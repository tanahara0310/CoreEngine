#include "pch.h"
#include "Particle/Emitter/GpuEmitter.h"

#include "Camera/Camera.h"
#include "Graphics/Render/DrawViewInfo.h"
#include "Graphics/Render/Particle/GpuParticleRenderer.h"
#include "Graphics/Render/RenderManager.h"
#include "Graphics/RHI/Descriptor/DescriptorAllocator.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RHI/Resource/ResourceFactory.h"
#include "Graphics/RHI/Resource/ResourceProfileZone.h"
#include "Graphics/RHI/Resource/UploadRing.h"
#include "Particle/Core/ParticleRenderDataBuilder.h"
#include "Particle/Core/ParticleResourceManager.h"

#include <algorithm>
#include <utility>
#include <vector>

namespace
{
    constexpr float kDegToRad = CoreEngine::MathCore::Constants::kDegToRad;

    /// @brief 放出をやめてから「全部消えた」と決めるまでに待つフレームの数（読み戻しの遅れ）
    constexpr uint32_t kReadbackLatencyFrames = 4;
}

namespace CoreEngine
{
    GpuEmitter::GpuEmitter()
    {
        // GPU で動くことをモジュールへ知らせる（インスペクタで CPU 専用の項目を隠す）
        ParticleModule* const modules[] = {
            mainModule_.get(), emissionModule_.get(), shapeModule_.get(),
            velocityModule_.get(), colorModule_.get(), forceModule_.get(),
            sizeModule_.get(), rotationModule_.get(), noiseModule_.get(),
        };
        for (ParticleModule* const module : modules) {
            module->SetGpuBackend(true);
        }

        // インスペクタの最大数の欄をバッファの容量の上限までにする
        mainModule_->SetCapacityLimit(kMaxParticles);
    }

    GpuEmitter::~GpuEmitter()
    {
        ReleaseGpuResources();
    }

    bool GpuEmitter::Initialize(const EmitterServices& services)
    {
        if (IsInitialized()) { return true; }
        if (!services.graphics || !services.renderManager) { return false; }

        graphics_ = services.graphics;
        capacity_ = ComputeCapacity();
        if (!CreateGpuResources()) {
            ReleaseGpuResources();
            return false;
        }
        renderer_ = services.renderManager->GetRendererAs<GpuParticleRenderer>(RenderPassType::GpuParticle);

        FinishInitialize();
        return true;
    }

    uint32_t GpuEmitter::ComputeCapacity() const
    {
        const uint32_t wanted = std::clamp(mainModule_->GetData().maxParticles, 1u, kMaxParticles);
        return (wanted + kCapacityGranularity - 1) / kCapacityGranularity * kCapacityGranularity;
    }

    void GpuEmitter::ReleaseGpuResources()
    {
        if (readbackResource_ && readbackData_) {
            readbackResource_->Unmap(0, nullptr);
        }
        readbackData_ = nullptr;
        if (!graphics_) { return; }

        for (UniqueDescriptor* const descriptor : {
                &particleUavGPU_, &counterUavGPU_, &freeListUavGPU_, &instancingUavGPU_, &instancingSrvGPU_ }) {
            descriptor->Reset();
        }

        graphics_->DeferRelease(std::move(particleResource_));
        graphics_->DeferRelease(counterResource_.Get());
        graphics_->DeferRelease(freeListResource_.Get());
        graphics_->DeferRelease(instancingResource_.Get());
        graphics_->DeferRelease(argsResource_.Get());
        graphics_->DeferRelease(std::move(uploadInitResource_));
        graphics_->DeferRelease(std::move(readbackResource_));
        counterResource_.Release();
        freeListResource_.Release();
        instancingResource_.Release();
        argsResource_.Release();
        paramsAddress_ = 0;
    }

