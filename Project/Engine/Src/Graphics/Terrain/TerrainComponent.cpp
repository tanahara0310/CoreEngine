#include "pch.h"
#include "TerrainComponent.h"

#include "Camera/View/ViewInfo.h"
#include "Collision/ColliderComponent.h"
#include "Collision/Mesh/CollisionMeshLibrary.h"
#include "EngineSystem/PlaybackState.h"
#include "GameObject/Component/Core/ComponentFactory.h"
#include "GameObject/Component/Core/ComponentService.h"
#include "GameObject/Component/Render/MaterialComponent.h"
#include "GameObject/Component/Render/MeshRendererComponent.h"
#include "GameObject/Component/Transform/TransformComponent.h"
#include "GameObject/GameObject.h"
#include "GameObject/GameObjectManager.h"
#include "Graphics/Model/Model.h"
#include "Graphics/Model/ModelManager.h"
#include "Graphics/Primitive/NestedGridMesh.h"
#include "Graphics/Render/Pass/RenderPass.h"
#include "Graphics/RHI/Barrier/BarrierBatch.h"
#include "Graphics/RHI/Command/DeferredReleaseQueue.h"
#include "Graphics/RHI/Command/UploadContext.h"
#include "Graphics/RHI/Descriptor/DescriptorAllocator.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RHI/Resource/ResourceFactory.h"
#include "Graphics/RHI/Resource/UploadRing.h"
#include "Graphics/Shader/ShaderProgram.h"
#include "Graphics/Terrain/TerrainChunkMeshGenerator.h"
#include "Graphics/Terrain/TerrainCVars.h"
#include "Graphics/Terrain/TerrainRenderPipeline.h"
#include "Reflection/PropertySerializer.h"
#include "Utility/FrameRate/Time.h"
#include "Utility/JsonManager/JsonManager.h"
#include "Utility/Logger/Logger.h"
#include "Utility/Path/ProjectPaths.h"

#ifdef CORE_EDITOR
#include "Editor/Terrain/TerrainHeightGenerator.h"
#include <imgui.h>
#endif

#include <algorithm>
#include <atomic>
#include <cstring>
#include <execution>
#include <filesystem>
#include <format>
#include <numeric>

REFLECT_REGISTER(CoreEngine::TerrainComponent)
COMPONENT_REGISTER(CoreEngine::TerrainComponent)

namespace CoreEngine
{
    namespace
    {
        /// @brief 段 0 の 1 マスの幅 [m]
        constexpr float kBaseCellSize = 0.5f;

        /// @brief 区画のモデルの材質の色（リニア）
        constexpr Vector4 kChunkColor{ 0.11f, 0.13f, 0.05f, 1.0f };

        /// @brief 資産に入れない保存キー
        constexpr const char* kAssetKey = "asset";
        constexpr const char* kVersionKey = "version";

        /// @brief Terrain.VS / Terrain.PS の gTerrain と同じ並び
        struct TerrainConstants
        {
            Matrix4x4 viewProjection;
            Matrix4x4 prevViewProjection;
            Vector4 levelOrigins[4];
            Vector2 terrainOriginXZ;
            Vector2 terrainSizeXZ;
            float baseCellSize;
            float gridCells;
            uint32_t levelCount;
            float blendCells;
            float heightBase;
            float heightScale;
            float sampleSpacing;
            float sampleCount;
            uint32_t debugMode;
            Vector3 cameraPosition;
        };
        static_assert(sizeof(TerrainConstants) == 256, "TerrainConstants は gTerrain と同じ 256 バイト");
        static_assert(offsetof(TerrainConstants, levelOrigins) == 128);
        static_assert(offsetof(TerrainConstants, terrainOriginXZ) == 192);
        static_assert(offsetof(TerrainConstants, baseCellSize) == 208);
        static_assert(offsetof(TerrainConstants, heightBase) == 224);
        static_assert(offsetof(TerrainConstants, debugMode) == 240);
        static_assert(offsetof(TerrainConstants, cameraPosition) == 244);

