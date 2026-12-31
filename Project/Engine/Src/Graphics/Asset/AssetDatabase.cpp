#include "pch.h"
#include "AssetDatabase.h"
#include "Utility/Path/ProjectPaths.h"
#include "AssetMetadata.h"
#include "Graphics/Model/Derived/ModelDerivedData.h"
#include "Graphics/Texture/Cook/CookedTexture.h"
#include "Utility/Path/CookedPath.h"
#include "Threading/ThreadPool.h"
#include "Utility/Logger/Logger.h"
#include <algorithm>
#include <chrono>
#include <optional>
#include <string_view>

namespace CoreEngine
{
    namespace
    {
        /// @brief パスを照合用のキーにする（区切りを '/'、ASCII の英字を小文字へ）
        std::string MakePathKey(std::string_view path)
        {
            std::string key(path);
            for (char& c : key) {
                if (c == '\\') {
                    c = '/';
                } else if (c >= 'A' && c <= 'Z') {
                    c = static_cast<char>(c - 'A' + 'a');
                }
            }
            return key;
        }

        /// @brief 検索に使う名前（最初のドットより前。例: GrayScale.CS.hlsl → GrayScale）を UTF-8 で返す
        std::string BaseName(const std::filesystem::path& path)
        {
            std::filesystem::path stem = path.stem();
            while (stem.has_extension()) {
                stem = stem.stem();
            }
            return Logger::GetInstance().PathToUtf8(stem);
        }

        /// @brief `Assets/Scenes/` の下のファイル（シーンの保存データ）か
        bool IsSceneSaveData(const std::filesystem::path& path)
        {
            bool afterAssets = false;
            for (const auto& part : path) {
                const std::string name = MakePathKey(Logger::GetInstance().PathToUtf8(part));
                if (afterAssets && name == "scenes") {
                    return true;
                }
                afterAssets = name == "assets";
            }
            return false;
        }
    }

    AssetDatabase& AssetDatabase::GetInstance()
    {
        static AssetDatabase instance;
        return instance;
    }

