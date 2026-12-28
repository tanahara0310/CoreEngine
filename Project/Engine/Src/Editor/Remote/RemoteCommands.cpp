#include "pch.h"
#include "RemoteCommands.h"
#include "RemoteCommandSupport.h"
#include "RemoteLogRelay.h"

#include "Diagnostics/EngineStats.h"
#include "Editor/Scene/SceneDebugEditor.h"
#include "Editor/ShaderGraph/ShaderGraphAsset.h"
#include "EngineSystem/EngineSystem.h"
#include "EngineSystem/EngineVersion.h"
#include "EngineSystem/PlaybackState.h"
#include "EngineSystem/Subsystem/DebugSubsystem.h"
#include "Graphics/Model/ModelManager.h"
#include "Graphics/Shader/ShaderCompiler.h"
#include "Scene/SceneManager.h"
#include "Utility/CVar/CVar.h"
#include "Utility/CVar/CVarRegistry.h"
#include "Utility/CVar/CVarTemporaryValues.h"
#include "Utility/FrameRate/Time.h"
#include "Utility/Logger/Logger.h"
#include "Utility/Path/ProjectPaths.h"
#include "Utility/String/Utf8.h"

#include <array>
#include <charconv>
#include <cmath>
#include <format>
#include <limits>
#include <type_traits>

namespace CoreEngine::Editor
{
    namespace
    {
        using json = nlohmann::json;

        constexpr double kPlaybackTimeoutSec = 10.0;
        constexpr double kSceneTimeoutSec = 120.0;
        constexpr double kLogTimeoutSec = 30.0;
        constexpr int64_t kMaxWaitFrames = 1'000'000;

        constexpr const char* BuildName()
        {
#if defined(_DEBUG)
            return "Debug";
#else
            return "Development";
#endif
        }

        SceneManager* FindSceneManager(const RemoteCommandContext& context)
        {
            return context.engine ? context.engine->GetSceneManager() : nullptr;
        }

        SceneDebugEditor* FindSceneEditor(const RemoteCommandContext& context)
        {
            DebugSubsystem* const debug = context.engine ? context.engine->GetDebugSubsystem() : nullptr;
            GameDebugUI* const ui = debug ? debug->GetGameDebugUI() : nullptr;
            return ui ? ui->GetSceneDebugEditor() : nullptr;
        }

        bool IsSceneDirty(const RemoteCommandContext& context)
        {
            const SceneDebugEditor* const editor = FindSceneEditor(context);
            return editor && editor->IsSceneDirty();
        }

        /// @brief シーンの切り替えが終わり、読み込み中の資源が無いか
        bool IsSceneSettled(EngineSystem* engine, const SceneManager& scenes)
        {
            if (scenes.IsSceneChangePending() || !scenes.CanLoadSceneNow()) {
                return false;
            }
            ModelManager* const models = engine ? engine->GetService<ModelManager>() : nullptr;
            if (!models) {
                return true;
            }
            models->UpdateResourceCacheStats();
            return EngineStats::GetInstance().GetResourceCacheStats().loadingResourceCount == 0;
        }

        json StateBody()
        {
            return { { "state", PlaybackStateName() } };
        }

        // ── CVar ──────────────────────────────────────────

        json ValueToJson(const CVarValue& value)
        {
            return std::visit([](const auto& v) -> json {
                using T = std::decay_t<decltype(v)>;
                if constexpr (std::is_same_v<T, float>) {
                    return ShortestDouble(v);
                } else if constexpr (std::is_arithmetic_v<T>) {
                    return v;
                } else if constexpr (std::is_same_v<T, Vector2>) {
                    return json::array({ ShortestDouble(v.x), ShortestDouble(v.y) });
                } else if constexpr (std::is_same_v<T, Vector3>) {
                    return json::array({ ShortestDouble(v.x), ShortestDouble(v.y), ShortestDouble(v.z) });
                } else {
                    return json::array({ ShortestDouble(v.x), ShortestDouble(v.y), ShortestDouble(v.z), ShortestDouble(v.w) });
                }
            }, value);
        }