        uint32_t NextSerial()
        {
            static std::atomic<uint32_t> serial{ 0 };
            return ++serial;
        }

        /// @brief `.terrain` の綴りを `.terraindata` の綴りにする
        std::string ToDataPath(const std::string& assetPath)
        {
            std::filesystem::path path(assetPath);
            path.replace_extension(".terraindata");
            return path.generic_string();
        }
    }

    TerrainComponent::TerrainComponent()
        : serial_(NextSerial())
    {
    }

    TerrainComponent::~TerrainComponent()
    {
        GBufferDrawers::Remove(this);
        ReleaseHeightMap();
    }

    void TerrainComponent::Awake()
    {
        graphics_ = FindService<GraphicsCore>(*this);
        modelManager_ = FindService<ModelManager>(*this);
        ShaderProgramCache* const shaders = FindService<ShaderProgramCache>(*this);
        if (graphics_ && shaders) {
            pipeline_ = TerrainRenderPipeline::Acquire(*graphics_, *shaders);
        }

        LoadSettingsFromAsset();
        LoadOrGenerateHeights();
        UploadHeightMap();
        RebuildChunks();
        awake_ = true;
    }

    void TerrainComponent::OnEnable()
    {
        if (!registered_) {
            GBufferDrawers::Add(this);
            registered_ = true;
        }
        SetChunksActive(true);
    }

    void TerrainComponent::OnDisable()
    {
        if (registered_) {
            GBufferDrawers::Remove(this);
            registered_ = false;
        }
        SetChunksActive(false);
    }

    void TerrainComponent::Update()
    {
        CommitEdits();
    }

    void TerrainComponent::OnDestroy()
    {
        if (registered_) {
            GBufferDrawers::Remove(this);
            registered_ = false;
        }
        DestroyChunks();
        ReleaseHeightMap();
        pipeline_.reset();
        awake_ = false;
    }

    void TerrainComponent::OnPropertyChanged(const Reflection::PropertyDescriptor& property)
    {
        if (!awake_) {
            return;
        }
        if (property.type == Reflection::PropertyType::AssetRef) {
            LoadSettingsFromAsset();
            LoadOrGenerateHeights();
            UploadHeightMap();
            RebuildChunks();
            pendingEdits_ = false;
            return;
        }
#ifdef CORE_EDITOR
        // 高さはすぐ作り直して描き、区画のモデルと資産は手を離してから移す
        RegenerateHeights();
        pendingEdits_ = true;
        if (!ImGui::GetCurrentContext() || !ImGui::IsAnyItemActive()) {
            CommitEdits();
        }
#endif
    }

    int TerrainComponent::GetResolutionIndex() const
    {
        const int cells = settings_.Clamped().resolution - 1;
        int index = 0;
        while ((64 << index) < cells) {
            ++index;
        }
        return index;
    }

    void TerrainComponent::SetResolutionIndex(int index)
    {
        settings_.resolution = (64 << std::clamp(index, 0, static_cast<int>(std::size(kResolutionNames)) - 1)) + 1;
    }

    float TerrainComponent::GetSizeMeters() const
    {
        const TerrainSettings clamped = settings_.Clamped();
        return static_cast<float>(clamped.resolution - 1) * clamped.spacing;
    }

    void TerrainComponent::SetAsset(std::string_view pathOrName)
    {
        asset_.SetPath(pathOrName);
        if (!awake_) {
            return;
        }
        LoadSettingsFromAsset();
        LoadOrGenerateHeights();
        UploadHeightMap();
        RebuildChunks();
        pendingEdits_ = false;
    }

    bool TerrainComponent::CreateAsset(const std::string& assetPath)
    {
        if (!field_ || !WriteAsset(assetPath)) {
            return false;
        }
        asset_.SetPath(assetPath);
        return true;
    }

