#include "pch.h"
#include "Script/ScriptHost.h"

#include "Script/Binding/AnimationBinding.h"
#include "Script/Binding/AudioBinding.h"
#include "Script/Binding/BindingRegistrar.h"
#include "Script/Binding/CameraRigBinding.h"
#include "Script/Binding/CameraShakeBinding.h"
#include "Script/Binding/ComponentBinding.h"
#include "Script/Binding/GameObjectBinding.h"
#include "Script/Binding/LogBinding.h"
#include "Script/Binding/MathBinding.h"
#include "Script/Binding/PhysicsBinding.h"
#include "Script/Binding/CVarBinding.h"
#include "Script/Binding/GizmosBinding.h"
#include "Script/Binding/RainBinding.h"
#include "Script/Binding/UpscalingBinding.h"
#include "Script/Binding/RandomBinding.h"
#include "Script/Binding/RenderingBinding.h"
#include "Script/Binding/WaterBinding.h"
#include "Script/Binding/SceneBinding.h"
#include "Script/Binding/ScriptInputBinding.h"
#include "Script/Binding/SessionBinding.h"
#include "Script/Binding/TestBinding.h"
#include "Script/Binding/TimeBinding.h"
#include "Script/Binding/TweenBinding.h"
#include "Script/Binding/UIBinding.h"
#include "Script/Binding/DecalBinding.h"
#include "Script/Binding/VisualEffectBinding.h"
#include "Script/ScriptComponent.h"
#include "Script/ScriptComponentType.h"
#include "Script/ScriptDiagnostics.h"
#include "Script/ScriptPredefined.h"
#include "Utility/Logger/Logger.h"

#ifdef CORE_EDITOR
#include "Editor/Script/EditorScriptBinding.h"
#endif

#include <angelscript.h>
#include <scriptarray/scriptarray.h>
#include <scriptbuilder/scriptbuilder.h>
#include <scriptdictionary/scriptdictionary.h>
#include <scripthelper/scripthelper.h>
#include <scriptmath/scriptmath.h>
#include <scriptstdstring/scriptstdstring.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <exception>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <vector>

namespace CoreEngine
{
    namespace
    {
        constexpr const char* kModuleName = "Game";
        constexpr const char* kComponentBaseName = "CoreEngine::ScriptComponent";

        /// エンジンのユーザーデータに実行環境を置くときの種類
        constexpr asPWORD kHostUserDataType = 0x436F7245;

#ifdef CORE_EDITOR
        struct LineBudget
        {
            uint32_t lines = 0;
            uint32_t limit = 0;
        };

        void CountLine(asIScriptContext* context, void* userData)
        {
            auto* const budget = static_cast<LineBudget*>(userData);
            if (++budget->lines > budget->limit) {
                context->Abort();
            }
        }
#endif

        /// @brief `#include` を読み飛ばす（フォルダの `.as` はすべて読み込み済み）
        int IgnoreInclude(const char* include, const char* from, CScriptBuilder* builder, void* userData)
        {
            (void)include;
            (void)from;
            (void)builder;
            (void)userData;
            return 0;
        }

        std::string ToGenericUtf8(const std::filesystem::path& path)
        {
            const std::u8string text = path.generic_u8string();
            return std::string(text.begin(), text.end());
        }

        /// @brief フォルダの `.as` を集める（相対パスの綴り順）
        std::vector<std::filesystem::path> CollectScriptFiles(const std::filesystem::path& root)
        {
            std::vector<std::filesystem::path> files;
            std::error_code ec;
            if (!std::filesystem::is_directory(root, ec)) {
                return files;
            }

            for (auto it = std::filesystem::recursive_directory_iterator(root, ec);
                 !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
                const std::filesystem::path relative = it->path().lexically_relative(root);
#ifndef CORE_EDITOR
                if (it.depth() == 0 && it->is_directory(ec) && relative == "Editor") {
                    it.disable_recursion_pending();
                    continue;
                }
#endif
                if (!it->is_regular_file(ec) || it->path().extension() != ".as") {
                    continue;
                }
                files.push_back(relative);
            }

            std::sort(files.begin(), files.end(), [](const std::filesystem::path& a, const std::filesystem::path& b) {
                return a.generic_u8string() < b.generic_u8string();
            });
            return files;
        }

        /// @brief ファイルの中身を読む（先頭の UTF-8 の BOM は落とす）
        bool ReadScriptText(const std::filesystem::path& path, std::string& out)
        {
            std::ifstream stream(path, std::ios::binary);
            if (!stream) {
                return false;
            }
            out.assign(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
            if (out.size() >= 3 &&
                static_cast<unsigned char>(out[0]) == 0xEF &&
                static_cast<unsigned char>(out[1]) == 0xBB &&
                static_cast<unsigned char>(out[2]) == 0xBF) {
                out.erase(0, 3);
            }
            return true;
        }
    }

    namespace
    {
        /// @brief 束縛した関数が投げた C++ の例外を、中身の分かるスクリプトの例外にする
        void TranslateAppException(asIScriptContext* context, void*)
        {
            try {
                throw;
            } catch (const std::exception& exception) {
                context->SetException(exception.what());
            } catch (...) {
                context->SetException("C++ の例外（型が分からない）");
            }
        }

