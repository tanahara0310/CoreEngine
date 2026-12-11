#include "pch.h"
#include "ModelManager.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RHI/Descriptor/DescriptorAllocator.h"
#include "Graphics/RHI/Resource/ResourceFactory.h"
#include "Graphics/Texture/TextureManager.h"
#include "Graphics/Asset/AssetDatabase.h"
#include "Graphics/Model/Derived/ModelDerivedData.h"
#include "Graphics/Primitive/IPrimitiveMeshGenerator.h"
#include "Graphics/Render/Model/Instancing/InstanceBatchManager.h"
#include "Graphics/Render/Model/BaseModelRenderer.h"
#include "Graphics/Model/Skeleton/SkinningComputeDispatcher.h"
#include "Graphics/Pipeline/CustomShaderPipelineCache.h"
#include "Graphics/Material/SurfaceMaterialPipeline.h"
#include "Diagnostics/EngineStats.h"
#include "Animation/AnimationLoader.h"
#include "Animation/PoseEvaluator.h"
#include "Threading/ThreadBudget.h"
#include "Threading/ThreadPool.h"
#include "Utility/Logger/Logger.h"
#include "Utility/Path/ProjectPaths.h"

#include <cassert>
#include <filesystem>
#include <algorithm>
#include <thread>

namespace CoreEngine
{
    ModelManager::ModelManager() = default;
    ModelManager::~ModelManager()
    {
        // 走行中のワーカーが dxCommon_ / TextureManager を触っている可能性があるので、
        // メンバ（threadPool_ 含む）を壊す前に必ず合流させる
        WaitForPreload();
    }

    void ModelManager::Initialize(GraphicsCore* dxCommon)
    {
        assert(dxCommon);
        dxCommon_ = dxCommon;
        customShaderPipelineCache_ = std::make_unique<CustomShaderPipelineCache>();

        // 頂点の色を持たないモデルが読む白（RGBA8 の全ビットが 1）
        constexpr uint32_t kWhite = 0xFFFFFFFFu;
        whiteVertexColorBuffer_ = ResourceFactory::CreateStaticBuffer<uint32_t>(dxCommon_->GetDevice(), kWhite);
        if (whiteVertexColorBuffer_) {
            if (DescriptorAllocator* descriptors = dxCommon_->GetDescriptorAllocator()) {
                D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
                srvDesc.Format = DXGI_FORMAT_UNKNOWN;
                srvDesc.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
                srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                srvDesc.Buffer.FirstElement = 0;
                srvDesc.Buffer.NumElements = 1;
                srvDesc.Buffer.StructureByteStride = sizeof(uint32_t);
                srvDesc.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_NONE;
                whiteVertexColorSRV_ = UniqueDescriptor(*descriptors,
                    descriptors->CreateSRV(whiteVertexColorBuffer_.Get(), srvDesc, "WhiteVertexColorSRV"));
            }
        }
    }

    D3D12_GPU_DESCRIPTOR_HANDLE ModelManager::GetWhiteVertexColorSRV() const
    {
        return whiteVertexColorSRV_.IsValid() ? whiteVertexColorSRV_.Gpu() : D3D12_GPU_DESCRIPTOR_HANDLE{};
    }

    void ModelManager::SetRenderContext(const ModelRenderContext& ctx)
    {
        assert(ctx.IsValid() && "ModelRenderContext must be fully initialized before setting on ModelManager");
        renderContext_ = ctx;

        // InstanceBatchManager を生成（フレーム数は3、最大インスタンス数は10000と仮定）
        // per-frame リングの段数は FrameSync のスロット数上限に合わせる
        // （ここに 3 を直書きすると設定の frameCount と食い違う）
        constexpr uint32_t kFrameCount = kMaxFramesInFlight;
        constexpr uint32_t kMaxInstancesPerFrame = 10000;
        instanceBatchManager_ = std::make_unique<InstanceBatchManager>();
        instanceBatchManager_->Initialize(dxCommon_, kFrameCount, kMaxInstancesPerFrame);

        // コンテキストにバッチマネージャーを追加
        renderContext_.instanceBatchManager = instanceBatchManager_.get();

        // レンダラーにもバッチマネージャーを設定
        if (renderContext_.modelRenderer) {
            renderContext_.modelRenderer->SetInstanceBatchManager(instanceBatchManager_.get());
        }

        // GPUスキニング(CS)ディスパッチャーを生成
        skinningDispatcher_ = std::make_unique<SkinningComputeDispatcher>();
        skinningDispatcher_->Initialize(dxCommon_->GetDevice());
        renderContext_.skinningDispatcher = skinningDispatcher_.get();

        // 3D モデルのマテリアルは通常モデルのレンダラーのコンパイラとリフレクションで組む
        BaseModelRenderer* const renderer = renderContext_.modelRenderer;
        surfaceMaterialPipelineCache_ = std::make_unique<SurfaceMaterialPipelineCache>(
            *dxCommon_, *renderer->GetShaderCompiler(), *renderer->GetReflectionBuilder());
    }