    void TerrainComponent::CommitEdits()
    {
        if (!pendingEdits_) {
            return;
        }
        pendingEdits_ = false;
        RebuildChunks();
#ifdef CORE_EDITOR
        if (asset_.IsSet() && PlaybackStateManager::GetInstance().IsEditing()) {
            WriteAsset(asset_.GetPath());
        }
#endif
    }

    void TerrainComponent::Rebuild()
    {
#ifdef CORE_EDITOR
        RegenerateHeights();
        pendingEdits_ = true;
        CommitEdits();
#endif
    }

    float TerrainComponent::GetHeight(float worldX, float worldZ) const
    {
        const GameObject* const owner = GetOwner();
        const Vector3 position = owner ? owner->GetWorldPosition() : Vector3{};
        if (!field_ || !field_->IsValid()) {
            return position.y;
        }
        const float half = field_->GetSizeMeters() * 0.5f;
        return position.y + field_->SampleHeight(worldX - (position.x - half), worldZ - (position.z - half));
    }

    std::string TerrainComponent::GetDataPath() const
    {
        return asset_.IsSet() ? ToDataPath(asset_.GetPath()) : std::string{};
    }

    void TerrainComponent::LoadSettingsFromAsset()
    {
        const Reflection::TypeDescriptor* const descriptor = GetTypeDescriptor();
        if (!asset_.IsSet() || !descriptor) {
            return;
        }
        json document = JsonManager::GetInstance().LoadJson(asset_.GetPath());
        if (!document.is_object()) {
            Logger::GetInstance().Warnf(LogCategory::System, "Terrain: 地形の資産を読めません: {}", asset_.GetPath());
            return;
        }
        document.erase(kAssetKey);
        document.erase(kVersionKey);
        Reflection::PropertySerializer::Load(*descriptor, this, document);
    }

    bool TerrainComponent::LoadOrGenerateHeights()
    {
#ifdef CORE_EDITOR
        const uint64_t hash = settings_.ComputeHash();
#endif
        if (asset_.IsSet()) {
            auto loaded = std::make_shared<TerrainHeightfield>();
            uint64_t savedHash = 0;
            if (TerrainDataFile::Read(ProjectPaths::Resolve(GetDataPath()), *loaded, savedHash)) {
#ifdef CORE_EDITOR
                if (savedHash == hash) {
                    field_ = std::move(loaded);
                    return true;
                }
#else
                field_ = std::move(loaded);
                return true;
#endif
            }
#ifndef CORE_EDITOR
            Logger::GetInstance().Logf(LogLevel::Error, LogCategory::System,
                "Terrain: 焼いた高さを読めません: {}", GetDataPath());
#endif
        }
#ifdef CORE_EDITOR
        field_ = std::make_shared<const TerrainHeightfield>(TerrainHeightGenerator::Generate(settings_));
        if (asset_.IsSet() && PlaybackStateManager::GetInstance().IsEditing()) {
            TerrainDataFile::Write(ProjectPaths::Resolve(GetDataPath()), *field_, hash);
        }
        return true;
#else
        field_.reset();
        return false;
#endif
    }

    void TerrainComponent::RegenerateHeights()
    {
#ifdef CORE_EDITOR
        field_ = std::make_shared<const TerrainHeightfield>(TerrainHeightGenerator::Generate(settings_));
        UploadHeightMap();
#endif
    }

    bool TerrainComponent::WriteAsset(const std::string& assetPath) const
    {
        const Reflection::TypeDescriptor* const descriptor = GetTypeDescriptor();
        if (!descriptor || !field_) {
            return false;
        }
        json document = json::object();
        Reflection::PropertySerializer::Save(*descriptor, this, document);
        document.erase(kAssetKey);
        document[kVersionKey] = descriptor->version;
        if (!JsonManager::GetInstance().SaveJson(assetPath, document)) {
            return false;
        }
        return TerrainDataFile::Write(ProjectPaths::Resolve(ToDataPath(assetPath)), *field_, settings_.ComputeHash());
    }

