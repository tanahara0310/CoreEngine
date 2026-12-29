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
#include "Graphics/Render/Model/VertexAnimation.h"
#include "Graphics/Render/Pass/RenderPass.h"
#include "Graphics/RHI/Barrier/BarrierBatch.h"
#include "Graphics/RHI/Command/DeferredReleaseQueue.h"
#include "Graphics/RHI/Command/UploadContext.h"
#include "Graphics/RHI/Debug/GpuStageScope.h"
#include "Graphics/RHI/Descriptor/DescriptorAllocator.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RHI/Resource/ResourceFactory.h"
#include "Graphics/RHI/Resource/UploadRing.h"
#include "Graphics/Shader/ShaderProgram.h"
#include "Graphics/Terrain/TerrainChunkMeshGenerator.h"
#include "Graphics/Terrain/TerrainCVars.h"
#include "Graphics/Terrain/TerrainGrassPipeline.h"
#include "Graphics/Terrain/TerrainRenderPipeline.h"
#include "Graphics/Upscaling/Upscaling.h"
#include "Math/Frustum.h"
#include "Math/MathCore.h"
#include "Reflection/PropertySerializer.h"
#include "Utility/FrameRate/Time.h"
#include "Utility/JsonManager/JsonManager.h"
#include "Utility/Logger/Logger.h"
#include "Utility/Path/ProjectPaths.h"

#ifdef CORE_EDITOR
#include "Editor/Terrain/TerrainHeightGenerator.h"
#include "Editor/Terrain/TerrainSurfaceBaker.h"
#include "Math/ColorSpace.h"
#include <imgui.h>
#endif

#include <algorithm>
#include <atomic>
#include <cmath>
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

        /// @brief 区画のモデルの材質の色（リニア。地表の色の図が無いとき）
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

        /// @brief Terrain.PS の gTerrainSurface と同じ並び
        struct TerrainSurfaceConstants
        {
            uint32_t materialCount;
            uint32_t flags;
            float nearDistance;
            float fadeWidth;
            float gradientScale;
            float padding[3];
        };
        static_assert(sizeof(TerrainSurfaceConstants) == 32, "TerrainSurfaceConstants は gTerrainSurface と同じ 32 バイト");

        /// @brief TerrainSurfaceConstants::flags の印（TerrainSurface.hlsli の kTerrainSurface* と同じ）
        constexpr uint32_t kSurfacePhoto = 1u << 0;
        constexpr uint32_t kSurfaceHexTiling = 1u << 1;
        constexpr uint32_t kSurfaceMacro = 1u << 2;
        constexpr uint32_t kSurfaceCliff = 1u << 3;
        constexpr uint32_t kSurfaceHeightBlend = 1u << 4;

        /// @brief 材質の無い地形に置く地表の図の一辺（描くときに束ねるだけで読まない）
        constexpr uint32_t kEmptySurfaceResolution = 2;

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

#ifdef CORE_EDITOR
        /// @brief 高さ [m] を 16bit の値にする
        uint16_t ToUnit(const TerrainHeightfield& field, float height)
        {
            const float unit = std::clamp((height - field.minHeight) * (65535.0f / field.heightRange), 0.0f, 65535.0f);
            return static_cast<uint16_t>(std::lround(unit));
        }

        /// @brief 正方形の値の並びを、一辺の数を変えて補間し直す
        std::vector<float> ResampleSquare(const std::vector<float>& source, uint32_t sourceResolution, uint32_t resolution)
        {
            std::vector<float> result(static_cast<size_t>(resolution) * resolution, 0.0f);
            if (sourceResolution < 2 || resolution < 2) {
                return result;
            }
            const float scale = static_cast<float>(sourceResolution - 1) / static_cast<float>(resolution - 1);
            for (uint32_t z = 0; z < resolution; ++z) {
                const float sz = static_cast<float>(z) * scale;
                const uint32_t z0 = (std::min)(static_cast<uint32_t>(sz), sourceResolution - 2);
                const float fz = sz - static_cast<float>(z0);
                for (uint32_t x = 0; x < resolution; ++x) {
                    const float sx = static_cast<float>(x) * scale;
                    const uint32_t x0 = (std::min)(static_cast<uint32_t>(sx), sourceResolution - 2);
                    const float fx = sx - static_cast<float>(x0);
                    const float* const r0 = source.data() + static_cast<size_t>(z0) * sourceResolution;
                    const float* const r1 = r0 + sourceResolution;
                    const float top = r0[x0] + (r0[x0 + 1] - r0[x0]) * fx;
                    const float bottom = r1[x0] + (r1[x0 + 1] - r1[x0]) * fx;
                    result[static_cast<size_t>(z) * resolution + x] = top + (bottom - top) * fz;
                }
            }
            return result;
        }