    std::unique_ptr<Model> ModelManager::CreateStaticModel(const std::string& filePath)
    {
        assert(IsInitialized());

        // パスを解決
        std::string resolvedPath = ResolveFilePath(filePath);

        std::string directoryPath, filename;
        SplitPath(resolvedPath, directoryPath, filename);

        // リソースを取得または読み込み
        ModelResource* resource = LoadModelResourceInternal(directoryPath, filename);
        assert(resource && resource->IsLoaded());

        // アニメーションコントローラーなしでインスタンスを作成
        auto instance = std::make_unique<Model>();
        instance->Initialize(resource, renderContext_);

        return instance;
    }

    std::unique_ptr<Model> ModelManager::CreateSkinnedModel(const std::string& filePath, const Animation* initialPose)
    {
        assert(IsInitialized());

        // パスを解決
        std::string resolvedPath = ResolveFilePath(filePath);

        std::string directoryPath, filename;
        SplitPath(resolvedPath, directoryPath, filename);

        // リソースを取得または読み込み
        ModelResource* resource = LoadModelResourceInternal(directoryPath, filename);
        assert(resource && resource->IsLoaded());

        auto instance = std::make_unique<Model>();
        instance->Initialize(resource, renderContext_);

        // スケルトンがない場合は静的モデルとして返す
        if (!resource->GetSkeleton()) {
            Logger::GetInstance().Logf(LogLevel::WARNING, LogCategory::Graphics, "{}",
                "CreateSkinnedModel: model has no skeleton, created as static model: " + filePath);
            return instance;
        }
        if (!instance->EnableSkinning()) {
            return instance;
        }

        // 最初のコマの姿勢でボーン行列を作る（Update が回らない停止中もこの姿勢で描く）
        const Skeleton& skeleton = *resource->GetSkeleton();
        Pose pose;
        if (initialPose) {
            PoseEvaluator::Sample(skeleton, PoseEvaluator::Bind(skeleton, *initialPose), 0.0f, pose);
        } else {
            PoseEvaluator::WriteBindPose(skeleton, pose);
        }
        std::vector<Matrix4x4> matrices;
        PoseEvaluator::ComputeSkeletonSpace(skeleton, pose, matrices);
        instance->UpdateSkinCluster(matrices);

        return instance;
    }

    bool ModelManager::ReadFileAnimations(const std::string& resolvedPath,
        std::vector<std::pair<std::string, Animation>>& out)
    {
        if (ModelResource* const resource = GetModelResource(resolvedPath); resource && resource->IsLoaded()) {
            out = resource->GetFileAnimations();
            return true;
        }
        MeshAsset asset;
        if (!ModelDerivedData::Load(Logger::GetInstance().Utf8ToPath(resolvedPath), asset)) {
            Logger::GetInstance().Warnf(LogCategory::Resource, "アニメーションのファイルを読めません: {}", resolvedPath);
            return false;
        }
        out = std::move(asset.animations);
        return true;
    }

    std::shared_ptr<const Animation> ModelManager::AcquireClip(const std::string& file, const std::string& sourceName)
    {
        if (file.empty()) {
            return nullptr;
        }
        const std::string resolvedPath = ResolveFilePath(file);
        const std::string key = resolvedPath + '|' + sourceName;
        {
            std::lock_guard<std::mutex> lock(clipMutex_);
            if (const auto it = clipCache_.find(key); it != clipCache_.end()) {
                return it->second;
            }
        }

        std::vector<std::pair<std::string, Animation>> animations;
        if (!ReadFileAnimations(resolvedPath, animations)) {
            return nullptr;
        }
        const Animation* const selected = AnimationLoader::Select(animations, sourceName, resolvedPath);
        if (!selected) {
            return nullptr;
        }
        auto clip = std::make_shared<const Animation>(*selected);

        std::lock_guard<std::mutex> lock(clipMutex_);
        const auto [it, inserted] = clipCache_.emplace(key, std::move(clip));
        return it->second;
    }