        CVarValue DefaultValue(const ICVar& cvar)
        {
            return VisitCVarType(cvar.GetType(), [&](auto* tag) -> CVarValue {
                using T = std::remove_pointer_t<decltype(tag)>;
                return cvar.As<T>()->GetDefault();
            });
        }

        json CVarToJson(const ICVar& cvar, bool detailed)
        {
            json result = {
                { "name", cvar.GetName() },
                { "type", CVarTypeName(cvar.GetType()) },
                { "value", ValueToJson(CVarTemporaryValues::Read(cvar)) },
                { "temporary", CVarTemporaryValues::IsTemporary(cvar) },
            };
            if (!detailed) {
                return result;
            }
            result["default"] = ValueToJson(DefaultValue(cvar));
            const char* const description = cvar.GetDescription();
            result["description"] = description ? description : "";
            if (const CVarRange range = cvar.GetRange(); range.valid) {
                result["range"] = json::array({ ShortestDouble(range.min), ShortestDouble(range.max) });
            }
            if (const CVarValue* const saved = CVarTemporaryValues::FindSaved(cvar)) {
                result["saved"] = ValueToJson(*saved);
            }
            result["noSave"] = HasFlag(cvar.GetFlags(), CVarFlags::NoSave);
            return result;
        }

        /// @brief 数の配列を Vector へ読む
        template <class T, size_t N>
        std::optional<T> ReadVector(const json& node, const std::array<float T::*, N>& members, size_t minCount)
        {
            if (!node.is_array() || node.size() < minCount || node.size() > N) {
                return std::nullopt;
            }
            T value{};
            if constexpr (std::is_same_v<T, Vector4>) {
                value.w = 1.0f;
            }
            for (size_t i = 0; i < node.size(); ++i) {
                if (!node[i].is_number()) {
                    return std::nullopt;
                }
                value.*members[i] = node[i].get<float>();
            }
            return value;
        }

        /// @brief 渡された値を cvar の型の値にする
        std::optional<CVarValue> ParseValue(const ICVar& cvar, const json& node, std::string& error)
        {
            const char* const name = cvar.GetName();
            switch (cvar.GetType()) {
            case CVarType::Bool:
                if (node.is_boolean()) {
                    return node.get<bool>();
                }
                if (node.is_number_integer() && (node.get<int64_t>() == 0 || node.get<int64_t>() == 1)) {
                    return node.get<int64_t>() != 0;
                }
                error = std::format("{} は bool なので true か false で渡してください", name);
                return std::nullopt;

            case CVarType::Int: {
                double number = 0.0;
                if (node.is_number_integer()) {
                    number = static_cast<double>(node.get<int64_t>());
                } else if (node.is_number_float()) {
                    number = node.get<double>();
                } else {
                    error = std::format("{} は int なので整数で渡してください", name);
                    return std::nullopt;
                }
                if (std::floor(number) != number
                    || number < static_cast<double>(std::numeric_limits<int>::min())
                    || number > static_cast<double>(std::numeric_limits<int>::max())) {
                    error = std::format("{} は int なので整数で渡してください", name);
                    return std::nullopt;
                }
                return static_cast<int>(number);
            }

            case CVarType::Float:
                if (node.is_number()) {
                    return node.get<float>();
                }
                error = std::format("{} は float なので数で渡してください", name);
                return std::nullopt;

            case CVarType::Vector2:
                if (auto value = ReadVector<Vector2, 2>(node, { &Vector2::x, &Vector2::y }, 2)) {
                    return *value;
                }
                error = std::format("{} は Vector2 なので [x, y] で渡してください", name);
                return std::nullopt;

            case CVarType::Vector3:
                if (auto value = ReadVector<Vector3, 3>(node, { &Vector3::x, &Vector3::y, &Vector3::z }, 3)) {
                    return *value;
                }
                error = std::format("{} は Vector3 なので [x, y, z] で渡してください", name);
                return std::nullopt;

            case CVarType::Color:
                if (auto value = ReadVector<Vector4, 4>(node, { &Vector4::x, &Vector4::y, &Vector4::z, &Vector4::w }, 3)) {
                    return *value;
                }
                error = std::format("{} は Color なので [r, g, b] か [r, g, b, a] で渡してください", name);
                return std::nullopt;
            }
            error = std::format("{} の型を扱えません", name);
            return std::nullopt;
        }