    void AssetDatabase::Initialize()
    {
        if (initialized_)
        {
            Logger::GetInstance().Logf(LogLevel::WARNING, LogCategory::System, "{}",
                "AssetDatabase is already initialized");
            return;
        }

        // カテゴリの優先順位を設定（数値が大きいほど優先）
        {
            std::unique_lock lock(mutex_);
            categoryPriority_["Application"] = 100;
            categoryPriority_["Engine"] = 50;
        }

        // スキャン対象ディレクトリを収集する。
        struct ScanTarget {
            std::filesystem::path path;
            std::string category;
        };
        std::vector<ScanTarget> targets;

        const std::filesystem::path appAssetsPath = ProjectPaths::Resolve("Application/Assets");
        const std::filesystem::path engineAssetsPath = ProjectPaths::Resolve("Engine/Assets");

        Logger::GetInstance().Logf(LogLevel::INFO, LogCategory::System,
            "アセットデータベースを作ります（プロジェクト: {} ／ エンジン: {}）",
            Logger::GetInstance().PathToUtf8(appAssetsPath),
            Logger::GetInstance().PathToUtf8(engineAssetsPath));

        if (std::filesystem::exists(appAssetsPath)) {
            targets.push_back({ appAssetsPath, "Application" });
        }
        if (std::filesystem::exists(engineAssetsPath)) {
            targets.push_back({ engineAssetsPath, "Engine" });
        }

        if (targets.empty()) {
            initialized_ = true;
            return;
        }

        // ワーカー数は ThreadBudget に決めさせる（プール乱立でコア数を超えないため）。
        // このプールはスキャン完了後に解放するので、枠は他のプールへ返る。
        ThreadPoolDesc poolDesc;
        poolDesc.name = "AssetScan";
        poolDesc.priority = WorkerPriority::Normal;   // 起動をブロックするので譲らない
        threadPool_ = std::make_unique<ThreadPool>(poolDesc);

        // フェーズ1: 全ディレクトリのファイル列挙を並列に実行する。
        struct FileEntry {
            std::filesystem::path filePath;
            std::string category;
        };

        std::vector<std::future<std::vector<FileEntry>>> scanFutures;
        scanFutures.reserve(targets.size());

        for (const auto& target : targets) {
            scanFutures.push_back(threadPool_->Submit(
                "Scan: " + target.category,
                [target]() -> std::vector<FileEntry> {
                    std::vector<FileEntry> files;
                    try {
                        for (const auto& entry : std::filesystem::recursive_directory_iterator(target.path)) {
                            if (entry.is_regular_file()) {
                                files.push_back({ entry.path(), target.category });
                            }
                        }
                    }
                    catch (const std::exception& e) {
                        Logger::GetInstance().Logf(LogLevel::Error, LogCategory::System, "{}",
                            "Failed to scan directory: " + target.path.string() + " (" + e.what() + ")");
                    }
                    return files;
                }
            ));
        }

        // 全ディレクトリの結果を統合する。
        std::vector<FileEntry> allFiles;
        for (auto& future : scanFutures) {
            // Wait はブロックする代わりにキューのタスクを引き受ける。
            // メインスレッドを遊ばせず fan-out の一部を肩代わりする
            threadPool_->Wait(future);
            auto files = future.get();
            allFiles.insert(allFiles.end(),
                std::make_move_iterator(files.begin()),
                std::make_move_iterator(files.end()));
        }

        // フェーズ2: 全ファイルの AssetInfo 構築を一括で並列実行する。
        std::vector<std::future<std::optional<AssetInfo>>> buildFutures;
        buildFutures.reserve(allFiles.size());

        for (const auto& file : allFiles) {
            buildFutures.push_back(threadPool_->Submit(
                "AssetInfo: " + Logger::GetInstance().PathToUtf8(file.filePath.filename()),
                [this, file]() -> std::optional<AssetInfo> {
                    return BuildAssetInfo(file.filePath, file.category);
                }
            ));
        }

        // フェーズ3: 全結果を集め、メインスレッドでまとめてインデックスに登録する。
        std::vector<AssetInfo> built;
        built.reserve(buildFutures.size());
        for (auto& future : buildFutures) {
            threadPool_->Wait(future);
            auto result = future.get();
            if (result.has_value()) {
                built.push_back(std::move(result.value()));
            }
        }

        threadPool_->Shutdown();
        threadPool_.reset();

        {
            std::unique_lock lock(mutex_);
            for (AssetInfo& info : built) {
                MergeAssetInfo(std::move(info));
            }
        }

        RegisterCookedAssets();

        size_t totalAssets = 0;
        {
            std::shared_lock lock(mutex_);
            totalAssets = assetsByGUID_.size();
        }

        initialized_ = true;

        Logger::GetInstance().Logf(LogLevel::INFO, LogCategory::System, "{}",
            "AssetDatabase initialized. Total assets: " + std::to_string(totalAssets));
    }

    void AssetDatabase::Finalize()
    {
        {
            std::unique_lock lock(mutex_);
            assetsByGUID_.clear();
            assetsByName_.clear();
            guidsByPath_.clear();
            categoryPriority_.clear();
        }
        initialized_ = false;

        Logger::GetInstance().Logf(LogLevel::INFO, LogCategory::System, "{}",
            "AssetDatabase finalized");
    }

    std::filesystem::path AssetDatabase::FindAssetPath(const std::string& name) const
    {
        return FindAssetPath(name, AssetType::Unknown);
    }