        /// @brief スクリプトのクラスを書いた節（ファイル）の名前を、そのクラスのスクリプトの関数から引く
        /// @return 引けなければ空
        std::string FindDeclaringSection(const asITypeInfo& type)
        {
            const auto sectionOf = [](const asIScriptFunction* function) -> std::string {
                const char* section = nullptr;
                if (function && function->GetDeclaredAt(&section, nullptr, nullptr) >= 0 && section && section[0] != '\0') {
                    return section;
                }
                return {};
            };
            for (asUINT i = 0; i < type.GetMethodCount(); ++i) {
                const asIScriptFunction* const method = type.GetMethodByIndex(i, false);
                if (method && method->GetObjectType() == &type) {
                    if (std::string section = sectionOf(method); !section.empty()) {
                        return section;
                    }
                }
            }
            for (asUINT i = 0; i < type.GetBehaviourCount(); ++i) {
                asEBehaviours behaviour = asBEHAVE_CONSTRUCT;
                if (std::string section = sectionOf(type.GetBehaviourByIndex(i, &behaviour)); !section.empty()) {
                    return section;
                }
            }
            for (asUINT i = 0; i < type.GetFactoryCount(); ++i) {
                if (std::string section = sectionOf(type.GetFactoryByIndex(i)); !section.empty()) {
                    return section;
                }
            }
            return {};
        }

        /// @brief パスのファイル名から拡張子を除いた部分（区切りは `/`）
        std::string FileStem(const std::string& path)
        {
            const std::size_t slash = path.find_last_of('/');
            const std::size_t begin = slash == std::string::npos ? 0 : slash + 1;
            const std::size_t dot = path.find_last_of('.');
            const std::size_t end = (dot == std::string::npos || dot < begin) ? path.size() : dot;
            return path.substr(begin, end - begin);
        }

        /// @brief スクリプトに書かれたクラスの宣言 1 つ
        struct ClassDeclaration
        {
            std::string nameSpace; ///< 名前空間（`A::B`。無ければ空）
            std::string name;      ///< クラス名
            std::string section;   ///< ファイル
            int row = 0;           ///< 行（1 から）

            /// @brief 名前空間つきの名前
            std::string QualifiedName() const { return nameSpace.empty() ? name : nameSpace + "::" + name; }

            /// @brief 場所（`ファイル N 行目`）
            std::string Place() const { return section + " " + std::to_string(row) + " 行目"; }
        };

        /// @brief ソースの字句 1 つ
        struct Token
        {
            std::string_view text;
            asETokenClass kind = asTC_UNKNOWN;
            int row = 0; ///< 行（1 から）
        };

        /// @brief ソースを字句に分ける（空白とコメントは除く）
        std::vector<Token> Tokenize(const asIScriptEngine& engine, const std::string& text)
        {
            std::vector<Token> tokens;
            int row = 1;
            for (std::size_t at = 0; at < text.size();) {
                asUINT length = 0;
                const asETokenClass kind = engine.ParseToken(text.data() + at, text.size() - at, &length);
                const std::size_t step = (std::min)(static_cast<std::size_t>((std::max)(length, 1u)), text.size() - at);
                const std::string_view piece(text.data() + at, step);
                if (kind != asTC_WHITESPACE && kind != asTC_COMMENT) {
                    tokens.push_back(Token{ piece, kind, row });
                }
                row += static_cast<int>(std::count(piece.begin(), piece.end(), '\n'));
                at += step;
            }
            return tokens;
        }

        /// @brief エンジンの名前空間の直下の名前（型・列挙・funcdef・関数と、Time などの下の名前空間）を集める
        std::unordered_set<std::string> CollectEngineNames(const asIScriptEngine& engine)
        {
            std::unordered_set<std::string> names;
            const std::string root = Script::kEngineNamespace;
            const std::string prefix = root + "::";
            const auto add = [&](const char* nameSpace, const char* name) {
                const std::string_view space = nameSpace ? nameSpace : "";
                if (space == root) {
                    if (name) {
                        names.insert(name);
                    }
                } else if (space.starts_with(prefix)) {
                    const std::string_view rest = space.substr(prefix.size());
                    names.insert(std::string(rest.substr(0, rest.find("::"))));
                }
                };
            for (asUINT i = 0; i < engine.GetObjectTypeCount(); ++i) {
                if (const asITypeInfo* const type = engine.GetObjectTypeByIndex(i)) {
                    add(type->GetNamespace(), type->GetName());
                }
            }
            for (asUINT i = 0; i < engine.GetEnumCount(); ++i) {
                if (const asITypeInfo* const type = engine.GetEnumByIndex(i)) {
                    add(type->GetNamespace(), type->GetName());
                }
            }
            for (asUINT i = 0; i < engine.GetFuncdefCount(); ++i) {
                if (const asITypeInfo* const type = engine.GetFuncdefByIndex(i)) {
                    add(type->GetNamespace(), type->GetName());
                }
            }
            for (asUINT i = 0; i < engine.GetGlobalFunctionCount(); ++i) {
                if (const asIScriptFunction* const function = engine.GetGlobalFunctionByIndex(i)) {
                    add(function->GetNamespace(), function->GetName());
                }
            }
            return names;
        }