        /// @brief 範囲の外なら理由を返す（色は範囲を見ない）
        std::optional<std::string> CheckRange(const ICVar& cvar, const CVarValue& value)
        {
            const CVarRange range = cvar.GetRange();
            if (!range.valid) {
                return std::nullopt;
            }
            const auto outside = [&](float v) { return v < range.min || v > range.max; };
            const bool isOutside = std::visit([&](const auto& v) {
                using T = std::decay_t<decltype(v)>;
                if constexpr (std::is_same_v<T, int> || std::is_same_v<T, float>) {
                    return outside(static_cast<float>(v));
                } else if constexpr (std::is_same_v<T, Vector2>) {
                    return outside(v.x) || outside(v.y);
                } else if constexpr (std::is_same_v<T, Vector3>) {
                    return outside(v.x) || outside(v.y) || outside(v.z);
                } else {
                    return false;
                }
            }, value);
            if (!isOutside) {
                return std::nullopt;
            }
            return std::format("{} の範囲は {} 〜 {} です", cvar.GetName(), range.min, range.max);
        }

        ICVar* FindCVar(const std::string& name, std::string& error)
        {
            ICVar* const cvar = CVarRegistry::Get().Find(name);
            if (!cvar) {
                error = std::format("その CVar はありません: {}（cvar.list で一覧）", name);
            }
            return cvar;
        }

        std::optional<LogLevel> ParseLogLevel(std::string_view name)
        {
            constexpr LogLevel kLevels[] = {
                LogLevel::Trace, LogLevel::Debug, LogLevel::Info, LogLevel::Warn, LogLevel::Error, LogLevel::Critical,
            };
            for (const LogLevel level : kLevels) {
                if (name == LogLevelName(level)) {
                    return level;
                }
            }
            return std::nullopt;
        }

        // ── 命令 ──────────────────────────────────────────

        RemoteOutcome RunHello(RemoteCommandContext& context, const json&)
        {
            json commands = json::array();
            for (const RemoteCommand& command : GetRemoteCommands()) {
                commands.push_back({ { "name", std::string(command.name) }, { "summary", std::string(command.summary) } });
            }
            const SceneManager* const scenes = FindSceneManager(context);
            const std::filesystem::path& root = ProjectPaths::ProjectRoot();
            return RemoteReply::Ok({
                { "engine", "CoreEngine" },
                { "version", kEngineVersion },
                { "build", BuildName() },
                { "project", WideToUtf8(root.filename().wstring()) },
                { "projectRoot", WideToUtf8(root.wstring()) },
                { "pid", static_cast<uint32_t>(GetCurrentProcessId()) },
                { "port", context.port },
                { "scene", scenes ? scenes->GetCurrentSceneName() : std::string{} },
                { "state", PlaybackStateName() },
                { "unsaved", IsSceneDirty(context) },
                { "frame", Time::FrameCount() },
                { "commands", std::move(commands) },
            });
        }

