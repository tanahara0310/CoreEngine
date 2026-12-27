#include "pch.h"
#include "ClothSimulation.h"

#include "GameObject/GameObject.h"
#include "Graphics/Cloth/ClothCVars.h"
#include "Graphics/Model/DeformedVertexBuffers.h"
#include "Graphics/Pipeline/ComputePipelineUtil.h"
#include "Graphics/RHI/Barrier/BarrierBatch.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RHI/Resource/ResourceFactory.h"
#include "Graphics/RHI/Resource/UploadRing.h"
#include "Graphics/RootSignature/RootSignatureConfig.h"
#include "Graphics/RootSignature/ShaderBinder.h"
#include "Graphics/Shader/ShaderProgram.h"
#include "Math/IntegerMath.h"
#include "Scene/Environment/WindCVars.h"
#include "Utility/FrameRate/Time.h"
#include "Utility/Logger/Logger.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <exception>
#include <initializer_list>
#include <iterator>
#include <numbers>

namespace CoreEngine
{
    namespace
    {
        constexpr uint32_t kGroupSize = 64;
        /// 1 フレームで進める時間の上限 [s]
        constexpr float kMaxFrameSeconds = 1.0f / 15.0f;
        /// 1 フレームでこれより動いた持ち主は、離れた所へ置き直したとみなす
        constexpr float kWarpDistance = 2.0f; // [m]
        constexpr float kWarpSpeed = 100.0f;  // [m/s]
        constexpr float kWarpCos = 0.0f;      // 90 度の回転
        /// 1 フレームに布へ伝える、持ち主の速度の変化の上限。超えた分は布ごと運ぶ
        constexpr float kMaxVelocityChange = 10.0f; // [m/s]
        constexpr float kMaxSpinChange = 15.0f;     // [rad/s]
        /// 固定粒子から離れてよい距離の余り（布の上の距離に対する比）
        constexpr float kTetherSlack = 0.02f;
        /// 斜めの制約の柔らかさ
        constexpr float kShearCompliance = 1.0e-6f;
        /// 風の乱れの模様が風下へ流れる速さ（シーンの風に対する比）と、模様が繰り返す長さ [m]
        constexpr float kTurbulenceDrift = 0.4f;
        constexpr float kTurbulencePeriod = 8.0f;
        /// 突風の揺らぎの周波数 [Hz]（草木の揺れの基本の周波数と同じ）と、時刻を折り返す周期 [s]
        constexpr float kGustHz = 0.25f;
        constexpr float kGustWrapSeconds = 240.0f;
        /// 当たる物を集める範囲に付ける余り [m]
        constexpr float kReachMargin = 0.1f;
        /// 骨で動く布の、最初の範囲を広げる量（最初の形の大きさに対する比）
        constexpr float kPoseMargin = 0.5f;
        /// 読み戻しを頼まれてから続けるフレーム数
        constexpr uint32_t kMeasureFrames = 60;

        /// @brief ClothSimulation.hlsli の入れ物
        enum Slot : size_t {
            gClothPass, gClothParticles, gClothTriangles, gClothConstraints, gClothInstances, gClothVertices,
            gClothSourceVertices, gClothColliders, gClothCollisionTriangles, gClothStart, gClothPositions,
            gClothVelocities, gClothOverflow, gClothCounters, gClothOutputVertices, gClothPreviousPositions,
            gClothBounds, gClothNearTriangles, gClothTargets, gClothPreviousLocals, gClothBlocks,
            gClothFollowers, gClothNormals, gClothFollowerPositions, gClothNearParticles, gClothGridHeads,
            gClothGridNodes, gClothSeparations, gClothImpulses, SlotCount
        };
        using StageDecls = std::array<ShaderBindingDecl, SlotCount>;

        /// @brief 段のシェーダが使う入れ物だけを必須にした宣言表を作る
        constexpr StageDecls MakeDecls(std::initializer_list<Slot> used)
        {
            StageDecls decls{ {
                { "gClothPass", ShaderBindingType::CBV, BindingUsage::Optional },
                { "gClothParticles", ShaderBindingType::SRV, BindingUsage::Optional },
                { "gClothTriangles", ShaderBindingType::SRV, BindingUsage::Optional },
                { "gClothConstraints", ShaderBindingType::SRV, BindingUsage::Optional },
                { "gClothInstances", ShaderBindingType::SRV, BindingUsage::Optional },
                { "gClothVertices", ShaderBindingType::SRV, BindingUsage::Optional },
                { "gClothSourceVertices", ShaderBindingType::SRV, BindingUsage::Optional },
                { "gClothColliders", ShaderBindingType::SRV, BindingUsage::Optional },
                { "gClothCollisionTriangles", ShaderBindingType::SRV, BindingUsage::Optional },
                { "gClothStart", ShaderBindingType::UAV, BindingUsage::Optional },
                { "gClothPositions", ShaderBindingType::UAV, BindingUsage::Optional },
                { "gClothVelocities", ShaderBindingType::UAV, BindingUsage::Optional },
                { "gClothOverflow", ShaderBindingType::UAV, BindingUsage::Optional },
                { "gClothCounters", ShaderBindingType::UAV, BindingUsage::Optional },
                { "gClothOutputVertices", ShaderBindingType::UAV, BindingUsage::Optional },
                { "gClothPreviousPositions", ShaderBindingType::UAV, BindingUsage::Optional },
                { "gClothBounds", ShaderBindingType::UAV, BindingUsage::Optional },
                { "gClothNearTriangles", ShaderBindingType::UAV, BindingUsage::Optional },
                { "gClothTargets", ShaderBindingType::UAV, BindingUsage::Optional },
                { "gClothPreviousLocals", ShaderBindingType::UAV, BindingUsage::Optional },
                { "gClothBlocks", ShaderBindingType::SRV, BindingUsage::Optional },
                { "gClothFollowers", ShaderBindingType::SRV, BindingUsage::Optional },
                { "gClothNormals", ShaderBindingType::UAV, BindingUsage::Optional },
                { "gClothFollowerPositions", ShaderBindingType::UAV, BindingUsage::Optional },
                { "gClothNearParticles", ShaderBindingType::UAV, BindingUsage::Optional },
                { "gClothGridHeads", ShaderBindingType::UAV, BindingUsage::Optional },
                { "gClothGridNodes", ShaderBindingType::UAV, BindingUsage::Optional },
                { "gClothSeparations", ShaderBindingType::UAV, BindingUsage::Optional },
                { "gClothImpulses", ShaderBindingType::SRV, BindingUsage::Optional },
            } };
            for (const Slot slot : used) {
                decls[slot].usage = BindingUsage::Required;
            }
            return decls;
        }