    std::vector<std::string> ModelManager::GetClipNames(const std::string& file)
    {
        std::vector<std::string> names;
        if (file.empty()) {
            return names;
        }
        std::vector<std::pair<std::string, Animation>> animations;
        if (!ReadFileAnimations(ResolveFilePath(file), animations)) {
            return names;
        }
        names.reserve(animations.size());
        for (const auto& [name, animation] : animations) {
            names.push_back(name);
        }
        return names;
    }

    void ModelManager::ForEachResource(const std::function<void(ModelResource*)>& callback)
    {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        for (auto& [key, resource] : resourceCache_) {
            if (resource && resource->IsLoaded()) {
                callback(resource.get());
            }
        }
    }

    std::unique_ptr<Model> ModelManager::CreatePrimitiveModel(const std::string& key, const IPrimitiveMeshGenerator& generator)
    {
        assert(IsInitialized());

        // キャッシュ確認
        {
            std::lock_guard<std::mutex> lock(cacheMutex_);
            auto it = resourceCache_.find(key);
            if (it != resourceCache_.end()) {
                auto instance = std::make_unique<Model>();
                instance->Initialize(it->second.get(), renderContext_);
                return instance;
            }
        }

        // メッシュデータを生成してリソースを作成
        ModelData modelData = generator.Generate();

        auto resource = std::make_unique<ModelResource>();
        auto& textureManager = TextureManager::GetInstance();
        resource->Initialize(dxCommon_, &textureManager);
        resource->SetFallbackVertexColorSRV(GetWhiteVertexColorSRV());
        resource->LoadFromModelData(std::move(modelData), key, generator.UseLod());

        ModelResource* resourcePtr = nullptr;
        {
            std::lock_guard<std::mutex> lock(cacheMutex_);
            auto [it, inserted] = resourceCache_.emplace(key, std::move(resource));
            resourcePtr = it->second.get();
        }

        auto instance = std::make_unique<Model>();
        instance->Initialize(resourcePtr, renderContext_);
        return instance;
    }

    void ModelManager::ReleasePrimitiveModel(const std::string& key)
    {
        std::unique_ptr<ModelResource> resource;
        {
            std::lock_guard<std::mutex> lock(cacheMutex_);
            auto it = resourceCache_.find(key);
            if (it == resourceCache_.end()) {
                return;
            }
            resource = std::move(it->second);
            resourceCache_.erase(it);
        }
        if (dxCommon_) {
            dxCommon_->DeferredRelease().PushForCurrentFrame(std::shared_ptr<ModelResource>(std::move(resource)));
        }
    }

    ModelResource* ModelManager::LoadModelResourceInternal(const std::string& directoryPath, const std::string& filename)
    {
        assert(IsInitialized());

        const std::string normalizedPath = MakeNormalizedPath(directoryPath, filename);

        // Phase 1: キャッシュ確認 + ロード権の確保
        while (true) {
            std::unique_lock<std::mutex> lock(cacheMutex_);

            // キャッシュヒット
            auto it = resourceCache_.find(normalizedPath);
            if (it != resourceCache_.end()) {
                EngineStats::GetInstance().RecordCacheHit();
                return it->second.get();
            }

            // 別スレッドが同じリソースをロード中なら完了まで待機
            if (loadingPaths_.count(normalizedPath) > 0) {
                cacheCondVar_.wait(lock, [&]() {
                    return resourceCache_.count(normalizedPath) > 0 ||
                        loadingPaths_.count(normalizedPath) == 0;
                    });
                continue; // 再チェック
            }

            // ロード権を確保して抜ける（キャッシュミス確定）
            EngineStats::GetInstance().RecordCacheMiss();
            loadingPaths_.insert(normalizedPath);
            break;
        }

        // Phase 2: ミューテックスを持たずにロード（重い処理）
        std::unique_ptr<ModelResource> resource;
        try {
            resource = std::make_unique<ModelResource>();
            auto& textureManager = TextureManager::GetInstance();
            resource->Initialize(dxCommon_, &textureManager);
            resource->SetFallbackVertexColorSRV(GetWhiteVertexColorSRV());
            resource->LoadFromFile(directoryPath, filename);
        }
        catch (...) {
            {
                std::lock_guard<std::mutex> lock(cacheMutex_);
                loadingPaths_.erase(normalizedPath);
            }
            cacheCondVar_.notify_all();
            throw;
        }

        // Phase 3: キャッシュ登録 + ロード権の解放
        ModelResource* resourcePtr = nullptr;
        {
            std::lock_guard<std::mutex> lock(cacheMutex_);
            loadingPaths_.erase(normalizedPath);
            auto [it, inserted] = resourceCache_.emplace(normalizedPath, std::move(resource));
            resourcePtr = it->second.get();
        }
        cacheCondVar_.notify_all();

        return resourcePtr;
    }