        /// @brief ソースの字句を順に読み、クラスの宣言を集める（コメントと文字列の中は見ない）
        void CollectClassDeclarations(const asIScriptEngine& engine, const std::string& section,
                                      const std::string& text, std::vector<ClassDeclaration>& out)
        {
            const std::vector<Token> tokens = Tokenize(engine, text);

            // 開いている波かっこごとに、名前空間ならその名前、それ以外なら空を積む
            std::vector<std::optional<std::string>> scopes;
            const auto isKeyword = [&tokens](std::size_t index, std::string_view word) {
                return index < tokens.size() && tokens[index].kind == asTC_KEYWORD && tokens[index].text == word;
                };

            for (std::size_t i = 0; i < tokens.size(); ++i) {
                if (isKeyword(i, "namespace")) {
                    std::string name;
                    std::size_t open = i + 1;
                    for (; open < tokens.size() && !isKeyword(open, "{"); ++open) {
                        name += tokens[open].text;
                    }
                    if (open < tokens.size()) {
                        scopes.emplace_back(std::move(name));
                        i = open;
                    }
                    continue;
                }
                if (isKeyword(i, "{")) {
                    scopes.emplace_back(std::nullopt);
                    continue;
                }
                if (isKeyword(i, "}")) {
                    if (!scopes.empty()) {
                        scopes.pop_back();
                    }
                    continue;
                }
                if (!isKeyword(i, "class") || i + 1 >= tokens.size() || tokens[i + 1].kind != asTC_IDENTIFIER) {
                    continue;
                }

                // `external shared class A;` のように `;` で終わるものは、ほかで書いたクラスを指すだけ
                const bool definition = !isKeyword(i + 2, ";");
                const bool atNamespaceScope = std::all_of(scopes.begin(), scopes.end(),
                    [](const std::optional<std::string>& scope) { return scope.has_value(); });
                if (definition && atNamespaceScope) {
                    ClassDeclaration declaration;
                    for (const std::optional<std::string>& scope : scopes) {
                        declaration.nameSpace += (declaration.nameSpace.empty() ? "" : "::") + *scope;
                    }
                    declaration.name = std::string(tokens[i + 1].text);
                    declaration.section = section;
                    declaration.row = tokens[i + 1].row;
                    out.push_back(std::move(declaration));
                }
                ++i;
            }
        }
    }

    ScriptHost::ScriptHost() = default;

    ScriptHost::~ScriptHost()
    {
        Shutdown();
    }