    bool GpuEmitter::CreateGpuResources()
    {
        ID3D12Device* const device = graphics_->GetDevice();
        DescriptorAllocator* const descriptorAllocator = graphics_->GetDescriptorAllocator();
        if (!device || !descriptorAllocator || capacity_ == 0) { return false; }

        // UAV バッファ（DEFAULT ヒープ）
        particleResource_ = CreateUavBuffer(device, sizeof(GpuParticleData) * capacity_);
        auto counter = CreateUavBuffer(device, sizeof(uint32_t) * kCounterCount);
        auto freeList = CreateUavBuffer(device, sizeof(uint32_t) * capacity_);
        auto instancing = CreateUavBuffer(device, sizeof(ParticleForGPU) * capacity_);
        if (!particleResource_ || !counter || !freeList || !instancing) { return false; }
        counterResource_.Reset(std::move(counter), D3D12_RESOURCE_STATE_COMMON);
        freeListResource_.Reset(std::move(freeList), D3D12_RESOURCE_STATE_COMMON);
        instancingResource_.Reset(std::move(instancing), D3D12_RESOURCE_STATE_COMMON);

        // 間接引数バッファ（ExecuteIndirect 用。コピー先と間接引数だけに使う）
        {
            D3D12_HEAP_PROPERTIES heapProps{};
            heapProps.Type = D3D12_HEAP_TYPE_DEFAULT;
            const D3D12_RESOURCE_DESC desc = ResourceFactory::MakeBufferDesc(256);
            Microsoft::WRL::ComPtr<ID3D12Resource> args;
            CORE_PROFILE_CREATE_RESOURCE("CreateBuffer", device, desc);
            if (FAILED(device->CreateCommittedResource(
                    &heapProps, D3D12_HEAP_FLAG_NONE, &desc,
                    D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&args)))) {
                return false;
            }
            argsResource_.Reset(std::move(args), D3D12_RESOURCE_STATE_COMMON);
        }

        // 初期化のコピー元：[0..15] 間接引数 / [16..31] カウンタの初期値 / [32..] フリーリストの初期値。
        // 粒のバッファはコミットリソースの OS のゼロ初期化（lifeTime=0 = 死んでいる）を使う
        {
            constexpr size_t kArgsIndex = kInitArgsOffset / sizeof(uint32_t);
            constexpr size_t kCountersIndex = kInitCountersOffset / sizeof(uint32_t);
            constexpr size_t kFreeListIndex = kInitFreeListOffset / sizeof(uint32_t);
            std::vector<uint32_t> initData(kFreeListIndex + capacity_, 0u);
            initData[kArgsIndex] = 6u;                                    // ビルボードの四角形の頂点数
            initData[kCountersIndex + kCounterFreeTopIndex] = capacity_; // freeTop（alive・draw は 0）
            for (uint32_t i = 0; i < capacity_; ++i) {
                initData[kFreeListIndex + i] = i;
            }
            uploadInitResource_ = ResourceFactory::CreateStaticBuffer<uint32_t>(device, initData);
        }

        // カウンタの読み戻し（統計用・開いたまま持つ）
        readbackResource_ = ResourceFactory::CreateBufferResource(
            device, sizeof(uint32_t) * kCounterCount, D3D12_HEAP_TYPE_READBACK);
        readbackResource_->Map(0, nullptr, reinterpret_cast<void**>(&readbackData_));