        struct StageDesc {
            const wchar_t* path;
            const char* name;
            StageDecls decls;
        };
        /// @brief ClothSimulation::StageIndex の順
        constexpr StageDesc kStageDescs[] = {
            { L"Engine/Assets/Shaders/Cloth/ClothTarget.CS.hlsl", "ClothTarget",
                MakeDecls({ gClothPass, gClothBlocks, gClothParticles, gClothInstances, gClothSourceVertices, gClothTargets }) },
            { L"Engine/Assets/Shaders/Cloth/ClothBegin.CS.hlsl", "ClothBegin",
                MakeDecls({ gClothPass, gClothBlocks, gClothParticles, gClothInstances, gClothStart, gClothVelocities, gClothTargets,
                    gClothPreviousLocals, gClothImpulses }) },
            { L"Engine/Assets/Shaders/Cloth/ClothNear.CS.hlsl", "ClothNear",
                MakeDecls({ gClothPass, gClothBlocks, gClothParticles, gClothInstances, gClothCollisionTriangles, gClothStart,
                    gClothVelocities, gClothNearTriangles }) },
            { L"Engine/Assets/Shaders/Cloth/ClothPredict.CS.hlsl", "ClothPredict",
                MakeDecls({ gClothPass, gClothBlocks, gClothParticles, gClothTriangles, gClothInstances, gClothStart, gClothPositions,
                    gClothVelocities, gClothTargets }) },
            { L"Engine/Assets/Shaders/Cloth/ClothSolve.CS.hlsl", "ClothSolve",
                MakeDecls({ gClothPass, gClothBlocks, gClothConstraints, gClothInstances, gClothPositions }) },
            { L"Engine/Assets/Shaders/Cloth/ClothSolveOverflow.CS.hlsl", "ClothSolveOverflow",
                MakeDecls({ gClothPass, gClothBlocks, gClothConstraints, gClothInstances, gClothPositions, gClothOverflow }) },
            { L"Engine/Assets/Shaders/Cloth/ClothFinish.CS.hlsl", "ClothFinish",
                MakeDecls({ gClothPass, gClothBlocks, gClothParticles, gClothInstances, gClothColliders, gClothCollisionTriangles,
                    gClothStart, gClothPositions, gClothVelocities, gClothOverflow, gClothCounters, gClothNearTriangles,
                    gClothTargets, gClothSeparations }) },
            { L"Engine/Assets/Shaders/Cloth/ClothBounds.CS.hlsl", "ClothBounds",
                MakeDecls({ gClothPass, gClothBlocks, gClothParticles, gClothStart, gClothVelocities, gClothBounds }) },
            { L"Engine/Assets/Shaders/Cloth/ClothWriteVertices.CS.hlsl", "ClothWriteVertices",
                MakeDecls({ gClothPass, gClothParticles, gClothTriangles, gClothInstances, gClothVertices,
                    gClothSourceVertices, gClothStart, gClothOutputVertices, gClothPreviousPositions, gClothPreviousLocals }) },
            { L"Engine/Assets/Shaders/Cloth/ClothNormals.CS.hlsl", "ClothNormals",
                MakeDecls({ gClothPass, gClothBlocks, gClothParticles, gClothTriangles, gClothStart, gClothNormals }) },
            { L"Engine/Assets/Shaders/Cloth/ClothWriteFollowers.CS.hlsl", "ClothWriteFollowers",
                MakeDecls({ gClothPass, gClothFollowers, gClothInstances, gClothSourceVertices, gClothStart, gClothNormals,
                    gClothFollowerPositions, gClothOutputVertices, gClothPreviousPositions }) },
            { L"Engine/Assets/Shaders/Cloth/ClothClearGrid.CS.hlsl", "ClothClearGrid",
                MakeDecls({ gClothPass, gClothGridHeads }) },
            { L"Engine/Assets/Shaders/Cloth/ClothFillGrid.CS.hlsl", "ClothFillGrid",
                MakeDecls({ gClothPass, gClothBlocks, gClothParticles, gClothInstances, gClothStart, gClothVelocities,
                    gClothGridHeads, gClothGridNodes }) },
            { L"Engine/Assets/Shaders/Cloth/ClothNearCloth.CS.hlsl", "ClothNearCloth",
                MakeDecls({ gClothPass, gClothBlocks, gClothParticles, gClothTriangles, gClothInstances,
                    gClothTargets, gClothNormals, gClothNearParticles, gClothGridHeads, gClothGridNodes }) },
            { L"Engine/Assets/Shaders/Cloth/ClothAgreeSides.CS.hlsl", "ClothAgreeSides",
                MakeDecls({ gClothPass, gClothBlocks, gClothNormals, gClothNearParticles }) },
            { L"Engine/Assets/Shaders/Cloth/ClothSeparate.CS.hlsl", "ClothSeparate",
                MakeDecls({ gClothPass, gClothBlocks, gClothParticles, gClothInstances, gClothPositions, gClothVelocities,
                    gClothNormals, gClothNearParticles, gClothSeparations }) },
        };