    bool ScriptHost::Initialize(const ScriptServices& services)
    {
        Logger& logger = Logger::GetInstance();

        engine_ = asCreateScriptEngine();
        if (!engine_) {
            logger.Logf(LogLevel::Error, LogCategory::Script, "AngelScript のエンジンを作れませんでした");
            return false;
        }

        engine_->SetUserData(this, kHostUserDataType);
        lifetimeToken_ = std::make_shared<int>(0);

        bool configured = engine_->SetMessageCallback(asFUNCTION(Script::OnCompilerMessage), nullptr, asCALL_CDECL) >= 0;
        configured = engine_->SetEngineProperty(asEP_COMPILER_WARNINGS, 2) >= 0 && configured;
        configured = engine_->SetContextCallbacks(&ScriptHost::RequestContext, &ScriptHost::ReturnContext, this) >= 0 && configured;
        configured = engine_->SetTranslateAppExceptionCallback(asFUNCTION(TranslateAppException), nullptr, asCALL_CDECL) >= 0 && configured;

        RegisterScriptArray(engine_, true);
        RegisterStdString(engine_);
        RegisterScriptDictionary(engine_);
        RegisterScriptMath(engine_);
        RegisterExceptionRoutines(engine_);

        // ここから先のエンジンの型と関数は CoreEngine の下へ登録する。
        // 既定の名前空間は登録の後も CoreEngine のままで、C++ から型を名前（Vector3 など）で引くときはここから探す
        configured = engine_->SetDefaultNamespace(Script::kEngineNamespace) >= 0 && configured;
        configured = Script::RegisterLogBinding(engine_) && configured;
        configured = Script::RegisterMathBinding(engine_) && configured;
        configured = Script::RegisterTimeBinding(engine_) && configured;
        configured = Script::RegisterGameObjectBinding(engine_) && configured;
        configured = Script::RegisterPhysicsBinding(engine_, services.engine) && configured;
        configured = Script::RegisterAnimationBinding(engine_) && configured;
        configured = Script::RegisterInputBinding(engine_, services.input) && configured;
        if (!services.input) {
            logger.Logf(LogLevel::Warn, LogCategory::Script, "入力が見つからないので、スクリプトの Input は常に押されていないを返します");
        }
        configured = Script::RegisterTweenBinding(engine_) && configured;
        configured = Script::RegisterUIBinding(engine_, services.engine) && configured;
        configured = Script::RegisterAudioBinding(engine_, services.audio) && configured;
        if (!services.audio) {
            logger.Logf(LogLevel::Warn, LogCategory::Script, "音が見つからないので、スクリプトの Audio は何も鳴らしません");
        }
        configured = Script::RegisterCameraShakeBinding(engine_) && configured;
        configured = Script::RegisterVisualEffectBinding(engine_, services.engine) && configured;
        configured = Script::RegisterDecalBinding(engine_, services.engine) && configured;
        configured = Script::RegisterCameraRigBinding(engine_) && configured;
        configured = Script::RegisterSceneBinding(engine_, services.engine) && configured;
        configured = Script::RegisterRenderingBinding(engine_, services.engine) && configured;
        configured = Script::RegisterWaterBinding(engine_, services.engine) && configured;
        configured = Script::RegisterRainBinding(engine_, services.engine) && configured;
        configured = Script::RegisterUpscalingBinding(engine_) && configured;
        if (!services.engine) {
            logger.Logf(LogLevel::Warn, LogCategory::Script, "エンジンが見つからないので、スクリプトの Scene・Rendering・Font・Physics・Water・Rain は何もしません");
        }
        configured = Script::RegisterSessionBinding(engine_) && configured;
        configured = Script::RegisterRandomBinding(engine_) && configured;
        configured = Script::RegisterCVarBinding(engine_) && configured;
        configured = Script::RegisterGizmosBinding(engine_) && configured;
        configured = Script::RegisterTestBinding(engine_) && configured;
#ifdef CORE_EDITOR
        configured = Editor::ScriptBinding::RegisterEditorGUI(engine_) && configured;
        configured = Editor::ScriptBinding::RegisterEditorScene(engine_) && configured;
        configured = Editor::ScriptBinding::RegisterEditorSceneView(engine_) && configured;
#endif
        // 手で書いた型（Transform・UIText・UIImage・Collider）を登録し終えてから、残りの型を記述子から作る
        configured = Script::RegisterComponentBinding(engine_) && configured;

        stringTypeId_ = engine_->GetTypeIdByDecl("string");
        vector2TypeId_ = engine_->GetTypeIdByDecl("Vector2");
        vector3TypeId_ = engine_->GetTypeIdByDecl("Vector3");
        vector4TypeId_ = engine_->GetTypeIdByDecl("Vector4");
        gameObjectHandleTypeId_ = engine_->GetTypeIdByDecl("GameObject@");
        if (!configured || stringTypeId_ < 0 || vector2TypeId_ < 0 || vector3TypeId_ < 0 || vector4TypeId_ < 0 ||
            gameObjectHandleTypeId_ < 0) {
            logger.Logf(LogLevel::Error, LogCategory::Script, "スクリプトから使う型と関数を登録できませんでした");
            return false;
        }

        logger.Logf(LogLevel::Info, LogCategory::Script, "AngelScript {} を初期化しました", asGetLibraryVersion());
        return true;
    }

    bool ScriptHost::CompileModule(const std::filesystem::path& root, CompiledModule& out)
    {
        Logger& logger = Logger::GetInstance();

        // 1 回目は今の中身そのまま。壊れたファイルはメッセージの受け先が集める
        std::set<std::string> broken;
        std::unordered_map<std::string, std::string> sources;
        engine_->SetMessageCallback(asFUNCTION(Script::OnCompilerMessage), &broken, asCALL_CDECL);
        const bool built = TryBuild(root, out, {}, sources);
        engine_->SetMessageCallback(asFUNCTION(Script::OnCompilerMessage), nullptr, asCALL_CDECL);

        if (built) {
            lastGoodSources_ = std::move(sources);
            return true;
        }
        ReportNameConflicts(sources);
        ReportMissingEngineUsing(broken, sources);

        // 2 回目は、壊れたファイルだけ最後に通った版へ戻して組み直す。
        // 書きかけの 1 つで、他のスクリプトまで前の状態へ戻るのを避けるため
        std::set<std::string> fallback;
        for (const std::string& section : broken) {
            if (lastGoodSources_.find(section) != lastGoodSources_.end()) {
                fallback.insert(section);
            }
        }
        if (fallback.empty()) {
            // 戻せる版が無い（起動して最初のコンパイルなど）
            return false;
        }

        sources.clear();
        if (!TryBuild(root, out, fallback, sources)) {
            logger.Logf(LogLevel::Error, LogCategory::Script,
                "壊れたファイルを前の版へ戻しても組めませんでした（{} 件）", fallback.size());
            return false;
        }

        // 戻したファイルは古いままなので、控えを上書きしない
        for (auto& [section, text] : sources) {
            if (fallback.find(section) == fallback.end()) {
                lastGoodSources_[section] = std::move(text);
            }
        }
        out.staleSections.assign(fallback.begin(), fallback.end());
        for (const std::string& section : out.staleSections) {
            logger.Logf(LogLevel::Warn, LogCategory::Script,
                "{} は直す前の版のまま動いています（このファイルのエラーを直すと入れ替わります）", section);
        }
        return true;
    }

