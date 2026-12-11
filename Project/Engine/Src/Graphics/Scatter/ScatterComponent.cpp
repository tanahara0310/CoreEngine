#include "pch.h"
#include "ScatterComponent.h"

#include "Camera/View/ViewInfo.h"
#include "GameObject/Component/Core/ComponentFactory.h"
#include "GameObject/Component/Core/ComponentService.h"
#include "GameObject/GameObject.h"
#include "Graphics/Asset/AssetRef.h"
#include "Graphics/Model/Model.h"
#include "Graphics/Model/ModelManager.h"
#include "Graphics/Model/ModelResource.h"
#include "Graphics/Render/Culling/ModelVisibility.h"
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
#include "Graphics/Scatter/ScatterGpu.h"
#include "Graphics/Scatter/ScatterRenderPipeline.h"
#include "Graphics/Shader/ShaderProgram.h"
#include "Math/Frustum.h"
#include "Utility/FrameRate/Time.h"
#include "Utility/Logger/Logger.h"

#include <algorithm>
#include <cmath>
#include <exception>
#include <numbers>

REFLECT_REGISTER(CoreEngine::ScatterComponent)
COMPONENT_REGISTER(CoreEngine::ScatterComponent)

namespace CoreEngine
{
    namespace
    {
        constexpr const char* kTypesKey = "types";

        /// @brief 1 つの種類で調べる格子の点の数の上限
        constexpr uint64_t kMaxCellsPerType = 16'000'000;

        /// @brief 乱数の使い道ごとの混ぜ値
        enum class Salt : uint32_t { Chance = 1, OffsetX, OffsetZ, Scale, Yaw, Variant };

        float Unit(uint32_t seed, Salt salt)
        {
            return ScatterHashToUnit(ScatterHash(seed, static_cast<uint32_t>(salt)));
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
        LoadModels();
        Generate();
    }

    void ScatterComponent::OnEnable()
    {
        if (!registered_) {
            GBufferDrawers::Add(this);
            registered_ = true;
        }
    }

    void ScatterComponent::OnDisable()
    {
        if (registered_) {
            GBufferDrawers::Remove(this);
            registered_ = false;
        }
    }

    void ScatterComponent::OnDestroy()
    {
        if (registered_) {
            GBufferDrawers::Remove(this);
            registered_ = false;
        }
        ReleaseGpu();
        drawables_.clear();
        commands_.clear();
        instances_.clear();
        pipeline_.reset();
        awake_ = false;
    }