        RemoteOutcome RunPlay(RemoteCommandContext&, const json&)
        {
            PlaybackStateManager& playback = PlaybackStateManager::GetInstance();
            if (playback.IsPaused()) {
                playback.TogglePause();
            }
            if (playback.IsPlaying()) {
                return RemoteReply::Ok(StateBody());
            }
            playback.Play();
            return RemoteOutcome::Wait(
                []() -> std::optional<RemoteReply> {
                    PlaybackStateManager& playback = PlaybackStateManager::GetInstance();
                    // 一時停止で始める設定のときも動かす
                    if (playback.IsPaused()) {
                        playback.TogglePause();
                    }
                    if (!playback.IsPlaying()) {
                        return std::nullopt;
                    }
                    return RemoteReply::Ok(StateBody());
                },
                kPlaybackTimeoutSec,
                "再生が始まりませんでした（シーンの読み込み中などで断られています）",
                [] { PlaybackStateManager::GetInstance().Stop(); });
        }

        RemoteOutcome RunStop(RemoteCommandContext&, const json&)
        {
            PlaybackStateManager& playback = PlaybackStateManager::GetInstance();
            if (playback.IsEditing()) {
                return RemoteReply::Ok(StateBody());
            }
            playback.Stop();
            return RemoteOutcome::Wait(
                []() -> std::optional<RemoteReply> {
                    if (!PlaybackStateManager::GetInstance().IsEditing()) {
                        return std::nullopt;
                    }
                    return RemoteReply::Ok(StateBody());
                },
                kPlaybackTimeoutSec,
                "停止できませんでした");
        }

        RemoteOutcome RunPause(RemoteCommandContext&, const json&)
        {
            PlaybackStateManager& playback = PlaybackStateManager::GetInstance();
            if (playback.IsEditing()) {
                return RemoteReply::Fail("再生していません（play の後に使ってください）");
            }
            playback.Pause();
            return RemoteOutcome::Wait(
                []() -> std::optional<RemoteReply> {
                    if (!PlaybackStateManager::GetInstance().IsPaused()) {
                        return std::nullopt;
                    }
                    return RemoteReply::Ok(StateBody());
                },
                kPlaybackTimeoutSec,
                "一時停止できませんでした");
        }

        RemoteOutcome RunSceneList(RemoteCommandContext& context, const json&)
        {
            const SceneManager* const scenes = FindSceneManager(context);
            if (!scenes) {
                return RemoteReply::Fail("シーンの管理がまだありません");
            }
            return RemoteReply::Ok({
                { "scenes", scenes->GetAllSceneNames() },
                { "current", scenes->GetCurrentSceneName() },
            });
        }

        RemoteOutcome RunSceneOpen(RemoteCommandContext& context, const json& arguments)
        {
            RemoteArguments args(arguments);
            const std::string name = args.RequiredString("name");
            const bool discard = args.Bool("discard", false);
            const double timeoutSec = args.Number("timeoutSec", kSceneTimeoutSec);
            if (args.HasError()) {
                return RemoteReply::Fail(args.Error());
            }

            SceneManager* const scenes = FindSceneManager(context);
            if (!scenes) {
                return RemoteReply::Fail("シーンの管理がまだありません");
            }
            if (!scenes->HasScene(name)) {
                return RemoteReply::Fail(std::format("そのシーンはありません: {}（scene.list で一覧）", name));
            }
            if (PlaybackStateManager::GetInstance().IsInPlayMode()) {
                return RemoteReply::Fail("再生中はシーンを開けません（先に stop）");
            }
            if (scenes->IsSceneChangePending() || !scenes->CanLoadSceneNow()) {
                return RemoteReply::Fail("ほかのシーンを読み込み中です（wait.scene で待ってから）");
            }
            if (IsSceneDirty(context) && !discard) {
                return RemoteReply::Fail("保存していない変更があります。捨てて開くなら discard: true を付けてください");
            }

            scenes->ChangeScene(name);
            EngineSystem* const engine = context.engine;
            return RemoteOutcome::Wait(
                [engine, scenes, name]() -> std::optional<RemoteReply> {
                    if (scenes->IsSceneChangePending() || !scenes->CanLoadSceneNow()) {
                        return std::nullopt;
                    }
                    if (scenes->GetCurrentSceneName() != name) {
                        return RemoteReply::Fail(std::format("{} を開けませんでした（今のシーンは {}）",
                            name, scenes->GetCurrentSceneName()));
                    }
                    if (!IsSceneSettled(engine, *scenes)) {
                        return std::nullopt;
                    }
                    return RemoteReply::Ok({ { "scene", name } });
                },
                timeoutSec,
                "シーンの読み込みが時間内に終わりませんでした");
        }