        /// @brief GPU だけが読み書きするバッファを作る
        void CreateWritable(GraphicsCore& graphics, size_t bytes, GpuResource& out)
        {
            const D3D12_RESOURCE_DESC desc =
                ResourceFactory::MakeBufferDesc((std::max)(bytes, size_t(16)), D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
            out.Reset(
                ResourceFactory::CreateTextureResource(graphics.GetDevice(), desc, D3D12_RESOURCE_STATE_UNORDERED_ACCESS),
                D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }

        /// @brief values の中身を持つ、シェーダが読むバッファを作る
        template <class T>
        void CreateReadOnly(GraphicsCore& graphics, ID3D12GraphicsCommandList* cmdList, const std::vector<T>& values,
            GpuResource& out)
        {
            static const T kEmpty{};
            const std::span<const T> source = values.empty() ? std::span<const T>(&kEmpty, 1) : std::span<const T>(values);
            Microsoft::WRL::ComPtr<ID3D12Resource> upload =
                ResourceFactory::CreateStaticBuffer<T>(graphics.GetDevice(), source);
            out.Reset(ResourceFactory::CreateTextureResource(graphics.GetDevice(),
                          ResourceFactory::MakeBufferDesc(source.size_bytes()), D3D12_RESOURCE_STATE_COPY_DEST),
                D3D12_RESOURCE_STATE_COPY_DEST);
            cmdList->CopyBufferRegion(out.Get(), 0, upload.Get(), 0, source.size_bytes());
            Barrier::Transition(cmdList, out, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            graphics.DeferRelease(std::move(upload));
        }

        /// @brief 読み戻しの輪を、bytes が入る大きさにする
        template <class TMeta>
        bool EnsureReadback(GraphicsCore& graphics, ReadbackRing<TMeta>& ring, size_t& capacity, size_t bytes)
        {
            if (bytes <= capacity) {
                return true;
            }
            if (capacity > 0) {
                for (uint32_t slot = 0; slot < kMaxFramesInFlight; ++slot) {
                    graphics.DeferRelease(ring.Buffer(slot));
                }
            }
            ring.Release();
            capacity = ring.Create(graphics.GetDevice(), bytes) ? bytes : 0;
            return capacity > 0;
        }

        /// @brief values を、シェーダが読む GPU のバッファへ写す（足りなければ大きいバッファに作り直す）
        /// @return シェーダが読めるバッファになっていれば true
        template <class T>
        bool WriteReadOnly(GraphicsCore& graphics, ID3D12GraphicsCommandList* cmdList, const std::vector<T>& values,
            GpuResource& out)
        {
            const size_t bytes = values.size() * sizeof(T);
            if (!out.IsValid() || out.Get()->GetDesc().Width < bytes) {
                if (out.IsValid()) {
                    graphics.DeferRelease(out.Get());
                }
                out.Reset(ResourceFactory::CreateTextureResource(graphics.GetDevice(),
                              ResourceFactory::MakeBufferDesc((std::max)(bytes, sizeof(T))), D3D12_RESOURCE_STATE_COPY_DEST),
                    D3D12_RESOURCE_STATE_COPY_DEST);
            }
            if (!values.empty()) {
                const UploadAllocation upload = graphics.GetUploadRing().AllocateArray<T>(values);
                if (!upload.IsValid()) {
                    return false;
                }
                Barrier::Transition(cmdList, out, D3D12_RESOURCE_STATE_COPY_DEST);
                cmdList->CopyBufferRegion(out.Get(), 0, upload.resource, upload.resourceOffset, bytes);
            }
            Barrier::Transition(cmdList, out, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            return true;
        }

        /// @brief 2 つの箱を囲む箱
        BoundingBox Merge(const BoundingBox& a, const BoundingBox& b)
        {
            return a.IsValid() ? (b.IsValid() ? a.Including(b.min).Including(b.max) : a) : b;
        }

        /// @brief 2 つの箱の重なり（重ならなければ無効な箱）
        BoundingBox Overlap(const BoundingBox& a, const BoundingBox& b)
        {
            return { { (std::max)(a.min.x, b.min.x), (std::max)(a.min.y, b.min.y), (std::max)(a.min.z, b.min.z) },
                { (std::min)(a.max.x, b.max.x), (std::min)(a.max.y, b.max.y), (std::min)(a.max.z, b.max.z) } };
        }

        /// @brief 平行移動を除いた行列
        Matrix4x4 WithoutTranslation(Matrix4x4 matrix)
        {
            matrix.SetTranslation({ 0.0f, 0.0f, 0.0f });
            return matrix;
        }

        /// @brief 拡大率を除いた回転
        Matrix4x4 ExtractRotation(const Matrix4x4& matrix)
        {
            Matrix4x4 rotation = MathCore::Matrix::Identity();
            rotation.SetAxis(0, Normalize(matrix.GetAxisX()));
            rotation.SetAxis(1, Normalize(matrix.GetAxisY()));
            rotation.SetAxis(2, Normalize(matrix.GetAxisZ()));
            return rotation;
        }

        /// @brief 回転の角度の余弦
        float RotationCos(const Matrix4x4& rotation)
        {
            return std::clamp((rotation.m[0][0] + rotation.m[1][1] + rotation.m[2][2] - 1.0f) * 0.5f, -1.0f, 1.0f);
        }

        /// @brief 回転の角度を share 倍にする
        Matrix4x4 ScaleRotation(const Matrix4x4& rotation, float share)
        {
            const Vector3 axis{ rotation.m[1][2] - rotation.m[2][1], rotation.m[2][0] - rotation.m[0][2],
                rotation.m[0][1] - rotation.m[1][0] };
            if (Length(axis) < 1.0e-6f) {
                return MathCore::Matrix::Identity();
            }
            return MathCore::Matrix::MakeRotateAxisAngle(Normalize(axis), std::acos(RotationCos(rotation)) * share);
        }

        /// @brief 制約の種類ごとの柔らかさ（縦横・斜め・曲がり。曲がりは粒子の間隔が 5cm のときの値）
        Vector3 MakeCompliance(const ClothSettings& settings)
        {
            const float stretch = 0.3f * settings.stretchiness * settings.stretchiness;
            const float bend = std::pow(10.0f, 1.5f - 5.5f * settings.stiffness);
            return { stretch, (std::max)(kShearCompliance, stretch), (std::max)(bend, stretch) };
        }

        /// @brief 持ち主が world に留まっているとしたときの入力
        ClothFrameInput OwnerStayed(ClothFrameInput input, const Matrix4x4& world)
        {
            input.world = world;
            return input;
        }

        /// @brief 布が、付いていく先に乗っているときの範囲（ワールド。骨で動く布は、姿勢の分だけ広げる）
        BoundingBox MakePoseReach(const ClothFrameInput& input)
        {
            const Vector3 size = input.mesh->restBounds.GetSize();
            const float margin = input.mesh->isSkinned ? (std::max)({ size.x, size.y, size.z }) * kPoseMargin : 0.0f;
            return input.mesh->restBounds.Expanded(margin).TransformBy(input.world);
        }

        /// @brief 突風の揺らぎ（平均が 1 の、風の速さの倍率）
        float EvaluateGust(float phase)
        {
            const float time = std::fmod(Time::TimeSinceStartup(), kGustWrapSeconds);
            const float base = 2.0f * std::numbers::pi_v<float> * kGustHz * time;
            return 1.0f + 0.30f * std::sin(base + phase) + 0.15f * std::sin(3.0f * base + 1.3f * phase);
        }

        /// @brief 場所ごとにずらす突風の位相 [rad]（草木の揺れの位相と同じ決め方）
        float MakeGustPhase(const Vector3& position)
        {
            const float value = Dot(position, Vector3{ 0.371f, 0.137f, 0.613f });
            return (value - std::floor(value)) * 2.0f * std::numbers::pi_v<float>;
        }
    }

    bool ClothSimulation::Initialize(GraphicsCore* graphics, ShaderProgramCache* shaderPrograms)
    {
        static_assert(std::size(kStageDescs) == kStageCount, "kStageDescs と StageIndex の並びがずれている");
        graphics_ = graphics;
        if (!graphics_ || !shaderPrograms) {
            return false;
        }
        isInitialized_ = true;
        for (size_t i = 0; i < kStageCount; ++i) {
            isInitialized_ = CreateStage(static_cast<StageIndex>(i), *shaderPrograms) && isInitialized_;
        }
        return isInitialized_;
    }

    bool ClothSimulation::CreateStage(StageIndex index, ShaderProgramCache& shaderPrograms)
    {
        const StageDesc& desc = kStageDescs[index];
        Stage& stage = stages_[index];
        Logger& log = Logger::GetInstance();

        const ShaderProgram* const program = shaderPrograms.GetOrCreateCompute(desc.path, desc.name);
        if (!program) {
            log.Errorf(LogCategory::Graphics, LogSubCategory::Pipeline,
                "ClothSimulation: {} をコンパイルできませんでした", desc.name);
            return false;
        }

        RootSignatureConfig config;
        config.SetDefaultSRVStrategy(BindingStrategy::RootDescriptor);
        config.SetDefaultUAVStrategy(BindingStrategy::RootDescriptor);
        config.ConfigureResource("gClothPass", BindingStrategy::RootConstants);
        if (index == kWriteVertices || index == kWriteFollowers) {
            config.ConfigureResource("gClothOutputVertices", BindingStrategy::DescriptorTable);
            config.ConfigureResource("gClothPreviousPositions", BindingStrategy::DescriptorTable);
        }
        const auto result = stage.rootSignature.Build(graphics_->GetDevice(), program->GetReflection(), config);
        if (!result.success) {
            log.Errorf(LogCategory::Graphics, LogSubCategory::Pipeline,
                "ClothSimulation: {} のルートシグネチャを作れませんでした: {}", desc.name, result.errorMessage);
            return false;
        }

        try {
            stage.bindings = BindingTable::Resolve(program->GetReflection(), desc.decls.data(), desc.decls.size(), desc.name);
        }
        catch (const std::exception& e) {
            log.Errorf(LogCategory::Graphics, LogSubCategory::Pipeline,
                "ClothSimulation: {} の結線が宣言と合いません: {}", desc.name, e.what());
            return false;
        }

        stage.pipeline = ComputePipelineUtil::Create(
            graphics_->GetDevice(), stage.rootSignature.GetRootSignature(), program->GetCS(), desc.name);
        return stage.pipeline != nullptr;
    }

    void ClothSimulation::Simulate(ID3D12GraphicsCommandList* cmdList, uint64_t frameNumber,
        std::span<const ClothFrameInput> inputs, std::span<const ClothBodyInput> bodies,
        const CollisionWorld* world, float deltaSeconds)
    {
        if (!isInitialized_ || !cmdList || frameNumber == lastFrameNumber_) {
            return;
        }
        lastFrameNumber_ = frameNumber;

        CollectMeasurements();
        CollectBounds();
        if (inputs.empty()) {
            cloths_.clear();
            measurements_.clear();
            colliders_.clear();
            collisionTriangles_.clear();
            ReleaseBuffers(buffers_);
            return;
        }
        if (!Matches(inputs)) {
            Rebuild(cmdList, inputs);
        }

        const float seconds = std::clamp(deltaSeconds, 0.0f, kMaxFrameSeconds);
        const bool advance = seconds > 0.0f;
        turbulenceTravel_ = std::fmod(
            turbulenceTravel_ + WindCVars::Speed.Get() * kTurbulenceDrift * seconds, kTurbulencePeriod);

        simulatedSeconds_ += seconds;

        impulses_.clear();
        for (size_t i = 0; i < cloths_.size(); ++i) {
            Cloth& cloth = cloths_[i];
            if (inputs[i].resetShape) {
                cloth.hasState = false;
                cloth.hasFollowerHistory = false;
                cloth.steppedSeconds = 0.0f;
            }
            cloth.isActive = !cloth.hasState || (advance && inputs[i].rate != ClothRate::Rest);
            if (cloth.isActive) {
                UpdateConstants(cloth, inputs[i], seconds);
                QueueImpulses(cloth, inputs[i]);
                cloth.rate = inputs[i].rate;
                cloth.steppedSeconds += seconds;
            } else if (advance) {
                Rest(cloth, inputs[i]);
            }
        }
        const bool areBlocksChanged = UpdateBlocks();
        const bool hasActive = particleBlocks_.all.count > 0;
        const bool areTrianglesChanged = advance && (GatherColliders(inputs, bodies, world) || areBlocksChanged);
        std::vector<ClothGpu::Instance> constants;
        constants.reserve(cloths_.size());
        for (const Cloth& cloth : cloths_) {
            constants.push_back(cloth.constants);
        }
        bool isReady = WriteReadOnly(*graphics_, cmdList, constants, buffers_.instances)
            && WriteReadOnly(*graphics_, cmdList, impulses_, buffers_.impulses)
            && WriteReadOnly(*graphics_, cmdList, colliders_, buffers_.colliders);
        if (areTrianglesChanged || !buffers_.collisionTriangles.IsValid()) {
            isReady = isReady && WriteReadOnly(*graphics_, cmdList, collisionTriangles_, buffers_.collisionTriangles);
        }
        if (areBlocksChanged || !buffers_.blocks.IsValid()) {
            isReady = isReady && WriteReadOnly(*graphics_, cmdList, blocks_, buffers_.blocks);
        }
        if (!isReady) {
            blockRates_.clear();
            return;
        }

        if (hasActive) {
            Barrier::UAVAll(cmdList);
            UpdateTargets(cmdList, inputs);
            Barrier::UAVAll(cmdList);
            ShaderBinder binder = BindStage(cmdList, kBegin);
            DispatchBlocks(cmdList, binder, kBegin, particleBlocks_.all);
            Barrier::UAVAll(cmdList);
            for (Cloth& cloth : cloths_) {
                cloth.hasState = true;
            }
        }
        if (advance && hasActive) {
            Step(cmdList, seconds);
            MeasureBounds(cmdList);
        }
        WriteVertices(cmdList, inputs, advance);

        if (ClothCVars::DebugDraw.Get()) {
            RequestMeasurement();
        }
        if (measureFrames_ > 0) {
            --measureFrames_;
            CopyForMeasurement(cmdList);
        }
    }

    bool ClothSimulation::Matches(std::span<const ClothFrameInput> inputs) const
    {
        return std::equal(cloths_.begin(), cloths_.end(), inputs.begin(), inputs.end(),
            [](const Cloth& cloth, const ClothFrameInput& input) {
                return cloth.id == input.id && cloth.mesh == input.mesh;
            });
    }

    void ClothSimulation::Rebuild(ID3D12GraphicsCommandList* cmdList, std::span<const ClothFrameInput> inputs)
    {
        std::vector<Cloth> oldCloths = std::move(cloths_);
        Buffers oldBuffers = std::move(buffers_);
        cloths_.clear();
        buffers_ = Buffers{};
        blockRates_.clear();
        hasSides_ = false;

        // 布の中の番号を、全部の布をつないだ番号へずらしながら並べる
        std::vector<ClothGpu::Particle> particles;
        std::vector<ClothGpu::ParticleTriangle> triangles;
        std::vector<ClothGpu::Constraint> constraints;
        std::vector<ClothGpu::Vertex> vertices;
        std::vector<ClothGpu::Follower> followers;
        for (const ClothFrameInput& input : inputs) {
            const ClothMesh& mesh = *input.mesh;
            const auto clothIndex = static_cast<uint32_t>(cloths_.size());
            const auto particleBegin = static_cast<uint32_t>(particles.size());
            const auto triangleBegin = static_cast<uint32_t>(triangles.size());

            Cloth cloth;
            cloth.id = input.id;
            cloth.mesh = input.mesh;
            cloth.particleBegin = particleBegin;
            cloth.constraintBegin = static_cast<uint32_t>(constraints.size());
            cloth.vertexBegin = static_cast<uint32_t>(vertices.size());
            cloth.followerBegin = static_cast<uint32_t>(followers.size());
            cloths_.push_back(std::move(cloth));

            for (ClothGpu::Particle particle : mesh.particles) {
                particle.cloth = clothIndex;
                particle.triangleBegin += triangleBegin;
                particle.frameNeighbor += particleBegin;
                particle.sheet += particleBegin;
                if (particle.tetherAnchor != ClothGpu::kNoParticle) {
                    particle.tetherAnchor += particleBegin;
                }
                particles.push_back(particle);
            }
            for (const ClothGpu::ParticleTriangle& triangle : mesh.particleTriangles) {
                triangles.push_back({ triangle.next + particleBegin, triangle.previous + particleBegin });
            }
            for (ClothGpu::Constraint constraint : mesh.constraints) {
                constraint.a += particleBegin;
                constraint.b += particleBegin;
                constraint.clothAndKind |= clothIndex << ClothGpu::kConstraintKindBits;
                constraints.push_back(constraint);
            }
            for (ClothGpu::Vertex vertex : mesh.vertices) {
                if (vertex.particle != ClothGpu::kNoParticle) {
                    vertex.particle += particleBegin;
                }
                vertices.push_back(vertex);
            }
            for (ClothGpu::Follower follower : mesh.followers) {
                for (uint32_t& particle : follower.particles) {
                    particle += particleBegin;
                }
                followers.push_back(follower);
            }
        }
        particleCount_ = static_cast<uint32_t>(particles.size());

        CreateReadOnly(*graphics_, cmdList, particles, buffers_.particles);
        CreateReadOnly(*graphics_, cmdList, triangles, buffers_.triangles);
        CreateReadOnly(*graphics_, cmdList, constraints, buffers_.constraints);
        CreateReadOnly(*graphics_, cmdList, vertices, buffers_.vertices);
        CreateReadOnly(*graphics_, cmdList, followers, buffers_.followers);
        const size_t particleBytes = particles.size() * sizeof(Vector4);
        CreateWritable(*graphics_, particleBytes, buffers_.positions[0]);
        CreateWritable(*graphics_, particleBytes, buffers_.positions[1]);
        CreateWritable(*graphics_, particleBytes, buffers_.velocities);
        CreateWritable(*graphics_, particles.size() * sizeof(ClothGpu::Target), buffers_.targets);
        CreateWritable(*graphics_, particleBytes, buffers_.previousLocals);
        CreateWritable(*graphics_, particleBytes, buffers_.normals);
        CreateWritable(*graphics_, followers.size() * sizeof(Vector4), buffers_.followerPositions);
        CreateWritable(*graphics_, particleBytes, buffers_.overflow);
        CreateWritable(*graphics_, cloths_.size() * sizeof(uint32_t), buffers_.counters);
        CreateWritable(*graphics_, particles.size() * ClothGpu::kNearTriangles * sizeof(uint32_t), buffers_.nearTriangles);
        CreateWritable(*graphics_, size_t(GetGridSize()) * sizeof(uint32_t), buffers_.gridHeads);
        CreateWritable(*graphics_, particles.size() * sizeof(ClothGpu::GridNode), buffers_.gridNodes);
        CreateWritable(*graphics_, particles.size() * ClothGpu::kNearParticles * sizeof(uint32_t), buffers_.nearParticles);
        CreateWritable(*graphics_, particles.size() * sizeof(ClothGpu::Separation), buffers_.separations);
        CreateWritable(*graphics_, cloths_.size() * sizeof(ClothGpu::Bounds), buffers_.bounds);
        CreateReadOnly(*graphics_, cmdList, std::vector<ClothGpu::Bounds>(cloths_.size()), buffers_.boundsClear);

        // 続きのある布の、粒子ごとの値を写す
        if (oldBuffers.velocities) {
            struct Copy {
                GpuResource& from;
                GpuResource& to;
                size_t stride;
            };
            const Copy copies[] = {
                { oldBuffers.positions[0], buffers_.positions[0], sizeof(Vector4) },
                { oldBuffers.velocities, buffers_.velocities, sizeof(Vector4) },
                { oldBuffers.targets, buffers_.targets, sizeof(ClothGpu::Target) },
                { oldBuffers.normals, buffers_.normals, sizeof(Vector4) },
            };
            {
                BarrierBatch barriers(cmdList);
                for (const Copy& copy : copies) {
                    barriers.Transition(copy.from, D3D12_RESOURCE_STATE_COPY_SOURCE);
                    barriers.Transition(copy.to, D3D12_RESOURCE_STATE_COPY_DEST);
                }
            }
            for (Cloth& cloth : cloths_) {
                const auto old = std::find_if(oldCloths.begin(), oldCloths.end(), [&cloth](const Cloth& candidate) {
                    return candidate.id == cloth.id && candidate.mesh == cloth.mesh && candidate.hasState;
                });
                if (old == oldCloths.end()) {
                    continue;
                }
                for (const Copy& copy : copies) {
                    cmdList->CopyBufferRegion(copy.to.Get(), UINT64(cloth.particleBegin) * copy.stride,
                        copy.from.Get(), UINT64(old->particleBegin) * copy.stride,
                        cloth.mesh->particles.size() * copy.stride);
                }
                const Cloth place = std::move(cloth);
                cloth = std::move(*old);
                cloth.particleBegin = place.particleBegin;
                cloth.constraintBegin = place.constraintBegin;
                cloth.vertexBegin = place.vertexBegin;
                cloth.followerBegin = place.followerBegin;
                cloth.hasFollowerHistory = false;
            }
            BarrierBatch barriers(cmdList);
            for (const Copy& copy : copies) {
                barriers.Transition(copy.to, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            }
        }
        ReleaseBuffers(oldBuffers);

        Logger::GetInstance().Infof(LogCategory::Graphics,
            "ClothSimulation: 布 {} 枚・粒子 {}・制約 {}・付いて行く頂点 {}", cloths_.size(), particleCount_,
            constraints.size(), followers.size());
    }

    void ClothSimulation::ReleaseBuffers(Buffers& buffers)
    {
        for (GpuResource* const resource : { &buffers.particles, &buffers.triangles, &buffers.constraints,
                 &buffers.vertices, &buffers.followers, &buffers.positions[0], &buffers.positions[1], &buffers.velocities, &buffers.targets,
                 &buffers.previousLocals, &buffers.normals, &buffers.followerPositions, &buffers.overflow, &buffers.counters,
                 &buffers.blocks, &buffers.instances, &buffers.colliders, &buffers.collisionTriangles,
                 &buffers.nearTriangles, &buffers.gridHeads, &buffers.gridNodes, &buffers.nearParticles, &buffers.separations,
                 &buffers.bounds, &buffers.boundsClear }) {
            if (resource->IsValid()) {
                graphics_->DeferRelease(resource->Get());
                resource->Release();
            }
        }
    }

    bool ClothSimulation::UpdateBlocks()
    {
        std::vector<ClothRate> rates;
        rates.reserve(cloths_.size());
        for (const Cloth& cloth : cloths_) {
            rates.push_back(cloth.isActive ? cloth.rate : ClothRate::Rest);
        }
        if (rates == blockRates_) {
            return false;
        }
        blockRates_ = std::move(rates);

        blocks_.clear();
        const auto start = [this] { return Range{ static_cast<uint32_t>(blocks_.size()), 0 }; };
        const auto close = [this](Range& range) { range.count = static_cast<uint32_t>(blocks_.size()) - range.begin; };
        const auto append = [this](const Cloth& cloth, uint32_t begin, uint32_t count) {
            const uint32_t mark = (cloth.rate == ClothRate::Half) ? ClothGpu::kBlockHalfRate : 0u;
            for (uint32_t offset = 0; offset < count; offset += kGroupSize) {
                blocks_.push_back({ begin + offset, (std::min)(kGroupSize, count - offset) | mark });
            }
        };
        // 進める布を細かさの順に回って、ブロックを並べる
        const auto collect = [&](const auto& appendCloth) {
            StepRange range{ start() };
            for (const ClothRate rate : { ClothRate::Full, ClothRate::Half }) {
                for (Cloth& cloth : cloths_) {
                    if (cloth.isActive && cloth.rate == rate) {
                        appendCloth(cloth, *cloth.mesh);
                    }
                }
                close(range.all);
                if (rate == ClothRate::Full) {
                    range.fullCount = range.all.count;
                }
            }
            return range;
        };

        uint32_t groupCount = 0;
        for (Cloth& cloth : cloths_) {
            cloth.particleBlocks = {};
            groupCount = cloth.isActive ? (std::max)(groupCount, cloth.mesh->GetGroupCount()) : groupCount;
        }
        particleBlocks_ = collect([&](Cloth& cloth, const ClothMesh& mesh) {
            cloth.particleBlocks = start();
            append(cloth, cloth.particleBegin, static_cast<uint32_t>(mesh.particles.size()));
            close(cloth.particleBlocks);
        });
        groupBlocks_.clear();
        for (uint32_t group = 0; group < groupCount; ++group) {
            groupBlocks_.push_back(collect([&](const Cloth& cloth, const ClothMesh& mesh) {
                if (group < mesh.GetGroupCount()) {
                    append(cloth, cloth.constraintBegin + mesh.GetGroupBegin(group), mesh.GetGroupSize(group));
                }
            }));
        }
        overflowBlocks_ = collect([&](const Cloth& cloth, const ClothMesh& mesh) {
            append(cloth, cloth.constraintBegin + mesh.groupOffsets.back(), mesh.GetOverflowCount());
        });
        return true;
    }

    bool ClothSimulation::GatherColliders(std::span<const ClothFrameInput> inputs,
        std::span<const ClothBodyInput> bodies, const CollisionWorld* world)
    {
        colliders_.clear();
        collisionTriangles_.clear();
        std::vector<BoundingBox> reaches(cloths_.size());
        BoundingBox all;
        for (size_t i = 0; i < cloths_.size(); ++i) {
            if (cloths_[i].isActive) {
                reaches[i] = EstimateReach(cloths_[i].extent, inputs[i]);
                all = Merge(all, reaches[i]);
            }
        }
        if (!all.IsValid()) {
            return false;
        }
        candidates_.Rebuild(world, bodies, all);

        bool areTrianglesChanged = false;
        for (size_t i = 0; i < cloths_.size(); ++i) {
            Cloth& cloth = cloths_[i];
            if (!cloth.isActive) {
                continue;
            }
            const ClothFrameInput& input = inputs[i];
            cloth.collector.Collect(candidates_, reaches[i], input.layer, input.owner, input.character);
            areTrianglesChanged = areTrianglesChanged || cloth.collector.AreTrianglesChanged();
            const std::span<const ClothGpu::Collider> shapes = cloth.collector.GetColliders();
            const std::span<const ClothGpu::CollisionTriangle> triangles = cloth.collector.GetTriangles();
            cloth.constants.colliderBegin = static_cast<uint32_t>(colliders_.size());
            cloth.constants.colliderCount = static_cast<uint32_t>(shapes.size());
            cloth.constants.collisionTriangleBegin = static_cast<uint32_t>(collisionTriangles_.size());
            cloth.constants.collisionTriangleCount = static_cast<uint32_t>(triangles.size());
            colliders_.insert(colliders_.end(), shapes.begin(), shapes.end());
            collisionTriangles_.insert(collisionTriangles_.end(), triangles.begin(), triangles.end());

            if (cloth.collector.GetDroppedTriangleCount() > 0 && !cloth.warnedTriangles) {
                cloth.warnedTriangles = true;
                Logger::GetInstance().Logf(LogLevel::Warn, LogCategory::System,
                    "布: \"{}\" の近くの三角形が多すぎるので、近い {} 枚だけに当たります（{} 枚を省きました。上限は r.Cloth.MaxTriangles）",
                    input.owner ? input.owner->GetName() : std::string(), triangles.size(),
                    cloth.collector.GetDroppedTriangleCount());
            }
        }
        return areTrianglesChanged;
    }

    BoundingBox ClothSimulation::EstimateReach(const Extent& extent, const ClothFrameInput& input) const
    {
        const ClothMesh& mesh = *input.mesh;
        const ClothSettings& settings = input.settings;
        const float elapsed = static_cast<float>(simulatedSeconds_ - extent.seconds);
        const float thickness = settings.thickness + mesh.layerDepth;
        const float drop = 0.5f * Length(input.gravity) * std::abs(settings.gravityScale) * elapsed * elapsed;

        // その場に残った分と、持ち主と一緒に運ばれた分の、両方を囲む
        const Matrix4x4 carry = MathCore::Matrix::Inverse(extent.world) * input.world;
        BoundingBox reach = Merge(extent.box, extent.box.TransformBy(carry));
        float speed = extent.speed;
        for (const Push& push : extent.pushes) {
            speed += push.speed;
        }
        reach = reach.Expanded(speed * elapsed + drop + thickness + kReachMargin);

        // 全部の粒子が固定した所につながっていて、その所が骨で動かなければ、そこから届く所までに絞る
        if (!mesh.isSkinned && mesh.freeCount == 0 && mesh.pinnedCount > 0) {
            const BoundingBox pinned =
                Merge(mesh.pinnedBounds.TransformBy(extent.world), mesh.pinnedBounds.TransformBy(input.world));
            reach = Overlap(reach, pinned.Expanded(mesh.reach * (1.0f + kTetherSlack + settings.stretchiness)
                + thickness + kReachMargin));
        }
        return reach;
    }

    void ClothSimulation::UpdateConstants(Cloth& cloth, const ClothFrameInput& input, float deltaSeconds) const
    {
        const ClothSettings& settings = input.settings;
        ClothGpu::Instance& constants = cloth.constants;
        const Vector3 origin = input.world.GetTranslation();

        constants.previousToLocal = constants.toLocal;
        constants.world = WithoutTranslation(input.world);
        constants.toLocal = MathCore::Matrix::Inverse(constants.world);
        constants.flags = (input.mesh->isSkinned ? ClothGpu::kInstanceSkinned : 0u)
            | ((input.mesh->isSkinned || settings.maxDistance > 0.0f) ? ClothGpu::kInstanceLimited : 0u);
        if (!cloth.hasState) {
            constants.previousToLocal = constants.toLocal;
            constants.carry = MathCore::Matrix::Identity();
            constants.flags |= ClothGpu::kInstanceReset;
            cloth.gustPhase = MakeGustPhase(origin);
            cloth.extent = { .box = MakePoseReach(input), .world = input.world,
                .seconds = simulatedSeconds_ - deltaSeconds, .version = cloth.extent.version + 1 };
        } else {
            const Vector3 movement = origin - cloth.world.GetTranslation();
            const Matrix4x4 turn =
                MathCore::Matrix::Transpose(ExtractRotation(cloth.world)) * ExtractRotation(input.world);
            const float turnCos = RotationCos(turn);
            const bool wasResting = cloth.rate == ClothRate::Rest;
            const bool isWarp = wasResting || Length(movement) > (std::max)(kWarpDistance, kWarpSpeed * deltaSeconds)
                || turnCos < kWarpCos;
            const float inertia = isWarp ? 0.0f : std::clamp(settings.inertia, 0.0f, 1.0f);

            // 布が遅れて受ける分だけを残して、あとは持ち主の動きと一緒に運ぶ
            const Vector3 change = movement / deltaSeconds - cloth.ownerVelocity;
            cloth.ownerVelocity += change * (kMaxVelocityChange / (std::max)(Length(change), kMaxVelocityChange));
            const float spin = std::acos(turnCos) / deltaSeconds;
            cloth.ownerSpin = (std::min)(spin, cloth.ownerSpin + kMaxSpinChange);
            const float share = (spin > 0.0f) ? 1.0f - inertia * cloth.ownerSpin / spin : 1.0f;
            constants.carry = (share >= 1.0f) ? turn
                : (share > 0.0f) ? ScaleRotation(turn, share) : MathCore::Matrix::Identity();
            constants.carry.SetTranslation(cloth.ownerVelocity * (-inertia * deltaSeconds));
            if (isWarp) {
                cloth.ownerVelocity = {};
                cloth.ownerSpin = 0.0f;
                constants.flags |= ClothGpu::kInstanceClearVelocity;
                cloth.gustPhase = MakeGustPhase(origin);
                const Matrix4x4 carry = MathCore::Matrix::Inverse(cloth.world) * input.world;
                cloth.extent = { .box = EstimateReach(cloth.extent, OwnerStayed(input, cloth.world)).TransformBy(carry),
                    .world = input.world, .seconds = simulatedSeconds_ - deltaSeconds,
                    .version = cloth.extent.version + 1 };
            }
            if (wasResting && input.mesh->isSkinned) {
                constants.flags |= ClothGpu::kInstanceResume;
                cloth.extent.box = Merge(cloth.extent.box, MakePoseReach(input));
            }
        }
        cloth.world = input.world;

        const Vector2 windDirection = WindCVars::NormalizedDirection();
        const float windSpeed = WindCVars::Speed.Get() * settings.windScale * EvaluateGust(cloth.gustPhase);
        constants.wind = Vector3{ windDirection.x, 0.0f, windDirection.y } * windSpeed;
        constants.gravity = input.gravity * settings.gravityScale;
        constants.damping = settings.damping;
        constants.inverseDensity = 1.0f / (std::max)(settings.density, 0.001f);
        constants.compliance = MakeCompliance(settings);
        constants.tetherScale = 1.0f + kTetherSlack + settings.stretchiness;
        constants.origin = origin;
        constants.turbulenceTravel = turbulenceTravel_;
        constants.thickness = (std::max)(settings.thickness, 0.0f) + input.mesh->layerDepth;
        constants.friction = (std::max)(settings.friction, 0.0f);
        constants.maxDistance = (settings.maxDistance > 0.0f) ? settings.maxDistance : kClothUnlimitedDistance;
        if (input.mesh->isSkinned && input.motionScale < 1.0f) {
            const float farthest = Length(input.mesh->restBounds.TransformBy(constants.world).GetSize());
            constants.maxDistance = (std::min)(constants.maxDistance, farthest) * (std::max)(input.motionScale, 0.0f);
        }
        constants.insideDistance = (std::max)(settings.insideDistance, 0.0f);
        constants.layerDepth = input.mesh->layerDepth;
        constants.clothGap = ClothCVars::ClothCollision.Get() ? (std::max)(settings.clothGap, 0.0f) : 0.0f;
        constants.flags |= (constants.clothGap > 0.0f) ? ClothGpu::kInstanceSeparate : 0u;
    }

    void ClothSimulation::QueueImpulses(Cloth& cloth, const ClothFrameInput& input)
    {
        cloth.constants.impulseBegin = static_cast<uint32_t>(impulses_.size());
        cloth.constants.impulseCount = static_cast<uint32_t>(input.impulses.size());
        if (input.impulses.empty()) {
            return;
        }
        Push push{ .seconds = simulatedSeconds_ };
        for (const ClothImpulse& impulse : input.impulses) {
            impulses_.push_back({ .center = impulse.center - cloth.constants.origin, .radius = impulse.radius,
                .speed = impulse.speed });
            push.speed += std::abs(impulse.speed);
        }
        cloth.extent.pushes.push_back(push);
    }

    void ClothSimulation::Rest(Cloth& cloth, const ClothFrameInput& input) const
    {
        if (cloth.rate != ClothRate::Rest) {
            cloth.rate = ClothRate::Rest;
            cloth.extent = { .box = EstimateReach(cloth.extent, OwnerStayed(input, cloth.world)), .world = cloth.world,
                .version = cloth.extent.version + 1 };
            cloth.collector.Reset();
            // 骨で動くモデルは、骨だけの形で描かせる
            cloth.needsSettle = cloth.needsSettle && !cloth.mesh->isSkinned;
            cloth.hasFollowerHistory = cloth.hasFollowerHistory && !cloth.mesh->isSkinned;
        }
        // 休む間は動かないので、測った時刻だけを進める
        cloth.extent.seconds = simulatedSeconds_;
    }

    void ClothSimulation::UpdateTargets(ID3D12GraphicsCommandList* cmdList, std::span<const ClothFrameInput> inputs)
    {
        ShaderBinder binder = BindStage(cmdList, kTarget);
        const BindingTable& bindings = stages_[kTarget].bindings;
        // 骨で動かない布は最初の形から求めるので、モデルの頂点は読まない
        binder.Set(bindings[gClothSourceVertices], buffers_.vertices.GpuAddress());
        DispatchBlocks(cmdList, binder, kTarget, particleBlocks_.all);
        for (size_t i = 0; i < cloths_.size(); ++i) {
            if (cloths_[i].mesh->isSkinned && cloths_[i].particleBlocks.count > 0) {
                binder.Set(bindings[gClothSourceVertices], inputs[i].skinnedVertices);
                DispatchBlocks(cmdList, binder, kTarget, cloths_[i].particleBlocks, { .flags = ClothGpu::kPassSkinned });
            }
        }
    }

    uint32_t ClothSimulation::GetGridSize() const
    {
        return std::bit_ceil((std::max)(particleCount_ * 2, 1u));
    }

    bool ClothSimulation::HasSeparation() const
    {
        return std::any_of(cloths_.begin(), cloths_.end(), [](const Cloth& cloth) {
            return cloth.isActive && (cloth.constants.flags & ClothGpu::kInstanceSeparate) != 0;
        });
    }

    void ClothSimulation::FindNearCloth(ID3D12GraphicsCommandList* cmdList, float deltaSeconds)
    {
        // となりのマスまで見れば足りるように、マスを、面に触れそうなとみなす最も遠い距離にする
        float radius = 0.0f;
        float gap = 0.0f;
        float depth = 0.0f;
        for (const Cloth& cloth : cloths_) {
            if (cloth.isActive) {
                radius = (std::max)(radius, cloth.mesh->maxRadius);
                gap = (std::max)(gap, cloth.constants.clothGap);
                depth = (std::max)(depth, cloth.constants.layerDepth);
            }
        }
        gap += depth * 2.0f;
        const ClothGpu::PassConstants constants{
            .count = GetGridSize(),
            .flags = hasSides_ ? 0u : ClothGpu::kPassForgetSides,
            .frameSeconds = deltaSeconds,
            .gridCell = std::hypot(radius + ClothGpu::kNearClothMargin, gap + ClothGpu::kNearClothMargin),
            .gridMask = GetGridSize() - 1,
            .nearGap = gap,
        };
        {
            ShaderBinder binder = BindStage(cmdList, kClearGrid);
            DispatchElements(cmdList, binder, kClearGrid, constants);
        }
        {
            ShaderBinder binder = BindStage(cmdList, kNormals);
            DispatchBlocks(cmdList, binder, kNormals, particleBlocks_.all);
        }
        Barrier::UAVAll(cmdList);
        for (const StageIndex index : { kFillGrid, kNearCloth, kAgreeSides }) {
            ShaderBinder binder = BindStage(cmdList, index);
            DispatchBlocks(cmdList, binder, index, particleBlocks_.all, constants);
            Barrier::UAVAll(cmdList);
        }
    }

    void ClothSimulation::Step(ID3D12GraphicsCommandList* cmdList, float deltaSeconds)
    {
        const bool hasSeparation = HasSeparation();
        if (hasSeparation) {
            FindNearCloth(cmdList, deltaSeconds);
        }
        hasSides_ = hasSeparation;
        if (!collisionTriangles_.empty()) {
            ShaderBinder binder = BindStage(cmdList, kNear);
            DispatchBlocks(cmdList, binder, kNear, particleBlocks_.all, { .frameSeconds = deltaSeconds });
            Barrier::UAVAll(cmdList);
        }

        // 回ごとに位置のバッファを入れ替えるので、偶数回に揃えて、どの布も終わりの位置を同じバッファに置く
        const float rate = static_cast<float>((std::max)(ClothCVars::SubstepRate.Get(), 1));
        const uint32_t maxPairs = static_cast<uint32_t>((std::max)(ClothCVars::MaxSubsteps.Get() / 2, 1));
        const uint32_t pairs = std::clamp(static_cast<uint32_t>(std::ceil(deltaSeconds * rate * 0.5f - 0.01f)), 1u, maxPairs);
        const uint32_t halfSteps = (pairs + 1) / 2 * 2;
        const uint32_t steps = (particleBlocks_.fullCount > 0) ? pairs * 2 : halfSteps;
        ClothGpu::PassConstants constants;
        constants.stepSeconds = deltaSeconds / static_cast<float>(steps);
        constants.frameSeconds = deltaSeconds;
        constants.halfRateScale = static_cast<float>(steps) / static_cast<float>(halfSteps);
        for (uint32_t step = 0; step < steps; ++step) {
            constants.stepEnd = static_cast<float>(step + 1) / static_cast<float>(steps);
            const auto run = [&](StageIndex index, std::span<const StepRange> ranges) {
                ShaderBinder binder = BindStage(cmdList, index, step % 2);
                for (const StepRange& range : ranges) {
                    // 半分の回数で進める布は、始めの方の回で最後まで進める
                    const Range blocks{ range.all.begin, (step < halfSteps) ? range.all.count : range.fullCount };
                    if (blocks.count > 0) {
                        DispatchBlocks(cmdList, binder, index, blocks, constants);
                        Barrier::UAVAll(cmdList);
                    }
                }
            };
            run(kPredict, { &particleBlocks_, 1 });
            run(kSolve, groupBlocks_);
            if (overflowBlocks_.all.count > 0) {
                run(kSolveOverflow, { &overflowBlocks_, 1 });
            }
            if (hasSeparation) {
                run(kSeparate, { &particleBlocks_, 1 });
            }
            run(kFinish, { &particleBlocks_, 1 });
        }
    }

    void ClothSimulation::WriteVertices(
        ID3D12GraphicsCommandList* cmdList, std::span<const ClothFrameInput> inputs, bool advance)
    {
        const auto isMoved = [advance](const Cloth& cloth) { return advance && cloth.isActive; };
        // 骨で動くモデルは、骨の変形が毎フレーム書き直すので、止まっていても書く
        std::vector<size_t> targets;
        for (size_t i = 0; i < cloths_.size(); ++i) {
            const Cloth& cloth = cloths_[i];
            if (isMoved(cloth) || cloth.needsSettle || !cloth.hasWritten
                || (cloth.mesh->isSkinned && cloth.rate != ClothRate::Rest)) {
                targets.push_back(i);
            }
        }
        if (targets.empty()) {
            return;
        }
        UpdateNormals(cmdList);

        {
            BarrierBatch barriers(cmdList);
            for (const size_t i : targets) {
                inputs[i].output->BeginWrite(barriers);
            }
        }

        const auto makeConstants = [&](size_t index, uint32_t begin, uint32_t count, bool hasPrevious) {
            const Cloth& cloth = cloths_[index];
            return ClothGpu::PassConstants{
                .begin = begin,
                .count = count,
                .cloth = static_cast<uint32_t>(index),
                .flags = (isMoved(cloth) && hasPrevious ? 0u : ClothGpu::kPassStill)
                    | (cloth.mesh->isSkinned ? ClothGpu::kPassSkinned : 0u),
            };
        };
        const auto bindModel = [&](ShaderBinder& binder, StageIndex stage, size_t index) {
            const BindingTable& bindings = stages_[stage].bindings;
            const DeformedVertexBuffers& output = *inputs[index].output;
            binder.Set(bindings[gClothSourceVertices], inputs[index].sourceVertices);
            binder.Set(bindings[gClothOutputVertices], output.GetVertexUav());
            binder.Set(bindings[gClothPreviousPositions], output.GetPrevPositionUav());
        };
        {
            ShaderBinder binder = BindStage(cmdList, kWriteVertices);
            for (const size_t i : targets) {
                // 布でない頂点は動かないので、最初の 1 回だけ書く
                const Cloth& cloth = cloths_[i];
                const uint32_t count =
                    cloth.hasWritten ? cloth.mesh->clothVertexCount : static_cast<uint32_t>(cloth.mesh->vertices.size());
                bindModel(binder, kWriteVertices, i);
                DispatchElements(cmdList, binder, kWriteVertices,
                    makeConstants(i, cloth.vertexBegin, count, cloth.hasWritten));
            }
        }
        if (HasFollowers()) {
            ShaderBinder binder = BindStage(cmdList, kWriteFollowers);
            for (const size_t i : targets) {
                Cloth& cloth = cloths_[i];
                bindModel(binder, kWriteFollowers, i);
                DispatchElements(cmdList, binder, kWriteFollowers, makeConstants(i, cloth.followerBegin,
                    static_cast<uint32_t>(cloth.mesh->followers.size()), cloth.hasFollowerHistory));
                cloth.hasFollowerHistory = true;
            }
        }

        BarrierBatch barriers(cmdList);
        for (const size_t i : targets) {
            const bool changed = isMoved(cloths_[i]) || !cloths_[i].hasWritten;
            inputs[i].output->EndWrite(barriers, changed);
            cloths_[i].needsSettle = changed;
            cloths_[i].hasWritten = true;
        }
    }

    bool ClothSimulation::HasFollowers() const
    {
        return std::any_of(cloths_.begin(), cloths_.end(),
            [](const Cloth& cloth) { return !cloth.mesh->followers.empty(); });
    }

    void ClothSimulation::UpdateNormals(ID3D12GraphicsCommandList* cmdList)
    {
        if (!HasFollowers()) {
            return;
        }
        ShaderBinder binder = BindStage(cmdList, kNormals);
        for (const Cloth& cloth : cloths_) {
            if (!cloth.mesh->followers.empty()) {
                DispatchBlocks(cmdList, binder, kNormals, cloth.particleBlocks);
            }
        }
        Barrier::UAVAll(cmdList);
    }

    ShaderBinder ClothSimulation::BindStage(
        ID3D12GraphicsCommandList* cmdList, StageIndex index, size_t startIndex)
    {
        Stage& stage = stages_[index];
        cmdList->SetComputeRootSignature(stage.rootSignature.GetRootSignature());
        cmdList->SetPipelineState(stage.pipeline.Get());

        ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
        const BindingTable& bindings = stage.bindings;
        binder.Set(bindings[gClothParticles], buffers_.particles.GpuAddress());
        binder.Set(bindings[gClothTriangles], buffers_.triangles.GpuAddress());
        binder.Set(bindings[gClothConstraints], buffers_.constraints.GpuAddress());
        binder.Set(bindings[gClothInstances], buffers_.instances.GpuAddress());
        binder.Set(bindings[gClothVertices], buffers_.vertices.GpuAddress());
        binder.Set(bindings[gClothColliders], buffers_.colliders.GpuAddress());
        binder.Set(bindings[gClothCollisionTriangles], buffers_.collisionTriangles.GpuAddress());
        binder.Set(bindings[gClothStart], buffers_.positions[startIndex].GpuAddress());
        binder.Set(bindings[gClothPositions], buffers_.positions[1 - startIndex].GpuAddress());
        binder.Set(bindings[gClothVelocities], buffers_.velocities.GpuAddress());
        binder.Set(bindings[gClothOverflow], buffers_.overflow.GpuAddress());
        binder.Set(bindings[gClothCounters], buffers_.counters.GpuAddress());
        binder.Set(bindings[gClothBounds], buffers_.bounds.GpuAddress());
        binder.Set(bindings[gClothNearTriangles], buffers_.nearTriangles.GpuAddress());
        binder.Set(bindings[gClothTargets], buffers_.targets.GpuAddress());
        binder.Set(bindings[gClothPreviousLocals], buffers_.previousLocals.GpuAddress());
        binder.Set(bindings[gClothBlocks], buffers_.blocks.GpuAddress());
        binder.Set(bindings[gClothFollowers], buffers_.followers.GpuAddress());
        binder.Set(bindings[gClothNormals], buffers_.normals.GpuAddress());
        binder.Set(bindings[gClothFollowerPositions], buffers_.followerPositions.GpuAddress());
        binder.Set(bindings[gClothNearParticles], buffers_.nearParticles.GpuAddress());
        binder.Set(bindings[gClothGridHeads], buffers_.gridHeads.GpuAddress());
        binder.Set(bindings[gClothGridNodes], buffers_.gridNodes.GpuAddress());
        binder.Set(bindings[gClothSeparations], buffers_.separations.GpuAddress());
        binder.Set(bindings[gClothImpulses], buffers_.impulses.GpuAddress());
        return binder;
    }

    void ClothSimulation::DispatchBlocks(ID3D12GraphicsCommandList* cmdList, ShaderBinder& binder, StageIndex index,
        const Range& blocks, ClothGpu::PassConstants constants) const
    {
        if (blocks.count == 0) {
            return;
        }
        constants.begin = blocks.begin;
        constants.count = blocks.count;
        const BindingTable& bindings = stages_[index].bindings;
        binder.SetConstants(bindings[gClothPass], constants);
        binder.ValidateBeforeDraw(bindings);
        cmdList->Dispatch(blocks.count, 1, 1);
    }

    void ClothSimulation::DispatchElements(ID3D12GraphicsCommandList* cmdList, ShaderBinder& binder, StageIndex index,
        const ClothGpu::PassConstants& constants) const
    {
        if (constants.count == 0) {
            return;
        }
        const BindingTable& bindings = stages_[index].bindings;
        binder.SetConstants(bindings[gClothPass], constants);
        binder.ValidateBeforeDraw(bindings);
        cmdList->Dispatch(DivRoundUp(constants.count, kGroupSize), 1, 1);
    }

    void ClothSimulation::MeasureBounds(ID3D12GraphicsCommandList* cmdList)
    {
        const size_t bytes = cloths_.size() * sizeof(ClothGpu::Bounds);
        if (!EnsureReadback(*graphics_, boundsReadback_, boundsReadbackBytes_, bytes)) {
            return;
        }
        {
            BarrierBatch barriers(cmdList);
            barriers.Transition(buffers_.boundsClear, D3D12_RESOURCE_STATE_COPY_SOURCE);
            barriers.Transition(buffers_.bounds, D3D12_RESOURCE_STATE_COPY_DEST);
        }
        cmdList->CopyBufferRegion(buffers_.bounds.Get(), 0, buffers_.boundsClear.Get(), 0, bytes);
        Barrier::Transition(cmdList, buffers_.bounds, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        {
            ShaderBinder binder = BindStage(cmdList, kBounds);
            DispatchBlocks(cmdList, binder, kBounds, particleBlocks_.all);
        }

        const uint32_t slot = graphics_->Frame().FrameIndex();
        BoundsFrame& frame = boundsReadback_.Meta(slot);
        frame.cloths.clear();
        frame.seconds = simulatedSeconds_;
        for (const Cloth& cloth : cloths_) {
            frame.cloths.push_back({ cloth.id, cloth.extent.version, cloth.world });
        }
        Barrier::Transition(cmdList, buffers_.bounds, D3D12_RESOURCE_STATE_COPY_SOURCE);
        cmdList->CopyBufferRegion(boundsReadback_.Buffer(slot), 0, buffers_.bounds.Get(), 0, bytes);
        Barrier::Transition(cmdList, buffers_.bounds, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        boundsReadback_.MarkSubmitted(slot, graphics_->Frame());
    }

    void ClothSimulation::CollectBounds()
    {
        if (boundsReadbackBytes_ == 0) {
            return;
        }
        const FrameSync& sync = graphics_->Frame();
        boundsReadback_.ForEachOldestFirst(sync, [&](uint32_t slot) {
            if (!boundsReadback_.TryTakeCompleted(slot, sync)) {
                return;
            }
            const BoundsFrame& frame = boundsReadback_.Meta(slot);
            boundsReadback_.Read(slot, frame.cloths.size() * sizeof(ClothGpu::Bounds), [&](const void* mapped) {
                const auto* const values = static_cast<const ClothGpu::Bounds*>(mapped);
                for (size_t i = 0; i < frame.cloths.size(); ++i) {
                    const BoundsFrame::Entry& entry = frame.cloths[i];
                    const ClothGpu::Bounds& value = values[i];
                    const auto cloth = std::find_if(cloths_.begin(), cloths_.end(), [&entry](const Cloth& candidate) {
                        return candidate.id == entry.id && candidate.extent.version == entry.version;
                    });
                    if (cloth == cloths_.end() || value.low[0] > value.high[0]) {
                        continue;
                    }
                    const auto toWorld = [origin = entry.world.GetTranslation()](const int32_t (&corner)[3]) {
                        return Vector3{ static_cast<float>(corner[0]), static_cast<float>(corner[1]),
                            static_cast<float>(corner[2]) } / ClothGpu::kBoundsScale + origin;
                    };
                    cloth->extent.box = BoundingBox(toWorld(value.low), toWorld(value.high));
                    cloth->extent.speed = static_cast<float>(value.speed) / ClothGpu::kBoundsScale;
                    cloth->extent.world = entry.world;
                    cloth->extent.seconds = frame.seconds;
                    std::erase_if(cloth->extent.pushes,
                        [&frame](const Push& push) { return push.seconds <= frame.seconds; });
                }
            });
        });
    }

    void ClothSimulation::RequestMeasurement()
    {
        measureFrames_ = kMeasureFrames;
    }

    const ClothMeasurement* ClothSimulation::FindMeasurement(uint64_t id) const
    {
        const auto it = std::find_if(measurements_.begin(), measurements_.end(),
            [id](const ClothMeasurement& measurement) { return measurement.id == id; });
        return (it != measurements_.end()) ? &*it : nullptr;
    }

    const ClothSimulation::Cloth* ClothSimulation::FindState(const ClothFrameInput& input) const
    {
        if (input.resetShape) {
            return nullptr;
        }
        const auto it = std::find_if(cloths_.begin(), cloths_.end(), [&input](const Cloth& cloth) {
            return cloth.id == input.id && cloth.mesh == input.mesh && cloth.hasState;
        });
        return (it != cloths_.end()) ? &*it : nullptr;
    }

    std::optional<ClothSimulation::Progress> ClothSimulation::FindProgress(const ClothFrameInput& input) const
    {
        const Cloth* const cloth = FindState(input);
        return cloth ? std::optional(Progress{ cloth->rate, cloth->steppedSeconds }) : std::nullopt;
    }

    BoundingBox ClothSimulation::FindReach(const ClothFrameInput& input) const
    {
        const Cloth* const cloth = FindState(input);
        if (!cloth) {
            return BoundingBox();
        }
        if (cloth->rate == ClothRate::Rest) {
            return cloth->extent.box.TransformBy(MathCore::Matrix::Inverse(cloth->extent.world) * input.world);
        }
        return EstimateReach(cloth->extent, input);
    }

    void ClothSimulation::CopyForMeasurement(ID3D12GraphicsCommandList* cmdList)
    {
        const size_t positionBytes = particleCount_ * sizeof(Vector4);
        const size_t targetBytes = particleCount_ * sizeof(ClothGpu::Target);
        const size_t counterBytes = cloths_.size() * sizeof(uint32_t);
        const size_t bytes = positionBytes + targetBytes + counterBytes;
        if (!EnsureReadback(*graphics_, readback_, readbackBytes_, bytes)) {
            return;
        }

        const uint32_t slot = graphics_->Frame().FrameIndex();
        MeasuredFrame& frame = readback_.Meta(slot);
        frame.cloths.clear();
        frame.particleCount = particleCount_;
        for (const Cloth& cloth : cloths_) {
            const std::span<const ClothGpu::Collider> colliders = cloth.collector.GetColliders();
            frame.cloths.push_back({ cloth.id, cloth.mesh, cloth.particleBegin, cloth.world.GetTranslation(),
                cloth.constants.maxDistance, cloth.rate,
                { colliders.begin(), colliders.end() } });
        }

        struct Copy {
            GpuResource& from;
            size_t bytes;
        };
        const Copy copies[] = {
            { buffers_.positions[0], positionBytes },
            { buffers_.targets, targetBytes },
            { buffers_.counters, counterBytes },
        };
        {
            BarrierBatch barriers(cmdList);
            barriers.UAVAll();
            for (const Copy& copy : copies) {
                barriers.Transition(copy.from, D3D12_RESOURCE_STATE_COPY_SOURCE);
            }
        }
        size_t offset = 0;
        for (const Copy& copy : copies) {
            cmdList->CopyBufferRegion(readback_.Buffer(slot), offset, copy.from.Get(), 0, copy.bytes);
            offset += copy.bytes;
        }
        {
            BarrierBatch barriers(cmdList);
            for (const Copy& copy : copies) {
                barriers.Transition(copy.from, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            }
        }
        readback_.MarkSubmitted(slot, graphics_->Frame());
    }

    void ClothSimulation::CollectMeasurements()
    {
        if (readbackBytes_ == 0) {
            return;
        }
        const FrameSync& sync = graphics_->Frame();
        readback_.ForEachOldestFirst(sync, [&](uint32_t slot) {
            if (!readback_.TryTakeCompleted(slot, sync)) {
                return;
            }
            const MeasuredFrame& frame = readback_.Meta(slot);
            const size_t positionBytes = frame.particleCount * sizeof(Vector4);
            const size_t targetBytes = frame.particleCount * sizeof(ClothGpu::Target);
            const size_t bytes = positionBytes + targetBytes + frame.cloths.size() * sizeof(uint32_t);
            readback_.Read(slot, bytes, [&](const void* mapped) {
                const auto* const start = static_cast<const std::byte*>(mapped);
                const auto* const positions = reinterpret_cast<const Vector4*>(start);
                const auto* const targets = reinterpret_cast<const ClothGpu::Target*>(start + positionBytes);
                const auto* const counters = reinterpret_cast<const uint32_t*>(start + positionBytes + targetBytes);
                measurements_.clear();
                for (size_t i = 0; i < frame.cloths.size(); ++i) {
                    const ClothMeasurementSource& entry = frame.cloths[i];
                    measurements_.push_back(
                        MeasureCloth(entry, positions + entry.particleBegin, targets + entry.particleBegin));
                    measurements_.back().brokenCount = counters[i];
                }
            });
        });
    }
}
