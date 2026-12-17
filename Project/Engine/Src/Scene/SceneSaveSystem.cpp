#include "pch.h"
#include <cstdint>
#include <fstream>
#include <iterator>
#include <limits>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "SceneSaveSystem.h"
#include "Collision/CollisionShape.h"
#include "GameObject/Component/Core/ObjectRef.h"
#include "GameObject/GameObjectManager.h"
#include "Graphics/Asset/AssetDatabase.h"
#include "Graphics/Asset/AssetRef.h"
#include "Reflection/PropertySerializer.h"
#include "Reflection/PropertyValue.h"
#include "Reflection/TypeDescriptor.h"
#include "Graphics/Light/Light.h"
#include "Scene/Feature/LightingFeature.h"
#include "Scene/PrefabSystem.h"
#include "Scene/SceneEnvironmentIO.h"
#include "Utility/Hash/Fnv1a.h"
#include "Utility/JsonManager/JsonManager.h"
#include "Utility/Logger/Logger.h"
#include "Utility/Path/ProjectPaths.h"
#include "Utility/Profiler/ProfileZone.h"
#include "Utility/String/FailWith.h"

#include <algorithm>
#include <functional>
#include <filesystem>

namespace CoreEngine
{
    namespace
    {
        /// @brief シーンの保存データを置くフォルダ
        constexpr const char* kScenesRoot = "Application/Assets/Scenes";

        /// @brief オブジェクトのファイルが持つ並び順の項目
        constexpr const char* kOrderKey = "order";

        /// @brief 古い形のマニフェストが持っていたオブジェクトの一覧
        constexpr const char* kLegacyObjectsKey = "objects";

        std::string MakeSceneDir(const std::string& sceneName) {
            return std::string(kScenesRoot) + "/" + sceneName;
        }

        /// @brief シーンマニフェスト（_scene.json）のパス
        std::string MakeManifestPath(const std::string& sceneName) {
            return MakeSceneDir(sceneName) + "/" + SceneSaveSystem::kManifestFileName;
        }

        /// @brief ひな形のフォルダ（丸ごと写して作るひな形だけが持つ。ほかは nullptr）
        const char* FindTemplateFolder(SceneSaveSystem::SceneTemplate templateKind) {
            switch (templateKind) {
            case SceneSaveSystem::SceneTemplate::Test:
                return "Engine/Templates/Scenes/Test";
            case SceneSaveSystem::SceneTemplate::TestEffects:
                return "Engine/Templates/Scenes/TestEffects";
            default:
                return nullptr;
            }
        }

        /// @brief シーンの見た目のファイル名
        constexpr const char* kEnvironmentFileName = SceneEnvironmentIO::kFileName;

        /// @brief オブジェクト個別ファイルのパス
        std::string MakeObjectPath(const std::string& sceneName, const std::string& key) {
            return MakeSceneDir(sceneName) + "/" + key + ".json";
        }

        /// @brief ファイルを文字列で読む（テキストの JSON なら改行の CR は除く。MessagePack はそのまま）
        bool ReadText(const std::filesystem::path& path, std::string& out)
        {
            std::string raw;
            if (!JsonManager::ReadBytes(path, raw)) {
                return false;
            }
            if (JsonManager::IsBinary(raw)) {
                out = std::move(raw);
                return true;
            }
            out.clear();
            out.reserve(raw.size());
            for (const char c : raw) {
                if (c != '\r') {
                    out.push_back(c);
                }
            }
            return true;
        }

        /// @brief オブジェクトのファイル 1 つ分
        struct ObjectFile
        {
            std::string key;                   ///< 保存キー（ファイル名）
            json data;                         ///< 中身
            std::uint64_t hash = 0;            ///< 中身（改行の CR を除いた文字列）のハッシュ
            std::optional<std::int64_t> order; ///< 並び順（書かれていなければ空）
            bool listed = true;                ///< 古い形のマニフェストの一覧に載っているか（新しい形では常に true）
            bool readable = true;              ///< JSON として読めたか（読めなければ data は空）
        };

        /// @brief この実行で最後に読み書きしたオブジェクトのファイル 1 つ分
        struct KnownFile
        {
            std::uint64_t hash = 0;            ///< 中身のハッシュ
            std::optional<std::int64_t> order; ///< 並び順
        };

        /// @brief 保存キー → この実行で最後に読み書きしたファイル
        using KnownFiles = std::unordered_map<std::string, KnownFile>;

        /// @brief ファイルを最後に調べたときの更新時刻と大きさ、そのときの中身のハッシュ
        struct FileStamp
        {
            std::filesystem::file_time_type writeTime{};
            std::uintmax_t size = 0;
            std::uint64_t hash = 0;
        };

        /// @brief シーンのフォルダについての、この実行の控え
        struct FolderState
        {
            KnownFiles objects;                                      ///< 最後に読み書きしたオブジェクトのファイル
            std::unordered_map<std::string, std::uint64_t> settings; ///< 最後に読み書きした設定のファイル（ファイル名 → 中身のハッシュ）
            std::unordered_map<std::string, std::uint64_t> broken;   ///< 読めなかったオブジェクトのファイル（ファイル名 → 中身のハッシュ）
            std::unordered_map<std::string, FileStamp> stamps;       ///< 外の変更を調べたときの控え（ファイル名 → 更新時刻と大きさ）
        };

        /// @brief シーンごとの控え（シーンを組み直しても残す）
        FolderState& FolderStateOf(const std::string& sceneName)
        {
            static std::unordered_map<std::string, FolderState> states;
            return states[sceneName];
        }

        /// @brief シーンごとの、この実行で最後に読み書きしたオブジェクトのファイル
        KnownFiles& KnownFilesOf(const std::string& sceneName)
        {
            return FolderStateOf(sceneName).objects;
        }

        /// @brief 次に振る並び順（これまでで一番大きい番号の次。無ければ 0）
        std::int64_t NextOrder(const KnownFiles& known)
        {
            std::int64_t next = 0;
            for (const auto& [key, file] : known) {
                if (file.order && *file.order >= next) {
                    next = *file.order + 1;
                }
            }
            return next;
        }

        /// @brief 古い形のマニフェストのオブジェクトの一覧（新しい形なら空）
        std::optional<std::vector<std::string>> ReadLegacyObjectList(const std::string& sceneName)
        {
            auto& jm = JsonManager::GetInstance();
            const std::string manifestPath = MakeManifestPath(sceneName);
            if (!jm.FileExists(manifestPath)) {
                return std::nullopt;
            }
            const json manifest = jm.LoadJson(manifestPath);
            const auto found = manifest.is_object() ? manifest.find(kLegacyObjectsKey) : manifest.end();
            if (found == manifest.end() || !found->is_array()) {
                return std::nullopt;
            }
            std::vector<std::string> keys;
            for (const auto& entry : *found) {
                if (entry.is_string() && !entry.get<std::string>().empty()) {
                    keys.push_back(entry.get<std::string>());
                }
            }
            return keys;
        }

        /// @brief シーンのフォルダにあるオブジェクトのファイルを、並び順で読む
        /// @details 並び順は order の小さい順、同じなら保存キーの順。order の無いものは後ろに置く。
        ///          古い形（マニフェストに一覧がある）なら一覧の順番を order にし、一覧に無いファイルは listed を false にする。
        ///          名前が `_` で始まるファイルは読まない。JSON として読めないファイルは名前を挙げ、readable を false にして返す。
        std::vector<ObjectFile> ReadObjectFiles(const std::string& sceneName)
        {
            namespace fs = std::filesystem;
            std::vector<ObjectFile> files;

            std::error_code ec;
            const fs::path dir = ProjectPaths::Resolve(MakeSceneDir(sceneName));
            if (!fs::is_directory(dir, ec)) {
                return files;
            }

            const std::optional<std::vector<std::string>> legacy = ReadLegacyObjectList(sceneName);
            std::unordered_map<std::string, std::int64_t> legacyOrder;
            if (legacy) {
                for (std::size_t i = 0; i < legacy->size(); ++i) {
                    legacyOrder.emplace((*legacy)[i], static_cast<std::int64_t>(i));
                }
            }

            Logger& log = Logger::GetInstance();
            for (const auto& entry : fs::directory_iterator(dir, ec)) {
                if (!entry.is_regular_file(ec) || entry.path().extension() != ".json") {
                    continue;
                }
                const std::string key = log.PathToUtf8(entry.path().stem());
                if (key.empty() || key.front() == '_') {
                    continue;
                }

                std::string text;
                ObjectFile file;
                file.key = key;
                if (ReadText(entry.path(), text)) {
                    file.data = JsonManager::Parse(text);
                }
                file.hash = Fnv1a::Hash(text);
                if (file.data.is_discarded() || !file.data.is_object()) {
                    log.Logf(LogLevel::Error, LogCategory::Resource,
                        "SceneSaveSystem: \"{}\" の {}.json を読めないので飛ばします", sceneName, key);
                    file.data = json();
                    file.readable = false;
                    files.push_back(std::move(file));
                    continue;
                }

                if (legacy) {
                    const auto found = legacyOrder.find(key);
                    file.listed = (found != legacyOrder.end());
                    if (file.listed) {
                        file.order = found->second;
                    }
                } else if (const auto order = file.data.find(kOrderKey);
                           order != file.data.end() && order->is_number_integer()) {
                    file.order = order->get<std::int64_t>();
                }
                files.push_back(std::move(file));
            }

            std::sort(files.begin(), files.end(), [](const ObjectFile& a, const ObjectFile& b) {
                if (a.order.has_value() != b.order.has_value()) {
                    return a.order.has_value();
                }
                if (a.order && *a.order != *b.order) {
                    return *a.order < *b.order;
                }
                return a.key < b.key;
            });
            return files;
        }