    std::filesystem::path AssetDatabase::FindAssetPath(const std::string& name, AssetType type) const
    {
        std::shared_lock lock(mutex_);

        // 種類が合うアセット情報（合わなければ nullptr）
        const auto matching = [this, type](const std::string& guid) -> const AssetInfo* {
            const AssetInfo* info = FindByGUIDUnlocked(guid);
            return (info && (type == AssetType::Unknown || info->type == type)) ? info : nullptr;
        };
        const auto priorityOf = [this](const std::string& category) {
            const auto it = categoryPriority_.find(category);
            return it != categoryPriority_.end() ? it->second : 0;
        };

        // まず完全一致で検索（複数ある場合は優先順位の高いもの、同じ優先順位なら先に登録したもの）
        auto it = assetsByName_.find(name);
        if (it != assetsByName_.end())
        {
            const AssetInfo* best = nullptr;
            int bestPriority = 0;
            for (const std::string& guid : it->second)
            {
                const AssetInfo* info = matching(guid);
                if (!info)
                {
                    continue;
                }
                const int priority = priorityOf(info->category);
                if (!best || priority > bestPriority)
                {
                    best = info;
                    bestPriority = priority;
                }
            }
            if (best)
            {
                return best->fullPath;
            }
        }

        // 拡張子なしで検索（先に登録したもの）
        std::string nameWithoutExt = name;
        size_t dotPos = name.find_last_of('.');
        if (dotPos != std::string::npos)
        {
            nameWithoutExt = name.substr(0, dotPos);
        }

        it = assetsByName_.find(nameWithoutExt);
        if (it != assetsByName_.end())
        {
            for (const std::string& guid : it->second)
            {
                if (const AssetInfo* info = matching(guid))
                {
                    return info->fullPath;
                }
            }
        }

        // 見つからない場合は空の path を返す
        return {};
    }

    std::string AssetDatabase::GetGUID(const std::filesystem::path& assetPath) const
    {
        std::shared_lock lock(mutex_);

        // パスからGUIDを逆引き
        for (const auto& pair : assetsByGUID_)
        {
            if (pair.second.fullPath == assetPath)
            {
                return pair.first;
            }
        }
        return "";
    }

    const AssetInfo* AssetDatabase::FindAssetByGUID(const std::string& guid) const
    {
        std::shared_lock lock(mutex_);
        return FindByGUIDUnlocked(guid);
    }

    const AssetInfo* AssetDatabase::FindAssetByPath(std::string_view path) const
    {
        std::shared_lock lock(mutex_);
        return FindByPathUnlocked(path);
    }

    std::string AssetDatabase::GetImportColorSpace(std::string_view path) const
    {
        std::shared_lock lock(mutex_);
        const AssetInfo* info = FindByPathUnlocked(path);
        return info ? info->colorSpace : std::string();
    }

    std::string AssetDatabase::GetImportFormat(std::string_view path) const
    {
        std::shared_lock lock(mutex_);
        const AssetInfo* info = FindByPathUnlocked(path);
        return info ? info->format : std::string();
    }

    bool AssetDatabase::SetImportSettings(const std::filesystem::path& assetPath, const std::string& colorSpace,
        const std::string& format)
    {
        // 9 スライスの枠の幅は今の .meta の値のまま書く
        AssetMetadata::ImportSettings settings = AssetMetadata::LoadImportSettings(AssetMetadata::GetMetaFilePath(assetPath));
        settings.colorSpace = colorSpace;
        settings.format = format;
        if (!AssetMetadata::SaveImportSettings(AssetMetadata::GetMetaFilePath(assetPath), settings)) {
            return false;
        }

        std::unique_lock lock(mutex_);
        const AssetInfo* found = FindByPathUnlocked(Logger::GetInstance().PathToUtf8(assetPath));
        if (found) {
            AssetInfo& info = assetsByGUID_.at(found->guid);
            info.colorSpace = colorSpace;
            info.format = format;
        }
        return true;
    }

    std::string AssetDatabase::GetImportLod(std::string_view path) const
    {
        std::shared_lock lock(mutex_);
        const AssetInfo* info = FindByPathUnlocked(path);
        return info ? info->lod : std::string();
    }

    bool AssetDatabase::SetImportLod(const std::filesystem::path& assetPath, const std::string& lod)
    {
        AssetMetadata::ImportSettings settings = AssetMetadata::LoadImportSettings(AssetMetadata::GetMetaFilePath(assetPath));
        settings.lod = lod;
        if (!AssetMetadata::SaveImportSettings(AssetMetadata::GetMetaFilePath(assetPath), settings)) {
            return false;
        }

        std::unique_lock lock(mutex_);
        const AssetInfo* found = FindByPathUnlocked(Logger::GetInstance().PathToUtf8(assetPath));
        if (found) {
            assetsByGUID_.at(found->guid).lod = lod;
        }
        return true;
    }

    std::array<float, 4> AssetDatabase::GetSliceBorder(std::string_view path) const
    {
        std::shared_lock lock(mutex_);
        const AssetInfo* info = FindByPathUnlocked(path);
        return info ? info->sliceBorder : std::array<float, 4>{};
    }