    void TerrainComponent::UploadHeightMap()
    {
        if (!graphics_ || !field_ || !field_->IsValid()) {
            return;
        }
        ID3D12Device* const device = graphics_->GetDevice();
        UploadContext* const uploadContext = graphics_->GetUploadContext();
        DescriptorAllocator* const descriptors = graphics_->GetDescriptorAllocator();
        if (!device || !uploadContext || !descriptors) {
            return;
        }

        const uint32_t resolution = field_->resolution;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = resolution;
        desc.Height = resolution;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.Format = DXGI_FORMAT_R16_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        desc.Flags = D3D12_RESOURCE_FLAG_NONE;

        if (!heightMap_.IsValid() || heightMapResolution_ != resolution) {
            ReleaseHeightMap();
            Microsoft::WRL::ComPtr<ID3D12Resource> texture =
                ResourceFactory::CreateTextureResource(device, desc, D3D12_RESOURCE_STATE_COPY_DEST);
            if (!texture) {
                Logger::GetInstance().Logf(LogLevel::Error, LogCategory::Graphics,
                    "Terrain: 高さの図のテクスチャを作れません（{}x{}）", resolution, resolution);
                return;
            }
            heightMap_.Reset(texture, D3D12_RESOURCE_STATE_COPY_DEST);

            D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
            srvDesc.Format = DXGI_FORMAT_R16_UNORM;
            srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            srvDesc.Texture2D.MipLevels = 1;
            heightMapSrv_ = UniqueDescriptor(*descriptors, descriptors->CreateSRV(heightMap_.Get(), srvDesc, "TerrainHeightMap"));
            heightMapResolution_ = resolution;
        }

        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
        UINT rowCount = 0;
        UINT64 rowBytes = 0;
        UINT64 totalBytes = 0;
        device->GetCopyableFootprints(&desc, 0, 1, 0, &footprint, &rowCount, &rowBytes, &totalBytes);

        Microsoft::WRL::ComPtr<ID3D12Resource> staging =
            ResourceFactory::CreateBufferResource(device, static_cast<size_t>(totalBytes));
        uint8_t* mapped = nullptr;
        if (!staging || FAILED(staging->Map(0, nullptr, reinterpret_cast<void**>(&mapped)))) {
            return;
        }
        const size_t sourceRowBytes = static_cast<size_t>(resolution) * sizeof(uint16_t);
        for (uint32_t row = 0; row < resolution; ++row) {
            std::memcpy(mapped + footprint.Offset + static_cast<size_t>(row) * footprint.Footprint.RowPitch,
                field_->heights.data() + static_cast<size_t>(row) * resolution, sourceRowBytes);
        }
        staging->Unmap(0, nullptr);

        UploadContext::ScopedRecording recording = uploadContext->BeginRecording();
        if (!recording.IsValid()) {
            return;
        }
        Barrier::Transition(recording.List(), heightMap_, D3D12_RESOURCE_STATE_COPY_DEST);
        D3D12_TEXTURE_COPY_LOCATION destination{};
        destination.pResource = heightMap_.Get();
        destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        destination.SubresourceIndex = 0;
        D3D12_TEXTURE_COPY_LOCATION source{};
        source.pResource = staging.Get();
        source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        source.PlacedFootprint = footprint;
        recording.List()->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
        Barrier::Transition(recording.List(), heightMap_,
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        recording.KeepAlive(std::move(staging));
    }

    void TerrainComponent::ReleaseHeightMap()
    {
        heightMapSrv_.Reset();
        if (heightMap_.IsValid()) {
            if (graphics_) {
                graphics_->DeferredRelease().PushForCurrentFrame(Microsoft::WRL::ComPtr<ID3D12Resource>(heightMap_.Get()));
            }
            heightMap_.Release();
        }
        heightMapResolution_ = 0;
    }

    void TerrainComponent::RebuildChunks()
    {
        DestroyChunks();
        GameObject* const owner = GetOwner();
        GameObjectManager* const manager = owner ? owner->GetObjectManager() : nullptr;
        if (!manager || !field_ || !field_->IsValid()) {
            return;
        }

        // 区画の形を並列に作る
        const uint32_t perSide = (field_->resolution - 1 + kChunkCells - 1) / kChunkCells;
        const float maxError = TerrainCVars::ProxyError.Get();
        std::vector<std::shared_ptr<const ModelData>> meshes(static_cast<size_t>(perSide) * perSide);
        std::vector<uint32_t> order(meshes.size());
        std::iota(order.begin(), order.end(), 0u);
        const TerrainHeightfield& field = *field_;
        std::for_each(std::execution::par, order.begin(), order.end(), [&](uint32_t i) {
            meshes[i] = std::make_shared<const ModelData>(
                TerrainChunkMeshGenerator::Build(field, i % perSide, i / perSide, kChunkCells, maxError));
        });

        ++chunkGeneration_;
        chunkTriangleCount_ = 0;
        TransformComponent* const parent = owner->GetComponent<TransformComponent>();
        const float half = field_->GetSizeMeters() * 0.5f;
        const bool active = IsActiveAndEnabled();
        for (uint32_t i = 0; i < meshes.size(); ++i) {
            const uint32_t x = i % perSide;
            const uint32_t z = i / perSide;
            chunkTriangleCount_ += static_cast<uint32_t>(meshes[i]->indices.size() / 3);

            auto object = std::make_unique<GameObject>();
            object->SetName(std::format("TerrainChunk_{}_{}", x, z));
            GameObject* const chunk = manager->AddObject(std::move(object));
            if (!chunk) {
                continue;
            }
            chunk->SetSerializeEnabled(false);

            std::string cacheKey = std::format("Primitive::TerrainChunk_{}_{}_{}_{}", serial_, chunkGeneration_, x, z);
            auto* renderer = chunk->AddComponent<MeshRendererComponent>(
                std::make_unique<TerrainChunkMeshGenerator>(meshes[i], cacheKey));
            renderer->SetDrawOnScreen(false);
            auto* material = chunk->AddComponent<MaterialComponent>();
            chunk->DispatchComponentStart();
            if (auto* transform = chunk->GetComponent<TransformComponent>()) {
                transform->SetParent(parent);
                transform->SetTranslate({ -half, 0.0f, -half });
            }
            material->SetColor(kChunkColor);
            material->SetPBR(0.0f, 0.92f, 1.0f);
            chunk->GetOrAddComponent<ColliderComponent>()->AddMesh(0);
            if (!active) {
                chunk->SetActive(false);
            }

            const Model* const model = renderer->GetModel();
            chunks_.push_back(Chunk{ chunk->GetObjectId(), std::move(cacheKey),
                model ? static_cast<const void*>(model->GetModelResource()) : nullptr });
        }
    }

    void TerrainComponent::DestroyChunks()
    {
        if (chunks_.empty()) {
            return;
        }
        const GameObject* const owner = GetOwner();
        GameObjectManager* const manager = owner ? owner->GetObjectManager() : nullptr;
        for (const Chunk& chunk : chunks_) {
            if (GameObject* const object = manager ? manager->FindObject(chunk.object) : nullptr) {
                object->Destroy();
            }
        }
        for (const Chunk& chunk : chunks_) {
            if (chunk.modelResource) {
                CollisionMeshLibrary::Forget(chunk.modelResource);
            }
            if (modelManager_) {
                modelManager_->ReleasePrimitiveModel(chunk.cacheKey);
            }
        }
        chunks_.clear();
        chunkTriangleCount_ = 0;
    }

    void TerrainComponent::SetChunksActive(bool active)
    {
        const GameObject* const owner = GetOwner();
        GameObjectManager* const manager = owner ? owner->GetObjectManager() : nullptr;
        if (!manager) {
            return;
        }
        for (const Chunk& chunk : chunks_) {
            if (GameObject* const object = manager->FindObject(chunk.object)) {
                object->SetActive(active);
            }
        }
    }

    void TerrainComponent::DrawGBuffer(const RenderContext& context)
    {
        if (!pipeline_ || !heightMapSrv_.IsValid() || !field_ || !field_->IsValid() || !context.frameViews
            || !IsActiveAndEnabled()) {
            return;
        }
        const ViewInfo& view = context.frameViews->Get(context.viewSettings.viewType);
        if (!view.isValid) {
            return;
        }

        // 前のフレームのビュー射影は、ちょうど 1 フレーム前に Game ビューを描いたときだけ使う
        const bool isGameView = context.viewSettings.viewType == RenderViewType::GameView;
        const uint64_t frame = Time::FrameCount();
        TerrainConstants constants{};
        constants.viewProjection = view.viewProjection;
        constants.prevViewProjection = (isGameView && prevViewFrame_ + 1 == frame) ? prevViewProjection_ : view.viewProjection;
        if (isGameView) {
            prevViewProjection_ = view.viewProjection;
            prevViewFrame_ = frame;
        }

        // 段ごとの範囲は、段の 2 マスの格子に揃えてカメラを囲む
        float origins[TerrainRenderPipeline::kLevelCount][2]{};
        for (uint32_t level = 0; level < TerrainRenderPipeline::kLevelCount; ++level) {
            const float cell = kBaseCellSize * static_cast<float>(1u << level);
            const float size = cell * static_cast<float>(TerrainRenderPipeline::kGridCells);
            origins[level][0] = NestedGridMesh::SnapRingOrigin(view.position.x, size, cell);
            origins[level][1] = NestedGridMesh::SnapRingOrigin(view.position.z, size, cell);
        }
        for (uint32_t pair = 0; pair < 4; ++pair) {
            const uint32_t even = pair * 2;
            const uint32_t odd = (std::min)(even + 1, TerrainRenderPipeline::kLevelCount - 1);
            constants.levelOrigins[pair] = Vector4{ origins[even][0], origins[even][1], origins[odd][0], origins[odd][1] };
        }

        const GameObject* const owner = GetOwner();
        if (!owner) {
            return;
        }
        const Vector3 position = owner->GetWorldPosition();
        const float size = field_->GetSizeMeters();
        constants.terrainOriginXZ = Vector2{ position.x - size * 0.5f, position.z - size * 0.5f };
        constants.terrainSizeXZ = Vector2{ size, size };
        constants.baseCellSize = kBaseCellSize;
        constants.gridCells = static_cast<float>(TerrainRenderPipeline::kGridCells);
        constants.levelCount = TerrainRenderPipeline::kLevelCount;
        constants.blendCells = TerrainRenderPipeline::kBlendCells;
        constants.heightBase = position.y + field_->minHeight;
        constants.heightScale = field_->heightRange;
        constants.sampleSpacing = field_->spacing;
        constants.sampleCount = static_cast<float>(field_->resolution);
        constants.debugMode = TerrainCVars::DebugLevels.Get() ? 1u : 0u;
        constants.cameraPosition = view.position;

        const D3D12_GPU_VIRTUAL_ADDRESS constantsAddress = graphics_->GetUploadRing().AllocateConstants(constants);
        if (constantsAddress == 0) {
            return;
        }
        ID3D12GraphicsCommandList* const cmdList = context.cmdList;
        pipeline_->Bind(cmdList);
        cmdList->SetGraphicsRootConstantBufferView(pipeline_->GetConstantsSlot().index, constantsAddress);
        cmdList->SetGraphicsRootDescriptorTable(pipeline_->GetHeightMapSlot().index, heightMapSrv_.Gpu());
        cmdList->DrawIndexedInstanced(pipeline_->GetIndexCount(), 1, 0, 0, 0);
    }
}