        /// @brief シーンのフォルダのオブジェクトを控えの形で読み、読んだ中身をこの実行の控えに記す
        std::shared_ptr<SceneSnapshot> LoadObjectFiles(const std::string& sceneName)
        {
            auto snapshot = std::make_shared<SceneSnapshot>();
            FolderState& state = FolderStateOf(sceneName);
            KnownFiles& known = state.objects;
            known.clear();
            state.broken.clear();

            // 古い形で一覧に無いファイルは読まず、次に保存するときに消す
            std::string unlisted;
            std::size_t unlistedCount = 0;
            for (ObjectFile& file : ReadObjectFiles(sceneName)) {
                // 読めなかったファイルは消さず、中身が変わったかだけを見られるようにする
                if (!file.readable) {
                    state.broken[file.key + ".json"] = file.hash;
                    continue;
                }
                known[file.key] = KnownFile{ file.hash, file.order };
                if (!file.listed) {
                    unlisted += unlisted.empty() ? file.key : ", " + file.key;
                    ++unlistedCount;
                    continue;
                }
                snapshot->objects.push_back(SceneSnapshot::Object{ file.key, std::move(file.data) });
            }
            if (unlistedCount > 0) {
                Logger::GetInstance().Logf(LogLevel::Error, LogCategory::Resource,
                    "SceneSaveSystem: \"{}\" にマニフェストの一覧に無いオブジェクトの JSON が {} 件あります"
                    "（読み込まず、次に保存するときに消します）: {}",
                    sceneName, unlistedCount, unlisted);
            }
            return snapshot;
        }

        /// @brief 保存された ID をオブジェクトへ戻す
        void RestoreObjectId(GameObjectManager& mgr, GameObject& object, const json& data)
        {
            if (!data.contains("id") || !data.at("id").is_string()) {
                return;
            }

            const std::string text = data.at("id").get<std::string>();
            const ObjectId id = ObjectId::FromString(text);
            if (!id.IsValid()) {
                Logger::GetInstance().Logf(LogLevel::Warn, LogCategory::Resource,
                    "SceneSaveSystem: \"{}\" の id \"{}\" を読めません",
                    object.GetSerializeKey(), text);
                return;
            }

            if (!mgr.AssignObjectId(object, id)) {
                const GameObject* other = mgr.FindObject(id);
                Logger::GetInstance().Logf(LogLevel::Warn, LogCategory::Resource,
                    "SceneSaveSystem: \"{}\" の id {} は \"{}\" が使っているので戻せません",
                    object.GetSerializeKey(), text,
                    other ? other->GetSerializeKey() : std::string{});
            }
        }

        /// @brief AssetRef の指す先を引き、見つからない・GUID とパスが食い違う・種類が違うものを警告する
        void WarnAssetRef(const std::string& sceneName, const GameObject& object,
                          const IComponent& component, const Reflection::PropertyDescriptor& p,
                          const Reflection::AssetRefValue& ref)
        {
            if (ref.guid.empty() && ref.path.empty()) {
                return;
            }

            Logger& log = Logger::GetInstance();
            const AssetInfo* byGuid =
                ref.guid.empty() ? nullptr : AssetDatabase::GetInstance().FindAssetByGUID(ref.guid);
            const AssetInfo* byPath = FindAssetInfo(ref.path);
            const AssetInfo* target = byGuid ? byGuid : byPath;

            if (!target) {
                log.Logf(LogLevel::Warn, LogCategory::Resource,
                    "SceneSaveSystem: \"{}\" の {} / {} / {} が指すアセット（GUID \"{}\" / パス \"{}\"）が見つかりません",
                    sceneName, object.GetSerializeKey(), component.GetTypeName(), p.name, ref.guid, ref.path);
                return;
            }

            if (!ref.guid.empty() && !byGuid) {
                log.Logf(LogLevel::Warn, LogCategory::Resource,
                    "SceneSaveSystem: \"{}\" の {} / {} / {} の GUID \"{}\" が見つからないので、パス \"{}\" で引きました",
                    sceneName, object.GetSerializeKey(), component.GetTypeName(), p.name, ref.guid, ref.path);
            } else if (byGuid && !ref.path.empty() && byPath != byGuid) {
                log.Logf(LogLevel::Warn, LogCategory::Resource,
                    "SceneSaveSystem: \"{}\" の {} / {} / {} のパス \"{}\" は GUID の指す \"{}\" と食い違っています（GUID を使います）",
                    sceneName, object.GetSerializeKey(), component.GetTypeName(), p.name,
                    ref.path, ToAssetPath(*byGuid));
            }

            if (target->type != p.assetType) {
                log.Logf(LogLevel::Warn, LogCategory::Resource,
                    "SceneSaveSystem: \"{}\" の {} / {} / {} が指す \"{}\" は {} ではなく {} です",
                    sceneName, object.GetSerializeKey(), component.GetTypeName(), p.name,
                    ToAssetPath(*target), AssetTypeToString(p.assetType), AssetTypeToString(target->type));
            }
        }

        /// @brief 復元したオブジェクトの参照（ObjectRef / AssetRef）のうち、指す先が見つからないものを警告する
        void WarnUnresolvedReferences(const GameObjectManager& mgr,
                                      const std::vector<const GameObject*>& objects,
                                      const std::string& sceneName)
        {
            Reflection::PropertyValue value;
            for (const GameObject* object : objects) {
                if (!object) continue;

                for (const auto& slot : object->GetAllComponents()) {
                    IComponent* component = slot.get();
                    const Reflection::TypeDescriptor* descriptor =
                        component ? component->GetTypeDescriptor() : nullptr;
                    if (!descriptor) continue;

                    for (const auto& p : descriptor->properties) {
                        if (!p.IsValid()) continue;

                        if (p.type == Reflection::PropertyType::AssetRef) {
                            value.LoadFrom(p, component->GetReflectionInstance());
                            if (const auto* asset =
                                    static_cast<const Reflection::AssetRefValue*>(value.Data(p.type))) {
                                WarnAssetRef(sceneName, *object, *component, p, *asset);
                            }
                            continue;
                        }
                        if (p.type != Reflection::PropertyType::ObjectRef) continue;

                        value.LoadFrom(p, component->GetReflectionInstance());
                        const auto* ref =
                            static_cast<const Reflection::ObjectRefValue*>(value.Data(p.type));
                        if (!ref || !ref->objectId.IsValid()) continue;

                        const GameObject* target = mgr.FindObject(ref->objectId);
                        if (target &&
                            FindReferencedComponent(*target, p, ref->componentType)) {
                            continue;
                        }

                        Logger::GetInstance().Logf(LogLevel::Warn, LogCategory::Resource,
                            "SceneSaveSystem: \"{}\" の {} / {} / {} が指す {}（{}）が見つかりません",
                            sceneName, object->GetSerializeKey(), component->GetTypeName(), p.name,
                            ref->objectId.ToString(), ref->componentType);
                    }
                }
            }
        }