    void ScriptHost::ReportNameConflicts(const std::unordered_map<std::string, std::string>& sources) const
    {
        std::vector<std::string> sections;
        sections.reserve(sources.size());
        for (const auto& [section, text] : sources) {
            sections.push_back(section);
        }
        std::sort(sections.begin(), sections.end());

        std::vector<ClassDeclaration> declarations;
        for (const std::string& section : sections) {
            CollectClassDeclarations(*engine_, section, sources.at(section), declarations);
        }

        Logger& logger = Logger::GetInstance();
        std::map<std::string, std::vector<const ClassDeclaration*>> byName;
        for (const ClassDeclaration& declaration : declarations) {
            byName[declaration.QualifiedName()].push_back(&declaration);

            const std::string lookup = "::" + declaration.QualifiedName();
            const asITypeInfo* const registered = engine_->GetTypeInfoByName(lookup.c_str());
            if (registered && declaration.name == registered->GetName() &&
                declaration.nameSpace == (registered->GetNamespace() ? registered->GetNamespace() : "")) {
                logger.Logf(LogLevel::Error, LogCategory::Script,
                    "クラス {}（{}）はエンジンの型と同じ名前なので使えません。名前を変えてください",
                    declaration.QualifiedName(), declaration.Place());
            }
        }

        for (const auto& [name, found] : byName) {
            if (found.size() < 2) {
                continue;
            }
            std::string places;
            for (const ClassDeclaration* declaration : found) {
                places += (places.empty() ? "" : "・") + declaration->Place();
            }
            logger.Logf(LogLevel::Error, LogCategory::Script,
                "クラス {} が {} か所で宣言されています（{}）。クラス名はフォルダが違ってもスクリプト全体で 1 つにしてください",
                name, found.size(), places);
        }
    }

    void ScriptHost::ReportMissingEngineUsing(const std::set<std::string>& brokenSections,
                                              const std::unordered_map<std::string, std::string>& sources) const
    {
        std::unordered_set<std::string> engineNames = CollectEngineNames(*engine_);

        // 基底クラス（CoreEngine の中に書いたクラス）はエンジンの名前に入れる。
        // ほかのクラスは、エンジンと同じ名前でもエンジンのものとして数えない
        std::unordered_set<std::string> scriptClasses;
        for (const auto& [section, text] : sources) {
            std::vector<ClassDeclaration> declarations;
            CollectClassDeclarations(*engine_, section, text, declarations);
            for (const ClassDeclaration& declaration : declarations) {
                if (declaration.nameSpace == Script::kEngineNamespace) {
                    engineNames.insert(declaration.name);
                } else {
                    scriptClasses.insert(declaration.name);
                }
            }
        }

        Logger& logger = Logger::GetInstance();
        for (const std::string& section : brokenSections) {
            const auto found = sources.find(section);
            if (found == sources.end()) {
                continue;
            }

            const std::vector<Token> tokens = Tokenize(*engine_, found->second);
            bool hasUsing = false;
            const Token* firstUse = nullptr;
            for (std::size_t i = 0; i < tokens.size(); ++i) {
                const Token& token = tokens[i];
                if (token.kind == asTC_KEYWORD && token.text == "using" && i + 2 < tokens.size()
                    && tokens[i + 1].text == "namespace" && tokens[i + 2].text == Script::kEngineNamespace) {
                    hasUsing = true;
                    break;
                }
                const bool qualified = i > 0 && (tokens[i - 1].text == "::" || tokens[i - 1].text == ".");
                if (!firstUse && token.kind == asTC_IDENTIFIER && !qualified
                    && engineNames.contains(std::string(token.text)) && !scriptClasses.contains(std::string(token.text))) {
                    firstUse = &token;
                }
            }
            if (hasUsing || !firstUse) {
                continue;
            }
            logger.Logf(LogLevel::Error, LogCategory::Script,
                "{} の {} 行目の {} はエンジンの機能です。ファイルの先頭に using namespace {}; を書くか、{}::{} と書いてください",
                section, firstUse->row, firstUse->text, Script::kEngineNamespace, Script::kEngineNamespace, firstUse->text);
        }
    }