        RemoteOutcome RunCVarGet(RemoteCommandContext&, const json& arguments)
        {
            RemoteArguments args(arguments);
            const std::string name = args.RequiredString("name");
            if (args.HasError()) {
                return RemoteReply::Fail(args.Error());
            }
            std::string error;
            const ICVar* const cvar = FindCVar(name, error);
            if (!cvar) {
                return RemoteReply::Fail(error);
            }
            return RemoteReply::Ok(CVarToJson(*cvar, true));
        }

        RemoteOutcome RunCVarList(RemoteCommandContext&, const json& arguments)
        {
            RemoteArguments args(arguments);
            const std::string prefix = args.String("prefix");
            if (args.HasError()) {
                return RemoteReply::Fail(args.Error());
            }
            json list = json::array();
            for (const ICVar* const cvar : CVarRegistry::Get().GetByPrefix(prefix)) {
                list.push_back(CVarToJson(*cvar, false));
            }
            return RemoteReply::Ok({ { "cvars", std::move(list) } });
        }

        RemoteOutcome RunCVarSet(RemoteCommandContext&, const json& arguments)
        {
            RemoteArguments args(arguments);
            const std::string name = args.RequiredString("name");
            const json* const valueNode = args.Find("value");
            if (args.HasError()) {
                return RemoteReply::Fail(args.Error());
            }
            if (!valueNode) {
                return RemoteReply::Fail("引数 value がありません");
            }
            std::string error;
            ICVar* const cvar = FindCVar(name, error);
            if (!cvar) {
                return RemoteReply::Fail(error);
            }
            const std::optional<CVarValue> value = ParseValue(*cvar, *valueNode, error);
            if (!value) {
                return RemoteReply::Fail(error);
            }
            if (const std::optional<std::string> outside = CheckRange(*cvar, *value)) {
                return RemoteReply::Fail(*outside);
            }
            const CVarValue previous = CVarTemporaryValues::Read(*cvar);
            if (!CVarTemporaryValues::Assign(*cvar, *value)) {
                return RemoteReply::Fail(std::format("{} へ書けませんでした", name));
            }
            json body = CVarToJson(*cvar, true);
            body["previous"] = ValueToJson(previous);
            return RemoteReply::Ok(std::move(body));
        }

        RemoteOutcome RunCVarReset(RemoteCommandContext&, const json& arguments)
        {
            RemoteArguments args(arguments);
            const std::string name = args.String("name");
            if (args.HasError()) {
                return RemoteReply::Fail(args.Error());
            }
            if (name.empty()) {
                const size_t restored = CVarTemporaryValues::RestoreAll();
                return RemoteReply::Ok({ { "restored", restored } });
            }
            std::string error;
            ICVar* const cvar = FindCVar(name, error);
            if (!cvar) {
                return RemoteReply::Fail(error);
            }
            const bool restored = CVarTemporaryValues::Restore(*cvar);
            json body = CVarToJson(*cvar, false);
            body["restored"] = restored ? 1 : 0;
            return RemoteReply::Ok(std::move(body));
        }