        /// @brief プレハブの根の保存 JSON を、プレハブとの差分の形にする
        void MakeRootInstanceJson(json& data, const GameObject& object, const PrefabSystem::InstanceIndex* index)
        {
            const Reflection::AssetRefValue prefab = object.GetPrefab().GetValue();
            // 中に参照を持つプレハブは、その組の ID へ付け替えたものと比べる。読んだ中身の指し先は ResolveBase の後で取る
            const GameObjectManager* const manager = object.GetObjectManager();
            const std::optional<PrefabSystem::PrefabContents> base =
                (manager && PrefabSystem::HasReferences(prefab))
                    ? PrefabSystem::ResolveBase(*manager, object, index) : std::nullopt;
            if (base) {
                data = PrefabSystem::MakeInstanceJson(data, *base);
            } else if (const PrefabSystem::PrefabContents* contents = PrefabSystem::Load(prefab)) {
                data = PrefabSystem::MakeInstanceJson(data, *contents);
            } else {
                Logger::GetInstance().Logf(LogLevel::Warn, LogCategory::Resource,
                    "SceneSaveSystem: \"{}\" のプレハブ（GUID \"{}\" / パス \"{}\"）を読めないので、構成をそのまま保存します",
                    object.GetSerializeKey(), prefab.guid, prefab.path);
            }
            data["prefab"] = Reflection::PropertySerializer::AssetRefToJson(prefab);
        }

        /// @brief プレハブの子の保存 JSON を、プレハブの子との差分の形にする
        /// @note 根が無い・プレハブにその番号が無いものは、プレハブの子の印を書かずにそのまま残す。
        void MakeChildInstanceJson(json& data, const GameObject& object, const PrefabSystem::InstanceIndex* index)
        {
            const GameObjectManager* const manager = object.GetObjectManager();
            const GameObject* const root = manager ? PrefabSystem::FindInstanceRoot(*manager, object) : nullptr;
            if (!root) {
                return;
            }

            const Reflection::AssetRefValue prefab = root->GetPrefab().GetValue();
            if (const PrefabSystem::PrefabContents* contents = PrefabSystem::Load(prefab)) {
                // 子の名前と有効・無効は ResolveBase の前に写す（ResolveBase はプレハブを読み直しうる）
                const PrefabSystem::PrefabChild* const child = PrefabSystem::FindChild(*contents, object.GetPrefabNode());
                const std::string childName = child ? child->name : std::string{};
                const bool childActive = child ? child->active : true;
                const std::optional<PrefabSystem::PrefabContents> base =
                    child ? PrefabSystem::ResolveBase(*manager, object, index) : std::nullopt;
                if (!base) {
                    Logger::GetInstance().Logf(LogLevel::Warn, LogCategory::Resource,
                        "SceneSaveSystem: \"{}\" はプレハブ \"{}\" に無い子（番号 {}）なので、構成をそのまま保存します",
                        object.GetSerializeKey(), prefab.path, object.GetPrefabNode());
                    return;
                }
                data = PrefabSystem::MakeInstanceJson(data, *base);

                // 名前と有効・無効は、プレハブと違うときだけ書く
                if (object.GetName() == childName) {
                    data.erase("name");
                }
                if (object.IsActive() == childActive) {
                    data.erase("active");
                }
            } else {
                Logger::GetInstance().Logf(LogLevel::Warn, LogCategory::Resource,
                    "SceneSaveSystem: \"{}\" のプレハブ（GUID \"{}\" / パス \"{}\"）を読めないので、構成をそのまま保存します",
                    object.GetSerializeKey(), prefab.guid, prefab.path);
            }
            data[PrefabSystem::kPrefabRootKey] = root->GetObjectId().ToString();
            data[PrefabSystem::kPrefabNodeKey] = object.GetPrefabNode();
        }

        /// @brief オブジェクト 1 体の保存 JSON を作る（プレハブから作ったものは差分の形にする）
        /// @param index シーンの置いた物の索引（無ければその組だけを調べる）
        json BuildObjectJson(const GameObject& object, const PrefabSystem::InstanceIndex* index = nullptr)
        {
            json data = object.Serialize();
            if (data.empty()) {
                return data;
            }

            data["id"] = object.GetObjectId().ToString();

            if (object.IsPrefabInstance()) {
                MakeRootInstanceJson(data, object, index);
            } else if (object.IsPrefabChild()) {
                MakeChildInstanceJson(data, object, index);
            }
            return data;
        }

        /// @brief プレハブの値に保存された差分を重ねて、オブジェクトへ戻す
        /// @param ids その置いた物の、プレハブの中の番号 → ID（子を持たなければ nullptr）
        void RestorePrefabInstance(const std::string& sceneName, GameObject& object, const json& data,
                                   const PrefabSystem::NodeIdMap* ids)
        {
            const Reflection::AssetRefValue prefab = PrefabSystem::ReadPrefabRef(data);
            const PrefabSystem::PrefabContents* contents = PrefabSystem::Load(prefab);
            if (!contents && !data.contains("components")) {
                Logger::GetInstance().Logf(LogLevel::Warn, LogCategory::Resource,
                    "SceneSaveSystem: \"{}\" の {} のプレハブ（GUID \"{}\" / パス \"{}\"）が見つからないので、足したコンポーネントだけで組みます",
                    sceneName, object.GetSerializeKey(), prefab.guid, prefab.path);
            }

            // 中に参照を持つプレハブは、その組の ID へ付け替えた値に差分を重ねる
            std::optional<PrefabSystem::PrefabContents> base;
            if (contents && PrefabSystem::HasReferences(prefab)) {
                PrefabSystem::NodeIdMap own;
                if (!ids) {
                    own.emplace(PrefabSystem::kRootNode, object.GetObjectId().ToString());
                }
                base = PrefabSystem::ResolveNode(*contents, PrefabSystem::kRootNode, ids ? *ids : own);
            }

            std::vector<std::string> problems;
            object.SetPrefab(prefab);
            object.Deserialize(PrefabSystem::ExpandInstanceJson(data, base ? &*base : contents, &problems));
            for (const std::string& problem : problems) {
                Logger::GetInstance().Logf(LogLevel::Warn, LogCategory::Resource,
                    "SceneSaveSystem: \"{}\" の {}: {}", sceneName, object.GetSerializeKey(), problem);
            }
        }

        /// @brief 保存 JSON から文字列の値を読む（無い・文字列でなければ空）
        std::string ReadString(const json& data, const char* key)
        {
            const auto found = data.find(key);
            return (found != data.end() && found->is_string()) ? found->get<std::string>() : std::string();
        }

        /// @brief プレハブの子の値に保存された差分を重ねて、オブジェクトへ戻す
        /// @param rootData 根の保存 JSON（見つからなければ nullptr）
        /// @param ids その置いた物の、プレハブの中の番号 → ID（見つからなければ nullptr）
        void RestorePrefabChild(const std::string& sceneName, GameObject& object, const json& data,
                                const json* rootData, const PrefabSystem::NodeIdMap* ids)
        {
            const std::string rootId = ReadString(data, PrefabSystem::kPrefabRootKey);
            const std::string node = ReadString(data, PrefabSystem::kPrefabNodeKey);

            const Reflection::AssetRefValue prefab =
                rootData ? PrefabSystem::ReadPrefabRef(*rootData) : Reflection::AssetRefValue{};
            const PrefabSystem::PrefabContents* contents = PrefabSystem::Load(prefab);
            const PrefabSystem::PrefabChild* const child = contents ? PrefabSystem::FindChild(*contents, node) : nullptr;
            const std::optional<PrefabSystem::PrefabContents> base =
                (child && ids) ? PrefabSystem::ResolveNode(*contents, node, *ids) : std::nullopt;
            if (!base && !data.contains("components")) {
                Logger::GetInstance().Logf(LogLevel::Warn, LogCategory::Resource,
                    "SceneSaveSystem: \"{}\" の {} が属するプレハブの子（根 {} / 番号 {}）が見つからないので、足したコンポーネントだけで組みます",
                    sceneName, object.GetSerializeKey(), rootId, node);
            }

            std::vector<std::string> problems;
            json full = PrefabSystem::ExpandInstanceJson(data, base ? &*base : nullptr, &problems);

            // 名前と有効・無効は、書いていなければプレハブの値
            if (child) {
                if (!full.contains("name")) {
                    full["name"] = child->name;
                }
                if (!full.contains("active")) {
                    full["active"] = child->active;
                }
            }

            // 根のデータがあれば、プレハブを読めなくてもプレハブの子として扱う
            if (rootData) {
                object.SetPrefabChild(ObjectId::FromString(rootId), node);
            }
            object.Deserialize(full);
            for (const std::string& problem : problems) {
                Logger::GetInstance().Logf(LogLevel::Warn, LogCategory::Resource,
                    "SceneSaveSystem: \"{}\" の {}: {}", sceneName, object.GetSerializeKey(), problem);
            }
        }