#endif
    }

    void TerrainComponent::SampleRect::Merge(const SampleRect& rect)
    {
        if (!rect.valid) {
            return;
        }
        if (!valid) {
            *this = rect;
            return;
        }
        x0 = (std::min)(x0, rect.x0);
        z0 = (std::min)(z0, rect.z0);
        x1 = (std::max)(x1, rect.x1);
        z1 = (std::max)(z1, rect.z1);
    }

    TerrainComponent::TerrainComponent()
        : serial_(NextSerial())
    {
#ifdef CORE_EDITOR
        generatorCache_ = std::make_unique<TerrainHeightGenerator::Cache>();
#endif
    }

    TerrainComponent::~TerrainComponent()
    {
        GBufferDrawers::Remove(this);
        ReleaseHeightMap();
        surfaceGpu_.Release();
    }

    void TerrainComponent::Awake()
    {
        graphics_ = FindService<GraphicsCore>(*this);
        modelManager_ = FindService<ModelManager>(*this);
        shaders_ = FindService<ShaderProgramCache>(*this);
        if (graphics_ && shaders_) {
            pipeline_ = TerrainRenderPipeline::Acquire(*graphics_, *shaders_);
        }

        LoadFromAsset();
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
        surfaceGpu_.Release();
        pipeline_.reset();
        grassPipeline_.reset();
        awake_ = false;
#ifdef CORE_EDITOR
        stroking_ = false;
        strokeField_.reset();
        painting_ = false;
#endif
    }

    void TerrainComponent::OnPropertyChanged(const Reflection::PropertyDescriptor& property)
    {
        if (!awake_) {
            return;
        }
        if (property.type == Reflection::PropertyType::AssetRef) {
            LoadFromAsset();
            pendingEdits_ = false;
            surfacePending_ = false;
            return;
        }
#ifdef CORE_EDITOR
        // 高さはすぐ作り直して描き、区画のモデルと資産は手を離してから移す
        OnLayersEdited(ImGui::GetCurrentContext() && ImGui::IsAnyItemActive());
#endif
    }

    void TerrainComponent::SaveLayersToJson(json& parameters) const
    {
        parameters["layers"] = TerrainLayersToJson(settings_.layers);
        SaveSurfaceToJson(parameters);
    }

    void TerrainComponent::LoadLayersFromJson(const json& parameters)
    {
        ReadLayers(parameters);
#ifdef CORE_EDITOR
        if (awake_) {
            OnLayersEdited(false);
        }
#endif
    }

    void TerrainComponent::ReadLayers(const json& parameters)
    {
        if (!parameters.is_object()) {
            return;
        }
        if (const auto it = parameters.find("layers"); it != parameters.end()) {
            TerrainLayersFromJson(*it, settings_.layers);
        }
        ReadSurface(parameters);
    }

    void TerrainComponent::SaveSurfaceToJson(json& parameters) const
    {
        parameters["materials"] = settings_.materials;
        parameters["surfaceRules"] = TerrainSurfaceRulesToJson(settings_.surfaceRules);
        parameters["concavityRadius"] = settings_.concavityRadius;
    }

    void TerrainComponent::LoadSurfaceFromJson(const json& parameters)
    {
        ReadSurface(parameters);
        if (!awake_) {
            return;
        }
#ifdef CORE_EDITOR
        OnSurfaceEdited(false, true);
#else
        LoadSurfaceMaterials();
#endif
    }

    void TerrainComponent::ReadSurface(const json& parameters)
    {
        if (!parameters.is_object()) {
            return;
        }
        if (const auto it = parameters.find("materials"); it != parameters.end() && it->is_array()) {
            settings_.materials.clear();
            for (const json& item : *it) {
                settings_.materials.push_back(item.is_string() ? item.get<std::string>() : std::string{});
            }
        }
        if (const auto it = parameters.find("surfaceRules"); it != parameters.end()) {
            TerrainSurfaceRulesFromJson(*it, settings_.surfaceRules);
        }
        if (const auto it = parameters.find("concavityRadius"); it != parameters.end() && it->is_number()) {
            settings_.concavityRadius = it->get<float>();
        }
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
        LoadFromAsset();
        pendingEdits_ = false;
        surfacePending_ = false;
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
        if (!pendingEdits_ && !surfacePending_) {
            return;
        }
#ifdef CORE_EDITOR
        if (regenerationDeferred_) {
            RegenerateHeights(false);
            if (EnsureSurface()) {
                UploadSurface();
            }
        }
#endif
        if (pendingEdits_) {
            RebuildChunks();
        } else {
            ++revision_;
        }
        pendingEdits_ = false;
        surfacePending_ = false;
#ifdef CORE_EDITOR
        // 変えた材質をファイルへ書き、地表の図が今のファイルから焼いた物になるよう値を揃える
        bool savedMaterial = false;
        const std::vector<TerrainMaterial>& materials = surfaceGpu_.GetMaterials();
        for (size_t i = 0; i < materialsDirty_.size() && i < materials.size() && i < settings_.materials.size(); ++i) {
            if (materialsDirty_[i] && !settings_.materials[i].empty()) {
                materials[i].Save(settings_.materials[i]);
                savedMaterial = true;
            }
            materialsDirty_[i] = false;
        }
        if (savedMaterial && surface_.IsValid()) {
            surface_.rulesHash = settings_.ComputeSurfaceHash();
        }
#endif
#ifdef CORE_EDITOR
        if (asset_.IsSet() && PlaybackStateManager::GetInstance().IsEditing()) {
            WriteAsset(asset_.GetPath());
        }
#endif
    }

    void TerrainComponent::Rebuild()
    {
#ifdef CORE_EDITOR
        OnLayersEdited(false);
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

    bool TerrainComponent::Raycast(const Vector3& origin, const Vector3& direction, float maxDistance, Vector3& hit) const
    {
        const GameObject* const owner = GetOwner();
        if (!owner || !field_ || !field_->IsValid() || maxDistance <= 0.0f) {
            return false;
        }
        const Vector3 position = owner->GetWorldPosition();
        const float half = field_->GetSizeMeters() * 0.5f;

        // 地形の XZ の範囲に入っている間だけを調べる
        float tMin = 0.0f;
        float tMax = maxDistance;
        const float origins[2] = { origin.x, origin.z };
        const float directions[2] = { direction.x, direction.z };
        const float centers[2] = { position.x, position.z };
        for (int axis = 0; axis < 2; ++axis) {
            const float low = centers[axis] - half;
            const float high = centers[axis] + half;
            if (std::abs(directions[axis]) < 1e-8f) {
                if (origins[axis] < low || origins[axis] > high) {
                    return false;
                }
                continue;
            }
            const float t1 = (low - origins[axis]) / directions[axis];
            const float t2 = (high - origins[axis]) / directions[axis];
            tMin = (std::max)(tMin, (std::min)(t1, t2));
            tMax = (std::min)(tMax, (std::max)(t1, t2));
        }
        if (tMin > tMax) {
            return false;
        }

        const auto above = [&](float t) {
            const Vector3 p = origin + direction * t;
            return p.y - GetHeight(p.x, p.z);
        };
        // サンプルの間隔の半分ずつ進み、地面の下へ入ったら二分して詰める
        const float step = field_->spacing * 0.5f;
        float previous = tMin;
        if (above(previous) < 0.0f) {
            return false;
        }
        for (float t = tMin + step; previous < tMax; t += step) {
            t = (std::min)(t, tMax);
            if (above(t) <= 0.0f) {
                float low = previous;
                float high = t;
                for (int i = 0; i < 20; ++i) {
                    const float middle = (low + high) * 0.5f;
                    (above(middle) > 0.0f ? low : high) = middle;
                }
                hit = origin + direction * high;
                hit.y = GetHeight(hit.x, hit.z);
                return true;
            }
            previous = t;
        }
        return false;
    }

    std::string TerrainComponent::GetDataPath() const
    {
        return asset_.IsSet() ? ToDataPath(asset_.GetPath()) : std::string{};
    }

    void TerrainComponent::LoadFromAsset()
    {
#ifdef CORE_EDITOR
        dataFileStale_ = false;
        if (painting_) {
            EndPaintStroke();
        }
#endif
        LoadSettingsFromAsset();
        LoadOrGenerateHeights();
        LoadSurfaceMaterials();
        EnsureSurface();
        UploadHeightMap();
        UploadSurface();
        RebuildChunks();
#ifdef CORE_EDITOR
        if (dataFileStale_ && field_ && asset_.IsSet() && PlaybackStateManager::GetInstance().IsEditing()) {
            TerrainDataFile::Write(ProjectPaths::Resolve(GetDataPath()), *field_, settings_.ComputeHash(), brushDelta_, &surface_);
        }
        dataFileStale_ = false;
#endif
    }

    void TerrainComponent::LoadSurfaceMaterials()
    {
        if (!graphics_) {
            return;
        }
        surfaceGpu_.LoadMaterials(*graphics_, settings_.Clamped().materials);
#ifdef CORE_EDITOR
        materialImageAverages_.clear();
        for (const TerrainMaterial& material : surfaceGpu_.GetMaterials()) {
            materialImageAverages_.push_back(TerrainSurfaceBaker::ComputeImageAverage(material.albedo));
        }
        materialsDirty_.assign(surfaceGpu_.GetMaterials().size(), false);
#endif
    }

    bool TerrainComponent::EnsureSurface()
    {
        if (!field_ || !field_->IsValid()) {
            return false;
        }
        if (settings_.materials.empty()) {
            if (surface_.IsValid() && surface_.resolution == kEmptySurfaceResolution) {
                return false;
            }
#ifdef CORE_EDITOR
            dataFileStale_ = dataFileStale_ || surface_.IsValid();
#endif
            surface_.Reset(kEmptySurfaceResolution);
            return true;
        }
#ifdef CORE_EDITOR
        if (surface_.IsValid() && surface_.resolution == field_->resolution
            && surface_.rulesHash == settings_.ComputeSurfaceHash()) {
            return false;
        }
        BakeSurface();
        dataFileStale_ = true;
        return true;
#else
        if (surface_.IsValid() && surface_.resolution == field_->resolution) {
            return false;
        }
        surface_.Reset(field_->resolution);
        return true;
#endif
    }

    void TerrainComponent::UploadSurface(const SampleRect& rect)
    {
        if (!graphics_ || !surface_.IsValid()) {
            return;
        }
        const uint32_t resolution = surface_.resolution;
        bool whole = !(rect.valid && rect.x1 < resolution && rect.z1 < resolution);
        if (exclusionsDirty_ || (!grassExclusions_.empty() && exclusionCut_.size() != surface_.control.size())) {
            RasterizeGrassExclusions();
            whole = true;
        }

        const uint32_t* control = nullptr;
        if (!exclusionCut_.empty()) {
            uploadControl_.resize(surface_.control.size());
            const uint32_t x0 = whole ? 0 : rect.x0;
            const uint32_t z0 = whole ? 0 : rect.z0;
            const uint32_t x1 = whole ? resolution - 1 : rect.x1;
            const uint32_t z1 = whole ? resolution - 1 : rect.z1;
            for (uint32_t z = z0; z <= z1; ++z) {
                for (uint32_t x = x0; x <= x1; ++x) {
                    const size_t index = static_cast<size_t>(z) * resolution + x;
                    const uint32_t value = surface_.control[index];
                    const uint8_t cut = (std::max)(static_cast<uint8_t>((value >> 18) & 255u), exclusionCut_[index]);
                    uploadControl_[index] = TerrainSurfaceMaps::WithGrassCut(value, cut);
                }
            }
            control = uploadControl_.data();
        }

        if (whole) {
            surfaceGpu_.UploadMaps(*graphics_, surface_, control);
        } else {
            surfaceGpu_.UploadMaps(*graphics_, surface_, rect.x0, rect.z0, rect.x1, rect.z1, control);
        }
        RefreshChunkColors();
    }

    D3D12_GPU_DESCRIPTOR_HANDLE TerrainComponent::GetChunkColorMap() const
    {
        return surfaceGpu_.HasMaps() ? surfaceGpu_.GetColorMap().GetSrvGpu() : D3D12_GPU_DESCRIPTOR_HANDLE{};
    }

    void TerrainComponent::ApplyChunkColor(GameObject& chunk) const
    {
        // 当たった面の色は地表の色の図（凹みの暗さは掛けない）。図が無ければ材質の 1 色
        const D3D12_GPU_DESCRIPTOR_HANDLE colorMap = GetChunkColorMap();
        if (auto* renderer = chunk.GetComponent<MeshRendererComponent>()) {
            renderer->SetRayTracingBaseColorOverride(colorMap);
        }
        if (auto* material = chunk.GetComponent<MaterialComponent>()) {
            material->SetColor(colorMap.ptr != 0 ? Vector4{ 1.0f, 1.0f, 1.0f, 1.0f } : kChunkColor);
        }
    }

    void TerrainComponent::RefreshChunkColors()
    {
        const D3D12_GPU_DESCRIPTOR_HANDLE colorMap = GetChunkColorMap();
        if (colorMap.ptr == chunkColorMap_.ptr) {
            return;
        }
        chunkColorMap_ = colorMap;
        const GameObject* const owner = GetOwner();
        GameObjectManager* const manager = owner ? owner->GetObjectManager() : nullptr;
        if (!manager) {
            return;
        }
        for (const Chunk& chunk : chunks_) {
            if (GameObject* const object = manager->FindObject(chunk.object)) {
                ApplyChunkColor(*object);
            }
        }
    }

    void TerrainComponent::SetGrassExclusions(const void* owner, std::vector<GrassExclusion> circles)
    {
        auto it = std::find_if(grassExclusions_.begin(), grassExclusions_.end(),
            [owner](const auto& entry) { return entry.first == owner; });
        if (circles.empty()) {
            if (it == grassExclusions_.end()) {
                return;
            }
            grassExclusions_.erase(it);
        } else if (it != grassExclusions_.end()) {
            it->second = std::move(circles);
        } else {
            grassExclusions_.emplace_back(owner, std::move(circles));
        }
        exclusionsDirty_ = true;
        if (awake_) {
            UploadSurface();
        }
    }

    void TerrainComponent::RasterizeGrassExclusions()
    {
        exclusionsDirty_ = false;
        exclusionCut_.clear();
        uploadControl_.clear();
        const GameObject* const owner = GetOwner();
        if (grassExclusions_.empty() || !owner || !field_ || !field_->IsValid() || !surface_.IsValid()
            || surface_.resolution != field_->resolution) {
            return;
        }
        const uint32_t resolution = surface_.resolution;
        const float spacing = field_->spacing;
        const Vector3 position = owner->GetWorldPosition();
        const float half = field_->GetSizeMeters() * 0.5f;
        const float originX = position.x - half;
        const float originZ = position.z - half;
        const int32_t last = static_cast<int32_t>(resolution) - 1;
        exclusionCut_.assign(surface_.control.size(), 0u);
        for (const auto& [source, circles] : grassExclusions_) {
            for (const GrassExclusion& circle : circles) {
                if (circle.radius <= 0.0f) {
                    continue;
                }
                const float localX = circle.x - originX;
                const float localZ = circle.z - originZ;
                const int32_t x0 = (std::max)(0, static_cast<int32_t>(std::floor((localX - circle.radius) / spacing)));
                const int32_t x1 = (std::min)(last, static_cast<int32_t>(std::ceil((localX + circle.radius) / spacing)));
                const int32_t z0 = (std::max)(0, static_cast<int32_t>(std::floor((localZ - circle.radius) / spacing)));
                const int32_t z1 = (std::min)(last, static_cast<int32_t>(std::ceil((localZ + circle.radius) / spacing)));
                for (int32_t z = z0; z <= z1; ++z) {
                    for (int32_t x = x0; x <= x1; ++x) {
                        const float dx = static_cast<float>(x) * spacing - localX;
                        const float dz = static_cast<float>(z) * spacing - localZ;
                        const float amount = 1.0f - MathCore::SmoothStep(circle.radius * 0.7f, circle.radius,
                            std::sqrt(dx * dx + dz * dz));
                        if (amount <= 0.0f) {
                            continue;
                        }
                        uint8_t& cut = exclusionCut_[static_cast<size_t>(z) * resolution + x];
                        cut = (std::max)(cut, static_cast<uint8_t>(std::lround(amount * 255.0f)));
                    }
                }
            }
        }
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
        ReadLayers(document);
    }

    bool TerrainComponent::LoadOrGenerateHeights()
    {
#ifdef CORE_EDITOR
        const uint64_t hash = settings_.ComputeHash();
        brushDelta_.clear();
#endif
        surface_ = TerrainSurfaceMaps{};
        if (asset_.IsSet()) {
            auto loaded = std::make_shared<TerrainHeightfield>();
            uint64_t savedHash = 0;
#ifdef CORE_EDITOR
            std::vector<float> savedDelta;
            if (TerrainDataFile::Read(ProjectPaths::Resolve(GetDataPath()), *loaded, savedHash, &savedDelta, &surface_)) {
                // ブラシで盛った分は、層を作り直しても残す
                if (savedDelta.size() == loaded->heights.size()) {
                    const uint32_t resolution = static_cast<uint32_t>(settings_.Clamped().resolution);
                    brushDelta_ = loaded->resolution == resolution
                        ? std::move(savedDelta) : ResampleSquare(savedDelta, loaded->resolution, resolution);
                }
                if (savedHash == hash) {
                    baseHeights_ = TerrainHeightGenerator::Dequantize(*loaded);
                    for (size_t i = 0; i < brushDelta_.size() && i < baseHeights_.size(); ++i) {
                        baseHeights_[i] -= brushDelta_[i];
                    }
                    field_ = std::move(loaded);
                    return true;
                }
            }
#else
            if (TerrainDataFile::Read(ProjectPaths::Resolve(GetDataPath()), *loaded, savedHash, nullptr, &surface_)) {
                field_ = std::move(loaded);
                return true;
            }
            Logger::GetInstance().Logf(LogLevel::Error, LogCategory::System,
                "Terrain: 焼いた高さを読めません: {}", GetDataPath());
#endif
        }
#ifdef CORE_EDITOR
        RegenerateHeights(false);
        dataFileStale_ = true;
        return field_ != nullptr;
#else
        field_.reset();
        return false;
#endif
    }

    void TerrainComponent::RegenerateHeights(bool interactive)
    {
#ifdef CORE_EDITOR
        TerrainHeightGenerator::Options options;
        options.cache = generatorCache_.get();
        options.allowErosion = !interactive;
        std::optional<std::vector<float>> heights = TerrainHeightGenerator::GenerateHeights(settings_, options);
        if (!heights) {
            regenerationDeferred_ = true;
            return;
        }
        regenerationDeferred_ = false;
        baseHeights_ = std::move(*heights);

        // ブラシで盛った分は一辺の数が変わったら補間し直す
        const size_t count = baseHeights_.size();
        if (!brushDelta_.empty() && brushDelta_.size() != count) {
            const auto previous = static_cast<uint32_t>(std::lround(std::sqrt(static_cast<double>(brushDelta_.size()))));
            const auto resolution = static_cast<uint32_t>(std::lround(std::sqrt(static_cast<double>(count))));
            brushDelta_ = ResampleSquare(brushDelta_, previous, resolution);
        }
        field_ = std::make_shared<const TerrainHeightfield>(
            TerrainHeightGenerator::Quantize(settings_, baseHeights_, brushDelta_));
        surface_.rulesHash = 0;
        UploadHeightMap();
#else
        (void)interactive;
#endif
    }

#ifdef CORE_EDITOR
    void TerrainComponent::OnLayersEdited(bool interactive)
    {
        if (stroking_) {
            EndBrushStroke();
        }
        if (painting_) {
            EndPaintStroke();
        }
        RegenerateHeights(interactive);
        if (EnsureSurface()) {
            UploadSurface();
        }
        pendingEdits_ = true;
        if (!interactive) {
            CommitEdits();
        }
    }

    TerrainComponent::SampleRect TerrainComponent::GetWholeRect() const
    {
        if (!field_ || !field_->IsValid()) {
            return {};
        }
        return SampleRect{ 0, 0, field_->resolution - 1, field_->resolution - 1, true };
    }

    void TerrainComponent::BeginBrushStroke()
    {
        if (!field_ || !field_->IsValid() || stroking_) {
            return;
        }
        const size_t count = field_->heights.size();
        if (baseHeights_.size() != count) {
            baseHeights_ = TerrainHeightGenerator::Dequantize(*field_);
            for (size_t i = 0; i < brushDelta_.size() && i < count; ++i) {
                baseHeights_[i] -= brushDelta_[i];
            }
        }
        if (brushDelta_.size() != count) {
            brushDelta_.assign(count, 0.0f);
        }
        strokeStartDelta_ = brushDelta_;
        strokeRect_ = {};
        strokeField_ = std::make_shared<TerrainHeightfield>(*field_);
        field_ = strokeField_;
        stroking_ = true;
    }

    void TerrainComponent::ApplyBrush(const TerrainBrush& brush, const Vector3& worldCenter, float deltaSeconds)
    {
        const GameObject* const owner = GetOwner();
        if (!stroking_ || !strokeField_ || !owner || brush.tool == TerrainBrushTool::None || brush.radius <= 0.0f) {
            return;
        }
        TerrainHeightfield& field = *strokeField_;
        const int32_t resolution = static_cast<int32_t>(field.resolution);
        const Vector3 position = owner->GetWorldPosition();
        const float half = field.GetSizeMeters() * 0.5f;
        const float centerX = (worldCenter.x - (position.x - half)) / field.spacing;
        const float centerZ = (worldCenter.z - (position.z - half)) / field.spacing;
        const float radiusCells = brush.radius / field.spacing;

        SampleRect rect;
        const int32_t x0 = (std::max)(0, static_cast<int32_t>(std::floor(centerX - radiusCells)));
        const int32_t z0 = (std::max)(0, static_cast<int32_t>(std::floor(centerZ - radiusCells)));
        const int32_t x1 = (std::min)(resolution - 1, static_cast<int32_t>(std::ceil(centerX + radiusCells)));
        const int32_t z1 = (std::min)(resolution - 1, static_cast<int32_t>(std::ceil(centerZ + radiusCells)));
        if (x0 > x1 || z0 > z1) {
            return;
        }
        rect = SampleRect{ static_cast<uint32_t>(x0), static_cast<uint32_t>(z0),
            static_cast<uint32_t>(x1), static_cast<uint32_t>(z1), true };

        const auto heightAt = [&](int32_t x, int32_t z) {
            x = std::clamp(x, 0, resolution - 1);
            z = std::clamp(z, 0, resolution - 1);
            const size_t i = static_cast<size_t>(z) * resolution + static_cast<size_t>(x);
            return baseHeights_[i] + brushDelta_[i];
        };

        // 盛る速さは強さ 1 で毎秒 10m。ならす・平らにするは強さ 1 で 1 秒におよそ 20 回分寄せる
        const float strength = std::clamp(brush.strength, 0.0f, 1.0f);
        const float raise = strength * 10.0f * deltaSeconds;
        const float pull = std::clamp(strength * 20.0f * deltaSeconds, 0.0f, 1.0f);
        const float targetHeight = brush.targetHeight - position.y;

        const uint32_t width = rect.x1 - rect.x0 + 1;
        std::vector<float> next(static_cast<size_t>(width) * (rect.z1 - rect.z0 + 1));
        for (int32_t z = z0; z <= z1; ++z) {
            for (int32_t x = x0; x <= x1; ++x) {
                const size_t i = static_cast<size_t>(z) * resolution + static_cast<size_t>(x);
                const size_t local = static_cast<size_t>(z - z0) * width + static_cast<size_t>(x - x0);
                next[local] = brushDelta_[i];
                const float dx = static_cast<float>(x) - centerX;
                const float dz = static_cast<float>(z) - centerZ;
                const float distance = std::sqrt(dx * dx + dz * dz) / radiusCells;
                if (distance >= 1.0f) {
                    continue;
                }
                const float falloff = (1.0f - distance * distance) * (1.0f - distance * distance);
                const float height = heightAt(x, z);
                switch (brush.tool) {
                case TerrainBrushTool::Raise:
                    next[local] += raise * falloff;
                    break;
                case TerrainBrushTool::Lower:
                    next[local] -= raise * falloff;
                    break;
                case TerrainBrushTool::Smooth: {
                    float sum = 0.0f;
                    for (int32_t oz = -1; oz <= 1; ++oz) {
                        for (int32_t ox = -1; ox <= 1; ++ox) {
                            sum += heightAt(x + ox, z + oz);
                        }
                    }
                    next[local] += (sum / 9.0f - height) * pull * falloff;
                    break;
                }
                case TerrainBrushTool::Flatten:
                    next[local] += (targetHeight - height) * pull * falloff;
                    break;
                default:
                    break;
                }
            }
        }
        for (int32_t z = z0; z <= z1; ++z) {
            for (int32_t x = x0; x <= x1; ++x) {
                const size_t i = static_cast<size_t>(z) * resolution + static_cast<size_t>(x);
                brushDelta_[i] = next[static_cast<size_t>(z - z0) * width + static_cast<size_t>(x - x0)];
                field.heights[i] = ToUnit(field, baseHeights_[i] + brushDelta_[i]);
            }
        }
        strokeRect_.Merge(rect);
        UploadHeightMap(rect);
        const SampleRect surfaceRect = ExpandSurfaceRect(rect);
        BakeSurface(surfaceRect);
        UploadSurface(surfaceRect);
        // 区画のモデルは塗り終えるまで古い高さのままなので、塗った区画は影を落とさない
        SetChunkShadows(GetChunkRange(rect), false);
    }

    TerrainComponent::BrushPatch TerrainComponent::EndBrushStroke()
    {
        BrushPatch before;
        if (!stroking_) {
            return before;
        }
        stroking_ = false;
        strokeField_.reset();
        if (strokeRect_.valid && field_) {
            before.resolution = field_->resolution;
            before.rect = strokeRect_;
            const uint32_t width = strokeRect_.x1 - strokeRect_.x0 + 1;
            before.values.reserve(static_cast<size_t>(width) * (strokeRect_.z1 - strokeRect_.z0 + 1));
            for (uint32_t z = strokeRect_.z0; z <= strokeRect_.z1; ++z) {
                const size_t row = static_cast<size_t>(z) * field_->resolution;
                before.values.insert(before.values.end(), strokeStartDelta_.begin() + static_cast<ptrdiff_t>(row + strokeRect_.x0),
                    strokeStartDelta_.begin() + static_cast<ptrdiff_t>(row + strokeRect_.x1 + 1));
            }
            RebuildChunks(strokeRect_);
            if (asset_.IsSet() && PlaybackStateManager::GetInstance().IsEditing()) {
                WriteAsset(asset_.GetPath());
            }
        }
        strokeStartDelta_.clear();
        strokeStartDelta_.shrink_to_fit();
        strokeRect_ = {};
        return before;
    }

    TerrainComponent::BrushPatch TerrainComponent::CaptureBrushPatch(const SampleRect& rect) const
    {
        BrushPatch patch;
        if (!field_ || !rect.valid || rect.x1 >= field_->resolution || rect.z1 >= field_->resolution) {
            return patch;
        }
        patch.resolution = field_->resolution;
        patch.rect = rect;
        for (uint32_t z = rect.z0; z <= rect.z1; ++z) {
            for (uint32_t x = rect.x0; x <= rect.x1; ++x) {
                const size_t i = static_cast<size_t>(z) * field_->resolution + x;
                patch.values.push_back(i < brushDelta_.size() ? brushDelta_[i] : 0.0f);
            }
        }
        return patch;
    }

    void TerrainComponent::RestoreBrushPatch(const BrushPatch& patch)
    {
        if (!field_ || !patch.rect.valid || patch.resolution != field_->resolution) {
            return;
        }
        if (stroking_) {
            EndBrushStroke();
        }
        const SampleRect& rect = patch.rect;
        const uint32_t width = rect.x1 - rect.x0 + 1;
        if (patch.values.size() != static_cast<size_t>(width) * (rect.z1 - rect.z0 + 1)) {
            return;
        }
        const size_t count = field_->heights.size();
        if (brushDelta_.size() != count) {
            brushDelta_.assign(count, 0.0f);
        }
        if (baseHeights_.size() != count) {
            return;
        }
        auto field = std::make_shared<TerrainHeightfield>(*field_);
        for (uint32_t z = rect.z0; z <= rect.z1; ++z) {
            for (uint32_t x = rect.x0; x <= rect.x1; ++x) {
                const size_t i = static_cast<size_t>(z) * field->resolution + x;
                brushDelta_[i] = patch.values[static_cast<size_t>(z - rect.z0) * width + (x - rect.x0)];
                field->heights[i] = ToUnit(*field, baseHeights_[i] + brushDelta_[i]);
            }
        }
        if (std::all_of(brushDelta_.begin(), brushDelta_.end(), [](float value) { return value == 0.0f; })) {
            brushDelta_.clear();
        }
        field_ = std::move(field);
        UploadHeightMap(rect);
        const SampleRect surfaceRect = ExpandSurfaceRect(rect);
        BakeSurface(surfaceRect);
        UploadSurface(surfaceRect);
        RebuildChunks(rect);
        if (asset_.IsSet() && PlaybackStateManager::GetInstance().IsEditing()) {
            WriteAsset(asset_.GetPath());
        }
    }

    void TerrainComponent::BakeSurface(const SampleRect& rect)
    {
        if (!field_ || !field_->IsValid()) {
            return;
        }
        if (settings_.materials.empty()) {
            surface_.Reset(kEmptySurfaceResolution);
            return;
        }
        const TerrainSettings clamped = settings_.Clamped();
        std::vector<Vector3> averages;
        averages.reserve(clamped.materials.size());
        const std::vector<TerrainMaterial>& materials = surfaceGpu_.GetMaterials();
        for (size_t i = 0; i < clamped.materials.size(); ++i) {
            const Vector3 tint = i < materials.size() ? ColorSpace::SrgbToLinear(materials[i].Clamped().color) : Vector3{ 0.5f, 0.5f, 0.5f };
            const Vector3 image = i < materialImageAverages_.size() ? materialImageAverages_[i] : Vector3{ 1.0f, 1.0f, 1.0f };
            averages.push_back(image * tint);
        }
        const bool whole = !rect.valid || surface_.resolution != field_->resolution || !surface_.IsValid();
        TerrainSurfaceBaker::Rect area;
        if (!whole) {
            area = TerrainSurfaceBaker::Rect{ rect.x0, rect.z0, rect.x1, rect.z1 };
        }
        TerrainSurfaceBaker::Bake(*field_, settings_, averages, surface_, area);
        if (whole) {
            surface_.rulesHash = settings_.ComputeSurfaceHash();
        }
    }

    TerrainComponent::SampleRect TerrainComponent::ExpandSurfaceRect(const SampleRect& rect) const
    {
        if (!rect.valid || !field_ || !field_->IsValid()) {
            return rect;
        }
        const auto margin = static_cast<uint32_t>(std::ceil(settings_.Clamped().concavityRadius / field_->spacing)) + 1u;
        const uint32_t last = field_->resolution - 1;
        return SampleRect{ rect.x0 > margin ? rect.x0 - margin : 0u, rect.z0 > margin ? rect.z0 - margin : 0u,
            (std::min)(rect.x1 + margin, last), (std::min)(rect.z1 + margin, last), true };
    }

    void TerrainComponent::OnSurfaceEdited(bool interactive, bool reloadMaterials)
    {
        if (painting_) {
            EndPaintStroke();
        }
        if (reloadMaterials) {
            LoadSurfaceMaterials();
        }
        BakeSurface();
        UploadSurface();
        surfacePending_ = true;
        if (!interactive) {
            CommitEdits();
        }
    }

    void TerrainComponent::SetSurfaceMaterial(size_t index, const TerrainMaterial& material, bool interactive)
    {
        if (!graphics_ || index >= surfaceGpu_.GetMaterials().size() || index >= settings_.materials.size()) {
            return;
        }
        const TerrainMaterial& previous = surfaceGpu_.GetMaterials()[index];
        const bool albedoChanged = previous.albedo != material.albedo;
        const bool surfaceChanged = previous.ToSurfaceJson() != material.ToSurfaceJson();
        surfaceGpu_.SetMaterial(*graphics_, index, material);
        if (albedoChanged && index < materialImageAverages_.size()) {
            materialImageAverages_[index] = TerrainSurfaceBaker::ComputeImageAverage(material.albedo);
        }
        if (index < materialsDirty_.size()) {
            materialsDirty_[index] = true;
        }
        if (surfaceChanged) {
            BakeSurface();
            UploadSurface();
        }
        surfacePending_ = true;
        if (!interactive) {
            CommitEdits();
        }
    }

    bool TerrainComponent::HasSurfacePaint() const
    {
        return std::any_of(surface_.paint.begin(), surface_.paint.end(), [](uint16_t value) { return value != 0; });
    }

    bool TerrainComponent::HasGrassCut() const
    {
        return surface_.HasGrassCut();
    }

    void TerrainComponent::BeginPaintStroke()
    {
        if (!field_ || !surface_.IsValid() || surface_.resolution != field_->resolution || painting_) {
            return;
        }
        if (stroking_) {
            EndBrushStroke();
        }
        paintStart_ = surface_.paint;
        grassCutStart_ = surface_.grassCut;
        paintRect_ = {};
        painting_ = true;
    }

    void TerrainComponent::ApplyPaint(uint32_t material, const Vector3& worldCenter, float radius, float strength, float deltaSeconds)
    {
        const GameObject* const owner = GetOwner();
        if (!painting_ || !owner || !field_ || !surface_.IsValid()) {
            return;
        }
        const Vector3 position = owner->GetWorldPosition();
        const float half = field_->GetSizeMeters() * 0.5f;
        const float amount = std::clamp(std::clamp(strength, 0.0f, 1.0f) * 5.0f * deltaSeconds, 0.0f, 1.0f);
        const TerrainSurfaceBaker::Rect changed = TerrainSurfaceBaker::Paint(*field_, surface_, material,
            worldCenter.x - (position.x - half), worldCenter.z - (position.z - half), radius, amount);
        if (changed.x0 > changed.x1 || changed.z0 > changed.z1) {
            return;
        }
        const SampleRect rect{ changed.x0, changed.z0, changed.x1, changed.z1, true };
        paintRect_.Merge(rect);
        BakeSurface(rect);
        UploadSurface(rect);
    }

    void TerrainComponent::ApplyGrassCut(const Vector3& worldCenter, float radius, float strength, bool restore, float deltaSeconds)
    {
        const GameObject* const owner = GetOwner();
        if (!painting_ || !owner || !field_ || !surface_.IsValid()) {
            return;
        }
        const Vector3 position = owner->GetWorldPosition();
        const float half = field_->GetSizeMeters() * 0.5f;
        const float amount = std::clamp(std::clamp(strength, 0.0f, 1.0f) * 5.0f * deltaSeconds, 0.0f, 1.0f);
        const TerrainSurfaceBaker::Rect changed = TerrainSurfaceBaker::CutGrass(*field_, surface_,
            worldCenter.x - (position.x - half), worldCenter.z - (position.z - half), radius, amount, restore);
        if (changed.x0 > changed.x1 || changed.z0 > changed.z1) {
            return;
        }
        const SampleRect rect{ changed.x0, changed.z0, changed.x1, changed.z1, true };
        paintRect_.Merge(rect);
        UploadSurface(rect);
    }

    TerrainComponent::PaintPatch TerrainComponent::EndPaintStroke()
    {
        PaintPatch before;
        if (!painting_) {
            return before;
        }
        painting_ = false;
        if (paintRect_.valid && paintStart_.size() == surface_.paint.size() && grassCutStart_.size() == surface_.grassCut.size()) {
            ++revision_;
            before.resolution = surface_.resolution;
            before.rect = paintRect_;
            for (uint32_t z = paintRect_.z0; z <= paintRect_.z1; ++z) {
                const size_t row = static_cast<size_t>(z) * surface_.resolution;
                before.values.insert(before.values.end(), paintStart_.begin() + static_cast<ptrdiff_t>(row + paintRect_.x0),
                    paintStart_.begin() + static_cast<ptrdiff_t>(row + paintRect_.x1 + 1));
                before.grass.insert(before.grass.end(), grassCutStart_.begin() + static_cast<ptrdiff_t>(row + paintRect_.x0),
                    grassCutStart_.begin() + static_cast<ptrdiff_t>(row + paintRect_.x1 + 1));
            }
            if (asset_.IsSet() && PlaybackStateManager::GetInstance().IsEditing()) {
                WriteAsset(asset_.GetPath());
            }
        }
        paintStart_.clear();
        paintStart_.shrink_to_fit();
        grassCutStart_.clear();
        grassCutStart_.shrink_to_fit();
        paintRect_ = {};
        return before;
    }

    TerrainComponent::PaintPatch TerrainComponent::CapturePaintPatch(const SampleRect& rect) const
    {
        PaintPatch patch;
        if (!surface_.IsValid() || !rect.valid || rect.x1 >= surface_.resolution || rect.z1 >= surface_.resolution) {
            return patch;
        }
        patch.resolution = surface_.resolution;
        patch.rect = rect;
        for (uint32_t z = rect.z0; z <= rect.z1; ++z) {
            const size_t row = static_cast<size_t>(z) * surface_.resolution;
            patch.values.insert(patch.values.end(), surface_.paint.begin() + static_cast<ptrdiff_t>(row + rect.x0),
                surface_.paint.begin() + static_cast<ptrdiff_t>(row + rect.x1 + 1));
            patch.grass.insert(patch.grass.end(), surface_.grassCut.begin() + static_cast<ptrdiff_t>(row + rect.x0),
                surface_.grassCut.begin() + static_cast<ptrdiff_t>(row + rect.x1 + 1));
        }
        return patch;
    }

    void TerrainComponent::RestorePaintPatch(const PaintPatch& patch)
    {
        if (painting_) {
            EndPaintStroke();
        }
        const SampleRect& rect = patch.rect;
        if (!surface_.IsValid() || !rect.valid || patch.resolution != surface_.resolution) {
            return;
        }
        const uint32_t width = rect.x1 - rect.x0 + 1;
        const size_t count = static_cast<size_t>(width) * (rect.z1 - rect.z0 + 1);
        if (patch.values.size() != count || patch.grass.size() != count) {
            return;
        }
        for (uint32_t z = rect.z0; z <= rect.z1; ++z) {
            const size_t source = static_cast<size_t>(z - rect.z0) * width;
            const size_t target = static_cast<size_t>(z) * surface_.resolution + rect.x0;
            std::copy_n(patch.values.begin() + static_cast<ptrdiff_t>(source), width,
                surface_.paint.begin() + static_cast<ptrdiff_t>(target));
            std::copy_n(patch.grass.begin() + static_cast<ptrdiff_t>(source), width,
                surface_.grassCut.begin() + static_cast<ptrdiff_t>(target));
        }
        BakeSurface(rect);
        UploadSurface(rect);
        ++revision_;
        if (asset_.IsSet() && PlaybackStateManager::GetInstance().IsEditing()) {
            WriteAsset(asset_.GetPath());
        }
    }
#endif

    bool TerrainComponent::WriteAsset(const std::string& assetPath) const
    {
        const Reflection::TypeDescriptor* const descriptor = GetTypeDescriptor();
        if (!descriptor || !field_) {
            return false;
        }
        json document = json::object();
        Reflection::PropertySerializer::Save(*descriptor, this, document);
        SaveLayersToJson(document);
        document.erase(kAssetKey);
        document[kVersionKey] = descriptor->version;
        if (!JsonManager::GetInstance().SaveJson(assetPath, document)) {
            return false;
        }
#ifdef CORE_EDITOR
        return TerrainDataFile::Write(ProjectPaths::Resolve(ToDataPath(assetPath)), *field_, settings_.ComputeHash(), brushDelta_,
            &surface_);
#else
        return TerrainDataFile::Write(ProjectPaths::Resolve(ToDataPath(assetPath)), *field_, settings_.ComputeHash(), {}, &surface_);
#endif
    }

    void TerrainComponent::UploadHeightMap(const SampleRect& rect)
    {
        if (!graphics_ || !field_ || !field_->IsValid()) {
            return;
        }
        const uint32_t resolution = field_->resolution;
        const bool recreated = heightMap_.Ensure(*graphics_, resolution, resolution, DXGI_FORMAT_R16_UNORM,
            DXGI_FORMAT_UNKNOWN, sizeof(uint16_t), "TerrainHeightMap");
        if (!heightMap_.IsValid()) {
            return;
        }
        // 矩形が無ければ全部を写す
        if (recreated || !rect.valid || rect.x1 >= resolution || rect.z1 >= resolution) {
            heightMap_.UploadAll(field_->heights.data());
            return;
        }
        heightMap_.Upload(field_->heights.data(), static_cast<size_t>(resolution) * sizeof(uint16_t),
            rect.x0, rect.z0, rect.x1 - rect.x0 + 1, rect.z1 - rect.z0 + 1);
    }

    void TerrainComponent::ReleaseHeightMap()
    {
        heightMap_.Release();
    }

    TerrainComponent::ChunkRange TerrainComponent::GetChunkRange(const SampleRect& rect) const
    {
        const uint32_t perSide = (field_->resolution - 1 + kChunkCells - 1) / kChunkCells;
        if (!rect.valid) {
            return ChunkRange{ 0, 0, perSide - 1, perSide - 1 };
        }
        return ChunkRange{
            rect.x0 > 0 ? (rect.x0 - 1) / kChunkCells : 0,
            rect.z0 > 0 ? (rect.z0 - 1) / kChunkCells : 0,
            (std::min)(perSide - 1, rect.x1 / kChunkCells),
            (std::min)(perSide - 1, rect.z1 / kChunkCells) };
    }

    void TerrainComponent::RebuildChunks(const SampleRect& rect)
    {
        ++revision_;
        GameObject* const owner = GetOwner();
        GameObjectManager* const manager = owner ? owner->GetObjectManager() : nullptr;
        if (!manager || !field_ || !field_->IsValid()) {
            DestroyChunks();
            return;
        }

        // 作り直す区画（矩形が無ければ全部）
        const bool whole = !rect.valid || chunks_.empty();
        const auto [cx0, cz0, cx1, cz1] = GetChunkRange(whole ? SampleRect{} : rect);
        if (whole) {
            DestroyChunks();
        } else {
            std::erase_if(chunks_, [&](const Chunk& chunk) {
                if (chunk.x < cx0 || chunk.x > cx1 || chunk.z < cz0 || chunk.z > cz1) {
                    return false;
                }
                DestroyChunk(chunk);
                return true;
            });
        }

        // 区画の形を並列に作る
        std::vector<std::pair<uint32_t, uint32_t>> targets;
        for (uint32_t z = cz0; z <= cz1; ++z) {
            for (uint32_t x = cx0; x <= cx1; ++x) {
                targets.emplace_back(x, z);
            }
        }
        const float maxError = TerrainCVars::ProxyError.Get();
        std::vector<std::shared_ptr<const ModelData>> meshes(targets.size());
        std::vector<uint32_t> order(targets.size());
        std::iota(order.begin(), order.end(), 0u);
        const TerrainHeightfield& field = *field_;
        std::for_each(std::execution::par, order.begin(), order.end(), [&](uint32_t i) {
            meshes[i] = std::make_shared<const ModelData>(
                TerrainChunkMeshGenerator::Build(field, targets[i].first, targets[i].second, kChunkCells, maxError));
        });

        ++chunkGeneration_;
        TransformComponent* const parent = owner->GetComponent<TransformComponent>();
        const float half = field_->GetSizeMeters() * 0.5f;
        const bool active = IsActiveAndEnabled();
        for (size_t i = 0; i < targets.size(); ++i) {
            const auto [x, z] = targets[i];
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
            material->SetPBR(0.0f, 0.92f, 1.0f);
            ApplyChunkColor(*chunk);
            chunk->GetOrAddComponent<ColliderComponent>()->AddMesh(0);
            if (!active) {
                chunk->SetActive(false);
            }

            const Model* const model = renderer->GetModel();
            chunks_.push_back(Chunk{ x, z, chunk->GetObjectId(), std::move(cacheKey),
                model ? static_cast<const void*>(model->GetModelResource()) : nullptr,
                static_cast<uint32_t>(meshes[i]->indices.size() / 3) });
        }

        chunkTriangleCount_ = 0;
        for (const Chunk& chunk : chunks_) {
            chunkTriangleCount_ += chunk.triangleCount;
        }
    }

    void TerrainComponent::DestroyChunk(const Chunk& chunk)
    {
        const GameObject* const owner = GetOwner();
        GameObjectManager* const manager = owner ? owner->GetObjectManager() : nullptr;
        if (GameObject* const object = manager ? manager->FindObject(chunk.object) : nullptr) {
            object->Destroy();
        }
        if (chunk.modelResource) {
            CollisionMeshLibrary::Forget(chunk.modelResource);
        }
        if (modelManager_) {
            modelManager_->ReleasePrimitiveModel(chunk.cacheKey);
        }
    }

    void TerrainComponent::DestroyChunks()
    {
        for (const Chunk& chunk : chunks_) {
            DestroyChunk(chunk);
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

#ifdef CORE_EDITOR
    void TerrainComponent::SetChunkShadows(const ChunkRange& range, bool cast)
    {
        const GameObject* const owner = GetOwner();
        GameObjectManager* const manager = owner ? owner->GetObjectManager() : nullptr;
        if (!manager) {
            return;
        }
        const RTVisibility visibility = cast ? RTVisibility::Auto : RTVisibility::Off;
        for (const Chunk& chunk : chunks_) {
            if (chunk.x < range.x0 || chunk.x > range.x1 || chunk.z < range.z0 || chunk.z > range.z1) {
                continue;
            }
            GameObject* const object = manager->FindObject(chunk.object);
            if (auto* const renderer = object ? object->GetComponent<MeshRendererComponent>() : nullptr) {
                renderer->SetCastShadows(visibility);
            }
        }
    }
#endif

    void TerrainComponent::DrawGBuffer(const RenderContext& context)
    {
        if (!pipeline_ || !heightMap_.IsValid() || !surfaceGpu_.HasMaps() || !field_ || !field_->IsValid() || !context.frameViews
            || !IsActiveAndEnabled()) {
            return;
        }
        const ViewInfo& view = context.frameViews->Get(context.viewSettings.viewType);
        if (!view.isValid) {
            return;
        }

        // 前のフレームのビュー射影とカメラの位置は、ちょうど 1 フレーム前に Game ビューを描いたときだけ使う
        const bool isGameView = context.viewSettings.viewType == RenderViewType::GameView;
        const uint64_t frame = Time::FrameCount();
        const bool hasPrevious = isGameView && prevViewFrame_ + 1 == frame;
        TerrainConstants constants{};
        constants.viewProjection = view.viewProjection;
        constants.prevViewProjection = hasPrevious ? prevViewProjection_ : view.viewProjection;
        const Vector3 prevCameraPosition = hasPrevious ? prevCameraPosition_ : view.position;
        if (isGameView) {
            prevViewProjection_ = view.viewProjection;
            prevCameraPosition_ = view.position;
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

        const std::span<const TerrainMaterialGpu> table = surfaceGpu_.GetTable();
        TerrainSurfaceConstants surfaceConstants{};
        surfaceConstants.materialCount = static_cast<uint32_t>(table.size());
        surfaceConstants.flags = (TerrainCVars::SurfacePhoto.Get() ? kSurfacePhoto : 0u)
            | (TerrainCVars::SurfaceHexTiling.Get() ? kSurfaceHexTiling : 0u)
            | (TerrainCVars::SurfaceMacro.Get() ? kSurfaceMacro : 0u)
            | (TerrainCVars::SurfaceCliff.Get() ? kSurfaceCliff : 0u)
            | (TerrainCVars::SurfaceHeightBlend.Get() ? kSurfaceHeightBlend : 0u);
        surfaceConstants.nearDistance = TerrainCVars::SurfaceNearDistance.Get();
        surfaceConstants.fadeWidth = surfaceConstants.nearDistance * 0.25f;
        surfaceConstants.gradientScale = std::exp2(Upscaling::GetTextureLodBias());

        UploadRing& ring = graphics_->GetUploadRing();
        const D3D12_GPU_VIRTUAL_ADDRESS constantsAddress = ring.AllocateConstants(constants);
        const D3D12_GPU_VIRTUAL_ADDRESS surfaceAddress = ring.AllocateConstants(surfaceConstants);
        // 材質の枠が無くても、シェーダーが読む先は 1 つ置く
        const TerrainMaterialGpu fallback{};
        const UploadAllocation materials = ring.AllocateArray<TerrainMaterialGpu>(
            table.empty() ? std::span<const TerrainMaterialGpu>(&fallback, 1) : table);
        if (constantsAddress == 0 || surfaceAddress == 0 || !materials.IsValid()) {
            return;
        }
        ID3D12GraphicsCommandList* const cmdList = context.cmdList;
        pipeline_->Bind(cmdList);
        cmdList->SetGraphicsRootConstantBufferView(pipeline_->GetConstantsSlot().index, constantsAddress);
        cmdList->SetGraphicsRootDescriptorTable(pipeline_->GetHeightMapSlot().index, heightMap_.GetSrvGpu());
        cmdList->SetGraphicsRootConstantBufferView(pipeline_->GetSurfaceConstantsSlot().index, surfaceAddress);
        cmdList->SetGraphicsRootDescriptorTable(pipeline_->GetControlMapSlot().index, surfaceGpu_.GetControlMap().GetSrvGpu());
        cmdList->SetGraphicsRootDescriptorTable(pipeline_->GetColorMapSlot().index, surfaceGpu_.GetColorMap().GetSrvGpu());
        cmdList->SetGraphicsRootShaderResourceView(pipeline_->GetMaterialsSlot().index, materials.gpuAddress);
        {
            GpuStageScope stage(cmdList, context.gpuProfiler, "GBuffer Terrain", GpuTimingCategory::GBufferDetail);
            cmdList->DrawIndexedInstanced(pipeline_->GetIndexCount(), 1, 0, 0, 0);
        }

        GpuStageScope stage(cmdList, context.gpuProfiler, "GBuffer Grass", GpuTimingCategory::GBufferDetail);
        DrawGrass(context, view, constantsAddress, constants.heightBase, constants.heightBase + constants.heightScale, prevCameraPosition);
    }

    void TerrainComponent::DrawGrass(const RenderContext& context, const ViewInfo& view, uint64_t terrainConstants,
                                     float heightMin, float heightMax, const Vector3& prevCameraPosition)
    {
        if (!TerrainCVars::Grass.Get() || !surfaceGpu_.HasGrass() || !graphics_->CanUseMeshShaders()) {
            return;
        }
        if (!grassPipeline_) {
            if (grassPipelineFailed_ || !shaders_) {
                return;
            }
            grassPipeline_ = TerrainGrassPipeline::Acquire(*graphics_, *shaders_);
            if (!grassPipeline_) {
                grassPipelineFailed_ = true;
                Logger::GetInstance().Warnf(LogCategory::Graphics, "Terrain: 草を描く PSO を作れないので、草を描きません");
                return;
            }
        }
        Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList6> meshList;
        if (FAILED(context.cmdList->QueryInterface(IID_PPV_ARGS(&meshList)))) {
            return;
        }

        // 段ごとの距離の輪と地形の範囲に掛かる区画のうち、視錐台に入る物を集める
        const int32_t levelCount = std::clamp(TerrainCVars::GrassLevels.Get(), 1, TerrainGrassPipeline::kMaxLevels);
        const float distance = TerrainCVars::GrassDistance.Get();
        float levelDistances[TerrainGrassPipeline::kMaxLevels];
        for (int32_t level = 0; level < TerrainGrassPipeline::kMaxLevels; ++level) {
            const int32_t steps = levelCount - 1 - (std::min)(level, levelCount - 1);
            levelDistances[level] = distance / static_cast<float>(1 << steps);
        }
        // 葉の根元は区切りの外へ、いちばん粗い段の格子の間隔の半分近くと、塊の中心へ寄せる分だけずれる
        const float margin = 0.5f * TerrainGrassPipeline::kJitter * TerrainGrassPipeline::kBladeSpacing
            * static_cast<float>(1 << (levelCount - 1)) + TerrainGrassPipeline::kClumpPullMax;
        const float maxBladeHeight = surfaceGpu_.GetMaxGrassHeight();
        const Vector3 position = GetOwner()->GetWorldPosition();
        const float half = field_->GetSizeMeters() * 0.5f;

        Frustum frustum;
        frustum.ExtractFromMatrix(view.viewProjection);
        std::vector<TerrainGrassChunk> chunks;
        for (int32_t level = 0; level < levelCount; ++level) {
            const float inner = level == 0 ? 0.0f : levelDistances[level - 1] - margin;
            const float outer = levelDistances[level] + margin;
            const float minX = (std::max)(position.x - half, view.position.x - outer);
            const float maxX = (std::min)(position.x + half, view.position.x + outer);
            const float minZ = (std::max)(position.z - half, view.position.z - outer);
            const float maxZ = (std::min)(position.z + half, view.position.z + outer);
            if (minX >= maxX || minZ >= maxZ) {
                continue;
            }
            const float chunkSize = TerrainGrassPipeline::kChunkSize * static_cast<float>(1 << level);
            const int32_t x0 = static_cast<int32_t>(std::floor(minX / chunkSize));
            const int32_t x1 = static_cast<int32_t>(std::floor(maxX / chunkSize));
            const int32_t z0 = static_cast<int32_t>(std::floor(minZ / chunkSize));
            const int32_t z1 = static_cast<int32_t>(std::floor(maxZ / chunkSize));
            for (int32_t z = z0; z <= z1; ++z) {
                for (int32_t x = x0; x <= x1; ++x) {
                    BoundingBox box;
                    box.min = Vector3{ static_cast<float>(x) * chunkSize - margin, heightMin, static_cast<float>(z) * chunkSize - margin };
                    box.max = Vector3{ box.min.x + chunkSize + margin * 2.0f, heightMax + maxBladeHeight,
                        box.min.z + chunkSize + margin * 2.0f };
                    const float nearX = (std::max)({ box.min.x - view.position.x, 0.0f, view.position.x - box.max.x });
                    const float nearZ = (std::max)({ box.min.z - view.position.z, 0.0f, view.position.z - box.max.z });
                    const float farX = (std::max)(std::abs(box.min.x - view.position.x), std::abs(box.max.x - view.position.x));
                    const float farZ = (std::max)(std::abs(box.min.z - view.position.z), std::abs(box.max.z - view.position.z));
                    if (nearX * nearX + nearZ * nearZ > outer * outer || farX * farX + farZ * farZ < inner * inner
                        || frustum.IsOutside(box)) {
                        continue;
                    }
                    chunks.push_back(TerrainGrassChunk{ x * TerrainGrassPipeline::kChunkPatches, z * TerrainGrassPipeline::kChunkPatches,
                        static_cast<uint32_t>(level), 0u });
                }
            }
        }
        if (chunks.empty()) {
            return;
        }

        const std::span<const TerrainGrassGpu> materials = surfaceGpu_.GetGrassTable();
        const VertexAnimationParams wind = VertexAnimationParams::Build();
        TerrainGrassConstants grass{};
        for (size_t i = 0; i < frustum.planes.size(); ++i) {
            const Plane& plane = frustum.planes[i];
            grass.frustumPlanes[i][0] = plane.normal.x;
            grass.frustumPlanes[i][1] = plane.normal.y;
            grass.frustumPlanes[i][2] = plane.normal.z;
            grass.frustumPlanes[i][3] = plane.d;
        }
        std::copy(std::begin(levelDistances), std::end(levelDistances), std::begin(grass.levelDistances));
        grass.bladeSpacing = TerrainGrassPipeline::kBladeSpacing;
        grass.maxBladeHeight = maxBladeHeight;
        grass.levelCount = static_cast<uint32_t>(levelCount);
        grass.widthStartDistance = levelDistances[0] * 0.75f;
        grass.translucencyScale = TerrainCVars::GrassTranslucency.Get() ? 1.0f : 0.0f;
        grass.pushRadius = TerrainCVars::GrassPushRadius.Get();
        grass.prevCameraPosition = prevCameraPosition;
        grass.viewWiden = TerrainCVars::GrassViewWiden.Get() ? 1.0f : 0.0f;
        grass.time = wind.time;
        grass.prevTime = wind.prevTime;
        grass.windStrength = wind.windStrength;
        grass.materialCount = static_cast<uint32_t>(materials.size());
        grass.windDirection = wind.windDir;

        UploadRing& ring = graphics_->GetUploadRing();
        const D3D12_GPU_VIRTUAL_ADDRESS grassAddress = ring.AllocateConstants(grass);
        const UploadAllocation materialList = ring.AllocateArray<TerrainGrassGpu>(materials);
        const UploadAllocation chunkList = ring.AllocateArray<TerrainGrassChunk>(chunks);
        if (grassAddress == 0 || !materialList.IsValid() || !chunkList.IsValid()) {
            return;
        }
        ID3D12GraphicsCommandList* const cmdList = context.cmdList;
        grassPipeline_->Bind(cmdList);
        cmdList->SetGraphicsRootConstantBufferView(grassPipeline_->GetTerrainConstantsSlot().index, terrainConstants);
        cmdList->SetGraphicsRootConstantBufferView(grassPipeline_->GetGrassConstantsSlot().index, grassAddress);
        cmdList->SetGraphicsRootDescriptorTable(grassPipeline_->GetHeightMapSlot().index, heightMap_.GetSrvGpu());
        cmdList->SetGraphicsRootDescriptorTable(grassPipeline_->GetControlMapSlot().index, surfaceGpu_.GetControlMap().GetSrvGpu());
        cmdList->SetGraphicsRootDescriptorTable(grassPipeline_->GetColorMapSlot().index, surfaceGpu_.GetColorMap().GetSrvGpu());
        cmdList->SetGraphicsRootShaderResourceView(grassPipeline_->GetMaterialsSlot().index, materialList.gpuAddress);
        cmdList->SetGraphicsRootShaderResourceView(grassPipeline_->GetChunksSlot().index, chunkList.gpuAddress);
        meshList->DispatchMesh(static_cast<UINT>(chunks.size()), 1, 1);
    }
}