    void ScatterComponent::OnPropertyChanged([[maybe_unused]] const Reflection::PropertyDescriptor& property)
    {
        if (awake_) {
            Generate();
        }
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
        if (awake_) {
            LoadModels();
            Generate();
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
        if (awake_) {
            LoadModels();
            Generate();
        }
    }

    void ScatterComponent::Regenerate()
    {
        if (awake_) {
            Generate();
        }
    }

    void ScatterComponent::LoadModels()
    {
        drawables_.clear();
        commands_.clear();
        typeFirstDrawable_.assign(types_.size(), 0);
        typeDrawableCount_.assign(types_.size(), 0);
        bucketCount_ = 0;
        missingModels_ = 0;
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

    void ScatterComponent::Generate()
    {
        instances_.clear();
        instancesDirty_ = true;
        const GameObject* const owner = GetOwner();
        if (!owner) {
            return;
        }
        const Vector3 origin = owner->GetWorldPosition();
        generatedOrigin_ = origin;
        const float half = areaSize_ * 0.5f;
        const float minX = origin.x - half;
        const float maxX = origin.x + half;
        const float minZ = origin.z - half;
        const float maxZ = origin.z + half;

        Logger& log = Logger::GetInstance();
        for (size_t t = 0; t < types_.size(); ++t) {
            const ScatterType type = types_[t].Clamped();
            if (!type.enabled || t >= typeDrawableCount_.size() || typeDrawableCount_[t] == 0 || type.density <= 0.0f) {
                continue;
            }
            // 格子は世界の原点に揃えるので、範囲を広げても今ある個体は動かない
            const float cell = type.spacing;
            const int64_t x0 = static_cast<int64_t>(std::floor(minX / cell));
            const int64_t x1 = static_cast<int64_t>(std::floor(maxX / cell));
            const int64_t z0 = static_cast<int64_t>(std::floor(minZ / cell));
            const int64_t z1 = static_cast<int64_t>(std::floor(maxZ / cell));
            const uint64_t cellCount = static_cast<uint64_t>(x1 - x0 + 1) * static_cast<uint64_t>(z1 - z0 + 1);
            if (cellCount > kMaxCellsPerType) {
                log.Warnf(LogCategory::Graphics, "大量配置: 種類「{}」は格子の点が {} 個で多すぎるので置きません（間隔を広げるか範囲を狭める）",
                    type.name, cellCount);
                continue;
            }
            const float chance = type.density * cell * cell / 100.0f;
            const uint32_t variants = typeDrawableCount_[t];
            for (int64_t z = z0; z <= z1; ++z) {
                for (int64_t x = x0; x <= x1; ++x) {
                    const uint32_t seed = ScatterHash(ScatterHash(type.seed, static_cast<uint32_t>(x)), static_cast<uint32_t>(z));
                    if (Unit(seed, Salt::Chance) >= chance) {
                        continue;
                    }
                    const float px = (static_cast<float>(x) + Unit(seed, Salt::OffsetX)) * cell;
                    const float pz = (static_cast<float>(z) + Unit(seed, Salt::OffsetZ)) * cell;
                    if (px < minX || px >= maxX || pz < minZ || pz >= maxZ) {
                        continue;
                    }
                    if (instances_.size() >= kMaxInstances) {
                        log.Warnf(LogCategory::Graphics, "大量配置: 置ける数の上限 {} に達したので、残りは置きません", kMaxInstances);
                        return;
                    }
                    ScatterInstance instance;
                    instance.position = Vector3{ px, origin.y, pz };
                    const float yaw = Unit(seed, Salt::Yaw) * 2.0f * std::numbers::pi_v<float>;
                    instance.SetRotation(0.0f, std::sin(yaw * 0.5f), 0.0f, std::cos(yaw * 0.5f));
                    instance.scale = type.scaleMin + (type.scaleMax - type.scaleMin) * Unit(seed, Salt::Scale);
                    const uint32_t variant = (std::min)(static_cast<uint32_t>(Unit(seed, Salt::Variant) * static_cast<float>(variants)),
                        variants - 1);
                    instance.typeVariant = PackScatterTypeVariant(static_cast<uint32_t>(t), variant);
                    instance.seed = seed;
                    instances_.push_back(instance);
                }
            }
        }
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
    }

    void ScatterComponent::DrawGBuffer(const RenderContext& context)
    {
        if (!ScatterCVars::Enabled.Get() || !IsActiveAndEnabled() || !graphics_ || !modelManager_ || !context.frameViews
            || drawables_.empty() || commands_.empty()) {
            return;
        }
        const GameObject* const owner = GetOwner();
        if (!owner) {
            return;
        }
        // オブジェクトを動かしたら置き直す
        const Vector3 origin = owner->GetWorldPosition();
        if (origin.x != generatedOrigin_.x || origin.y != generatedOrigin_.y || origin.z != generatedOrigin_.z) {
            Generate();
        }
        if (instances_.empty()) {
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
        params.lod1Coverage = ModelVisibility::kLod1CoverageThreshold;
        params.lod2Coverage = ModelVisibility::kLod2CoverageThreshold;
        params.forcedLod = optimization.forcedLodIndex >= 0 ? optimization.forcedLodIndex : (optimization.lodEnabled ? -1 : -2);
        params.frustumCulling = optimization.frustumCullingEnabled ? 1u : 0u;
        params.instanceCount = static_cast<uint32_t>(instances_.size());
        params.bucketCount = bucketCount_;
        params.commandCount = commandCount;
        params.capacity = matrixCapacity_;
        const D3D12_GPU_VIRTUAL_ADDRESS matrixAddress = matrices_.GpuAddress();
        params.matrixAddressLow = static_cast<uint32_t>(matrixAddress & 0xFFFFFFFFull);
        params.matrixAddressHigh = static_cast<uint32_t>(matrixAddress >> 32);

        std::vector<ScatterTypeGpu> types(types_.size());
        for (size_t t = 0; t < types_.size(); ++t) {
            types[t].firstDrawable = typeFirstDrawable_[t];
            types[t].drawableCount = typeDrawableCount_[t];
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