        /// @brief コライダーのメッシュの形が、ファイルで指すモデルを探す
        /// @param add 見つけたモデルのアセット情報を受け取る
        template <typename AddFunction>
        void CollectColliderMeshModels(const json& entry, const AddFunction& add)
        {
            const auto type = entry.find("type");
            if (type == entry.end() || !type->is_string() || type->get_ref<const std::string&>() != "Collider") {
                return;
            }
            const json& parameters = entry.at("parameters");
            const auto shapes = parameters.find("shapes");
            if (shapes == parameters.end() || !shapes->is_array()) {
                return;
            }

            const std::string fileSource = kCollisionMeshSourceNames[static_cast<int>(CollisionMeshSource::File)];
            for (const auto& shape : *shapes) {
                if (!shape.is_object()) { continue; }
                const auto mesh = shape.find("mesh");
                if (mesh == shape.end() || !mesh->is_object()) { continue; }
                const auto source = mesh->find("source");
                const auto model = mesh->find("model");
                if (source == mesh->end() || !source->is_string() || source->get_ref<const std::string&>() != fileSource
                    || model == mesh->end() || !model->is_string()) {
                    continue;
                }
                add(AssetDatabase::GetInstance().FindAssetByPath(model->get_ref<const std::string&>()));
            }
        }

        /// @brief components 配列からモデルを指す参照を探し、そのパスを重ならないように足す
        /// @details 参照は AssetRef と、モデルの綴りの文字列（Animator の model など）の 2 通り
        void CollectModelRefs(const json& components, std::vector<std::string>& modelPaths)
        {
            if (!components.is_array()) {
                return;
            }

            const auto add = [&modelPaths](const AssetInfo* info) {
                if (!info || info->type != AssetType::Model) {
                    return;
                }
                std::string path = ToAssetPath(*info);
                if (std::find(modelPaths.begin(), modelPaths.end(), path) == modelPaths.end()) {
                    modelPaths.push_back(std::move(path));
                }
            };

            for (const auto& entry : components) {
                if (!entry.is_object() || !entry.contains("parameters") ||
                    !entry.at("parameters").is_object()) {
                    continue;
                }
                for (const auto& node : entry.at("parameters")) {
                    if (node.is_string()) {
                        add(AssetDatabase::GetInstance().FindAssetByPath(node.get_ref<const std::string&>()));
                        continue;
                    }
                    Reflection::AssetRefValue ref;
                    if (node.is_object() && Reflection::PropertySerializer::JsonToAssetRef(node, ref)) {
                        add(ResolveAssetRef(ref));
                    }
                }
                CollectColliderMeshModels(entry, add);
            }
        }

        /// @brief オブジェクト 1 体の保存 JSON からモデルを指す参照を探し、そのパスを重ならないように足す
        void CollectObjectModelRefs(const json& data, std::vector<std::string>& modelPaths)
        {
            // プレハブから作るものはプレハブの値を重ねてから探し、プレハブの子の分も足す
            if (data.contains("prefab")) {
                const PrefabSystem::PrefabContents* const contents =
                    PrefabSystem::Load(PrefabSystem::ReadPrefabRef(data));
                const json expanded = PrefabSystem::ExpandInstanceJson(data, contents);
                if (expanded.contains("components")) {
                    CollectModelRefs(expanded.at("components"), modelPaths);
                }
                if (contents) {
                    for (const PrefabSystem::PrefabChild& child : contents->children) {
                        CollectModelRefs(child.components, modelPaths);
                    }
                }
            } else if (data.contains(PrefabSystem::kPrefabRootKey)) {
                // プレハブの子は、足したコンポーネントの分だけ探す
                const json expanded = PrefabSystem::ExpandInstanceJson(data, nullptr);
                if (expanded.contains("components")) {
                    CollectModelRefs(expanded.at("components"), modelPaths);
                }
            } else if (data.contains("components")) {
                CollectModelRefs(data.at("components"), modelPaths);
            }
        }

        /// @brief 保存するオブジェクトを、保存 JSON と一緒に並びどおりに訪問する
        /// @param visitor (保存キー, 保存 JSON) を受け取る
        /// @note 保存しないもの・キーの無いもの・削除の印が付いたもの・書く値の無いものは来ない。
        void ForEachSavedObject(const GameObjectManager& mgr,
                                const std::function<void(const std::string& key, json data)>& visitor)
        {
            const PrefabSystem::InstanceIndex index = PrefabSystem::BuildInstanceIndex(mgr);
            for (const auto& obj : mgr.GetAllObjects()) {
                if (!obj || obj->IsMarkedForDestroy() || !obj->IsSerializeEnabled()) continue;
                const std::string& key = obj->GetSerializeKey();
                if (key.empty()) continue;

                json data = BuildObjectJson(*obj, &index);
                if (!data.empty()) {
                    visitor(key, std::move(data));
                }
            }
        }

        /// @brief キーを「, 」でつなぐ
        std::string JoinKeys(const std::vector<std::string>& keys)
        {
            std::string text;
            for (const std::string& key : keys) {
                if (!text.empty()) {
                    text += ", ";
                }
                text += key;
            }
            return text;
        }

        /// @brief ファイルの中身のハッシュ（改行の CR は除く。無い・読めないなら空）
        std::optional<std::uint64_t> HashFile(const std::filesystem::path& path)
        {
            std::string text;
            if (!ReadText(path, text)) {
                return std::nullopt;
            }
            return Fnv1a::Hash(text);
        }

        /// @brief 書く・消す前に、外の変更とぶつかるかを決める
        /// @param known この実行で最後に読み書きした中身（無ければ空）
        /// @param mine 書こうとしている中身（消すなら空）
        SceneSaveSystem::FileWrite DecideFileWrite(const std::filesystem::path& path,
                                                   std::optional<std::uint64_t> known,
                                                   std::optional<std::uint64_t> mine)
        {
            using FileWrite = SceneSaveSystem::FileWrite;
            const std::optional<std::uint64_t> disk = HashFile(path);
            if (disk == mine) {
                return FileWrite::Write;
            }
            if (!known) {
                // この実行で読み書きしていないファイルが外にあれば、それを消す・書き換えることになる
                return disk ? FileWrite::Conflict : FileWrite::Write;
            }
            if (disk == known) {
                return FileWrite::Write;
            }
            // 外で変わった（消されたも含む）。自分が変えていなければ外のものを残す
            return (mine == known) ? FileWrite::KeepOutside : FileWrite::Conflict;
        }

        /// @brief オブジェクトの並び順（前に読み書きした番号。無ければ nextOrder を振って進める）
        std::int64_t OrderFor(const KnownFiles& known, const std::string& key, std::int64_t& nextOrder)
        {
            const auto found = known.find(key);
            if (found != known.end() && found->second.order) {
                return *found->second.order;
            }
            return nextOrder++;
        }

        /// @brief この実行で最後に読み書きしたオブジェクトのファイルの中身（無ければ空）
        std::optional<std::uint64_t> KnownHash(const KnownFiles& known, const std::string& key)
        {
            const auto found = known.find(key);
            if (found == known.end()) {
                return std::nullopt;
            }
            return found->second.hash;
        }

        /// @brief この実行で読み書きしたのに、保存したものに無いオブジェクト（消したもの）のファイルを消す
        /// @param savedKeys 今回保存するオブジェクトの保存キー
        /// @param overwrite 外で変わったファイルも消すか
        /// @note この実行で読み書きしていないファイル（ほかの人が足したものなど）は消さない。
        void RemoveDeletedObjectFiles(const std::string& sceneName, const std::unordered_set<std::string>& savedKeys,
                                      bool overwrite)
        {
            KnownFiles& known = KnownFilesOf(sceneName);
            std::vector<std::string> removed;
            std::vector<std::string> kept;
            for (auto it = known.begin(); it != known.end();) {
                if (savedKeys.contains(it->first)) {
                    ++it;
                    continue;
                }
                const std::filesystem::path path = ProjectPaths::Resolve(MakeObjectPath(sceneName, it->first));
                const SceneSaveSystem::FileWrite action = DecideFileWrite(path, it->second.hash, std::nullopt);
                if (action == SceneSaveSystem::FileWrite::KeepOutside
                    || (action == SceneSaveSystem::FileWrite::Conflict && !overwrite)) {
                    kept.push_back(it->first);
                    ++it;
                    continue;
                }
                std::error_code ec;
                std::filesystem::remove(path, ec);
                if (ec) {
                    Logger::GetInstance().Logf(LogLevel::Error, LogCategory::Resource,
                        "SceneSaveSystem: \"{}\" の {}.json を消せませんでした（エラー {}）",
                        sceneName, it->first, ec.value());
                    ++it;
                    continue;
                }
                removed.push_back(it->first);
                it = known.erase(it);
            }

            Logger& log = Logger::GetInstance();
            if (!removed.empty()) {
                std::sort(removed.begin(), removed.end());
                log.Logf(LogLevel::Info, LogCategory::Resource,
                    "SceneSaveSystem: \"{}\" から消したオブジェクトの JSON を {} 件消しました: {}",
                    sceneName, removed.size(), JoinKeys(removed));
            }
            if (!kept.empty()) {
                std::sort(kept.begin(), kept.end());
                log.Logf(LogLevel::Warn, LogCategory::Resource,
                    "SceneSaveSystem: \"{}\" で消したオブジェクトのうち、外で変わった JSON {} 件は消さずに残しました: {}",
                    sceneName, kept.size(), JoinKeys(kept));
            }
        }