    void ModelManager::PreloadModels(const std::vector<std::string>& filePaths)
    {
        BeginPreload(filePaths);
        WaitForPreload();
    }

    std::pair<size_t, size_t> ModelManager::GetPreloadProgress()
    {
        std::lock_guard<std::mutex> lock(preloadMutex_);
        size_t completed = 0;
        for (auto& future : preloadFutures_) {
            if (!future.valid() ||
                future.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
                ++completed;
            }
        }
        return { completed, preloadFutures_.size() };
    }

    void ModelManager::BeginPreload(const std::vector<std::string>& filePaths)
    {
        if (filePaths.empty()) return;

        EnsureThreadPool();

        Logger& log = Logger::GetInstance();
        std::lock_guard<std::mutex> lock(preloadMutex_);
        preloadFutures_.reserve(preloadFutures_.size() + filePaths.size());

        for (const auto& path : filePaths) {
            preloadFutures_.push_back(threadPool_->Submit(
                // path は UTF-8。std::filesystem::path(std::string) は ANSI コードページ
                // 解釈なので、日本語を含むパスを渡すと変換に失敗して例外が飛ぶ
                "Model: " + log.PathToUtf8(log.Utf8ToPath(path).filename()),
                [this, path]() {
                // 例外はここで止める。future に載せて後で get() の場所まで運ぶと、
                // 起動シーケンスと無関係な地点で飛んで原因が分からなくなる。
                // 先読みはあくまで最適化なので、失敗しても本番のロードに任せればよい。
                try {
                    std::string resolved = ResolveFilePath(path);
                    std::string dir, file;
                    SplitPath(resolved, dir, file);
                    LoadModelResourceInternal(dir, file);
                }
                catch (const std::exception& e) {
                    Logger::GetInstance().Logf(LogLevel::Warn, LogCategory::Resource,
                        "モデル先読みに失敗（本番ロードで再試行されます）: {} ({})", path, e.what());
                }
                catch (...) {
                    Logger::GetInstance().Logf(LogLevel::Warn, LogCategory::Resource,
                        "モデル先読みに失敗（本番ロードで再試行されます）: {}", path);
                }
                }));
        }
    }

    void ModelManager::WaitForPreload()
    {
        // ワーカーが完了報告のために preloadMutex_ を取ることは無いが、
        // 待っている間に BeginPreload が追加できるよう、ロックは取り出しの間だけにする
        std::vector<std::future<void>> futures;
        {
            std::lock_guard<std::mutex> lock(preloadMutex_);
            futures.swap(preloadFutures_);
        }

        for (auto& f : futures) {
            if (f.valid()) {
                // Wait は待つ代わりにキューのタスクを引き受ける。
                // モデルロードは内部でテクスチャロードを待つので、この待ちが
                // ワーカー上で起きるとプールが自分自身を待って詰まりうる
                if (threadPool_) {
                    threadPool_->Wait(f);
                }
                f.get();
            }
        }
    }

    std::future<void> ModelManager::SubmitWork(const char* label, std::function<void()> work)
    {
        EnsureThreadPool();
        return threadPool_->Submit(label, std::move(work));
    }

    void ModelManager::EnsureThreadPool()
    {
        if (!threadPool_) {
            ThreadPoolDesc poolDesc;
            poolDesc.name = "ModelLoad";
            poolDesc.threadCount = ThreadBudget::Share(ThreadBudget::kModelLoadShare);
            poolDesc.priority = WorkerPriority::Normal;
            threadPool_ = std::make_unique<ThreadPool>(poolDesc);
        }
    }