        RemoteOutcome RunWaitFrames(RemoteCommandContext&, const json& arguments)
        {
            RemoteArguments args(arguments);
            const double count = args.Number("count", 1.0);
            const double timeoutSec = args.Number("timeoutSec", 0.0);
            if (args.HasError()) {
                return RemoteReply::Fail(args.Error());
            }
            if (std::floor(count) != count || count < 1.0 || count > static_cast<double>(kMaxWaitFrames)) {
                return RemoteReply::Fail(std::format("count は 1 〜 {} の整数で渡してください", kMaxWaitFrames));
            }
            const uint64_t target = Time::FrameCount() + static_cast<uint64_t>(count);
            return RemoteOutcome::Wait(
                [target]() -> std::optional<RemoteReply> {
                    if (Time::FrameCount() < target) {
                        return std::nullopt;
                    }
                    return RemoteReply::Ok({ { "frame", Time::FrameCount() } });
                },
                timeoutSec,
                "決めたフレームの数が時間内に進みませんでした");
        }

        RemoteOutcome RunWaitScene(RemoteCommandContext& context, const json& arguments)
        {
            RemoteArguments args(arguments);
            const double timeoutSec = args.Number("timeoutSec", kSceneTimeoutSec);
            if (args.HasError()) {
                return RemoteReply::Fail(args.Error());
            }
            SceneManager* const scenes = FindSceneManager(context);
            if (!scenes) {
                return RemoteReply::Fail("シーンの管理がまだありません");
            }
            EngineSystem* const engine = context.engine;
            return RemoteOutcome::Wait(
                [engine, scenes]() -> std::optional<RemoteReply> {
                    if (!IsSceneSettled(engine, *scenes)) {
                        return std::nullopt;
                    }
                    return RemoteReply::Ok({ { "scene", scenes->GetCurrentSceneName() } });
                },
                timeoutSec,
                "シーンの読み込みが時間内に終わりませんでした");
        }

        RemoteOutcome RunWaitLog(RemoteCommandContext& context, const json& arguments)
        {
            RemoteArguments args(arguments);
            const std::string contains = args.String("contains");
            const std::string category = args.String("category");
            const double after = args.Number("after", static_cast<double>(context.logMark));
            const double timeoutSec = args.Number("timeoutSec", kLogTimeoutSec);
            if (args.HasError()) {
                return RemoteReply::Fail(args.Error());
            }
            if (contains.empty() && category.empty()) {
                return RemoteReply::Fail("contains か category のどちらかを渡してください");
            }
            if (after < 0.0) {
                return RemoteReply::Fail("after は 0 以上で渡してください");
            }
            RemoteLogRelay* const logs = context.logs;
            const uint64_t mark = static_cast<uint64_t>(after);
            return RemoteOutcome::Wait(
                [logs, mark, contains, category]() -> std::optional<RemoteReply> {
                    std::optional<RemoteLogRelay::Line> line = logs->FindSince(mark, contains, category);
                    if (!line) {
                        return std::nullopt;
                    }
                    return RemoteReply::Ok(RemoteLogRelay::ToJson(*line));
                },
                timeoutSec,
                std::format("ログに「{}」が時間内に出ませんでした", contains.empty() ? category : contains));
        }

        RemoteOutcome RunLogSubscribe(RemoteCommandContext& context, const json& arguments)
        {
            RemoteArguments args(arguments);
            const std::string levelName = args.String("level", "info");
            std::vector<std::string> categories = args.StringList("categories");
            if (args.HasError()) {
                return RemoteReply::Fail(args.Error());
            }
            const std::optional<LogLevel> level = ParseLogLevel(levelName);
            if (!level) {
                return RemoteReply::Fail(std::format("level は trace / debug / info / warn / error / critical のどれかです（{}）", levelName));
            }
            json body = { { "level", LogLevelName(*level) }, { "categories", categories } };
            context.logs->Subscribe(*level, std::move(categories));
            return RemoteReply::Ok(std::move(body));
        }

        RemoteOutcome RunLogUnsubscribe(RemoteCommandContext& context, const json&)
        {
            context.logs->Unsubscribe();
            return RemoteReply::Ok();
        }