    bool AssetDatabase::SetSliceBorder(const std::filesystem::path& assetPath, const std::array<float, 4>& border)
    {
        AssetMetadata::ImportSettings settings = AssetMetadata::LoadImportSettings(AssetMetadata::GetMetaFilePath(assetPath));
        settings.sliceBorder = border;
        if (!AssetMetadata::SaveImportSettings(AssetMetadata::GetMetaFilePath(assetPath), settings)) {
            return false;
        }

        {
            std::unique_lock lock(mutex_);
            const AssetInfo* found = FindByPathUnlocked(Logger::GetInstance().PathToUtf8(assetPath));
            if (found) {
                assetsByGUID_.at(found->guid).sliceBorder = border;
            }
        }
        sliceBorderRevision_.fetch_add(1, std::memory_order_relaxed);
        return true;
    }

    const AssetInfo* AssetDatabase::FindByGUIDUnlocked(const std::string& guid) const
    {
        const auto it = assetsByGUID_.find(guid);
        return it != assetsByGUID_.end() ? &it->second : nullptr;
    }

    const AssetInfo* AssetDatabase::FindByPathUnlocked(std::string_view path) const
    {
        if (path.empty()) {
            return nullptr;
        }

        Logger& log = Logger::GetInstance();
        std::string relative(path);
        const std::filesystem::path asPath = log.Utf8ToPath(relative);
        if (asPath.is_absolute()) {
            // 綴りへ直す（どちらの根の下でもなければ見つからない扱い）
            const std::filesystem::path spelled = ProjectPaths::MakeRelative(asPath);
            if (spelled.empty()) {
                return nullptr;
            }
            relative = log.PathToUtf8(spelled);
        }

        const std::string key = MakePathKey(relative);
        auto it = guidsByPath_.find(key);
        if (it == guidsByPath_.end() &&
            !key.starts_with("application/assets/") && !key.starts_with("engine/assets/")) {
            // Application/Assets/ を省いた相対パスとして引き直す
            it = guidsByPath_.find("application/assets/" + key);
        }
        return it != guidsByPath_.end() ? FindByGUIDUnlocked(it->second) : nullptr;
    }

    std::vector<const AssetInfo*> AssetDatabase::GetAssetsOfType(AssetType type) const
    {
        std::shared_lock lock(mutex_);
        std::vector<const AssetInfo*> assets;
        for (const auto& [guid, info] : assetsByGUID_) {
            if (info.type == type) {
                assets.push_back(&info);
            }
        }
        std::sort(assets.begin(), assets.end(),
            [](const AssetInfo* a, const AssetInfo* b) { return a->relativePath < b->relativePath; });
        return assets;
    }

    const AssetInfo* AssetDatabase::ImportAsset(const std::filesystem::path& assetPath)
    {
        Logger& log = Logger::GetInstance();
        const std::filesystem::path fullPath = (assetPath.is_absolute()
            ? assetPath
            : ProjectPaths::Resolve(log.PathToUtf8(assetPath))).lexically_normal();
        const std::string fullPathUtf8 = log.PathToUtf8(fullPath);
        if (const AssetInfo* existing = FindAssetByPath(fullPathUtf8)) {
            return existing;
        }

        // Engine/Assets の下なら Engine、Application/Assets の下なら Application のアセットとして登録する
        const std::string key = MakePathKey(log.PathToUtf8(ProjectPaths::MakeRelative(fullPath)));
        if (key.empty()) {
            return nullptr;
        }
        const std::string category = key.starts_with("engine/") ? "Engine" : "Application";
        std::optional<AssetInfo> info = BuildAssetInfo(fullPath, category);
        if (!info) {
            return nullptr;
        }

        std::unique_lock lock(mutex_);
        // 情報を作っている間に別のスレッドが同じファイルを登録していれば、そちらを返す
        if (const AssetInfo* existing = FindByPathUnlocked(fullPathUtf8)) {
            return existing;
        }
        const std::string guid = info->guid;
        MergeAssetInfo(std::move(*info));
        ++revision_;
        return FindByGUIDUnlocked(guid);
    }