        // UAV / SRV
        const auto makeUavDesc = [](UINT elementCount, UINT stride) {
            D3D12_UNORDERED_ACCESS_VIEW_DESC uavDesc{};
            uavDesc.Format = DXGI_FORMAT_UNKNOWN;
            uavDesc.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
            uavDesc.Buffer.FirstElement = 0;
            uavDesc.Buffer.NumElements = elementCount;
            uavDesc.Buffer.StructureByteStride = stride;
            return uavDesc;
        };
        particleUavGPU_ = UniqueDescriptor(*descriptorAllocator, descriptorAllocator->CreateUAV(particleResource_.Get(),
            makeUavDesc(capacity_, sizeof(GpuParticleData)), "GpuParticleUAV"));
        counterUavGPU_ = UniqueDescriptor(*descriptorAllocator, descriptorAllocator->CreateUAV(counterResource_.Get(),
            makeUavDesc(kCounterCount, sizeof(uint32_t)), "GpuParticleCounterUAV"));
        freeListUavGPU_ = UniqueDescriptor(*descriptorAllocator, descriptorAllocator->CreateUAV(freeListResource_.Get(),
            makeUavDesc(capacity_, sizeof(uint32_t)), "GpuParticleFreeListUAV"));
        instancingUavGPU_ = UniqueDescriptor(*descriptorAllocator, descriptorAllocator->CreateUAV(instancingResource_.Get(),
            makeUavDesc(capacity_, sizeof(ParticleForGPU)), "GpuParticleInstancingUAV"));
        {
            D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
            srvDesc.Format = DXGI_FORMAT_UNKNOWN;
            srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srvDesc.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
            srvDesc.Buffer.FirstElement = 0;
            srvDesc.Buffer.NumElements = capacity_;
            srvDesc.Buffer.StructureByteStride = sizeof(ParticleForGPU);
            instancingSrvGPU_ = UniqueDescriptor(*descriptorAllocator,
                descriptorAllocator->CreateSRV(instancingResource_.Get(), srvDesc, "GpuParticleInstancingSRV"));
        }