        RemoteOutcome RunQuit(RemoteCommandContext& context, const json& arguments)
        {
            RemoteArguments args(arguments);
            const bool discard = args.Bool("discard", false);
            if (args.HasError()) {
                return RemoteReply::Fail(args.Error());
            }
            if (IsSceneDirty(context) && !discard) {
                return RemoteReply::Fail("保存していない変更があります。捨てて閉じるなら discard: true を付けてください");
            }
            context.quitRequested = true;
            return RemoteReply::Ok();
        }

        RemoteOutcome RunShaderGraphSave(RemoteCommandContext&, const json& arguments)
        {
            RemoteArguments args(arguments);
            const std::string path = args.RequiredString("path");
            if (args.HasError()) {
                return RemoteReply::Fail(args.Error());
            }
            const std::filesystem::path file = ProjectPaths::Resolve(path);
            Editor::ShaderGraph::Graph graph;
            std::string error;
            std::vector<std::string> warnings;
            if (!Editor::ShaderGraph::LoadGraphFile(file, graph, error, warnings)) {
                return RemoteReply::Fail(std::format("グラフを読めません: {}", error));
            }
            ShaderCompiler compiler;
            compiler.Initialize();
            const Editor::ShaderGraph::SaveResult result = Editor::ShaderGraph::SaveGraph(file, graph, compiler);
            if (!result.graphSaved || !result.error.empty()) {
                return RemoteReply::Fail(std::format("保存できません: {}", result.error));
            }
            return RemoteReply::Ok({
                { "shader", Logger::GetInstance().PathToUtf8(Editor::ShaderGraph::GeneratedShaderPath(file, graph.target)) },
                { "shaderWritten", result.shaderWritten },
                { "updatedMaterials", result.updatedMaterials },
                { "warnings", warnings },
            });
        }

        constexpr RemoteCommand kCommands[] = {
            { "hello",           "版・構成・プロジェクト・今のシーン・再生の状態・保存していない変更・命令の一覧", RunHello },
            { "play",            "再生する（再生が始まるまで待つ）", RunPlay },
            { "stop",            "停止して編集へ戻る（戻るまで待つ）", RunStop },
            { "pause",           "再生を一時停止する", RunPause },
            { "scene.list",      "開けるシーンの一覧", RunSceneList },
            { "scene.open",      "シーンを開く {name, discard} （読み込みが終わるまで待つ）", RunSceneOpen },
            { "cvar.get",        "CVar の値と説明 {name}", RunCVarGet },
            { "cvar.list",       "CVar の一覧 {prefix}", RunCVarList },
            { "cvar.set",        "CVar を一時的に変える {name, value}（保存されず、切れたら戻る）", RunCVarSet },
            { "cvar.reset",      "一時的に変えた CVar を戻す {name}（name が無ければ全部）", RunCVarReset },
            { "wait.frames",     "フレームが進むのを待つ {count}", RunWaitFrames },
            { "wait.scene",      "シーンの読み込みが終わるのを待つ {timeoutSec}", RunWaitScene },
            { "wait.log",        "ログに行が出るのを待つ {contains, category, after, timeoutSec}（既定は一つ前の命令から）", RunWaitLog },
            { "log.subscribe",   "ログを知らせで受け取る {level, categories}", RunLogSubscribe },
            { "log.unsubscribe", "ログの知らせをやめる", RunLogUnsubscribe },
            { "input.action",    "アクションを押したことにする {id, mode, frames, value}（tap は離すまで待つ）", RunInputAction },
            { "input.key",       "キーを押したことにする {key, mode, frames}（tap は離すまで待つ）", RunInputKey },
            { "input.clear",     "押したことにした入力を全部離す", RunInputClear },
            { "capture",         "画面を PNG に撮る {target, path}（書き終えるまで待つ）", RunCapture },
            { "object.find",     "オブジェクトを探す {name, tag}（無ければ全部）", RunObjectFind },
            { "object.get",      "オブジェクトの位置とコンポーネントの中身 {id か name}", RunObjectGet },
            { "cloth.stats",     "布ごとの計算の細かさ（full・half・rest）・粒子の数・伸び・固定した所のずれ・動ける距離からのはみ出し・当たる物へ入った深さ・壊れた粒子の数（読み戻すまで待つ）。positions を true にすると粒子の位置・付いていく先の位置・当たる形も返す", RunClothStats },
            { "script.call",     "スクリプトの関数を呼んで戻り値を返す {function, object, component, args}（再生中だけ）", RunScriptCall },
            { "ui.items",        "エディタの画面に描いた部品の一覧 {window, contains}", RunUiItems },
            { "ui.click",        "エディタの画面の部品を押す {label か x・y, window, button, double}（離すまで待つ）", RunUiClick },
            { "ui.hover",        "エディタの画面の部品にマウスを置いたままにする {label か x・y, wheel, ctrl, shift, alt, window}（wheel を渡すと、その場でホイールを回す）", RunUiHover },
            { "ui.drag",         "エディタの画面をドラッグする {label か x・y, dx, dy, frames, window, button}", RunUiDrag },
            { "ui.type",         "エディタの画面へ文字かキーを打つ {text か key, ctrl, shift, alt}", RunUiType },
            { "shadergraph.save", "シェーダーグラフを保存してシェーダを書き出す {path}（Application/Assets/… の綴り）", RunShaderGraphSave },
            { "quit",            "エディタを閉じる {discard}", RunQuit },
        };
    }