    void AssetDatabase::Refresh()
    {
        Logger::GetInstance().Logf(LogLevel::INFO, LogCategory::System, "{}",
            "Refreshing AssetDatabase...");

        {
            std::unique_lock lock(mutex_);
            assetsByGUID_.clear();
            assetsByName_.clear();
            guidsByPath_.clear();
        }
        initialized_ = false;

        Initialize();
        ++revision_;
    }

    std::optional<AssetInfo> AssetDatabase::BuildAssetInfo(
        const std::filesystem::path& assetPath,
        const std::string& category) const
    {
        if (!std::filesystem::exists(assetPath) || std::filesystem::is_directory(assetPath))
        {
            return std::nullopt;
        }

        // メタファイルの拡張子は除外
        if (assetPath.extension() == ".meta")
        {
            return std::nullopt;
        }

        AssetType type = GetAssetType(assetPath);
        if (type == AssetType::Unknown)
        {
            return std::nullopt;
        }

        // 綴り（Application/… か Engine/…）で引けないファイルは登録しない
        std::filesystem::path relativePath = ProjectPaths::MakeRelative(assetPath);
        if (relativePath.empty())
        {
            return std::nullopt;
        }

        // メタファイルからGUIDを取得または生成（ファイルI/O）
        std::string guid = AssetMetadata::LoadOrCreateMetaFile(assetPath, type);
        if (guid.empty())
        {
            return std::nullopt;
        }

        AssetInfo info;
        info.guid = guid;
        // 検索キーになる name / fileName は UTF-8 で登録する。
        // 呼び出し側の検索名も UTF-8 に統一してあり、path::string()（ANSI）で
        // 登録すると非 ASCII のファイル名で一致しなくなる。
        Logger& log = Logger::GetInstance();
        // 複合拡張子（例: GrayScale.CS.hlsl）に対してもベース名（GrayScale）で検索できるようにする
        info.name = BaseName(assetPath);
        info.fileName = log.PathToUtf8(assetPath.filename());
        info.fullPath = assetPath;
        info.relativePath = std::move(relativePath);
        info.type = type;
        info.category = category;
        info.lastModified = GetFileLastModified(assetPath);
        if (type == AssetType::Texture)
        {
            const AssetMetadata::ImportSettings import = AssetMetadata::LoadImportSettings(AssetMetadata::GetMetaFilePath(assetPath));
            info.colorSpace = import.colorSpace;
            info.format = import.format;
            info.sliceBorder = import.sliceBorder;
        }
        else if (type == AssetType::Model)
        {
            info.lod = AssetMetadata::LoadImportSettings(AssetMetadata::GetMetaFilePath(assetPath)).lod;
        }

        return info;
    }

    void AssetDatabase::MergeAssetInfo(AssetInfo&& info)
    {
        const std::string guid = info.guid;
        const std::string name = info.name;
        const std::string fileName = info.fileName;
        Logger& log = Logger::GetInstance();
        const std::string pathKey = MakePathKey(log.PathToUtf8(info.relativePath));

        assetsByGUID_[guid] = std::move(info);

        // 綴り（Application/… か Engine/…）で登録
        guidsByPath_[pathKey] = guid;

        // ベース名（例: GrayScale）で登録
        assetsByName_[name].push_back(guid);

        // ファイル名フル（例: GrayScale.CS.hlsl）で登録
        assetsByName_[fileName].push_back(guid);

        // 中間 stem（例: GrayScale.CS）でも検索できるよう全 stem を登録
        std::filesystem::path stem = log.Utf8ToPath(fileName).stem();
        while (stem.has_extension()) {
            assetsByName_[log.PathToUtf8(stem)].push_back(guid);
            stem = stem.stem();
        }
    }