        /// @brief オブジェクトの保存 JSON に並び順を書き、外の変更とぶつからなければファイルへ保存して控えに記す
        /// @param nextOrder 並び順が決まっていないときに振る番号（振ったら進める）
        /// @param overwrite 外で変わったファイルも自分の値で書くか
        /// @return 書いたら true（外で変わったので書かなかったときも false）
        bool WriteObjectFile(const std::string& sceneName, const std::string& key, json data,
                             std::int64_t& nextOrder, bool overwrite)
        {
            KnownFiles& known = KnownFilesOf(sceneName);
            const std::int64_t order = OrderFor(known, key, nextOrder);
            data[kOrderKey] = order;
            const std::string text = JsonManager::ToFileText(data);
            const std::uint64_t mine = Fnv1a::Hash(text);

            const SceneSaveSystem::FileWrite action = DecideFileWrite(
                ProjectPaths::Resolve(MakeObjectPath(sceneName, key)), KnownHash(known, key), mine);
            if (action == SceneSaveSystem::FileWrite::KeepOutside
                || (action == SceneSaveSystem::FileWrite::Conflict && !overwrite)) {
                return false;
            }

            if (!JsonManager::GetInstance().SaveJson(MakeObjectPath(sceneName, key), data)) {
                return false;
            }
            known[key] = KnownFile{ mine, order };
            return true;
        }
    }

    // ===== パスヘルパー =====

    std::string SceneSaveSystem::GetSceneDir() const {
        return MakeSceneDir(sceneName_);
    }

    std::string SceneSaveSystem::GetManifestPath() const {
        return MakeManifestPath(sceneName_);
    }

    // ===== 先読み用のパス列挙 =====

    std::vector<std::string> SceneSaveSystem::CollectModelPaths(const std::string& sceneName)
    {
        std::vector<std::string> modelPaths;
        if (sceneName.empty()) {
            return modelPaths;
        }

        for (const ObjectFile& file : ReadObjectFiles(sceneName)) {
            if (file.readable && file.listed) {
                CollectObjectModelRefs(file.data, modelPaths);
            }
        }

        return modelPaths;
    }

    std::vector<std::string> SceneSaveSystem::CollectModelPaths(const SceneSnapshot& snapshot)
    {
        std::vector<std::string> modelPaths;
        for (const SceneSnapshot::Object& object : snapshot.objects) {
            CollectObjectModelRefs(object.data, modelPaths);
        }
        return modelPaths;
    }

    // ===== 控え =====

    std::shared_ptr<const SceneSnapshot> SceneSaveSystem::CaptureSnapshot(const GameObjectManager& mgr)
    {
        auto snapshot = std::make_shared<SceneSnapshot>();
        ForEachSavedObject(mgr, [&snapshot](const std::string& key, json data) {
            snapshot->objects.push_back(SceneSnapshot::Object{ key, std::move(data) });
        });
        return snapshot;
    }

    // ===== Load =====

    void SceneSaveSystem::Load(GameObjectManager* mgr)
    {
        BeginLoad(mgr);
        while (!StepLoad()) {
        }
    }

    float SceneSaveSystem::GetLoadProgress() const
    {
        if (pendingObjects_.empty()) {
            return 1.0f;
        }
        return static_cast<float>(loadIndex_) / static_cast<float>(pendingObjects_.size());
    }

    bool SceneSaveSystem::StepLoad()
    {
        if (loadIndex_ < pendingObjects_.size()) {
            const PendingObject& pending = pendingObjects_[loadIndex_++];
            const json* data = pending.data;
            if (data && !data->is_null() && pending.object) {
                if (loadManager_) {
                    RestoreObjectId(*loadManager_, *pending.object, *data);
                }
                if (data->contains("prefab")) {
                    const auto ids = loadNodeIds_.find(ReadString(*data, "id"));
                    RestorePrefabInstance(sceneName_, *pending.object, *data,
                        ids != loadNodeIds_.end() ? &ids->second : nullptr);
                } else if (data->contains(PrefabSystem::kPrefabRootKey)) {
                    const std::string rootId = ReadString(*data, PrefabSystem::kPrefabRootKey);
                    const auto rootData = loadRootData_.find(rootId);
                    const auto ids = loadNodeIds_.find(rootId);
                    RestorePrefabChild(sceneName_, *pending.object, *data,
                        rootData != loadRootData_.end() ? &rootData->second->data : nullptr,
                        ids != loadNodeIds_.end() ? &ids->second : nullptr);
                } else {
                    pending.object->Deserialize(*data);
                }
            }
            if (loadIndex_ < pendingObjects_.size()) {
                return false;
            }
        }

        // 全員を復元し終えたら、指す先が見つからない参照を挙げる
        if (loadManager_) {
            std::vector<const GameObject*> restored;
            restored.reserve(pendingObjects_.size());
            for (const PendingObject& pending : pendingObjects_) {
                restored.push_back(pending.object);
            }
            WarnUnresolvedReferences(*loadManager_, restored, sceneName_);
            loadManager_ = nullptr;
        }
        pendingObjects_.clear();
        loadIndex_ = 0;
        restoreSnapshot_.reset();
        loadRootData_.clear();
        loadNodeIds_.clear();
        loadAddedChildren_.clear();
        return true;
    }

    std::vector<std::string> SceneSaveSystem::ListSavedScenes()
    {
        namespace fs = std::filesystem;
        std::vector<std::string> names;

        std::error_code ec;
        const fs::path root = ProjectPaths::Resolve(kScenesRoot);
        if (!fs::is_directory(root, ec)) {
            return names;
        }
        for (const auto& entry : fs::directory_iterator(root, ec)) {
            if (!entry.is_directory(ec) || !fs::is_regular_file(entry.path() / "_scene.json", ec)) {
                continue;
            }
            const std::string name = Logger::GetInstance().PathToUtf8(entry.path().filename());
            if (!name.empty()) {
                names.push_back(name);
            }
        }
        std::sort(names.begin(), names.end());
        return names;
    }