    double ShortestDouble(float value)
    {
        char buffer[32];
        const auto written = std::to_chars(buffer, buffer + sizeof(buffer), value);
        double result = value;
        if (written.ec == std::errc{}) {
            std::from_chars(buffer, written.ptr, result);
        }
        return result;
    }

    void ShortenFloats(nlohmann::json& value)
    {
        if (value.is_number_float()) {
            const double number = value.get<double>();
            const float narrow = static_cast<float>(number);
            if (std::isfinite(number) && static_cast<double>(narrow) == number) {
                value = ShortestDouble(narrow);
            }
            return;
        }
        if (value.is_structured()) {
            for (nlohmann::json& item : value) {
                ShortenFloats(item);
            }
        }
    }

    RemoteReply RemoteReply::Ok(nlohmann::json body)
    {
        RemoteReply reply;
        reply.body = body.is_null() ? nlohmann::json::object() : std::move(body);
        return reply;
    }

    RemoteReply RemoteReply::Fail(std::string message)
    {
        RemoteReply reply;
        reply.success = false;
        reply.message = std::move(message);
        return reply;
    }

    RemoteOutcome RemoteOutcome::Wait(RemoteWaiter waiter, double timeoutSec, std::string timeoutMessage,
                                      std::function<void()> onTimeout)
    {
        RemoteOutcome outcome;
        outcome.waiter = std::move(waiter);
        outcome.timeoutSec = timeoutSec;
        outcome.timeoutMessage = std::move(timeoutMessage);
        outcome.onTimeout = std::move(onTimeout);
        return outcome;
    }

    std::span<const RemoteCommand> GetRemoteCommands()
    {
        return kCommands;
    }

    const RemoteCommand* FindRemoteCommand(std::string_view name)
    {
        for (const RemoteCommand& command : kCommands) {
            if (command.name == name) {
                return &command;
            }
        }
        return nullptr;
    }

    const char* PlaybackStateName()
    {
        const PlaybackStateManager& playback = PlaybackStateManager::GetInstance();
        if (playback.IsEditing()) {
            return "editing";
        }
        return playback.IsPaused() ? "paused" : "playing";
    }

    const char* LogLevelName(LogLevel level)
    {
        switch (level) {
        case LogLevel::Trace:    return "trace";
        case LogLevel::Debug:    return "debug";
        case LogLevel::Warn:     return "warn";
        case LogLevel::Error:    return "error";
        case LogLevel::Critical: return "critical";
        default:                 return "info";
        }
    }
}