    std::string ModelManager::MakeNormalizedPath(const std::string& directoryPath, const std::string& filename) const
    {
        // ディレクトリパスとファイル名を結合
        std::string fullPath = directoryPath;
        if (!fullPath.empty() && fullPath.back() != '/' && fullPath.back() != '\\') {
            fullPath += "/";
        }
        fullPath += filename;

        // UTF-8 の文字列と path の往復は必ず Logger の Utf8ToPath / PathToUtf8 を通す。
        // path(std::string) と path::string() は ANSI 変換なので、非 ASCII のファイル名が壊れる。
        // PathToUtf8 は区切りも '/' に正規化する。
        Logger& log = Logger::GetInstance();
        return log.PathToUtf8(log.Utf8ToPath(fullPath).lexically_normal());
    }

    void ModelManager::SplitPath(const std::string& filePath, std::string& outDirectory, std::string& outFilename) const
    {
        // 入出力とも UTF-8。往復は MakeNormalizedPath と同じ理由で Logger を通す。
        Logger& log = Logger::GetInstance();
        const std::filesystem::path path = log.Utf8ToPath(filePath);
        outDirectory = log.PathToUtf8(path.parent_path());
        outFilename = log.PathToUtf8(path.filename());
    }

    ModelResource* ModelManager::GetModelResource(const std::string& filePath)
    {
        std::string resolvedPath = ResolveFilePath(filePath);

        std::string directoryPath, filename;
        SplitPath(resolvedPath, directoryPath, filename);

        std::string normalizedPath = MakeNormalizedPath(directoryPath, filename);

        std::lock_guard<std::mutex> lock(cacheMutex_);
        auto it = resourceCache_.find(normalizedPath);
        if (it != resourceCache_.end()) {
            return it->second.get();
        }

        return nullptr;
    }

    std::string ModelManager::ResolveFilePath(const std::string& filePath) const
    {
        // 入力パスのバックスラッシュをスラッシュに統一
        std::string normalized = filePath;
        std::replace(normalized.begin(), normalized.end(), '\\', '/');

        // この関数が扱う std::string は一貫して UTF-8。path との往復は Logger の
        // Utf8ToPath / PathToUtf8 を通し、ANSI コードページを混入させない。
        Logger& log = Logger::GetInstance();
        auto& assetDB = AssetDatabase::GetInstance();

        // 綴り（Application/… か Engine/…）か絶対パスで引けたら、その場所のモデルを使う
        if (const AssetInfo* info = assetDB.FindAssetByPath(normalized); info && info->type == AssetType::Model) {
            return log.PathToUtf8(info->fullPath);
        }

        // 引けなければ名前で引く（移動・リネーム耐性）。フォルダ付きで頼まれていたら警告する
        std::filesystem::path inputPath = log.Utf8ToPath(normalized);
        std::string searchName = log.PathToUtf8(inputPath.filename());
        if (searchName.empty()) {
            searchName = normalized;
        }

        std::filesystem::path assetPath = assetDB.FindAssetPath(searchName, AssetType::Model);
        if (assetPath.empty() && inputPath.has_stem()) {
            assetPath = assetDB.FindAssetPath(log.PathToUtf8(inputPath.stem()), AssetType::Model);
        }
        if (!assetPath.empty()) {
            if (inputPath.has_parent_path()) {
                log.Logf(LogLevel::WARNING, LogCategory::Resource, "モデル {} が見つからないので、同じ名前の {} を使います",
                    normalized, log.PathToUtf8(assetPath));
            }
            return log.PathToUtf8(assetPath);
        }

        // 絶対パス（C:/ など）の場合はそのまま返す
        if (normalized.length() >= 2 && normalized[1] == ':') {
            return normalized;
        }

        // Application/Assets・Engine/Assets で始まらないものには basePath_ を足す
        if (!normalized.starts_with("Application/Assets/") &&
            !normalized.starts_with("Engine/Assets/")) {
            normalized = basePath_ + normalized;
        }

        // 相対のまま返すと実行時のカレント基準になり、起動方法で読み先が変わる
        return log.PathToUtf8(ProjectPaths::Resolve(normalized));
    }

    void ModelManager::UpdateResourceCacheStats()
    {
        auto& cacheStats = EngineStats::GetInstance().GetResourceCacheStats();
        std::lock_guard<std::mutex> lock(cacheMutex_);
        cacheStats.loadedModelCount = static_cast<uint32_t>(resourceCache_.size());
        cacheStats.loadingResourceCount = static_cast<uint32_t>(loadingPaths_.size());
    }
}