    std::optional<std::filesystem::file_time_type> SceneSaveSystem::FindLastWriteTime(const std::string& sceneName)
    {
        namespace fs = std::filesystem;
        std::optional<fs::file_time_type> newest;

        std::error_code ec;
        const fs::path dir = ProjectPaths::Resolve(MakeSceneDir(sceneName));
        if (!fs::is_directory(dir, ec)) {
            return newest;
        }
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (!entry.is_regular_file(ec)) {
                continue;
            }
            const fs::file_time_type time = entry.last_write_time(ec);
            if (!ec && (!newest || time > *newest)) {
                newest = time;
            }
        }
        return newest;
    }

    bool SceneSaveSystem::IsValidSceneName(const std::string& name, std::string* error)
    {
        if (name.empty()) {
            return FailWith(error, "名前を入れてください");
        }
        if (name.front() == '_') {
            return FailWith(error, "`_` で始まる名前は使えません（保存データの予約）");
        }
        if (name.find_first_of("\\/:*?\"<>|") != std::string::npos) {
            return FailWith(error, "\\ / : * ? \" < > | は使えません");
        }
        if (JsonManager::GetInstance().FileExists(MakeManifestPath(name))) {
            return FailWith(error, "同じ名前のシーンが既にあります");
        }
        if (error) {
            error->clear();
        }
        return true;
    }

    bool SceneSaveSystem::CreateScene(const std::string& sceneName, SceneTemplate templateKind,
                                      std::string* error)
    {
        if (!IsValidSceneName(sceneName, error)) {
            return false;
        }

        auto& jm = JsonManager::GetInstance();
        if (!jm.CreateJsonDirectory(MakeSceneDir(sceneName))) {
            if (error) {
                *error = "フォルダを作れませんでした";
            }
            return false;
        }

        if (const char* const templateFolder = FindTemplateFolder(templateKind)) {
            std::error_code ec;
            std::filesystem::copy(ProjectPaths::Resolve(templateFolder), ProjectPaths::Resolve(MakeSceneDir(sceneName)),
                std::filesystem::copy_options::overwrite_existing, ec);
            if (ec) {
                return FailWith(error, std::string("ひな形を写せませんでした: ") + templateFolder);
            }
            Logger::GetInstance().Logf(LogLevel::Info, LogCategory::Resource,
                "シーン {} を作りました（ひな形: {}）", sceneName, templateFolder);
            return true;
        }

        json manifest = json::object();

        if (templateKind == SceneTemplate::Basic) {
            // 太陽をシーンのオブジェクトとして置く（値は LightingFeature の既定と同じ）
            const json sun = {
                { "active", true },
                { "name", "Sun" },
                { kOrderKey, 0 },
                { "components", json::array({
                    json{
                        { "type", "Transform" },
                        { "enabled", true },
                        { "parameters", json{
                            { "translate", json::array({ 0.0f, 5.0f, 0.0f }) },
                            { "rotate", json::array({ 0.0f, 0.0f, 0.0f }) },
                            { "scale", json::array({ 1.0f, 1.0f, 1.0f }) },
                        } },
                    },
                    json{
                        { "type", "Light" },
                        { "enabled", true },
                        { "parameters", json{
                            { "type", 0 },
                            { "color", json::array({ 1.0f, 1.0f, 1.0f, 1.0f }) },
                            { "intensity", LightUnits::kSunIlluminanceLux },
                            { "direction", json::array({ -0.45073172f, -0.65011942f, 0.61170721f }) },
                            { "isAtmosphereSun", true },
                            { "atmosphereIntensity", LightingFeature::kDefaultSunAtmosphereIntensity },
                        } },
                    },
                }) },
            };
            if (!jm.SaveJson(MakeObjectPath(sceneName, "Sun"), sun)) {
                if (error) {
                    *error = "太陽のファイルを書けませんでした";
                }
                return false;
            }

            // ゲームの視点をシーンのオブジェクトとして置く（構図は Transform が持つ）
            const json camera = {
                { "active", true },
                { "name", "MainCamera" },
                { kOrderKey, 1 },
                { "components", json::array({
                    json{
                        { "type", "Transform" },
                        { "enabled", true },
                        { "parameters", json{
                            { "translate", json::array({ 0.0f, 3.0f, -30.0f }) },
                            { "rotate", json::array({ 0.0f, 0.0f, 0.0f }) },
                            { "scale", json::array({ 1.0f, 1.0f, 1.0f }) },
                        } },
                    },
                    json{
                        { "type", "Camera" },
                        { "enabled", true },
                        { "parameters", json{
                            { "isMainCamera", true },
                            { "projection", 0 },
                            { "fov", 45.0f },
                            { "nearClip", 0.1f },
                            { "farClip", 1000.0f },
                        } },
                    },
                }) },
            };
            if (!jm.SaveJson(MakeObjectPath(sceneName, "MainCamera"), camera)) {
                if (error) {
                    *error = "カメラのファイルを書けませんでした";
                }
                return false;
            }

            manifest["defaultGround"] = true;
        }

        if (templateKind == SceneTemplate::Game2D) {
            // 正面（+Z）を向く平行投影のカメラ。大きさ 5.4 で、1 単位 100 ピクセルの画像が 1080 の高さに等倍で映る
            const json camera = {
                { "active", true },
                { "name", "MainCamera" },
                { kOrderKey, 0 },
                { "components", json::array({
                    json{
                        { "type", "Transform" },
                        { "enabled", true },
                        { "parameters", json{
                            { "translate", json::array({ 0.0f, 0.0f, -10.0f }) },
                            { "rotate", json::array({ 0.0f, 0.0f, 0.0f }) },
                            { "scale", json::array({ 1.0f, 1.0f, 1.0f }) },
                        } },
                    },
                    json{
                        { "type", "Camera" },
                        { "enabled", true },
                        { "parameters", json{
                            { "isMainCamera", true },
                            { "projection", 1 },
                            { "fov", 45.0f },
                            { "orthographicSize", 5.4f },
                            { "nearClip", 0.3f },
                            { "farClip", 1000.0f },
                            { "background", 1 },
                            { "backgroundColor", json::array({ 0.19f, 0.30f, 0.47f, 1.0f }) },
                        } },
                    },
                }) },
            };
            if (!jm.SaveJson(MakeObjectPath(sceneName, "MainCamera"), camera)) {
                if (error) {
                    *error = "カメラのファイルを書けませんでした";
                }
                return false;
            }

            // 指定した色がそのまま出るよう、トーンカーブ・ローカル露出・レンズフレアを止め、空の上に出る雲も止める
            const json environment = {
                { "r.Cloud.Enabled", false },
                { "r.LensFlare.Enabled", false },
                { "r.LocalExposure.Enabled", false },
                { "r.ToneMapping.Operator", 3 },
            };
            if (!jm.SaveJson(MakeSceneDir(sceneName) + "/" + kEnvironmentFileName, environment)) {
                if (error) {
                    *error = "見た目のファイルを書けませんでした";
                }
                return false;
            }

            manifest["defaultGround"] = false;
        }

        if (!jm.SaveJson(MakeManifestPath(sceneName), manifest)) {
            if (error) {
                *error = "マニフェストを書けませんでした";
            }
            return false;
        }

        Logger::GetInstance().Logf(LogLevel::Info, LogCategory::Resource,
            "シーン {} を作りました", sceneName);
        return true;
    }

    SceneSaveSystem::ManifestSettings SceneSaveSystem::LoadManifestSettings(const std::string& sceneName)
    {
        ManifestSettings settings;
        auto& jm = JsonManager::GetInstance();
        const std::string manifestPath = MakeManifestPath(sceneName);
        if (!jm.FileExists(manifestPath)) {
            return settings;
        }

        const json manifest = jm.LoadJson(manifestPath);
        if (!manifest.is_object()) {
            return settings;
        }
        if (const auto features = manifest.find("features"); features != manifest.end() && features->is_array()) {
            for (const auto& entry : *features) {
                if (entry.is_string() && !entry.get<std::string>().empty()) {
                    settings.features.push_back(entry.get<std::string>());
                }
            }
        }
        if (const auto ground = manifest.find("defaultGround"); ground != manifest.end() && ground->is_boolean()) {
            settings.defaultGround = ground->get<bool>();
        }
        if (const auto collision = manifest.find("collision");
            collision != manifest.end() && collision->is_object()) {
            const auto pairs = collision->find("pairs");
            if (pairs != collision->end() && pairs->is_array()) {
                std::vector<std::pair<std::string, std::string>> parsed;
                for (const auto& entry : *pairs) {
                    if (!entry.is_array() || entry.size() != 2 ||
                        !entry[0].is_string() || !entry[1].is_string()) {
                        continue;
                    }
                    parsed.emplace_back(entry[0].get<std::string>(), entry[1].get<std::string>());
                }
                settings.collisionPairs = std::move(parsed);
            }
        }
        if (const auto rig = manifest.find("cameraRig"); rig != manifest.end() && rig->is_string()) {
            settings.cameraRig = rig->get<std::string>();
        }
        return settings;
    }

    bool SceneSaveSystem::SaveManifestSettings(const ManifestSettings& settings, bool overwrite)
    {
        if (sceneName_.empty()) {
            return false;
        }

        auto& jm = JsonManager::GetInstance();
        jm.CreateJsonDirectory(GetSceneDir());

        const json manifest = BuildManifest(settings);
        const FileWrite action = DecideSettingsFileWrite(sceneName_, kManifestFileName, JsonManager::ToFileText(manifest));
        if (action == FileWrite::KeepOutside || (action == FileWrite::Conflict && !overwrite)) {
            Logger::GetInstance().Logf(LogLevel::Warn, LogCategory::Resource,
                "SceneSaveSystem: \"{}\" の {} は外で変わったので書きませんでした", sceneName_, kManifestFileName);
            return false;
        }
        if (!jm.SaveJson(GetManifestPath(), manifest)) {
            return false;
        }
        RememberSettingsFile(sceneName_, kManifestFileName);
        return true;
    }

    SceneSaveSystem::FileWrite SceneSaveSystem::CheckManifestSettings(const ManifestSettings& settings) const
    {
        if (sceneName_.empty()) {
            return FileWrite::Write;
        }
        return DecideSettingsFileWrite(sceneName_, kManifestFileName, JsonManager::ToFileText(BuildManifest(settings)));
    }

    json SceneSaveSystem::BuildManifest(const ManifestSettings& settings) const
    {
        // ここで扱わない項目はそのまま残す
        auto& jm = JsonManager::GetInstance();
        json manifest = jm.FileExists(GetManifestPath()) ? jm.LoadJson(GetManifestPath()) : json::object();
        if (!manifest.is_object()) {
            manifest = json::object();
        }

        if (settings.features.empty()) {
            manifest.erase("features");
        } else {
            manifest["features"] = settings.features;
        }

        if (settings.defaultGround) {
            manifest["defaultGround"] = *settings.defaultGround;
        } else {
            manifest.erase("defaultGround");
        }

        if (settings.collisionPairs) {
            json pairs = json::array();
            for (const auto& [first, second] : *settings.collisionPairs) {
                pairs.push_back(json::array({ first, second }));
            }
            manifest["collision"] = json{ { "pairs", std::move(pairs) } };
        } else {
            manifest.erase("collision");
        }

        if (settings.cameraRig.empty()) {
            manifest.erase("cameraRig");
        } else {
            manifest["cameraRig"] = settings.cameraRig;
        }
        return manifest;
    }

    void SceneSaveSystem::BeginLoad(GameObjectManager* mgr)
    {
        pendingObjects_.clear();
        restoredKeys_.clear();
        loadIndex_ = 0;
        loadManager_ = mgr;
        loadRootData_.clear();
        loadNodeIds_.clear();
        loadAddedChildren_.clear();

        if (!mgr || (sceneName_.empty() && !restoreSnapshot_)) return;

        // 保存ファイルから読むときも、フォルダの中身を控えの形にしてから同じ手順で組む
        if (!restoreSnapshot_) {
            restoreSnapshot_ = LoadObjectFiles(sceneName_);
        }

        auto findObjectBySerializeKey = [mgr](const std::string& key) -> GameObject* {
            for (const auto& obj : mgr->GetAllObjects()) {
                if (obj && obj->GetSerializeKey() == key) {
                    return obj.get();
                }
            }
            return nullptr;
        };

        // プレハブの根と子を先に調べ、根の ID ごとに「プレハブの中の番号 → ID」をまとめる
        for (const SceneSnapshot::Object& entry : restoreSnapshot_->objects) {
            const json& data = entry.data;
            const std::string id = ReadString(data, "id");
            if (id.empty()) {
                continue;
            }
            if (data.contains("prefab")) {
                loadRootData_.emplace(id, &entry);
                loadNodeIds_[id].emplace(PrefabSystem::kRootNode, id);
            } else if (data.contains(PrefabSystem::kPrefabRootKey)) {
                const std::string rootId = ReadString(data, PrefabSystem::kPrefabRootKey);
                const std::string node = ReadString(data, PrefabSystem::kPrefabNodeKey);
                if (!rootId.empty() && !node.empty()) {
                    loadNodeIds_[rootId].emplace(node, id);
                }
            }
        }

        // 根のプレハブを読めて、その番号の子がプレハブに無いか
        const auto isRemovedPrefabChild = [this](const json& data) {
            const auto root = loadRootData_.find(ReadString(data, PrefabSystem::kPrefabRootKey));
            if (root == loadRootData_.end()) {
                return false;
            }
            const PrefabSystem::PrefabContents* const contents =
                PrefabSystem::Load(PrefabSystem::ReadPrefabRef(root->second->data));
            return contents && !PrefabSystem::FindChild(*contents, ReadString(data, PrefabSystem::kPrefabNodeKey));
        };

        // 控えの 1 件を置く（プレハブから消えた子で、読み込まないものは false）
        const auto placeDataObject =
            [this, mgr, &findObjectBySerializeKey, &isRemovedPrefabChild](const std::string& key, const json& data) {
                // 既にシーン側が同じキーで生成済みなら保存データからは作らない
                if (findObjectBySerializeKey(key)) {
                    return true;
                }

                const bool hasComponents = data.contains("components") && data["components"].is_array();
                const bool isPrefabChild = data.contains(PrefabSystem::kPrefabRootKey);

                // プレハブから消えた子は置かない（構成を持つものは残す）
                if (isPrefabChild && !hasComponents && isRemovedPrefabChild(data)) {
                    Logger::GetInstance().Logf(LogLevel::Warn, LogCategory::Resource,
                        "SceneSaveSystem: \"{}\" の {} は、プレハブから消えた子（番号 {}）なので読み込みません（次に保存するときに消します）",
                        sceneName_, key, ReadString(data, PrefabSystem::kPrefabNodeKey));
                    return false;
                }

                // プレハブから作るものと、コンポーネントの構成を持つものは空のオブジェクトだけを置き、
                // 構成は復元時に組む
                if (data.contains("prefab") || isPrefabChild || hasComponents) {
                    auto obj = std::make_unique<GameObject>();
                    obj->SetName(key);
                    mgr->AddObject(std::move(obj));
                }
                return true;
            };

        // キーから控えの値を引けるようにし、控えの並びどおりにオブジェクトを置く（読み込まない子は引けなくする）
        std::unordered_map<std::string, const json*> snapshotData;
        for (const SceneSnapshot::Object& entry : restoreSnapshot_->objects) {
            if (placeDataObject(entry.key, entry.data)) {
                snapshotData.emplace(entry.key, &entry.data);
            }
        }

        // プレハブにあるのに保存データに無い子を、根の並びの順に足す
        for (const SceneSnapshot::Object& entry : restoreSnapshot_->objects) {
            const std::string rootId = ReadString(entry.data, "id");
            if (rootId.empty() || !entry.data.contains("prefab")) {
                continue;
            }
            const PrefabSystem::PrefabContents* const contents =
                PrefabSystem::Load(PrefabSystem::ReadPrefabRef(entry.data));
            if (!contents) {
                continue;
            }

            auto& ids = loadNodeIds_[rootId];
            for (const PrefabSystem::PrefabChild& child : contents->children) {
                if (ids.contains(child.node)) {
                    continue;
                }
                auto obj = std::make_unique<GameObject>();
                obj->SetSerializeKey(entry.key + "_" + child.name);
                obj->SetName(child.name);
                const GameObject* const added = mgr->AddObject(std::move(obj));
                ids.emplace(child.node, added->GetObjectId().ToString());

                json data = json::object();
                data[PrefabSystem::kPrefabRootKey] = rootId;
                data[PrefabSystem::kPrefabNodeKey] = child.node;
                const SceneSnapshot::Object& addedEntry = loadAddedChildren_.emplace_back(
                    SceneSnapshot::Object{ added->GetSerializeKey(), std::move(data) });
                snapshotData.emplace(addedEntry.key, &addedEntry.data);

                Logger::GetInstance().Logf(LogLevel::Info, LogCategory::Resource,
                    "SceneSaveSystem: \"{}\" の {} に、プレハブへ足された子 \"{}\" を置きました",
                    sceneName_, entry.key, child.name);
            }
        }

        // 復元対象を確定させる（実際のデシリアライズは StepLoad が 1 体ずつ行う）
        for (const auto& obj : mgr->GetAllObjects()) {
            if (!obj || !obj->IsSerializeEnabled()) continue;
            const std::string& key = obj->GetSerializeKey();
            if (key.empty()) continue;

            const auto found = snapshotData.find(key);
            if (found == snapshotData.end()) continue;

            pendingObjects_.push_back(PendingObject{ obj.get(), found->second });
            restoredKeys_.insert(key);
        }
    }

    // ===== SaveScene =====

    void SceneSaveSystem::SaveScene(GameObjectManager* mgr, bool overwrite)
    {
        if (sceneName_.empty() || !mgr) return;

        auto& jm = JsonManager::GetInstance();
        jm.CreateJsonDirectory(GetSceneDir());

        // 古い形のマニフェストなら、オブジェクトの一覧を外す（ほかの項目は読み込んだまま残す）
        json manifest = jm.FileExists(GetManifestPath()) ? jm.LoadJson(GetManifestPath()) : json::object();
        if (manifest.is_object() && manifest.contains(kLegacyObjectsKey)) {
            manifest.erase(kLegacyObjectsKey);
            if (jm.SaveJson(GetManifestPath(), manifest)) {
                RememberSettingsFile(sceneName_, kManifestFileName);
            }
        }

        // 各オブジェクトを個別ファイルに保存する（並び順は前に読み書きした番号、新しいものは続きの番号）。
        // 外で変わったファイルは、自分が変えていなければ外のものを残し、ぶつかるものは overwrite のときだけ書く
        std::int64_t nextOrder = NextOrder(KnownFilesOf(sceneName_));
        std::unordered_set<std::string> savedKeys;
        std::vector<std::string> kept;
        ForEachSavedObject(*mgr, [this, &nextOrder, &savedKeys, &kept, overwrite](const std::string& key, json data) {
            savedKeys.insert(key);
            if (!WriteObjectFile(sceneName_, key, std::move(data), nextOrder, overwrite)) {
                kept.push_back(key);
            }
        });
        if (!kept.empty()) {
            std::sort(kept.begin(), kept.end());
            Logger::GetInstance().Logf(LogLevel::Warn, LogCategory::Resource,
                "SceneSaveSystem: \"{}\" の JSON {} 件は外で変わったので書きませんでした: {}",
                sceneName_, kept.size(), JoinKeys(kept));
        }

        // この実行で読み書きしたのに今は無いオブジェクト（消したもの）の JSON を消す
        RemoveDeletedObjectFiles(sceneName_, savedKeys, overwrite);

        if (onSaveNotification_) {
            onSaveNotification_("シーンを保存しました: " + sceneName_);
        }
    }

    // ===== SaveObject =====

    void SceneSaveSystem::SaveObject(GameObject* obj)
    {
        if (sceneName_.empty() || !obj || !obj->IsSerializeEnabled()) return;
        const std::string& key = obj->GetSerializeKey();
        if (key.empty()) return;

        auto& jm = JsonManager::GetInstance();
        jm.CreateJsonDirectory(GetSceneDir());

        // オブジェクトデータを個別ファイルに保存（外で変わっていたら書かない）
        json data = BuildObjectJson(*obj);
        if (data.empty()) {
            return;
        }
        std::int64_t nextOrder = NextOrder(KnownFilesOf(sceneName_));
        if (!WriteObjectFile(sceneName_, key, std::move(data), nextOrder, false)) {
            if (onSaveNotification_) {
                onSaveNotification_("\"" + obj->GetName() + "\" のファイルは外で変わったので保存しませんでした");
            }
            return;
        }

        // 古い形のシーンなら、一覧に載せる（載っていないと次に読まない）
        const std::string manifestPath = GetManifestPath();
        json manifest = jm.FileExists(manifestPath) ? jm.LoadJson(manifestPath) : json::object();
        const auto legacy = manifest.is_object() ? manifest.find(kLegacyObjectsKey) : manifest.end();
        if (legacy != manifest.end() && legacy->is_array()
            && std::find(legacy->begin(), legacy->end(), json(key)) == legacy->end()) {
            legacy->push_back(key);
            if (jm.SaveJson(manifestPath, manifest)) {
                RememberSettingsFile(sceneName_, kManifestFileName);
            }
        }

        if (onSaveNotification_) {
            onSaveNotification_("\"" + obj->GetName() + "\" を保存しました");
        }
    }

    // ===== 外の変更 =====

    std::vector<std::string> SceneSaveSystem::CheckSaveConflicts(const GameObjectManager& mgr) const
    {
        std::vector<std::string> conflicts;
        if (sceneName_.empty()) {
            return conflicts;
        }

        const KnownFiles& known = KnownFilesOf(sceneName_);
        std::int64_t nextOrder = NextOrder(known);
        std::unordered_set<std::string> keys;
        ForEachSavedObject(mgr, [this, &known, &nextOrder, &keys, &conflicts](const std::string& key, json data) {
            keys.insert(key);
            data[kOrderKey] = OrderFor(known, key, nextOrder);
            const FileWrite action = DecideFileWrite(ProjectPaths::Resolve(MakeObjectPath(sceneName_, key)),
                KnownHash(known, key), Fnv1a::Hash(JsonManager::ToFileText(data)));
            if (action == FileWrite::Conflict) {
                conflicts.push_back(key + ".json");
            }
        });
        for (const auto& [key, file] : known) {
            if (keys.contains(key)) {
                continue;
            }
            const FileWrite action = DecideFileWrite(
                ProjectPaths::Resolve(MakeObjectPath(sceneName_, key)), file.hash, std::nullopt);
            if (action == FileWrite::Conflict) {
                conflicts.push_back(key + ".json");
            }
        }
        std::sort(conflicts.begin(), conflicts.end());
        return conflicts;
    }

    void SceneSaveSystem::RememberSettingsFile(const std::string& sceneName, const std::string& fileName)
    {
        auto& settings = FolderStateOf(sceneName).settings;
        const std::optional<std::uint64_t> hash = HashFile(ProjectPaths::Resolve(MakeSceneDir(sceneName) + "/" + fileName));
        if (hash) {
            settings[fileName] = *hash;
        } else {
            settings.erase(fileName);
        }
    }

    SceneSaveSystem::FileWrite SceneSaveSystem::DecideSettingsFileWrite(const std::string& sceneName,
                                                                        const std::string& fileName,
                                                                        const std::string& text)
    {
        const auto& settings = FolderStateOf(sceneName).settings;
        const auto found = settings.find(fileName);
        const std::optional<std::uint64_t> known = (found != settings.end())
            ? std::optional<std::uint64_t>(found->second) : std::nullopt;
        std::string normalized;
        normalized.reserve(text.size());
        for (const char c : text) {
            if (c != '\r') {
                normalized.push_back(c);
            }
        }
        return DecideFileWrite(ProjectPaths::Resolve(MakeSceneDir(sceneName) + "/" + fileName), known,
            Fnv1a::Hash(normalized));
    }

    std::filesystem::path SceneSaveSystem::ResolveSceneFolder(const std::string& sceneName)
    {
        return ProjectPaths::Resolve(MakeSceneDir(sceneName));
    }

    std::vector<SceneSaveSystem::ExternalChange> SceneSaveSystem::FindExternalChanges(const std::string& sceneName)
    {
        CORE_PROFILE_ZONE("SceneSaveSystem::FindExternalChanges");
        namespace fs = std::filesystem;
        std::vector<ExternalChange> changes;

        std::error_code ec;
        const fs::path dir = ResolveSceneFolder(sceneName);
        if (!fs::is_directory(dir, ec)) {
            return changes;
        }

        FolderState& state = FolderStateOf(sceneName);
        Logger& log = Logger::GetInstance();
        std::unordered_set<std::string> seen;
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (!entry.is_regular_file(ec) || entry.path().extension() != ".json") {
                continue;
            }
            const std::string fileName = log.PathToUtf8(entry.path().filename());
            const std::string stem = log.PathToUtf8(entry.path().stem());
            if (stem.empty()) {
                continue;
            }
            seen.insert(fileName);

            // 更新時刻と大きさが前に調べたときと同じなら、中身を読まずに前のハッシュを使う
            FileStamp stamp;
            stamp.writeTime = entry.last_write_time(ec);
            stamp.size = entry.file_size(ec);
            FileStamp& cached = state.stamps[fileName];
            if (cached.writeTime != stamp.writeTime || cached.size != stamp.size || cached.hash == 0) {
                const std::optional<std::uint64_t> hash = HashFile(entry.path());
                if (!hash) {
                    continue;
                }
                stamp.hash = *hash;
                cached = stamp;
            }
            const std::uint64_t hash = cached.hash;

            std::optional<std::uint64_t> known;
            if (stem.front() == '_') {
                const auto found = state.settings.find(fileName);
                if (found != state.settings.end()) {
                    known = found->second;
                } else if (fileName != kManifestFileName && fileName != kEnvironmentFileName) {
                    continue;
                }
            } else if (const auto found = state.objects.find(stem); found != state.objects.end()) {
                known = found->second.hash;
            } else if (const auto broken = state.broken.find(fileName); broken != state.broken.end()) {
                known = broken->second;
            }

            if (!known) {
                changes.push_back(ExternalChange{ fileName, ExternalChange::Kind::Added });
            } else if (*known != hash) {
                changes.push_back(ExternalChange{ fileName, ExternalChange::Kind::Changed });
            }
        }

        for (const auto& [key, file] : state.objects) {
            if (!seen.contains(key + ".json")) {
                changes.push_back(ExternalChange{ key + ".json", ExternalChange::Kind::Removed });
            }
        }
        for (const auto& [fileName, hash] : state.settings) {
            if (!seen.contains(fileName)) {
                changes.push_back(ExternalChange{ fileName, ExternalChange::Kind::Removed });
            }
        }

        std::sort(changes.begin(), changes.end(), [](const ExternalChange& a, const ExternalChange& b) {
            return a.fileName < b.fileName;
        });
        return changes;
    }
}
