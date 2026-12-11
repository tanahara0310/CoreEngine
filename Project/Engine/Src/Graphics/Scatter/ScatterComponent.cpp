#include "pch.h"
#include "ScatterComponent.h"

#include "Camera/View/ViewInfo.h"
#include "EngineSystem/PlaybackState.h"
#include "Collision/ColliderComponent.h"
#include "GameObject/Component/Core/ComponentFactory.h"
#include "GameObject/Component/Core/ComponentService.h"
#include "GameObject/Component/Transform/TransformComponent.h"
#include "GameObject/GameObject.h"
#include "GameObject/GameObjectManager.h"
#include "Graphics/Asset/AssetRef.h"
#include "Graphics/Model/Model.h"
#include "Graphics/Model/ModelManager.h"
#include "Graphics/Model/ModelResource.h"
#include "Graphics/Render/Model/BaseModelRenderer.h"
#include "Graphics/Render/Model/ModelBindings.h"
#include "Graphics/Render/Model/ModelDrawPacket.h"
#include "Graphics/Render/Pass/RenderPass.h"
#include "Graphics/Render/RenderOptimizationSettings.h"
#include "Graphics/RHI/Barrier/BarrierBatch.h"
#include "Graphics/RHI/Command/DeferredReleaseQueue.h"
#include "Graphics/RHI/Command/UploadContext.h"
#include "Graphics/RHI/Debug/GpuStageScope.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RHI/Resource/ResourceFactory.h"
#include "Graphics/RHI/Resource/UploadRing.h"
#include "Graphics/Scatter/ScatterCVars.h"
#include "Graphics/Scatter/ScatterCollisionMesh.h"
#include "Graphics/Scatter/ScatterGpu.h"
#include "Graphics/Scatter/ScatterPlacement.h"
#include "Graphics/Scatter/ScatterRenderPipeline.h"
#include "Graphics/Shader/ShaderProgram.h"
#include "Graphics/Terrain/TerrainComponent.h"
#include "Graphics/Terrain/TerrainHeightfield.h"
#include "Math/Frustum.h"
#include "Reflection/PropertySerializer.h"
#include "Utility/FrameRate/Time.h"
#include "Utility/Hash/Fnv1a.h"
#include "Utility/JsonManager/JsonManager.h"
#include "Utility/Logger/Logger.h"
#include "Utility/Path/ProjectPaths.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <exception>
#include <execution>
#include <filesystem>
#include <format>
#include <map>
#include <numeric>

REFLECT_REGISTER(CoreEngine::ScatterComponent)
COMPONENT_REGISTER(CoreEngine::ScatterComponent)

namespace CoreEngine
{
    namespace
    {
        constexpr const char* kTypesKey = "types";
        constexpr const char* kAssetKey = "asset";
        constexpr const char* kVersionKey = "version";

        /// @brief `.scatter` の綴りを `.scatterdata` の綴りにする
        std::string ToDataPath(const std::string& assetPath)
        {
            std::filesystem::path path(assetPath);
            path.replace_extension(".scatterdata");
            return path.generic_string();
        }

        bool CanWriteAsset()
        {
#ifdef CORE_EDITOR
            return PlaybackStateManager::GetInstance().IsEditing();
#else
            return false;
#endif
        }
    }

    ScatterComponent::ScatterComponent() = default;

    ScatterComponent::~ScatterComponent()
    {
        GBufferDrawers::Remove(this);
        ReleaseGpu();
    }

    void ScatterComponent::Awake()
    {
        graphics_ = FindService<GraphicsCore>(*this);
        modelManager_ = FindService<ModelManager>(*this);
        shaders_ = FindService<ShaderProgramCache>(*this);
        awake_ = true;
        LoadFromAsset();
        Refresh();
    }

    void ScatterComponent::OnEnable()
    {
        if (!registered_) {
            GBufferDrawers::Add(this);
            registered_ = true;
        }
        SetCollisionActive(true);
        if (placed_) {
            UpdateGrassExclusions(true);
        }
    }

    void ScatterComponent::OnDisable()
    {
        if (registered_) {
            GBufferDrawers::Remove(this);
            registered_ = false;
        }
        SetCollisionActive(false);
        UpdateGrassExclusions(false);
    }

    void ScatterComponent::OnDestroy()
    {
        if (registered_) {
            GBufferDrawers::Remove(this);
            registered_ = false;
        }
        DestroyCollision();
        UpdateGrassExclusions(false);
        collisionKey_ = 0;
        grassKey_ = 0;
        ReleaseGpu();
        drawables_.clear();
        commands_.clear();
        instances_.clear();
        manual_.clear();
        excludedSeeds_.clear();
        stored_ = {};
        storedValid_ = false;
        pipeline_.reset();
        placedTerrain_ = nullptr;
        placed_ = false;
        awake_ = false;
    }

    void ScatterComponent::OnPropertyChanged(const Reflection::PropertyDescriptor& property)
    {
        if (!awake_) {
            return;
        }
        if (property.type == Reflection::PropertyType::AssetRef) {
            LoadFromAsset();
            Refresh();
            return;
        }
        placementDirty_ = true;
        assetDirty_ = true;
        Refresh();
    }

    void ScatterComponent::SaveTypesToJson(json& parameters) const
    {
        json types = json::array();
        for (const ScatterType& type : types_) {
            types.push_back(type.ToJson());
        }
        parameters[kTypesKey] = std::move(types);
    }