        resetPending_ = true;
        return true;
    }

    Microsoft::WRL::ComPtr<ID3D12Resource> GpuEmitter::CreateUavBuffer(ID3D12Device* device, size_t sizeInBytes)
    {
        D3D12_HEAP_PROPERTIES heapProperties{};
        heapProperties.Type = D3D12_HEAP_TYPE_DEFAULT;

        const size_t alignedSize = (sizeInBytes + 255) & ~static_cast<size_t>(0xFF);
        const D3D12_RESOURCE_DESC resourceDesc =
            ResourceFactory::MakeBufferDesc(alignedSize, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);

        Microsoft::WRL::ComPtr<ID3D12Resource> buffer;
        CORE_PROFILE_CREATE_RESOURCE("CreateBuffer", device, resourceDesc);
        if (FAILED(device->CreateCommittedResource(
                &heapProperties, D3D12_HEAP_FLAG_NONE, &resourceDesc,
                D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&buffer)))) {
            return nullptr;
        }
        return buffer;
    }

    uint32_t GpuEmitter::GetEffectiveCapacity() const
    {
        return std::clamp(mainModule_->GetData().maxParticles, 1u, (std::max)(capacity_, 1u));
    }

    void GpuEmitter::Tick(float deltaTime)
    {
        ++frameSeed_;
        pendingDeltaTime_ += deltaTime;

        // 最大数が変わったらバッファを取り直す（生きている粒は消える）
        if (IsInitialized() && ComputeCapacity() != capacity_) {
            ReleaseGpuResources();
            capacity_ = ComputeCapacity();
            if (!CreateGpuResources()) {
                ReleaseGpuResources();
                capacity_ = 0;
            }
        }

        if (!mainModule_->IsEnabled()) {
            return;
        }

        Matrix4x4 delta;
        if (ConsumeLocalDelta(delta)) {
            pendingLocalDelta_ = hasPendingLocalDelta_ ? pendingLocalDelta_ * delta : delta;
            hasPendingLocalDelta_ = true;
        }

        const uint32_t emitCount = AdvancePlayback(deltaTime);
        if (emissionModule_->IsEnabled()) {
            Emit(emitCount);
        }
    }

    void GpuEmitter::Emit(uint32_t count)
    {
        // 1 フレームの放出数は容量までにする（超えた分は放出の CS が捨てる）
        pendingEmitCount_ = (std::min)(pendingEmitCount_ + count, GetEffectiveCapacity());
    }

    bool GpuEmitter::IsFinished() const
    {
        if (playback_.IsPlaying() || pendingEmitCount_ > 0) {
            return false;
        }
        if (!IsInitialized() || capacity_ == 0) {
            return true;
        }
        return framesSinceEmit_ >= kReadbackLatencyFrames && GetAliveCount() == 0;
    }

    void GpuEmitter::Draw(const DrawViewInfo& view)
    {
        const Camera* const camera = view.GetCamera();
        if (!camera || !IsInitialized() || capacity_ == 0) {
            return;
        }

        // 粒を消すフレームは放出しない（出す数は次のフレームへ持ち越す）
        const bool resetting = resetPending_;
        emitCountThisFrame_ = resetting ? 0u : pendingEmitCount_;
        if (!resetting) {
            pendingEmitCount_ = 0;
        }
        framesSinceEmit_ = (emitCountThisFrame_ > 0) ? 0 : (std::min)(framesSinceEmit_ + 1, 1000u);

        const Matrix4x4 viewMatrix = camera->GetViewMatrix();
        const Matrix4x4 projectionMatrix = camera->GetProjectionMatrix();

        const auto& mainData = mainModule_->GetData();
        const auto& shapeData = shapeModule_->GetData();
        const auto& velocityData = velocityModule_->GetData();
        const auto& forceData = forceModule_->GetData();
        const auto& rotationData = rotationModule_->GetData();
        const auto& noiseData = noiseModule_->GetData();

        GpuParticleParams& p = params_;

        p.billboardMatrix = ParticleRenderDataBuilder::CreateBillboardMatrix(viewMatrix, billboardType_);
        p.viewProjection = viewMatrix * projectionMatrix;
        p.velocityAligned = billboardType_ == BillboardType::VelocityAligned ? 1u : 0u;
        p.cameraPosition = ParticleRenderDataBuilder::CameraPositionFromView(viewMatrix);
        p.velocityStretch = drawSettings_.velocityStretch;

        const ParticleOrbitMotion orbit = velocityModule_->MakeOrbitMotion(GetWorldMatrix());
        p.orbitCenter = orbit.center;
        p.orbitEnabled = orbit.enabled ? 1u : 0u;
        p.orbitAngularVelocity = orbit.angularVelocity;
        p.orbitRadial = orbit.radial;

        // ===== フレーム情報 =====
        p.emitterPosition = GetEmitterPosition();
        p.deltaTime = pendingDeltaTime_;
        p.emitCount = emitCountThisFrame_;
        p.bufferCapacity = capacity_;
        p.effectiveCapacity = GetEffectiveCapacity();
        p.frameSeed = frameSeed_;
        // 粒を消すフレームは、更新の CS が全部のスロットを空にしてフリーリストを作り直す
        p.reset = resetting ? 1u : 0u;
        p.gravityModifier = mainData.gravityModifier;
        p.applyLocalDelta = hasPendingLocalDelta_ ? 1u : 0u;
        p.emitterScale = GetWorldScale();

        // ===== Main（放出元の時間で決めた始めの値の範囲） =====
        RefreshLifetimeTable();
        const ParticleStartRange start = mainModule_->EvaluateStartRange(GetCycleRatio());
        p.startColorMin = start.colorMin;
        p.startColorMax = start.colorMax;
        p.startSizeMin = start.sizeMin;
        p.startSizeMax = start.sizeMax;
        p.startLifetimeMin = start.lifetimeMin;
        p.startLifetimeMax = start.lifetimeMax;
        p.startSpeedMin = start.speedMin;
        p.startSpeedMax = start.speedMax;
        p.startColorJitter = start.colorJitter;
        p.startSize3D = start.size3D ? 1u : 0u;
        p.startRotation = {
            mainData.startRotation.x * kDegToRad,
            mainData.startRotation.y * kDegToRad,
            mainData.startRotation.z * kDegToRad,
        };
        p.startRotationRandomness = mainData.startRotationRandomness;
        p.shapeEnabled = shapeModule_->IsEnabled() ? 1u : 0u;
        p.velocityEnabled = velocityModule_->IsEnabled() ? 1u : 0u;
        p.velocityUseRandomDir = velocityData.useRandomDirection ? 1u : 0u;

        // ===== Shape =====
        p.shapeScale = shapeData.scale;
        p.shapeType = static_cast<uint32_t>(shapeData.shapeType);
        p.shapeRadius = shapeData.radius;
        p.shapeInnerRadius = shapeData.innerRadius;
        p.shapeHeight = shapeData.height;
        p.shapeAngleRad = shapeData.angle * kDegToRad;
        p.shapeEmissionDirection = shapeData.emissionDirection;
        p.shapeRandomPositionRange = shapeData.randomPositionRange;
        p.shapeCirclePlane = static_cast<uint32_t>(shapeData.circlePlane);
        p.shapeEmitFromSurface = shapeData.emitFromSurface ? 1u : 0u;

        // ===== Velocity =====
        p.velocityDirection = velocityData.startSpeed;
        p.velocitySpreadRad = velocityData.spreadAngle * kDegToRad;
        p.velocityRandomRange = velocityData.randomSpeedRange;

        // ===== Force =====
        p.gravity = forceData.gravity;
        p.drag = forceData.drag;
        p.wind = forceData.wind;
        p.forceEnabled = forceModule_->IsEnabled() ? 1u : 0u;
        p.fieldAcceleration = forceData.acceleration;
        p.useAccelerationField = forceData.useAccelerationField ? 1u : 0u;
        p.fieldMin = forceData.area.min;
        p.fieldMax = forceData.area.max;

        // ===== 寿命で変わる値（値は表から引く） =====
        p.colorEnabled = colorModule_->IsEnabled() ? 1u : 0u;
        p.sizeEnabled = sizeModule_->IsEnabled() ? 1u : 0u;

        // ===== Rotation =====
        p.rotationEnabled = rotationModule_->IsEnabled() ? 1u : 0u;
        p.rotationUse2D = rotationData.use2DRotation ? 1u : 0u;
        p.rotationSpeed3D = rotationData.rotationSpeed;
        p.rotation2DSpeed = rotationData.rotation2DSpeed;
        p.rotationSpeedRandomness3D = rotationData.rotationSpeedRandomness;
        p.rotation2DSpeedRandomness = rotationData.rotation2DSpeedRandomness;
        p.rotationDirectionMode = static_cast<uint32_t>(rotationData.rotationDirection);

        // ===== Noise =====
        p.noisePositionAmount = noiseData.positionAmount;
        p.noiseEnabled = noiseModule_->IsEnabled() ? 1u : 0u;
        p.noiseStrength = noiseData.strength;
        p.noiseFrequency = noiseData.frequency;
        p.noiseScrollSpeed = noiseData.scrollSpeed;
        p.noiseDamping = noiseData.damping ? 1u : 0u;

        // ===== 放出元 =====
        p.emitterWorld = GetWorldMatrix();
        p.localDelta = hasPendingLocalDelta_ ? pendingLocalDelta_ : MathCore::Matrix::Identity();
        p.colorScale = colorScale_;

        pendingDeltaTime_ = 0.0f;
        hasPendingLocalDelta_ = false;

        // 放出・更新のディスパッチと描画はレンダラーが行う。定数はこのフレームの UploadRing に置く
        paramsAddress_ = graphics_->GetUploadRing().AllocateConstants(params_);
        lifetimeTableAddress_ = graphics_->GetUploadRing()
            .AllocateArray<ParticleLifetimeRow>(lifetimeTable_.Rows()).gpuAddress;
        if (renderer_) {
            renderer_->DrawGpu(this);
        }
    }
}