    void AssetDatabase::RegisterCookedAssets()
    {
        Logger& log = Logger::GetInstance();
        size_t registeredTextures = 0;
        size_t registeredModels = 0;

        // 画像の DDS（sRGB 版とリニア版は同じ元の画像に戻るので、2 つ目は登録済みとして飛ばす）とモデルの .cmesh を、元のファイルとして登録する
        const auto registerCooked = [&](const std::filesystem::path& cookedRelative, const std::string& category) {
            AssetType type = AssetType::Texture;
            std::filesystem::path sourceRelative = CookedTexture::ToSourcePath(cookedRelative);
            if (sourceRelative.empty()) {
                type = AssetType::Model;
                sourceRelative = ModelDerivedData::ToSourcePath(cookedRelative);
            }
            if (sourceRelative.empty()) {
                return;
            }
            const std::string sourceRelativeUtf8 = log.PathToUtf8(sourceRelative);

            std::unique_lock lock(mutex_);
            if (guidsByPath_.contains(MakePathKey(sourceRelativeUtf8))) {
                return;
            }

            const std::filesystem::path sourcePath = ProjectPaths::Resolve(sourceRelativeUtf8);
            const std::filesystem::path metaPath = AssetMetadata::GetMetaFilePath(sourcePath);
            const std::string guid = AssetMetadata::LoadGUID(metaPath);
            if (guid.empty()) {
                log.Logf(LogLevel::WARNING, LogCategory::System, "{}",
                    "クック済みのデータに対応する .meta が無いので登録しません: " + sourceRelativeUtf8);
                return;
            }

            AssetInfo info;
            info.guid = guid;
            info.name = BaseName(sourcePath);
            info.fileName = log.PathToUtf8(sourcePath.filename());
            info.fullPath = sourcePath;
            info.relativePath = sourceRelative;
            info.type = type;
            info.category = category;
            if (type == AssetType::Texture) {
                const AssetMetadata::ImportSettings import = AssetMetadata::LoadImportSettings(metaPath);
                info.colorSpace = import.colorSpace;
                info.format = import.format;
                info.sliceBorder = import.sliceBorder;
                ++registeredTextures;
            } else {
                info.lod = AssetMetadata::LoadImportSettings(metaPath).lod;
                ++registeredModels;
            }
            MergeAssetInfo(std::move(info));
        };
        for (const char* folder : CookedPath::kFolders) {
            const std::filesystem::path cookedRoot = ProjectPaths::Resolve(folder);
            std::error_code ec;
            if (!std::filesystem::is_directory(cookedRoot, ec)) {
                continue;
            }
            const std::string category = std::string_view(folder).starts_with("Engine") ? "Engine" : "Application";

            for (auto it = std::filesystem::recursive_directory_iterator(cookedRoot, ec);
                !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
                if (it->is_regular_file(ec)) {
                    registerCooked(ProjectPaths::MakeRelative(it->path()), category);
                }
            }
        }
        // 中身が同じなので置かなかった DDS は、別名の一覧から登録する
        for (const std::filesystem::path& alias : CookedTexture::AliasPaths()) {
            registerCooked(alias, (_wcsicmp(alias.begin()->c_str(), L"Engine") == 0) ? "Engine" : "Application");
        }

        if (registeredTextures > 0 || registeredModels > 0) {
            log.Logf(LogLevel::INFO, LogCategory::System, "クック済みのテクスチャを {} 件・モデルを {} 件登録しました",
                registeredTextures, registeredModels);
        }
    }

    AssetType AssetDatabase::GetAssetType(const std::filesystem::path& path)
    {
        std::string ext = path.extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(),
            [](unsigned char c) { return static_cast<char>(::tolower(c)); });