    void ScatterComponent::LoadTypesFromJson(const json& parameters)
    {
        const auto it = parameters.find(kTypesKey);
        if (it == parameters.end() || !it->is_array()) {
            return;
        }
        types_.clear();
        for (const json& node : *it) {
            if (types_.size() >= kMaxTypes) {
                break;
            }
            types_.push_back(ScatterType::FromJson(node));
        }
        modelsDirty_ = true;
        placementDirty_ = true;
        if (awake_ && !loadingAsset_) {
            assetDirty_ = true;
            Refresh();
        }
    }

    void ScatterComponent::OnTypesEdited()
    {
        if (types_.size() > kMaxTypes) {
            types_.resize(kMaxTypes);
        }
        for (ScatterType& type : types_) {
            type = type.Clamped();
        }
        modelsDirty_ = true;
        placementDirty_ = true;
        assetDirty_ = true;
        Refresh();
    }

    void ScatterComponent::Regenerate()
    {
        storedValid_ = false;
        stored_ = {};
        placementDirty_ = true;
        forcePlace_ = true;
        Refresh();
    }

    TerrainComponent* ScatterComponent::FindTerrain() const
    {
        return Sibling<TerrainComponent>();
    }

    void ScatterComponent::LoadFromAsset()
    {
        placed_ = false;
        storedValid_ = false;
        stored_ = {};
        excludedSeeds_.clear();
        manual_.clear();
        placementDirty_ = true;
        if (!asset_.IsSet()) {
            return;
        }
        const std::string path = asset_.GetPath();
        if (const Reflection::TypeDescriptor* const descriptor = GetTypeDescriptor()) {
            json document = JsonManager::GetInstance().LoadJson(path);
            if (document.is_object()) {
                document.erase(kAssetKey);
                document.erase(kVersionKey);
                loadingAsset_ = true;
                Reflection::PropertySerializer::Load(*descriptor, this, document);
                LoadTypesFromJson(document);
                loadingAsset_ = false;
            } else {
                Logger::GetInstance().Warnf(LogCategory::Graphics, "大量配置: 配置の資産を読めません: {}", path);
            }
        }
        if (ScatterDataFile::Read(ProjectPaths::Resolve(ToDataPath(path)), stored_)) {
            storedValid_ = true;
            excludedSeeds_ = stored_.excludedSeeds;
            manual_ = stored_.manual;
        }
        assetDirty_ = false;
    }

    bool ScatterComponent::CreateAsset(const std::string& assetPath)
    {
        if (!WriteAsset(assetPath)) {
            return false;
        }
        asset_.SetPath(assetPath);
        assetDirty_ = false;
        return true;
    }

    bool ScatterComponent::WriteAsset(const std::string& assetPath) const
    {
        const Reflection::TypeDescriptor* const descriptor = GetTypeDescriptor();
        if (!descriptor) {
            return false;
        }
        json document = json::object();
        Reflection::PropertySerializer::Save(*descriptor, this, document);
        SaveTypesToJson(document);
        document.erase(kAssetKey);
        document[kVersionKey] = descriptor->version;
        if (!JsonManager::GetInstance().SaveJson(assetPath, document)) {
            return false;
        }
        return WriteData(assetPath);
    }

    bool ScatterComponent::WriteData(const std::string& assetPath) const
    {
        ScatterData data;
        data.inputHash = inputHash_;
        data.instances.assign(instances_.begin(), instances_.begin() + static_cast<ptrdiff_t>((std::min)(generatedCount_, instances_.size())));
        data.excludedSeeds = excludedSeeds_;
        data.manual = manual_;
        return ScatterDataFile::Write(ProjectPaths::Resolve(ToDataPath(assetPath)), data);
    }

    static_assert(ScatterComponent::kMaxLods == SubMeshData::kMaxLodCount);

    void ScatterComponent::LoadModels()
    {
        drawables_.clear();
        commands_.clear();
        typeFirstDrawable_.assign(types_.size(), 0);
        typeDrawableCount_.assign(types_.size(), 0);
        bucketCount_ = 0;
        missingModels_ = 0;
        ++layoutRevision_;
        visibleByType_.clear();
        if (!modelManager_) {
            return;
        }

        Logger& log = Logger::GetInstance();
        for (size_t t = 0; t < types_.size(); ++t) {
            typeFirstDrawable_[t] = static_cast<uint32_t>(drawables_.size());
            for (const std::string& path : types_[t].models) {
                if (path.empty()) {
                    continue;
                }
                Drawable drawable;
                drawable.type = static_cast<uint32_t>(t);
                drawable.path = path;
                if (!FindAssetInfo(path, AssetType::Model)) {
                    ++missingModels_;
                    log.Warnf(LogCategory::Graphics, "大量配置: モデル {} が見つからないので置きません", path);
                    continue;
                }
                try {
                    drawable.model = modelManager_->CreateStaticModel(path);
                }
                catch (const std::exception& e) {
                    ++missingModels_;
                    log.Warnf(LogCategory::Graphics, "大量配置: モデル {} を読めません: {}", path, e.what());
                    continue;
                }
                drawable.resource = drawable.model ? drawable.model->GetModelResource() : nullptr;
                if (!drawable.resource || drawable.resource->GetSubMeshes().empty()) {
                    ++missingModels_;
                    continue;
                }
                const BoundingBox bounds = drawable.resource->GetLocalBoundingBox();
                drawable.boundsCenter = (bounds.min + bounds.max) * 0.5f;
                const Vector3 half = (bounds.max - bounds.min) * 0.5f;
                drawable.boundsRadius = std::sqrt(half.x * half.x + half.y * half.y + half.z * half.z);
                drawable.lodCount = 1;
                for (const SubMeshData& subMesh : drawable.resource->GetSubMeshes()) {
                    drawable.lodCount = (std::max)(drawable.lodCount, subMesh.lodCount);
                }
                drawable.lodCount = (std::min)(drawable.lodCount, SubMeshData::kMaxLodCount);
                drawable.firstBucket = bucketCount_;
                bucketCount_ += drawable.lodCount;

                const uint32_t index = static_cast<uint32_t>(drawables_.size());
                const uint32_t subMeshCount = static_cast<uint32_t>(drawable.resource->GetSubMeshes().size());
                for (uint32_t lod = 0; lod < drawable.lodCount; ++lod) {
                    for (uint32_t subMesh = 0; subMesh < subMeshCount; ++subMesh) {
                        commands_.push_back(DrawCommand{ index, lod, subMesh });
                    }
                }
                drawables_.push_back(std::move(drawable));
                ++typeDrawableCount_[t];
            }
        }
    }