    bool ScriptHost::TryBuild(const std::filesystem::path& root, CompiledModule& out,
                              const std::set<std::string>& fallbackSections,
                              std::unordered_map<std::string, std::string>& outSources)
    {
        Logger& logger = Logger::GetInstance();
        const auto started = std::chrono::steady_clock::now();
        const std::vector<std::filesystem::path> files = CollectScriptFiles(root);
        if (files.empty()) {
            logger.Logf(LogLevel::Warn, LogCategory::Script, "スクリプトがありません: {}", logger.PathToUtf8(root));
            return false;
        }

        // 今のモジュールを残したままコンパイルするので、名前は世代で分ける
        const std::string moduleName = std::string(kModuleName) + "@" + std::to_string(moduleGeneration_ + 1);
        CScriptBuilder builder;
        builder.SetIncludeCallback(&IgnoreInclude, nullptr);
        if (builder.StartNewModule(engine_, moduleName.c_str()) < 0) {
            logger.Logf(LogLevel::Error, LogCategory::Script, "スクリプトのモジュールを作れませんでした");
            return false;
        }

        std::string text;
        for (const std::filesystem::path& relative : files) {
            const std::string section = ToGenericUtf8(relative);
            if (fallbackSections.find(section) != fallbackSections.end()) {
                // このファイルだけ、最後に通った版で組む
                text = lastGoodSources_.at(section);
            }
            else if (!ReadScriptText(root / relative, text)) {
                logger.Logf(LogLevel::Error, LogCategory::Script, "スクリプトを読めません: {}", section);
                builder.GetModule()->Discard();
                return false;
            }
            outSources[section] = text;
            if (builder.AddSectionFromMemory(section.c_str(), text.c_str(), static_cast<unsigned int>(text.size())) < 0) {
                logger.Logf(LogLevel::Error, LogCategory::Script, "スクリプトを追加できません: {}", section);
                builder.GetModule()->Discard();
                return false;
            }
        }

        if (builder.BuildModule() < 0) {
            logger.Logf(LogLevel::Error, LogCategory::Script,
                "スクリプトのコンパイルに失敗しました（{} ファイル）", files.size());
            builder.GetModule()->Discard();
            return false;
        }
        asIScriptModule* const module = builder.GetModule();

        asITypeInfo* const base = module->GetTypeInfoByName(kComponentBaseName);
        if (!base) {
            logger.Logf(LogLevel::Error, LogCategory::Script,
                "クラス {} がありません（ScriptComponent.as）", kComponentBaseName);
            module->Discard();
            return false;
        }

        for (asUINT i = 0; i < module->GetObjectTypeCount(); ++i) {
            asITypeInfo* const type = module->GetObjectTypeByIndex(i);
            if (!type || type == base || !type->DerivesFrom(base)) {
                continue;
            }
            if ((type->GetFlags() & asOBJ_ABSTRACT) != 0) {
                continue;
            }
            out.types.push_back(std::make_unique<ScriptComponentType>(*this, type, base, builder));

            const ScriptComponentType& added = *out.types.back();
            logger.Logf(LogLevel::Info, LogCategory::Script, "コンポーネントの型 {}（{}）: プロパティ {} 個",
                added.GetName(), added.GetDisplayName(), added.GetDescriptor().properties.size());
        }

        // コンポーネントのクラスは「1 ファイルに 1 つ」「ファイル名 = クラス名」で書く。外れていても動かすが、警告を出す
        std::unordered_map<std::string, std::vector<std::string>> classesBySection;
        for (const auto& type : out.types) {
            const std::string section = FindDeclaringSection(*type->GetTypeInfo());
            if (section.empty()) {
                continue;
            }
            type->SetSourceSection(section);
            classesBySection[section].push_back(type->GetName());
            if (FileStem(section) != type->GetName()) {
                logger.Logf(LogLevel::Warn, LogCategory::Script,
                    "コンポーネントのクラス {} が {} に書かれています。ファイル名をクラス名と同じにしてください",
                    type->GetName(), section);
            }
        }
        for (const auto& [section, names] : classesBySection) {
            if (names.size() < 2) {
                continue;
            }
            std::string joined;
            for (const std::string& name : names) {
                joined += (joined.empty() ? "" : "・") + name;
            }
            logger.Logf(LogLevel::Warn, LogCategory::Script,
                "{} にコンポーネントのクラスが {} 個あります（{}）。1 ファイルに 1 つにしてください",
                section, names.size(), joined);
        }

        // ファイル名とクラス名が同じ型を先に並べる（名前空間違いで同じ名前のコンポーネントは、先の方が使われる）
        std::stable_partition(out.types.begin(), out.types.end(), [](const std::unique_ptr<ScriptComponentType>& type) {
            return FileStem(type->GetSourceSection()) == type->GetName();
            });

        out.module = module;
        const double elapsedMs =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
        logger.Logf(LogLevel::Info, LogCategory::Script,
            "スクリプト {} ファイルをコンパイルしました（コンポーネントの型 {} 個・{:.1f}ms）",
            files.size(), out.types.size(), elapsedMs);
#ifdef CORE_EDITOR
        if (moduleListener_.compiled) {
            moduleListener_.compiled(*module, builder, outSources);
        }
#endif
        return true;
    }

    bool ScriptHost::Build(const std::filesystem::path& root)
    {
        if (!engine_) {
            return false;
        }
        if (!components_.empty()) {
            Logger::GetInstance().Logf(LogLevel::Error, LogCategory::Script,
                "スクリプトのコンポーネントが {} 個残っているので、コンパイルし直せません（読み直しは Reload から行う）",
                components_.size());
            return false;
        }

        CompiledModule built;
        if (!CompileModule(root, built)) {
            return false;
        }
#ifdef CORE_EDITOR
        if (moduleListener_.discarding) {
            moduleListener_.discarding();
        }
#endif
        DiscardModule();
        module_ = built.module;
        types_ = std::move(built.types);
        ++moduleGeneration_;
#ifdef CORE_EDITOR
        if (moduleListener_.swapped) {
            moduleListener_.swapped();
        }
#endif
        return true;
    }