        // テクスチャ
        if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".bmp" || ext == ".tga" || ext == ".dds" || ext == ".hdr")
        {
            return AssetType::Texture;
        }

        // モデル（.fbx を含む）
        if (ext == ".obj" || ext == ".fbx" || ext == ".gltf" || ext == ".glb")
        {
            return AssetType::Model;
        }

        // シェーダー（.cs は C# ファイルと重複するため除外）
        if (ext == ".hlsl" || ext == ".hlsli" || ext == ".vs" || ext == ".ps" || ext == ".gs")
        {
            return AssetType::Shader;
        }

        // オーディオ
        if (ext == ".wav" || ext == ".mp3" || ext == ".ogg")
        {
            return AssetType::Audio;
        }

        // マテリアル
        if (ext == ".mat" || ext == ".material")
        {
            return AssetType::Material;
        }

        // シーン
        if (ext == ".scene")
        {
            return AssetType::Scene;
        }

        // 物理の材質
        if (ext == ".physmat")
        {
            return AssetType::PhysicsMaterial;
        }

        // 水のプロファイル
        if (ext == ".waterprofile")
        {
            return AssetType::WaterProfile;
        }

        // 地形
        if (ext == ".terrain")
        {
            return AssetType::Terrain;
        }
        if (ext == ".terrainmat")
        {
            return AssetType::TerrainMaterial;
        }

        // 大量配置
        if (ext == ".scatter")
        {
            return AssetType::Scatter;
        }

        // エフェクト
        if (ext == ".vfx")
        {
            return AssetType::VisualEffect;
        }

        // デカールの見た目
        if (ext == ".decal")
        {
            return AssetType::Decal;
        }

        // 灯具の配光
        if (ext == ".ies")
        {
            return AssetType::LightProfile;
        }

        // シェーダーグラフとサブグラフ
        if (ext == ".shadergraph" || ext == ".shadersubgraph")
        {
            return AssetType::ShaderGraph;
        }

        // アニメーター設定
        if (ext == ".animator")
        {
            return AssetType::AnimatorController;
        }

        // プレハブ
        if (ext == ".prefab")
        {
            return AssetType::Prefab;
        }

        // アニメーション
        if (ext == ".anim" || ext == ".animation")
        {
            return AssetType::Animation;
        }

        // モデルのマテリアル定義（.obj から参照される）
        if (ext == ".mtl")
        {
            return AssetType::MaterialLibrary;
        }

        // 表形式のデータ
        if (ext == ".csv")
        {
            return AssetType::Csv;
        }

        // JSON のデータ（シーンの保存データは登録しない）
        if (ext == ".json")
        {
            return IsSceneSaveData(path) ? AssetType::Unknown : AssetType::Json;
        }

        return AssetType::Unknown;
    }

    uint64_t AssetDatabase::GetFileLastModified(const std::filesystem::path& path)
    {
        try
        {
            auto ftime = std::filesystem::last_write_time(path);
            auto sctp = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
                ftime - std::filesystem::file_time_type::clock::now() + std::chrono::system_clock::now()
            );
            return std::chrono::duration_cast<std::chrono::seconds>(sctp.time_since_epoch()).count();
        }
        catch (...)
        {
            return 0;
        }
    }

    std::filesystem::path AssetDatabase::GetLibraryPath() const
    {
        // アセットから作り直せる派生物（テクスチャキャッシュ等）の置き場
        return ProjectPaths::Intermediate();
    }

    std::vector<std::filesystem::path> AssetDatabase::GetShaderIncludeDirectories() const
    {
        std::shared_lock lock(mutex_);
        std::vector<std::filesystem::path> dirs;
        for (const auto& [guid, info] : assetsByGUID_)
        {
            if (info.type != AssetType::Shader)
            {
                continue;
            }
            // シェーダーグラフが作るシェーダは、ほかから include されない
            if (info.fullPath.filename().wstring().find(L".Graph.") != std::wstring::npos)
            {
                continue;
            }
            auto dir = info.fullPath.parent_path();
            if (std::find(dirs.begin(), dirs.end(), dir) == dirs.end())
            {
                dirs.push_back(dir);
            }
        }
        // 並びはパスの順にそろえる
        std::sort(dirs.begin(), dirs.end());
        return dirs;
    }

    std::filesystem::path AssetDatabase::GetTextureCachePath() const
    {
        std::filesystem::path cachePath = GetLibraryPath() / "TextureCache";

        // フォルダが存在しない場合は作成
        if (!std::filesystem::exists(cachePath))
        {
            try
            {
                std::filesystem::create_directories(cachePath);
                Logger::GetInstance().Logf(LogLevel::INFO, LogCategory::System, "{}",
                    "Created TextureCache directory: " + cachePath.string());
            }
            catch (const std::exception& e)
            {
                Logger::GetInstance().Logf(LogLevel::Error, LogCategory::System, "{}",
                    "Failed to create TextureCache directory: " + std::string(e.what()));
            }
        }

        return cachePath;
    }

    std::filesystem::path AssetDatabase::GetCachedTexturePath(const std::string& guid, const std::string& extension) const
    {
        return GetTextureCachePath() / (guid + extension);
    }
}