    void ScatterComponent::Refresh()
    {
        if (!awake_) {
            return;
        }
        if (modelsDirty_) {
            modelsDirty_ = false;
            placementDirty_ = true;
            LoadModels();
        }
        const GameObject* const owner = GetOwner();
        if (!owner) {
            return;
        }
        const TerrainComponent* const terrain = FindTerrain();
        const Vector3 origin = owner->GetWorldPosition();
        const uint64_t revision = terrain ? terrain->GetRevision() : 0;
        const bool moved = origin.x != placedOrigin_.x || origin.y != placedOrigin_.y || origin.z != placedOrigin_.z;
        if (!placementDirty_ && !moved && terrain == placedTerrain_ && revision == placedRevision_ && areaSize_ == placedAreaSize_) {
            return;
        }

        ScatterGround ground;
        ground.center = origin;
        ground.size = areaSize_;
        if (terrain) {
            // 地形の高さが読めるまで待つ
            const TerrainHeightfield* const field = terrain->GetHeightfield();
            if (!field || !field->IsValid()) {
                return;
            }
            ground.field = field;
            ground.size = terrain->GetSizeMeters();
            ground.surface = &terrain->GetSurfaceMaps();
            ground.concavityRadius = terrain->GetSettings().concavityRadius;
        }
        placementDirty_ = false;
        placedOrigin_ = origin;
        placedTerrain_ = terrain;
        placedRevision_ = revision;
        placedAreaSize_ = areaSize_;
        Place(ground);
        BuildChunkRanges();

        // 記録・当たりの形・草を刈る半径が変わったときだけ、当たりと草を作り直す
        uint64_t instancesHash = Fnv1a::kOffsetBasis;
        Fnv1a::MixBytes(instancesHash, instances_.data(), instances_.size() * sizeof(ScatterInstance));
        uint64_t collisionKey = instancesHash;
        uint64_t grassKey = instancesHash;
        Fnv1a::MixValue(collisionKey, origin);
        for (const ScatterType& type : types_) {
            Fnv1a::MixValue(collisionKey, type.collision);
            Fnv1a::MixValue(grassKey, type.clearGrassRadius);
        }
        for (const Drawable& drawable : drawables_) {
            Fnv1a::MixValue(collisionKey, drawable.resource);
        }
        if (collisionKey != collisionKey_) {
            collisionKey_ = collisionKey;
            RebuildCollision();
        }
        if (grassKey != grassKey_) {
            grassKey_ = grassKey;
            UpdateGrassExclusions(IsActiveAndEnabled());
        }
    }