    ScriptHost::ReloadReport ScriptHost::Reload(const std::filesystem::path& root)
    {
        Logger& logger = Logger::GetInstance();
        ReloadReport report;
        if (!engine_) {
            return report;
        }

        const auto started = std::chrono::steady_clock::now();
        CompiledModule built;
        if (!CompileModule(root, built)) {
            logger.Logf(LogLevel::Warn, LogCategory::Script,
                "スクリプトを読み直せないので、前のスクリプトのまま動かします");
            return report;
        }
        report.compiled = true;
        report.staleSections = std::move(built.staleSections);

        // 値を控えてスクリプトのオブジェクトを手放させてから、前のモジュールを捨てる
        const std::vector<ScriptComponent*> alive(components_.begin(), components_.end());
        for (ScriptComponent* const component : alive) {
            component->PrepareForReload();
        }
#ifdef CORE_EDITOR
        if (moduleListener_.discarding) {
            moduleListener_.discarding();
        }
#endif
        DiscardModule();
        for (asIScriptContext* const context : contextPool_) {
            context->Release();
        }
        contextPool_.clear();
        engine_->GarbageCollect(asGC_FULL_CYCLE);

        module_ = built.module;
        types_ = std::move(built.types);
        ++moduleGeneration_;

        std::unordered_map<std::string, std::size_t> orphans;
        for (ScriptComponent* const component : alive) {
            const ScriptComponentType* const type = FindType(component->GetTypeName());
            if (type && component->RebindType(*type)) {
                ++report.restored;
            } else {
                ++report.orphaned;
                ++orphans[component->GetTypeName()];
            }
        }
        for (const auto& [name, count] : orphans) {
            logger.Logf(LogLevel::Warn, LogCategory::Script,
                "クラス {} が無くなったので、そのコンポーネント {} 個は値を持ったまま止まります", name, count);
        }

        // 繋ぎ直しが全部済んでから知らせる（スクリプトが他のコンポーネントを引けるようにする）
        for (ScriptComponent* const component : alive) {
            component->NotifyScriptReloaded();
        }
#ifdef CORE_EDITOR
        if (moduleListener_.swapped) {
            moduleListener_.swapped();
        }
#endif

        report.elapsedMs =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
        return report;
    }

    const ScriptComponentType* ScriptHost::FindType(std::string_view name) const
    {
        for (const std::unique_ptr<ScriptComponentType>& type : types_) {
            if (type->GetName() == name) {
                return type.get();
            }
        }
        return nullptr;
    }

    void ScriptHost::Shutdown()
    {
        const std::vector<ScriptComponent*> alive(components_.begin(), components_.end());
        for (ScriptComponent* const component : alive) {
            component->ReleaseScriptObject();
        }
        components_.clear();
        DiscardModule();

        if (!engine_) {
            return;
        }
        engine_->GarbageCollect(asGC_FULL_CYCLE);
        engine_->SetContextCallbacks(nullptr, nullptr, nullptr);
        for (asIScriptContext* const context : contextPool_) {
            context->Release();
        }
        contextPool_.clear();
        lifetimeToken_.reset();
        engine_->ShutDownAndRelease();
        engine_ = nullptr;
        stringTypeId_ = 0;
        vector2TypeId_ = 0;
        vector3TypeId_ = 0;
        vector4TypeId_ = 0;
        gameObjectHandleTypeId_ = 0;
    }

    void ScriptHost::CollectGarbageStep()
    {
        if (engine_) {
            engine_->GarbageCollect(asGC_ONE_STEP);
        }
    }

    void ScriptHost::EndFrameStats()
    {
        FrameStats stats;
        for (const std::unique_ptr<ScriptComponentType>& type : types_) {
            type->RollFrameCost();
            stats.updateMs += type->GetLastFrameCostMs();
        }
        stats.liveComponents = components_.size();
        stats.pooledContexts = contextPool_.size();
        if (engine_) {
            asUINT currentSize = 0;
            engine_->GetGCStatistics(&currentSize);
            stats.gcObjects = currentSize;
        }
        frameStats_ = stats;
    }

    bool ScriptHost::WritePredefined(const std::filesystem::path& file) const
    {
        return engine_ && Script::WriteScriptPredefined(*engine_, file);
    }

    asIScriptObject* ScriptHost::CreateObject(const ScriptComponentType& type)
    {
        if (!engine_ || !type.GetTypeInfo()) {
            return nullptr;
        }
        return static_cast<asIScriptObject*>(engine_->CreateScriptObject(type.GetTypeInfo()));
    }

    bool ScriptHost::CallMethod(asIScriptFunction* function, asIScriptObject* object,
                                const std::function<std::string()>& describeCaller, std::uint32_t lineBudget)
    {
        if (!engine_ || !function || !object) {
            return false;
        }
        asIScriptContext* const context = engine_->RequestContext();
        if (!context) {
            return false;
        }

        int result = context->Prepare(function);
        if (result >= 0) {
            result = context->SetObject(object);
        }
        return RunPrepared(context, result, describeCaller, lineBudget);
    }

    bool ScriptHost::CallMethod(asIScriptFunction* function, asIScriptObject* object,
                                const std::function<int(asIScriptContext*)>& setArguments,
                                const std::function<std::string()>& describeCaller, std::uint32_t lineBudget)
    {
        if (!engine_ || !function || !object) {
            return false;
        }
        asIScriptContext* const context = engine_->RequestContext();
        if (!context) {
            return false;
        }

        int result = context->Prepare(function);
        if (result >= 0) {
            result = context->SetObject(object);
        }
        if (result >= 0 && setArguments) {
            result = setArguments(context);
        }
        return RunPrepared(context, result, describeCaller, lineBudget);
    }