    void ScatterComponent::RebuildCollision()
    {
        DestroyCollision();
        GameObject* const owner = GetOwner();
        GameObjectManager* const manager = owner ? owner->GetObjectManager() : nullptr;
        if (!manager) {
            return;
        }

        // 種類の中のモデルごとの当たりの形
        std::vector<ScatterCollisionTemplate> shapes(drawables_.size());
        bool any = false;
        for (size_t d = 0; d < drawables_.size(); ++d) {
            const Drawable& drawable = drawables_[d];
            if (drawable.type >= types_.size() || !drawable.resource || !drawable.resource->IsLoaded()) {
                continue;
            }
            const ScatterCollision kind = types_[drawable.type].collision;
            if (kind == ScatterCollision::None) {
                continue;
            }
            shapes[d] = BuildScatterCollisionTemplate(drawable.resource->GetModelData(),
                drawable.resource->GetLocalBoundingBox(), kind);
            any |= !shapes[d].IsEmpty();
        }
        if (!any) {
            return;
        }

        // 当たりのある個体を当たりの区画ごとに分ける
        const auto startTime = std::chrono::steady_clock::now();
        std::map<std::pair<int64_t, int64_t>, std::vector<uint32_t>> groups;
        for (uint32_t i = 0; i < static_cast<uint32_t>(instances_.size()); ++i) {
            const ScatterInstance& instance = instances_[i];
            const Drawable* const drawable = FindDrawable(instance);
            if (!drawable || shapes[static_cast<size_t>(drawable - drawables_.data())].IsEmpty()) {
                continue;
            }
            groups[{ static_cast<int64_t>(std::floor(instance.position.x / kCollisionChunkSize)),
                static_cast<int64_t>(std::floor(instance.position.z / kCollisionChunkSize)) }].push_back(i);
        }
        std::vector<const std::vector<uint32_t>*> members;
        std::vector<std::pair<int64_t, int64_t>> keys;
        for (const auto& [key, indices] : groups) {
            keys.push_back(key);
            members.push_back(&indices);
        }

        // 区画ごとの三角形の集まりを並列に作る（頂点は大量配置のオブジェクトの位置から測る）
        const Vector3 origin = owner->GetWorldPosition();
        std::vector<std::shared_ptr<const Geometry::TriangleMesh>> meshes(members.size());
        std::vector<uint32_t> order(members.size());
        std::iota(order.begin(), order.end(), 0u);
        std::for_each(std::execution::par, order.begin(), order.end(), [&](uint32_t c) {
            Geometry::TriangleMeshInput input;
            for (const uint32_t i : *members[c]) {
                const ScatterInstance& instance = instances_[i];
                const Drawable* const drawable = FindDrawable(instance);
                if (!drawable) {
                    continue;
                }
                const ScatterCollisionTemplate& shape = shapes[static_cast<size_t>(drawable - drawables_.data())];
                if (!shape.IsEmpty()) {
                    AppendScatterCollision(input, shape, instance.BuildWorldMatrix(), origin);
                }
            }
            if (!input.indices.empty()) {
                meshes[c] = Geometry::TriangleMesh::Build(input);
            }
        });

        TransformComponent* const parent = owner->GetComponent<TransformComponent>();
        const bool active = IsActiveAndEnabled();
        for (size_t c = 0; c < meshes.size(); ++c) {
            if (!meshes[c]) {
                continue;
            }
            auto object = std::make_unique<GameObject>();
            object->SetName(std::format("ScatterCollision_{}_{}", keys[c].first, keys[c].second));
            GameObject* const chunk = manager->AddObject(std::move(object));
            if (!chunk) {
                continue;
            }
            chunk->SetSerializeEnabled(false);
            if (auto* transform = chunk->GetOrAddComponent<TransformComponent>()) {
                transform->SetParent(parent);
                transform->SetTranslate({ 0.0f, 0.0f, 0.0f });
            }
            chunk->GetOrAddComponent<ColliderComponent>()->AddTriangleMesh(meshes[c]);
            chunk->DispatchComponentStart();
            if (!active) {
                chunk->SetActive(false);
            }
            collisionChunks_.push_back(chunk->GetObjectId());
            collisionTriangleCount_ += meshes[c]->Stats().triangles;
        }
        const double milliseconds =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startTime).count();
        Logger::GetInstance().Infof(LogCategory::Graphics, "大量配置: 当たりを {} 区画・{} 三角形に束ねました（{:.1f}ms）",
            collisionChunks_.size(), collisionTriangleCount_, milliseconds);
    }

    void ScatterComponent::DestroyCollision()
    {
        const GameObject* const owner = GetOwner();
        GameObjectManager* const manager = owner ? owner->GetObjectManager() : nullptr;
        for (const ObjectId chunk : collisionChunks_) {
            if (GameObject* const object = manager ? manager->FindObject(chunk) : nullptr) {
                object->Destroy();
            }
        }
        collisionChunks_.clear();
        collisionTriangleCount_ = 0;
    }

    void ScatterComponent::SetCollisionActive(bool active)
    {
        const GameObject* const owner = GetOwner();
        GameObjectManager* const manager = owner ? owner->GetObjectManager() : nullptr;
        if (!manager) {
            return;
        }
        for (const ObjectId chunk : collisionChunks_) {
            if (GameObject* const object = manager->FindObject(chunk)) {
                object->SetActive(active);
            }
        }
    }

    void ScatterComponent::UpdateGrassExclusions(bool active)
    {
        TerrainComponent* const terrain = FindTerrain();
        if (!terrain) {
            return;
        }
        std::vector<TerrainComponent::GrassExclusion> circles;
        grassCleared_ = ScatterCVars::ClearGrass.Get();
        if (active && grassCleared_) {
            for (const ScatterInstance& instance : instances_) {
                const uint32_t type = instance.GetType();
                if (type < types_.size() && types_[type].clearGrassRadius > 0.0f) {
                    circles.push_back({ instance.position.x, instance.position.z,
                        types_[type].clearGrassRadius * instance.scale });
                }
            }
        }
        terrain->SetGrassExclusions(this, std::move(circles));
    }

    const ScatterComponent::Drawable* ScatterComponent::FindDrawable(const ScatterInstance& instance) const
    {
        const uint32_t type = instance.GetType();
        if (type >= typeDrawableCount_.size() || typeDrawableCount_[type] == 0) {
            return nullptr;
        }
        const uint32_t variant = (std::min)(instance.GetVariant(), typeDrawableCount_[type] - 1);
        const uint32_t index = typeFirstDrawable_[type] + variant;
        return index < drawables_.size() ? &drawables_[index] : nullptr;
    }

    void ScatterComponent::BuildChunkRanges()
    {
        chunkRanges_.clear();
        const auto chunkKey = [](const Vector3& position) {
            return std::pair{ static_cast<int64_t>(std::floor(position.x / kChunkSize)),
                static_cast<int64_t>(std::floor(position.z / kChunkSize)) };
        };
        const uint32_t count = static_cast<uint32_t>(instances_.size());
        uint32_t begin = 0;
        while (begin < count) {
            const auto key = chunkKey(instances_[begin].position);
            uint32_t end = begin + 1;
            while (end < count && chunkKey(instances_[end].position) == key) {
                ++end;
            }
            Vector3 lo = instances_[begin].position;
            Vector3 hi = lo;
            for (uint32_t i = begin; i < end; ++i) {
                const Vector3& p = instances_[i].position;
                lo = { (std::min)(lo.x, p.x), (std::min)(lo.y, p.y), (std::min)(lo.z, p.z) };
                hi = { (std::max)(hi.x, p.x), (std::max)(hi.y, p.y), (std::max)(hi.z, p.z) };
            }
            ChunkRange range;
            range.center = (lo + hi) * 0.5f;
            range.begin = begin;
            range.end = end;
            for (uint32_t i = begin; i < end; ++i) {
                const ScatterInstance& instance = instances_[i];
                const Drawable* const drawable = FindDrawable(instance);
                const float extent = drawable ? (Length(drawable->boundsCenter) + drawable->boundsRadius) * instance.scale : 0.0f;
                range.radius = (std::max)(range.radius, Length(instance.position - range.center) + extent);
            }
            chunkRanges_.push_back(range);
            begin = end;
        }
    }

    void ScatterComponent::ForEachShadowCaster(const Vector3& cameraPosition, float distance,
        const std::function<void(const Model&, const Matrix4x4&)>& fn) const
    {
        if (!ScatterCVars::Enabled.Get() || !IsActiveAndEnabled() || distance <= 0.0f) {
            return;
        }
        for (const ChunkRange& range : chunkRanges_) {
            if (Length(range.center - cameraPosition) - range.radius > distance) {
                continue;
            }
            for (uint32_t i = range.begin; i < range.end; ++i) {
                const ScatterInstance& instance = instances_[i];
                const uint32_t type = instance.GetType();
                if (type >= types_.size() || !types_[type].castShadow) {
                    continue;
                }
                const Drawable* const drawable = FindDrawable(instance);
                if (!drawable || !drawable->model) {
                    continue;
                }
                const float extent = (Length(drawable->boundsCenter) + drawable->boundsRadius) * instance.scale;
                if (Length(instance.position - cameraPosition) - extent > distance) {
                    continue;
                }
                fn(*drawable->model, instance.BuildWorldMatrix());
            }
        }
    }

    void ScatterComponent::Place(const ScatterGround& ground)
    {
        const ScatterPlacementSettings settings{ kChunkSize, kMaxInstances };
        const uint64_t hash = ComputeScatterInputHash(types_, typeDrawableCount_, ground, settings);
        if (placed_ && !forcePlace_ && hash == inputHash_) {
            // 置き方の入力が変わっていなければ、置いた記録はそのまま使う
            if (asset_.IsSet() && CanWriteAsset() && assetDirty_) {
                WriteAsset(asset_.GetPath());
            }
            assetDirty_ = false;
            return;
        }
        inputHash_ = hash;
        placed_ = true;
        forcePlace_ = false;
        warnings_.clear();
        instances_.clear();
        instancesDirty_ = true;

        bool generated = false;
        if (storedValid_ && stored_.inputHash == inputHash_) {
            instances_ = std::move(stored_.instances);
        } else {
            const auto start = std::chrono::steady_clock::now();
            instances_ = PlaceScatter(types_, typeDrawableCount_, ground, excludedSeeds_, settings, &warnings_);
            generated = true;
            const double milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            Logger::GetInstance().Infof(LogCategory::Graphics, "大量配置: 規則で {} 個を置きました（種類 {}・{:.1f}ms）", instances_.size(),
                types_.size(), milliseconds);
        }
        stored_ = {};
        storedValid_ = false;
        generatedCount_ = instances_.size();
        for (const ScatterInstance& instance : manual_) {
            if (instance.GetType() < typeDrawableCount_.size() && typeDrawableCount_[instance.GetType()] > 0) {
                instances_.push_back(instance);
            }
        }
        placedByType_.assign(types_.size(), 0);
        for (const ScatterInstance& instance : instances_) {
            if (instance.GetType() < placedByType_.size()) {
                ++placedByType_[instance.GetType()];
            }
        }
        for (const std::string& warning : warnings_) {
            Logger::GetInstance().Warnf(LogCategory::Graphics, "大量配置: {}", warning);
        }

        if (asset_.IsSet() && CanWriteAsset()) {
            if (assetDirty_) {
                WriteAsset(asset_.GetPath());
            } else if (generated) {
                WriteData(asset_.GetPath());
            }
        }
        assetDirty_ = false;
    }

    void ScatterComponent::UploadInstances()
    {
        instancesDirty_ = false;
        if (instanceBuffer_) {
            graphics_->DeferredRelease().PushForCurrentFrame(std::move(instanceBuffer_));
        }
        if (instances_.empty()) {
            return;
        }
        const uint64_t bytes = static_cast<uint64_t>(instances_.size()) * sizeof(ScatterInstance);
        ID3D12Device* const device = graphics_->GetDevice();
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        const D3D12_RESOURCE_DESC desc = ResourceFactory::MakeBufferDesc(bytes);
        if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON,
                nullptr, IID_PPV_ARGS(&instanceBuffer_)))) {
            Logger::GetInstance().Warnf(LogCategory::Graphics, "大量配置: 記録のバッファ（{} バイト）を作れません", bytes);
            return;
        }
        instanceBuffer_->SetName(L"ScatterInstances");

        // 中身は別のコマンドリストで写す（バッファは COMMON から暗黙に写し先・読み先へ移る）
        UploadContext* const upload = graphics_->GetUploadContext();
        Microsoft::WRL::ComPtr<ID3D12Resource> staging = ResourceFactory::CreateStaticBufferFromBytes(device, instances_.data(), bytes);
        if (!upload || !staging) {
            instanceBuffer_.Reset();
            return;
        }
        UploadContext::ScopedRecording recording = upload->BeginRecording();
        if (!recording.IsValid()) {
            instanceBuffer_.Reset();
            return;
        }
        recording.List()->CopyBufferRegion(instanceBuffer_.Get(), 0, staging.Get(), 0, bytes);
        recording.KeepAlive(std::move(staging));
    }

    bool ScatterComponent::EnsureUavBuffer(GpuResource& buffer, uint64_t bytes, D3D12_RESOURCE_STATES state, const wchar_t* name)
    {
        bytes = (std::max)(bytes, uint64_t{ 16 });
        if (buffer.IsValid() && buffer.Desc().Width >= bytes) {
            return true;
        }
        ReleaseBuffer(buffer);
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        const D3D12_RESOURCE_DESC desc = ResourceFactory::MakeBufferDesc(bytes, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        Microsoft::WRL::ComPtr<ID3D12Resource> resource;
        if (FAILED(graphics_->GetDevice()->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr,
                IID_PPV_ARGS(&resource)))) {
            Logger::GetInstance().Warnf(LogCategory::Graphics, "大量配置: GPU のバッファ（{} バイト）を作れません", bytes);
            return false;
        }
        resource->SetName(name);
        buffer.Reset(std::move(resource), state);
        return true;
    }

    bool ScatterComponent::EnsureBuffers(uint32_t bucketCount, uint32_t commandCount)
    {
        const uint32_t instanceCount = static_cast<uint32_t>(instances_.size());
        const uint32_t capacity = (std::min)(instanceCount, static_cast<uint32_t>((std::max)(ScatterCVars::MaxVisible.Get(), 1)));
        if (matrixCapacity_ != capacity) {
            ReleaseBuffer(matrices_);
            matrixCapacity_ = capacity;
        }
        return EnsureUavBuffer(counts_, uint64_t{ bucketCount } * sizeof(uint32_t), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, L"ScatterCounts")
            && EnsureUavBuffer(offsets_, uint64_t{ bucketCount } * sizeof(uint32_t), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, L"ScatterOffsets")
            && EnsureUavBuffer(visible_, uint64_t{ instanceCount } * sizeof(uint32_t) * 2, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, L"ScatterVisible")
            && EnsureUavBuffer(args_, uint64_t{ commandCount } * ScatterRenderPipeline::kArgsStride, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, L"ScatterArgs")
            && EnsureUavBuffer(matrices_, uint64_t{ capacity } * ScatterRenderPipeline::kMatrixBytes, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, L"ScatterMatrices");
    }

    void ScatterComponent::ReleaseBuffer(GpuResource& buffer)
    {
        if (!buffer.IsValid()) {
            return;
        }
        Microsoft::WRL::ComPtr<ID3D12Resource> resource = buffer.Get();
        buffer.Release();
        if (graphics_) {
            graphics_->DeferredRelease().PushForCurrentFrame(std::move(resource));
        }
    }

    void ScatterComponent::ReleaseGpu()
    {
        if (graphics_ && instanceBuffer_) {
            graphics_->DeferredRelease().PushForCurrentFrame(std::move(instanceBuffer_));
        }
        instanceBuffer_.Reset();
        ReleaseBuffer(counts_);
        ReleaseBuffer(offsets_);
        ReleaseBuffer(visible_);
        ReleaseBuffer(args_);
        ReleaseBuffer(matrices_);
        matrixCapacity_ = 0;
        instancesDirty_ = true;
        if (visibleReadbackReady_) {
            for (uint32_t slot = 0; slot < kMaxFramesInFlight; ++slot) {
                Microsoft::WRL::ComPtr<ID3D12Resource> buffer = visibleReadback_.Buffer(slot);
                if (graphics_ && buffer) {
                    graphics_->DeferredRelease().PushForCurrentFrame(std::move(buffer));
                }
            }
            visibleReadback_.Release();
            visibleReadbackReady_ = false;
        }
        visibleByType_.clear();
    }

    void ScatterComponent::CopyVisibleCounts(ID3D12GraphicsCommandList* cmdList)
    {
        if (visibleReadbackFailed_ || bucketCount_ == 0) {
            return;
        }
        if (!visibleReadbackReady_) {
            if (!visibleReadback_.Create(graphics_->GetDevice(), size_t{ kMaxVisibleStatsBuckets } * sizeof(uint32_t))) {
                visibleReadbackFailed_ = true;
                return;
            }
            visibleReadbackReady_ = true;
        }
        const FrameSync& sync = graphics_->Frame();
        const uint32_t slot = sync.FrameIndex();
        const uint32_t count = (std::min)(bucketCount_, kMaxVisibleStatsBuckets);
        Barrier::Transition(cmdList, counts_, D3D12_RESOURCE_STATE_COPY_SOURCE);
        cmdList->CopyBufferRegion(visibleReadback_.Buffer(slot), 0, counts_.Get(), 0, uint64_t{ count } * sizeof(uint32_t));
        Barrier::Transition(cmdList, counts_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        visibleReadback_.Meta(slot) = VisibleStatsMeta{ layoutRevision_, count };
        visibleReadback_.MarkSubmitted(slot, sync);
    }

    void ScatterComponent::ReadVisibleCounts()
    {
        if (!visibleReadbackReady_) {
            return;
        }
        const FrameSync& sync = graphics_->Frame();
        std::vector<uint32_t> counts;
        // 古い枠から読み、いちばん新しい数を残す
        visibleReadback_.ForEachOldestFirst(sync, [&](uint32_t slot) {
            if (!visibleReadback_.TryTakeCompleted(slot, sync)) {
                return;
            }
            const VisibleStatsMeta meta = visibleReadback_.Meta(slot);
            if (meta.layoutRevision != layoutRevision_ || meta.bucketCount == 0) {
                return;
            }
            counts.resize(meta.bucketCount);
            const bool read = visibleReadback_.Read(slot, counts.size() * sizeof(uint32_t), [&counts](const void* mapped) {
                std::memcpy(counts.data(), mapped, counts.size() * sizeof(uint32_t));
            });
            if (!read) {
                return;
            }
            visibleByType_.assign(types_.size(), {});
            for (const Drawable& drawable : drawables_) {
                for (uint32_t lod = 0; lod < drawable.lodCount && lod < kMaxLods; ++lod) {
                    const uint32_t bucket = drawable.firstBucket + lod;
                    if (bucket < counts.size() && drawable.type < visibleByType_.size()) {
                        visibleByType_[drawable.type][lod] += counts[bucket];
                    }
                }
            }
        });
    }

    void ScatterComponent::DrawGBuffer(const RenderContext& context)
    {
        if (!ScatterCVars::Enabled.Get() || !IsActiveAndEnabled() || !graphics_ || !modelManager_ || !context.frameViews) {
            return;
        }
        Refresh();
        if (placed_ && ScatterCVars::ClearGrass.Get() != grassCleared_) {
            UpdateGrassExclusions(true);
        }
        if (drawables_.empty() || commands_.empty() || instances_.empty()) {
            return;
        }
        const ViewInfo& view = context.frameViews->Get(context.viewSettings.viewType);
        if (!view.isValid) {
            return;
        }
        BaseModelRenderer* const renderer = modelManager_->GetRenderContext().modelRenderer;
        if (!renderer) {
            return;
        }
        if (!pipeline_) {
            if (pipelineFailed_ || !shaders_) {
                return;
            }
            pipeline_ = ScatterRenderPipeline::Acquire(*graphics_, *shaders_);
            if (!pipeline_) {
                pipelineFailed_ = true;
                Logger::GetInstance().Warnf(LogCategory::Graphics, "大量配置: 見える個体を選ぶ CS を作れないので描きません");
                return;
            }
        }
        const RootSlot matrixSlot = renderer->GetGBufferBindings()[ModelBind::gInstanceData];
        if (matrixSlot.kind != RootSlotKind::RootSRV) {
            return;
        }
        ID3D12CommandSignature* const signature = pipeline_->GetDrawSignature(renderer->GetGBufferRootSignature(), matrixSlot.index);
        if (!signature) {
            return;
        }

        if (instancesDirty_ || !instanceBuffer_) {
            UploadInstances();
        }
        const uint32_t commandCount = static_cast<uint32_t>(commands_.size());
        if (!instanceBuffer_ || !EnsureBuffers(bucketCount_, commandCount)) {
            return;
        }

        // 前のフレームのビュー射影は、ちょうど 1 フレーム前に Game ビューを描いたときだけ使う
        const bool isGameView = context.viewSettings.viewType == RenderViewType::GameView;
        const uint64_t frame = Time::FrameCount();
        if (isGameView) {
            ReadVisibleCounts();
        }
        const bool hasPrevious = isGameView && prevViewFrame_ + 1 == frame;
        ScatterParamsGpu params{};
        params.viewProjection = view.viewProjection;
        params.prevViewProjection = hasPrevious ? prevViewProjection_ : view.viewProjection;
        if (isGameView) {
            prevViewProjection_ = view.viewProjection;
            prevViewFrame_ = frame;
        }
        Frustum frustum;
        frustum.ExtractFromMatrix(view.viewProjection);
        for (size_t i = 0; i < frustum.planes.size() && i < std::size(params.frustumPlanes); ++i) {
            const Plane& plane = frustum.planes[i];
            params.frustumPlanes[i] = Vector4{ plane.normal.x, plane.normal.y, plane.normal.z, plane.d };
        }
        const RenderOptimizationSettings& optimization = RenderOptimizationSettings::Get();
        params.cameraPosition = view.position;
        params.projectionScale = view.projection.m[1][1];
        params.forcedLod = optimization.forcedLodIndex >= 0 ? optimization.forcedLodIndex : (optimization.lodEnabled ? -1 : -2);
        params.frustumCulling = optimization.frustumCullingEnabled ? 1u : 0u;
        params.instanceCount = static_cast<uint32_t>(instances_.size());
        params.bucketCount = bucketCount_;
        params.commandCount = commandCount;
        params.capacity = matrixCapacity_;
        const D3D12_GPU_VIRTUAL_ADDRESS matrixAddress = matrices_.GpuAddress();
        params.matrixAddressLow = static_cast<uint32_t>(matrixAddress & 0xFFFFFFFFull);
        params.matrixAddressHigh = static_cast<uint32_t>(matrixAddress >> 32);

        const float distanceScale = (std::max)(ScatterCVars::DistanceScale.Get(), 0.01f);
        std::vector<ScatterTypeGpu> types(types_.size());
        for (size_t t = 0; t < types_.size(); ++t) {
            types[t].firstDrawable = typeFirstDrawable_[t];
            types[t].drawableCount = typeDrawableCount_[t];
            types[t].drawDistance = types_[t].drawDistance * distanceScale;
            types[t].minCoverage = types_[t].minScreenSize * 0.01f / distanceScale;
            types[t].lod1Coverage = types_[t].lod1ScreenSize * 0.01f / distanceScale;
            types[t].lod2Coverage = types_[t].lod2ScreenSize * 0.01f / distanceScale;
        }
        std::vector<ScatterDrawableGpu> drawables(drawables_.size());
        for (size_t d = 0; d < drawables_.size(); ++d) {
            drawables[d].boundsCenter = drawables_[d].boundsCenter;
            drawables[d].boundsRadius = drawables_[d].boundsRadius;
            drawables[d].firstBucket = drawables_[d].firstBucket;
            drawables[d].lodCount = drawables_[d].lodCount;
        }
        std::vector<ScatterCommandGpu> commands(commands_.size());
        for (size_t c = 0; c < commands_.size(); ++c) {
            const DrawCommand& command = commands_[c];
            const Drawable& drawable = drawables_[command.drawable];
            const SubMeshLodRange& range = drawable.resource->GetSubMeshes()[command.subMesh].GetLod(command.lod);
            commands[c].bucket = drawable.firstBucket + command.lod;
            commands[c].indexCount = range.indexCount;
            commands[c].startIndex = range.startIndex;
        }

        UploadRing& ring = graphics_->GetUploadRing();
        ScatterRenderPipeline::DispatchInput input;
        input.params = ring.AllocateConstants(params);
        const UploadAllocation typeList = ring.AllocateArray<ScatterTypeGpu>(types);
        const UploadAllocation drawableList = ring.AllocateArray<ScatterDrawableGpu>(drawables);
        const UploadAllocation commandList = ring.AllocateArray<ScatterCommandGpu>(commands);
        if (input.params == 0 || !typeList.IsValid() || !drawableList.IsValid() || !commandList.IsValid()) {
            return;
        }
        input.instances = instanceBuffer_->GetGPUVirtualAddress();
        input.types = typeList.gpuAddress;
        input.drawables = drawableList.gpuAddress;
        input.commands = commandList.gpuAddress;
        input.counts = counts_.GpuAddress();
        input.offsets = offsets_.GpuAddress();
        input.visible = visible_.GpuAddress();
        input.args = args_.GpuAddress();
        input.matrices = matrixAddress;
        input.instanceCount = params.instanceCount;
        input.bucketCount = bucketCount_;

        ID3D12GraphicsCommandList* const cmdList = context.cmdList;
        {
            GpuStageScope stage(cmdList, context.gpuProfiler, "GBuffer Scatter Cull", GpuTimingCategory::GBufferDetail);
            Barrier::Transition(cmdList, matrices_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            Barrier::Transition(cmdList, args_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            pipeline_->Dispatch(cmdList, input);
            Barrier::Transition(cmdList, matrices_, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            Barrier::Transition(cmdList, args_, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
            // 見えている数は Game ビューの分を 1 フレームに 1 回だけ写す
            if (isGameView && visibleCopiedFrame_ != frame) {
                visibleCopiedFrame_ = frame;
                CopyVisibleCounts(cmdList);
            }
        }

        // モデルの G バッファの PSO で、行列の場所と数を引数から差して描く
        GpuStageScope stage(cmdList, context.gpuProfiler, "GBuffer Scatter", GpuTimingCategory::GBufferDetail);
        renderer->BeginGBufferPass(cmdList);
        const BindingTable& bindings = renderer->GetGBufferBindings();
        for (uint32_t c = 0; c < commandCount; ++c) {
            const DrawCommand& command = commands_[c];
            const Drawable& drawable = drawables_[command.drawable];
            const ModelResource& resource = *drawable.resource;
            const SubMeshData& subMesh = resource.GetSubMeshes()[command.subMesh];
            const ModelResource::PBRTextureHandles& textures = resource.GetMaterialTextures(subMesh.materialIndex);

            ModelDrawPacket packet;
            packet.vertexBufferViews[0] = resource.GetVertexBufferView();
            packet.vertexBufferViewCount = 1;
            packet.indexBufferView = resource.GetIndexBufferView();
            packet.materialCBV = drawable.model->GetMaterialCBVAddress(subMesh.materialIndex);
            packet.baseColorSRV = textures.baseColor;
            packet.normalMapSRV = textures.normal;
            packet.metallicRoughnessSRV = textures.metallicRoughness;
            packet.occlusionSRV = textures.occlusion;
            packet.emissiveSRV = textures.emissive;
            packet.vertexColorSRV = resource.GetVertexColorSRV();
            renderer->BindModelDrawResources(cmdList, packet, bindings);
            cmdList->ExecuteIndirect(signature, 1, args_.Get(), uint64_t{ c } * ScatterRenderPipeline::kArgsStride, nullptr, 0);
        }
        renderer->EndPass();
    }
}