    bool ScriptHost::CallFunction(asIScriptFunction* function, const std::function<int(asIScriptContext*)>& setArguments,
                                  const std::function<std::string()>& describeCaller, std::uint32_t lineBudget)
    {
        if (!engine_ || !function) {
            return false;
        }
        asIScriptContext* const context = engine_->RequestContext();
        if (!context) {
            return false;
        }

        int result = context->Prepare(function);
        if (result >= 0 && setArguments) {
            result = setArguments(context);
        }
        return RunPrepared(context, result, describeCaller, lineBudget);
    }

    ScriptHost* ScriptHost::FromEngine(asIScriptEngine* engine)
    {
        return engine ? static_cast<ScriptHost*>(engine->GetUserData(kHostUserDataType)) : nullptr;
    }

    bool ScriptHost::Invoke(asIScriptFunction* function, asIScriptObject* object,
                            const std::function<int(asIScriptContext*)>& setArguments,
                            const std::function<void(asIScriptContext*)>& readResult,
                            const std::function<std::string()>& describeCaller,
                            std::string* failure, std::uint32_t lineBudget)
    {
        if (!engine_ || !function) {
            if (failure) {
                *failure = "スクリプトのエンジンか関数がありません";
            }
            return false;
        }
        asIScriptContext* const context = engine_->RequestContext();
        if (!context) {
            if (failure) {
                *failure = "スクリプトのコンテキストを用意できませんでした";
            }
            return false;
        }

        int result = context->Prepare(function);
        if (result >= 0 && object) {
            result = context->SetObject(object);
        }
        if (result >= 0 && setArguments) {
            result = setArguments(context);
        }
        return RunPrepared(context, result, describeCaller, lineBudget, readResult, failure);
    }

    bool ScriptHost::RunPrepared(asIScriptContext* context, int result,
                                 const std::function<std::string()>& describeCaller, std::uint32_t lineBudget,
                                 const std::function<void(asIScriptContext*)>& readResult, std::string* failure)
    {
#ifdef CORE_EDITOR
        LineBudget budget;
        budget.limit = lineBudget;
        if (result >= 0) {
            result = context->SetLineCallback(asFUNCTION(CountLine), &budget, asCALL_CDECL);
        }
#endif
        if (result >= 0) {
            result = context->Execute();
        }

        const bool finished = result == asEXECUTION_FINISHED;
        if (finished) {
            if (readResult) {
                readResult(context);
            }
        } else {
            const std::string caller = describeCaller ? describeCaller() : std::string("スクリプト");
            std::string headline;
            if (result == asEXECUTION_EXCEPTION) {
                headline = caller + " で例外が起きました";
            } else if (result == asEXECUTION_ABORTED) {
                headline = caller + " が 1 回の呼び出しで " + std::to_string(lineBudget) + " 行を超えたので中断しました";
            } else {
                headline = caller + " を実行できませんでした（" + std::to_string(result) + "）";
            }
            Script::LogFailedExecution(context, headline);
            if (failure) {
                *failure = headline;
                const std::string exception = Script::DescribeException(context);
                if (!exception.empty()) {
                    *failure += "（" + exception + "）";
                }
            }
        }

#ifdef CORE_EDITOR
        context->ClearLineCallback();
#endif
        engine_->ReturnContext(context);
        return finished;
    }

    const char* ScriptHost::GetTypeDeclaration(int typeId) const
    {
        return engine_ ? engine_->GetTypeDeclaration(typeId) : nullptr;
    }

    int ScriptHost::GetArrayElementTypeId(int typeId) const
    {
        if (!engine_ || (typeId & asTYPEID_OBJHANDLE) != 0) {
            return -1;
        }
        const asITypeInfo* const type = engine_->GetTypeInfoById(typeId);
        if (!type || type->GetSubTypeCount() != 1 || !type->GetName() || std::string(type->GetName()) != "array") {
            return -1;
        }
        return type->GetSubTypeId(0);
    }

    void ScriptHost::RegisterComponent(ScriptComponent* component)
    {
        if (component) {
            components_.insert(component);
        }
    }

    void ScriptHost::UnregisterComponent(ScriptComponent* component)
    {
        components_.erase(component);
    }

    asIScriptContext* ScriptHost::RequestContext(asIScriptEngine* engine, void* userData)
    {
        auto* const host = static_cast<ScriptHost*>(userData);
        if (!host->contextPool_.empty()) {
            asIScriptContext* const context = host->contextPool_.back();
            host->contextPool_.pop_back();
            return context;
        }
        return engine->CreateContext();
    }

    void ScriptHost::ReturnContext(asIScriptEngine* engine, asIScriptContext* context, void* userData)
    {
        (void)engine;
        if (!context) {
            return;
        }
        context->Unprepare();
        static_cast<ScriptHost*>(userData)->contextPool_.push_back(context);
    }

    void ScriptHost::DiscardModule()
    {
        types_.clear();
        if (module_) {
            module_->Discard();
            module_ = nullptr;
        }
    }
}
