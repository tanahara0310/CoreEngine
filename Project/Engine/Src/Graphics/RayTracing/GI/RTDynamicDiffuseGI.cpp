#include "pch.h"
#include "RTDynamicDiffuseGI.h"

#include <algorithm>
#include <cmath>
#include <exception>
#include <iterator>

#include "Camera/View/ViewInfo.h"
#include "Graphics/Pipeline/ComputePipelineUtil.h"
#include "Graphics/Pipeline/PipelineStateManager.h"
#include "Graphics/Render/GBuffer/GBufferManager.h"
#include "Graphics/Render/Pass/RenderPass.h"
#include "Graphics/RHI/Barrier/BarrierBatch.h"
#include "Graphics/RHI/Debug/GpuStageScope.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RHI/Resource/UploadRing.h"
#include "Graphics/RayTracing/AccelerationStructureManager.h"
#include "Graphics/RayTracing/RTHitShading.h"
#include "Graphics/RootSignature/RootSignatureConfig.h"
#include "Graphics/RootSignature/ShaderBinder.h"
#include "Graphics/Shader/CBufferLayout.h"
#include "Graphics/Shader/CBufferReflectionCheck.h"
#include "Graphics/Shader/ShaderProgram.h"
#include "Math/IntegerMath.h"
#include "Utility/CVar/CVar.h"
#include "Utility/FrameRate/Time.h"
#include "Utility/Logger/Logger.h"

namespace CoreEngine
{
    namespace
    {
        CVar<bool> cvEnabled{
            "r.DDGI.Enabled", false,
            "動く光の照り返し（DDGI）。格子に並べた点から全方向へレイを撃ち、当たった面の明るさを点に覚えさせる。"
            "入れたときに点の画像を作る" };

        CVar<Vector3> cvVolumeCenter{
            "r.DDGI.Volume.Center", Vector3{ 0.0f, 4.0f, 0.0f },
            "点を並べる入れ物の中心 [m]。入れ物の大きさは点の間隔 × 点の数（24 × 12 × 24）" };

        CVar<float> cvProbeSpacing{
            "r.DDGI.Volume.Spacing", 1.5f,
            "点の間隔 [m]。小さいほど細かい照り返しを拾えるが、覆う広さが狭くなる",
            CVarRange{ 0.25f, 16.0f } };

        CVar<int> cvRaysPerProbe{
            "r.DDGI.RaysPerProbe", 128,
            "1 点から 1 回に撃つレイの本数。多いほど点の値のざわつきが減り、重くなる",
            CVarRange{ 32.0f, 256.0f } };

        CVar<int> cvProbesPerFrame{
            "r.DDGI.ProbesPerFrame", 4096,
            "1 フレームに測る点の数の上限。全部の点を測り終えるまで、残りは次のフレームへ回す",
            CVarRange{ 64.0f, 8192.0f } };

        CVar<float> cvHysteresis{
            "r.DDGI.Hysteresis", 0.97f,
            "前の値を残す割合。大きいほどなめらかだが、光が変わったときの追従が遅れる",
            CVarRange{ 0.0f, 0.995f } };

        CVar<float> cvMaxRayDistance{
            "r.DDGI.MaxRayDistance", 200.0f,
            "点から撃つレイの長さ [m]。これより遠い物は当たらず、空として数える",
            CVarRange{ 1.0f, 2000.0f } };

        CVar<float> cvNormalBias{
            "r.DDGI.NormalBias", 0.1f,
            "読む位置を面の法線の向きへずらす量（点の間隔に対する割合）。大きいほど壁の向こうの光が漏れにくい",
            CVarRange{ 0.0f, 1.0f } };

        CVar<float> cvViewBias{
            "r.DDGI.ViewBias", 0.2f,
            "読む位置を視点の向きへずらす量（点の間隔に対する割合）",
            CVarRange{ 0.0f, 1.0f } };

        CVar<float> cvIntensity{
            "r.DDGI.Intensity", 1.0f,
            "照り返しの強さ",
            CVarRange{ 0.0f, 4.0f } };

        CVar<float> cvBackfaceRatio{
            "r.DDGI.BackfaceRatio", 0.25f,
            "面の裏に当たったレイがこの割合を超えた点は、物に埋まっているとみなす（外へずらし、出られなければ使わない）",
            CVarRange{ 0.0f, 1.0f } };

        CVar<bool> cvProbeRelocation{
            "r.DDGI.Probe.Relocation", true,
            "物に埋まった点と面に近すぎる点を、格子の位置から点の間隔の 45% まで外へずらす" };

        CVar<bool> cvProbeClassification{
            "r.DDGI.Probe.Classification", true,
            "物に埋まった点と、まわりに面が無い点を使わない（測り直さず、読む側も数えない）" };

        CVar<float> cvProbeMinSurfaceDistance{
            "r.DDGI.Probe.MinSurfaceDistance", 0.2f,
            "点をずらすとき、面からこの距離まで離す（点の間隔に対する割合）",
            CVarRange{ 0.0f, 0.45f } };

        CVar<bool> cvDebugProbes{
            "r.DDGI.Debug.Probes", false,
            "点を球で描く。球の色はその向きに面した白い面の明るさ。紫はまだ一度も測っていない点、"
            "暗い赤は物に埋まった点、小さな灰色はまわりに面が無い点",
            CVarRange{}, CVarFlags::NoSave };

        CVar<float> cvDebugProbeRadius{
            "r.DDGI.Debug.ProbeRadius", 0.12f,
            "点の球の半径（点の間隔に対する割合）",
            CVarRange{ 0.02f, 0.5f }, CVarFlags::NoSave };

        CVar<int> cvDebugView{
            "r.DDGI.Debug.View", 0,
            "画面の表示。0 = 通常 / 1 = 白い面が環境光の拡散で受ける明るさだけ（入れ物の中は点の値、外は空の光）",
            CVarRange{ 0.0f, 1.0f }, CVarFlags::NoSave };

        /// @brief 点の照り返しの画像の形式
        constexpr DXGI_FORMAT kIrradianceFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
        /// @brief 点の距離の画像の形式（平均と二乗の平均）
        constexpr DXGI_FORMAT kDistanceFormat = DXGI_FORMAT_R16G16_FLOAT;
        /// @brief 点の状態の画像の形式（ずらした量と測り直した回数）
        constexpr DXGI_FORMAT kProbeDataFormat = DXGI_FORMAT_R32G32B32A32_FLOAT;
        /// @brief 1 フレームのレイの結果の画像の形式（明るさと距離）
        constexpr DXGI_FORMAT kRayDataFormat = DXGI_FORMAT_R32G32B32A32_FLOAT;
        /// @brief 距離の画素に効くレイの表の形式（レイの番号と重み）
        constexpr DXGI_FORMAT kDistanceWeightsFormat = DXGI_FORMAT_R32G32_FLOAT;
        /// @brief 点の画像を読み書きしない間の状態（描く段もライティングも読める）
        constexpr D3D12_RESOURCE_STATES kProbeReadState = D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE;
        /// @brief 空へ抜けたレイが読む空のキューブマップのミップ（ぼかした空）
        constexpr float kSkyMip = 3.0f;
        /// @brief 点の球の頂点の数（DDGIProbeDebug.hlsli の kDDGIProbeSphereVertexCount と同じ）
        constexpr UINT kProbeSphereVertexCount = 16 * 8 * 6;

        /// @brief DDGITrace.CS.hlsl・DDGIBlend.hlsli の DDGIUpdateConstants
        struct alignas(16) DDGIUpdateConstants {
            Matrix4x4 rayRotation;    // offset  0
            uint32_t updateStart;     // offset 64
            uint32_t updateCount;     // offset 68
            uint32_t totalProbeCount; // offset 72
            float hysteresis;         // offset 76
            float maxRayDistance;     // offset 80
            float backfaceRatio;      // offset 84
            float skyMip;             // offset 88
            uint32_t pad0;            // offset 92
        };
        static_assert(sizeof(DDGIUpdateConstants) == 96, "DDGIUpdateConstants と HLSL の cbuffer の大きさが違う");

        constexpr Cb::Field kDDGIUpdateConstantsFields[] = {
            CB_FIELD(DDGIUpdateConstants, rayRotation),
            CB_FIELD(DDGIUpdateConstants, updateStart), CB_FIELD(DDGIUpdateConstants, updateCount),
            CB_FIELD(DDGIUpdateConstants, totalProbeCount), CB_FIELD(DDGIUpdateConstants, hysteresis),
            CB_FIELD(DDGIUpdateConstants, maxRayDistance), CB_FIELD(DDGIUpdateConstants, backfaceRatio),
            CB_FIELD(DDGIUpdateConstants, skyMip), CB_FIELD(DDGIUpdateConstants, pad0),
        };
        CB_VERIFY_LAYOUT(DDGIUpdateConstants, kDDGIUpdateConstantsFields);
        CB_BIND_HLSL(DDGIUpdateConstants, kDDGIUpdateConstantsFields, "DDGIUpdateConstants");

        constexpr Cb::Field kDDGIVolumeFields[] = {
            CB_FIELD(DDGIVolumeGpu, cascadeOriginSpacing), CB_FIELD(DDGIVolumeGpu, cascadeScroll),
            CB_FIELD(DDGIVolumeGpu, probeCountX), CB_FIELD(DDGIVolumeGpu, probeCountY),
            CB_FIELD(DDGIVolumeGpu, probeCountZ), CB_FIELD(DDGIVolumeGpu, cascadeCount),
            CB_FIELD(DDGIVolumeGpu, irradianceTexelSize), CB_FIELD(DDGIVolumeGpu, distanceTexelSize),
            CB_FIELD(DDGIVolumeGpu, normalBias), CB_FIELD(DDGIVolumeGpu, viewBias),
            CB_FIELD(DDGIVolumeGpu, intensity), CB_FIELD(DDGIVolumeGpu, raysPerProbe),
        };
        CB_VERIFY_LAYOUT(DDGIVolumeGpu, kDDGIVolumeFields);
        CB_BIND_HLSL(DDGIVolumeGpu, kDDGIVolumeFields, "gDDGIVolume");

        /// @brief DDGIProbeState.CS.hlsl の DDGIProbeStateConstants
        struct alignas(16) DDGIProbeStateConstants {
            uint32_t updateStart;     // offset  0
            uint32_t updateCount;     // offset  4
            uint32_t totalProbeCount; // offset  8
            float backfaceRatio;      // offset 12
            float minSurfaceRatio;    // offset 16
            uint32_t relocation;      // offset 20
            uint32_t classification;  // offset 24
            uint32_t pad0;            // offset 28
        };
        static_assert(sizeof(DDGIProbeStateConstants) == 32, "DDGIProbeStateConstants と HLSL の cbuffer の大きさが違う");

        constexpr Cb::Field kDDGIProbeStateConstantsFields[] = {
            CB_FIELD(DDGIProbeStateConstants, updateStart), CB_FIELD(DDGIProbeStateConstants, updateCount),
            CB_FIELD(DDGIProbeStateConstants, totalProbeCount), CB_FIELD(DDGIProbeStateConstants, backfaceRatio),
            CB_FIELD(DDGIProbeStateConstants, minSurfaceRatio), CB_FIELD(DDGIProbeStateConstants, relocation),
            CB_FIELD(DDGIProbeStateConstants, classification), CB_FIELD(DDGIProbeStateConstants, pad0),
        };
        CB_VERIFY_LAYOUT(DDGIProbeStateConstants, kDDGIProbeStateConstantsFields);
        CB_BIND_HLSL(DDGIProbeStateConstants, kDDGIProbeStateConstantsFields, "DDGIProbeStateConstants");

        /// @brief DDGIResetProbes.CS.hlsl の DDGIResetConstants
        struct alignas(16) DDGIResetConstants {
            uint32_t atlasWidth;  // offset  0
            uint32_t atlasHeight; // offset  4
            uint32_t pad0;        // offset  8
            uint32_t pad1;        // offset 12
        };
        static_assert(sizeof(DDGIResetConstants) == 16, "DDGIResetConstants と HLSL の cbuffer の大きさが違う");

        constexpr Cb::Field kDDGIResetConstantsFields[] = {
            CB_FIELD(DDGIResetConstants, atlasWidth), CB_FIELD(DDGIResetConstants, atlasHeight),
            CB_FIELD(DDGIResetConstants, pad0), CB_FIELD(DDGIResetConstants, pad1),
        };
        CB_VERIFY_LAYOUT(DDGIResetConstants, kDDGIResetConstantsFields);
        CB_BIND_HLSL(DDGIResetConstants, kDDGIResetConstantsFields, "DDGIResetConstants");

        /// @brief DDGIProbeDebug.hlsli の DDGIProbeDebugConstants
        struct alignas(16) DDGIProbeDebugConstants {
            Matrix4x4 viewProjection;     // offset   0
            Matrix4x4 prevViewProjection; // offset  64
            float probeRadius;            // offset 128
            uint32_t probeCount;          // offset 132
            uint32_t pad0;                // offset 136
            uint32_t pad1;                // offset 140
        };
        static_assert(sizeof(DDGIProbeDebugConstants) == 144, "DDGIProbeDebugConstants と HLSL の cbuffer の大きさが違う");

        constexpr Cb::Field kDDGIProbeDebugConstantsFields[] = {
            CB_FIELD(DDGIProbeDebugConstants, viewProjection), CB_FIELD(DDGIProbeDebugConstants, prevViewProjection),
            CB_FIELD(DDGIProbeDebugConstants, probeRadius), CB_FIELD(DDGIProbeDebugConstants, probeCount),
            CB_FIELD(DDGIProbeDebugConstants, pad0), CB_FIELD(DDGIProbeDebugConstants, pad1),
        };
        CB_VERIFY_LAYOUT(DDGIProbeDebugConstants, kDDGIProbeDebugConstantsFields);
        CB_BIND_HLSL(DDGIProbeDebugConstants, kDDGIProbeDebugConstantsFields, "DDGIProbeDebugConstants");

        namespace ProbeStateBind {
            enum Slot : size_t { DDGIProbeStateConstants, gDDGIVolume, RTHitShadingConstants, gScene, gDDGIProbeData, Count };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "DDGIProbeStateConstants", ShaderBindingType::CBV, BindingUsage::Required },
                { "gDDGIVolume",             ShaderBindingType::CBV, BindingUsage::Required },
                { "RTHitShadingConstants",   ShaderBindingType::CBV, BindingUsage::Required },
                { "gScene",                  ShaderBindingType::SRV, BindingUsage::Required },
                { "gDDGIProbeData",          ShaderBindingType::UAV, BindingUsage::Required },
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }

        namespace TraceBind {
            enum Slot : size_t {
                DDGIUpdateConstants, gDDGIVolume, RTHitShadingConstants, gScene,
                gDDGIIrradiance, gDDGIDistance, gDDGIProbeData, gDDGIRayData, Count
            };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "DDGIUpdateConstants",   ShaderBindingType::CBV, BindingUsage::Required },
                { "gDDGIVolume",           ShaderBindingType::CBV, BindingUsage::Required },
                { "RTHitShadingConstants", ShaderBindingType::CBV, BindingUsage::Required },
                { "gScene",                ShaderBindingType::SRV, BindingUsage::Required },
                { "gDDGIIrradiance",       ShaderBindingType::SRV, BindingUsage::Required },
                { "gDDGIDistance",         ShaderBindingType::SRV, BindingUsage::Required },
                { "gDDGIProbeData",        ShaderBindingType::SRV, BindingUsage::Required },
                { "gDDGIRayData",          ShaderBindingType::UAV, BindingUsage::Required },
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }

        namespace DistanceWeightsBind {
            enum Slot : size_t { DDGIUpdateConstants, gDDGIVolume, gDDGIDistanceWeights, Count };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "DDGIUpdateConstants",  ShaderBindingType::CBV, BindingUsage::Required },
                { "gDDGIVolume",          ShaderBindingType::CBV, BindingUsage::Required },
                { "gDDGIDistanceWeights", ShaderBindingType::UAV, BindingUsage::Required },
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }

        namespace BlendIrradianceBind {
            enum Slot : size_t { DDGIUpdateConstants, gDDGIVolume, gDDGIRayData, gDDGIOutput, gDDGIProbeData, Count };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "DDGIUpdateConstants", ShaderBindingType::CBV, BindingUsage::Required },
                { "gDDGIVolume",         ShaderBindingType::CBV, BindingUsage::Required },
                { "gDDGIRayData",        ShaderBindingType::SRV, BindingUsage::Required },
                { "gDDGIOutput",         ShaderBindingType::UAV, BindingUsage::Required },
                { "gDDGIProbeData",      ShaderBindingType::UAV, BindingUsage::Required },
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }

        namespace BlendDistanceBind {
            enum Slot : size_t {
                DDGIUpdateConstants, gDDGIVolume, gDDGIRayData, gDDGIDistanceWeights, gDDGIOutput, gDDGIProbeData, Count
            };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "DDGIUpdateConstants",  ShaderBindingType::CBV, BindingUsage::Required },
                { "gDDGIVolume",          ShaderBindingType::CBV, BindingUsage::Required },
                { "gDDGIRayData",         ShaderBindingType::SRV, BindingUsage::Required },
                { "gDDGIDistanceWeights", ShaderBindingType::SRV, BindingUsage::Required },
                { "gDDGIOutput",          ShaderBindingType::UAV, BindingUsage::Required },
                { "gDDGIProbeData",       ShaderBindingType::UAV, BindingUsage::Required },
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }

        namespace ResetBind {
            enum Slot : size_t { DDGIResetConstants, gDDGIProbeData, Count };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "DDGIResetConstants", ShaderBindingType::CBV, BindingUsage::Required },
                { "gDDGIProbeData",     ShaderBindingType::UAV, BindingUsage::Required },
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }

        namespace ProbeDebugBind {
            enum Slot : size_t { DDGIProbeDebugConstants, gDDGIVolume, gDDGIProbeData, gDDGIIrradiance, Count };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "DDGIProbeDebugConstants", ShaderBindingType::CBV, BindingUsage::Required },
                { "gDDGIVolume",             ShaderBindingType::CBV, BindingUsage::Required },
                { "gDDGIProbeData",          ShaderBindingType::SRV, BindingUsage::Required },
                { "gDDGIIrradiance",         ShaderBindingType::SRV, BindingUsage::Required },
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }

        /// @brief 整数の乱数（PCG のハッシュ）
        uint32_t HashPcg(uint32_t value)
        {
            const uint32_t state = value * 747796405u + 2891336453u;
            const uint32_t word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
            return (word >> 22u) ^ word;
        }

        /// @brief 0 以上 1 未満の乱数
        float HashToUnit(uint32_t value)
        {
            return static_cast<float>(HashPcg(value) >> 8) * (1.0f / 16777216.0f);
        }

        /// @brief seed 番目の、向きのそろわない回転
        Matrix4x4 MakeRandomRotation(uint32_t seed)
        {
            const float z = HashToUnit(seed * 3u + 0u) * 2.0f - 1.0f;
            const float phi = HashToUnit(seed * 3u + 1u) * 6.28318531f;
            const float radius = std::sqrt((std::max)(0.0f, 1.0f - z * z));
            const Vector3 axis{ radius * std::cos(phi), radius * std::sin(phi), z };
            const float angle = HashToUnit(seed * 3u + 2u) * 6.28318531f;
            return MathCore::Matrix::MakeRotateAxisAngle(axis, angle);
        }
    }

    RTDynamicDiffuseGI::RTDynamicDiffuseGI() = default;

    RTDynamicDiffuseGI::~RTDynamicDiffuseGI()
    {
        if (probeDebugRegistered_) {
            GBufferDrawers::Remove(this);
        }
    }

    bool RTDynamicDiffuseGI::IsEnabledByCVar()
    {
        return cvEnabled.Get();
    }

    bool RTDynamicDiffuseGI::CreateComputePipeline(const RTEffectInitContext& init, const wchar_t* file, const char* name,
        const ShaderBindingDecl* decls, size_t declCount, bool hitShading, ComputePipeline& out)
    {
        Logger& log = Logger::GetInstance();
        const ShaderProgram* program = init.shaderProgramCache->GetOrCreateCompute(file, name, L"cs_6_6");
        if (!program) {
            log.Errorf(LogCategory::Graphics, LogSubCategory::Pipeline, "{}: シェーダーをコンパイルできませんでした", name);
            return false;
        }

        RootSignatureConfig config;
        if (hitShading) {
            // 物の材質の表とテクスチャをヒープ内の番号で引く（Include/RayTracing/RTSceneTables.hlsli）
            config.SetFlags(D3D12_ROOT_SIGNATURE_FLAG_CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED);
            config.ConfigureSampler("gLinearWrap", SamplerConfig::Linear());
            config.ConfigureSampler("gDDGISampler", SamplerConfig::LinearClamp());
        }
        else {
            config.SetFlags(D3D12_ROOT_SIGNATURE_FLAG_NONE);
        }
        const auto buildResult = out.rootSignature.Build(dxCommon_->GetDevice(), program->GetReflection(), config);
        if (!buildResult.success) {
            log.Errorf(LogCategory::Graphics, LogSubCategory::Pipeline,
                "{}: ルートシグネチャを作れませんでした: {}", name, buildResult.errorMessage);
            return false;
        }

        try {
            out.bindings = BindingTable::Resolve(program->GetReflection(), decls, declCount, name);
        }
        catch (const std::exception& e) {
            log.Errorf(LogCategory::Graphics, LogSubCategory::Pipeline,
                "{}: シェーダーの結線が宣言と合いません: {}", name, e.what());
            return false;
        }

        out.pipelineState = ComputePipelineUtil::Create(
            dxCommon_->GetDevice(), out.rootSignature.GetRootSignature(), program->GetCS(), name);
        return out.pipelineState != nullptr;
    }

    bool RTDynamicDiffuseGI::CreateProbeDebugPipeline(const RTEffectInitContext& init)
    {
        Logger& log = Logger::GetInstance();
        const ShaderProgram* program = init.shaderProgramCache->GetOrCreateGraphics(
            L"DDGIProbeDebug.VS.hlsl", L"DDGIProbeDebug.PS.hlsl", "DDGIProbeDebug", L"vs_6_6", L"ps_6_6");
        if (!program) {
            log.Errorf(LogCategory::Graphics, LogSubCategory::Pipeline, "DDGIProbeDebug: シェーダーをコンパイルできませんでした");
            return false;
        }

        RootSignatureConfig config;
        config.ConfigureSampler("gDDGISampler", SamplerConfig::LinearClamp());
        const auto buildResult = probeDebugRootSignature_.Build(dxCommon_->GetDevice(), program->GetReflection(), config);
        if (!buildResult.success) {
            log.Errorf(LogCategory::Graphics, LogSubCategory::Pipeline,
                "DDGIProbeDebug: ルートシグネチャを作れませんでした: {}", buildResult.errorMessage);
            return false;
        }

        try {
            probeDebugBindings_ = BindingTable::Resolve(
                program->GetReflection(), ProbeDebugBind::kDecls, ProbeDebugBind::Count, "DDGIProbeDebug");
        }
        catch (const std::exception& e) {
            log.Errorf(LogCategory::Graphics, LogSubCategory::Pipeline,
                "DDGIProbeDebug: シェーダーの結線が宣言と合いません: {}", e.what());
            return false;
        }

        probeDebugPipelines_ = std::make_unique<PipelineStateManager>();
        PipelineStateBuilder builder = probeDebugPipelines_->CreateBuilder();
        builder.SetDebugName("DDGIProbeDebug")
            .SetInputLayoutFromReflection(program->GetReflection())
            .SetRasterizer(D3D12_CULL_MODE_NONE, D3D12_FILL_MODE_SOLID)
            .SetDepthStencil(true, true)
            .SetPrimitiveTopology(D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE)
            .SetRenderTargetFormats(GBufferManager::kRenderTargetFormats,
                static_cast<UINT>(std::size(GBufferManager::kRenderTargetFormats)));
        if (!builder.BuildGBuffer(dxCommon_->GetDevice(), program->GetVS(), program->GetPS(),
                probeDebugRootSignature_.GetRootSignature())) {
            log.Errorf(LogCategory::Graphics, LogSubCategory::Pipeline, "DDGIProbeDebug: PSO を作れませんでした");
            return false;
        }
        probeDebugPipelineState_ = probeDebugPipelines_->GetPipelineState();
        return probeDebugPipelineState_ != nullptr;
    }

    bool RTDynamicDiffuseGI::Initialize(const RTEffectInitContext& init)
    {
        dxCommon_ = init.dxCommon;
        descriptorAllocator_ = init.descriptorAllocator;
        asMgr_ = init.asMgr;
        if (!dxCommon_ || !descriptorAllocator_ || !asMgr_ || !init.shaderProgramCache) {
            return false;
        }

        initialized_ =
            CreateComputePipeline(init, L"DDGIProbeState.CS.hlsl", "DDGIProbeState",
                ProbeStateBind::kDecls, ProbeStateBind::Count, true, probeStatePipeline_)
            && CreateComputePipeline(init, L"DDGITrace.CS.hlsl", "DDGITrace",
                TraceBind::kDecls, TraceBind::Count, true, tracePipeline_)
            && CreateComputePipeline(init, L"DDGIDistanceWeights.CS.hlsl", "DDGIDistanceWeights",
                DistanceWeightsBind::kDecls, DistanceWeightsBind::Count, false, distanceWeightsPipeline_)
            && CreateComputePipeline(init, L"DDGIBlendIrradiance.CS.hlsl", "DDGIBlendIrradiance",
                BlendIrradianceBind::kDecls, BlendIrradianceBind::Count, false, blendIrradiancePipeline_)
            && CreateComputePipeline(init, L"DDGIBlendDistance.CS.hlsl", "DDGIBlendDistance",
                BlendDistanceBind::kDecls, BlendDistanceBind::Count, false, blendDistancePipeline_)
            && CreateComputePipeline(init, L"DDGIResetProbes.CS.hlsl", "DDGIResetProbes",
                ResetBind::kDecls, ResetBind::Count, false, resetPipeline_);
        if (initialized_ && !CreateProbeDebugPipeline(init)) {
            // 点の球が描けなくても照り返しは測る
            probeDebugPipelineState_ = nullptr;
        }
        return initialized_;
    }

    void RTDynamicDiffuseGI::BeginFrame()
    {
        const bool drawProbes = initialized_ && probeDebugPipelineState_ && cvEnabled.Get() && cvDebugProbes.Get();
        if (drawProbes != probeDebugRegistered_) {
            if (drawProbes) {
                GBufferDrawers::Add(this);
            }
            else {
                GBufferDrawers::Remove(this);
            }
            probeDebugRegistered_ = drawProbes;
        }
    }

    void RTDynamicDiffuseGI::SyncSettingsFromCVars()
    {
        settings_.enabled = cvEnabled.Get();
        settings_.volumeCenter = cvVolumeCenter.Get();
        settings_.probeSpacing = cvProbeSpacing.Get();
        settings_.raysPerProbe = cvRaysPerProbe.Get();
        settings_.probesPerFrame = cvProbesPerFrame.Get();
        settings_.hysteresis = cvHysteresis.Get();
        settings_.maxRayDistance = cvMaxRayDistance.Get();
        settings_.normalBias = cvNormalBias.Get();
        settings_.viewBias = cvViewBias.Get();
        settings_.intensity = cvIntensity.Get();
        settings_.backfaceRatio = cvBackfaceRatio.Get();
        settings_.relocation = cvProbeRelocation.Get();
        settings_.classification = cvProbeClassification.Get();
        settings_.minSurfaceRatio = cvProbeMinSurfaceDistance.Get();
        settings_.debugProbes = cvDebugProbes.Get();
        settings_.debugProbeRadius = cvDebugProbeRadius.Get();
        settings_.debugView = cvDebugView.Get();
    }

    void RTDynamicDiffuseGI::BuildVolume()
    {
        const float spacing = (std::max)(settings_.probeSpacing, 0.01f);
        const Vector3& center = settings_.volumeCenter;
        // 入れ物を動かしたら、点の値を持ち越さずに測り直す
        if (center.x != appliedCenter_.x || center.y != appliedCenter_.y || center.z != appliedCenter_.z
            || spacing != appliedSpacing_) {
            appliedCenter_ = center;
            appliedSpacing_ = spacing;
            needsReset_ = true;
        }

        volume_ = {};
        volume_.probeCountX = kProbeCountX;
        volume_.probeCountY = kProbeCountY;
        volume_.probeCountZ = kProbeCountZ;
        volume_.cascadeCount = 1;
        const Vector3 halfExtent{
            static_cast<float>(kProbeCountX - 1) * spacing * 0.5f,
            static_cast<float>(kProbeCountY - 1) * spacing * 0.5f,
            static_cast<float>(kProbeCountZ - 1) * spacing * 0.5f };
        volume_.cascadeOriginSpacing[0] = Vector4{
            center.x - halfExtent.x, center.y - halfExtent.y, center.z - halfExtent.z, spacing };
        const UINT irradianceWidth = kProbeCountX * kProbeCountY * kIrradianceTexels;
        const UINT irradianceHeight = kProbeCountZ * volume_.cascadeCount * kIrradianceTexels;
        const UINT distanceWidth = kProbeCountX * kProbeCountY * kDistanceTexels;
        const UINT distanceHeight = kProbeCountZ * volume_.cascadeCount * kDistanceTexels;
        volume_.irradianceTexelSize = Vector2{ 1.0f / static_cast<float>(irradianceWidth), 1.0f / static_cast<float>(irradianceHeight) };
        volume_.distanceTexelSize = Vector2{ 1.0f / static_cast<float>(distanceWidth), 1.0f / static_cast<float>(distanceHeight) };
        volume_.normalBias = settings_.normalBias;
        volume_.viewBias = settings_.viewBias;
        volume_.intensity = settings_.intensity;
        volume_.raysPerProbe = static_cast<uint32_t>(std::clamp(settings_.raysPerProbe, 1, static_cast<int>(kMaxRaysPerProbe)));
    }

    bool RTDynamicDiffuseGI::EnsureTextures()
    {
        const UINT probeColumns = volume_.probeCountX * volume_.probeCountY;
        const UINT probeRows = volume_.probeCountZ * volume_.cascadeCount;
        const UINT updateRows = static_cast<UINT>((std::max)(settings_.probesPerFrame, 1));

        ID3D12Resource* const previousIrradiance = textures_.GetResource(kSlotIrradiance);
        ID3D12Resource* const previousDistance = textures_.GetResource(kSlotDistance);
        ID3D12Resource* const previousProbeData = textures_.GetResource(kSlotProbeData);

        RayTracingOutputViewSet::TextureOptions options{};
        options.format = kIrradianceFormat;
        texturesReady_ = textures_.EnsureTexture(dxCommon_, descriptorAllocator_,
            probeColumns * kIrradianceTexels, probeRows * kIrradianceTexels, kSlotIrradiance, "DDGI", "DDGI_Irradiance", options);
        options.format = kDistanceFormat;
        texturesReady_ = texturesReady_ && textures_.EnsureTexture(dxCommon_, descriptorAllocator_,
            probeColumns * kDistanceTexels, probeRows * kDistanceTexels, kSlotDistance, "DDGI", "DDGI_Distance", options);
        options.format = kProbeDataFormat;
        texturesReady_ = texturesReady_ && textures_.EnsureTexture(dxCommon_, descriptorAllocator_,
            probeColumns, probeRows, kSlotProbeData, "DDGI", "DDGI_ProbeData", options);
        options.format = kRayDataFormat;
        texturesReady_ = texturesReady_ && textures_.EnsureTexture(dxCommon_, descriptorAllocator_,
            volume_.raysPerProbe, updateRows, kSlotRayData, "DDGI", "DDGI_RayData", options);
        const UINT distanceInterior = kDistanceTexels - 2;
        options.format = kDistanceWeightsFormat;
        texturesReady_ = texturesReady_ && textures_.EnsureTexture(dxCommon_, descriptorAllocator_,
            1 + kDistanceWeightEntries, distanceInterior * distanceInterior, kSlotDistanceWeights,
            "DDGI", "DDGI_DistanceWeights", options);

        // 作り直した画像は、点を測っていない状態へ戻す
        if (textures_.GetResource(kSlotIrradiance) != previousIrradiance
            || textures_.GetResource(kSlotDistance) != previousDistance
            || textures_.GetResource(kSlotProbeData) != previousProbeData) {
            needsReset_ = true;
        }
        return texturesReady_;
    }

    void RTDynamicDiffuseGI::ResetProbes(ID3D12GraphicsCommandList* cmdList)
    {
        GpuResource& probeData = textures_.Resource(kSlotProbeData);
        {
            BarrierBatch batch(cmdList);
            batch.Transition(probeData, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }

        DDGIResetConstants constants{};
        constants.atlasWidth = textures_.GetWidth(kSlotProbeData);
        constants.atlasHeight = textures_.GetHeight(kSlotProbeData);

        cmdList->SetComputeRootSignature(resetPipeline_.rootSignature.GetRootSignature());
        cmdList->SetPipelineState(resetPipeline_.pipelineState.Get());
        ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
        binder.Set(resetPipeline_.bindings[ResetBind::DDGIResetConstants], dxCommon_->GetUploadRing().AllocateConstants(constants));
        binder.Set(resetPipeline_.bindings[ResetBind::gDDGIProbeData], textures_.GetUAVHandle(kSlotProbeData));
        binder.ValidateBeforeDraw(resetPipeline_.bindings);
        cmdList->Dispatch(DivRoundUp(constants.atlasWidth, 8u), DivRoundUp(constants.atlasHeight, 8u), 1);

        BarrierBatch batch(cmdList);
        batch.UAV(probeData);

        needsReset_ = false;
        hasUpdated_ = false;
        nextProbe_ = 0;
    }

    void RTDynamicDiffuseGI::Update(ID3D12GraphicsCommandList* cmdList, uint64_t frameNumber,
        const RTHitShadingInput& hitShading, GpuTimestampProfiler* profiler)
    {
        if (lastUpdateFrame_ == frameNumber) {
            return;
        }
        // 切っていた間があれば、点の値を持ち越さずに測り直す
        if (lastUpdateFrame_ + 1 != frameNumber) {
            needsReset_ = true;
        }
        lastUpdateFrame_ = frameNumber;
        SyncSettingsFromCVars();

        // 失敗した経路でも状態がデバッグ窓に出るように、先に埋める
        dispatchInfo_ = {};
        dispatchInfo_.passName = "DDGI";
        dispatchInfo_.blasCount = asMgr_ ? asMgr_->GetBLASCount() : 0;

        if (!settings_.enabled) {
            dispatchInfo_.status = RayTracingDispatchStatus::Skipped;
            return;
        }
        if (!initialized_) {
            dispatchInfo_.status = RayTracingDispatchStatus::NotInitialized;
            return;
        }
        if (!asMgr_ || !asMgr_->IsSupported()) {
            dispatchInfo_.status = RayTracingDispatchStatus::RayTracingUnsupported;
            return;
        }
        if (!asMgr_->IsTLASReady()) {
            dispatchInfo_.status = RayTracingDispatchStatus::NoTLAS;
            return;
        }
        if (!cmdList) {
            dispatchInfo_.status = RayTracingDispatchStatus::InvalidCommandList;
            return;
        }
        if (!hitShading.enabled) {
            dispatchInfo_.status = RayTracingDispatchStatus::Skipped;
            return;
        }

        BuildVolume();
        if (!EnsureTextures()) {
            dispatchInfo_.status = RayTracingDispatchStatus::OutputAllocationFailed;
            return;
        }
        if (needsReset_) {
            ResetProbes(cmdList);
        }

        const uint32_t totalProbes = volume_.probeCountX * volume_.probeCountY * volume_.probeCountZ * volume_.cascadeCount;
        const uint32_t updateCount = (std::min)(static_cast<uint32_t>(textures_.GetHeight(kSlotRayData)), totalProbes);
        const uint32_t rayCount = volume_.raysPerProbe;

        DDGIUpdateConstants constants{};
        constants.rayRotation = MakeRandomRotation(rotationSeed_++);
        constants.updateStart = nextProbe_;
        constants.updateCount = updateCount;
        constants.totalProbeCount = totalProbes;
        constants.hysteresis = settings_.hysteresis;
        constants.maxRayDistance = settings_.maxRayDistance;
        constants.backfaceRatio = settings_.backfaceRatio;
        constants.skyMip = kSkyMip;
        nextProbe_ = (nextProbe_ + updateCount) % totalProbes;

        UploadRing& ring = dxCommon_->GetUploadRing();
        const D3D12_GPU_VIRTUAL_ADDRESS constantsAddress = ring.AllocateConstants(constants);
        const D3D12_GPU_VIRTUAL_ADDRESS volumeAddress = ring.AllocateConstants(volume_);
        const D3D12_GPU_VIRTUAL_ADDRESS hitShadingAddress = UploadRTHitShadingConstants(*dxCommon_, hitShading);

        GpuResource& irradiance = textures_.Resource(kSlotIrradiance);
        GpuResource& distance = textures_.Resource(kSlotDistance);
        GpuResource& probeData = textures_.Resource(kSlotProbeData);
        GpuResource& rayData = textures_.Resource(kSlotRayData);
        GpuResource& distanceWeights = textures_.Resource(kSlotDistanceWeights);

        // 測る点の置き場所と、使うかどうかを決める
        {
            BarrierBatch batch(cmdList);
            batch.Transition(probeData, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }
        cmdList->SetComputeRootSignature(probeStatePipeline_.rootSignature.GetRootSignature());
        cmdList->SetPipelineState(probeStatePipeline_.pipelineState.Get());
        {
            DDGIProbeStateConstants stateConstants{};
            stateConstants.updateStart = constants.updateStart;
            stateConstants.updateCount = constants.updateCount;
            stateConstants.totalProbeCount = constants.totalProbeCount;
            stateConstants.backfaceRatio = settings_.backfaceRatio;
            stateConstants.minSurfaceRatio = settings_.minSurfaceRatio;
            stateConstants.relocation = settings_.relocation ? 1u : 0u;
            stateConstants.classification = settings_.classification ? 1u : 0u;

            const BindingTable& bindings = probeStatePipeline_.bindings;
            ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
            binder.Set(bindings[ProbeStateBind::DDGIProbeStateConstants], ring.AllocateConstants(stateConstants));
            binder.Set(bindings[ProbeStateBind::gDDGIVolume], volumeAddress);
            binder.Set(bindings[ProbeStateBind::RTHitShadingConstants], hitShadingAddress);
            binder.Set(bindings[ProbeStateBind::gScene], asMgr_->GetTLASSRVHandle());
            binder.Set(bindings[ProbeStateBind::gDDGIProbeData], textures_.GetUAVHandle(kSlotProbeData));
            binder.ValidateBeforeDraw(bindings);
            GpuStageScope stage(cmdList, profiler, "DDGI Probe State", GpuTimingCategory::PreLightingDetail);
            cmdList->Dispatch(updateCount, 1, 1);
        }

        // 点からレイを撃つ（点の画像は前のフレームの値として読む）。距離の画素に効くレイの表も作る
        {
            BarrierBatch batch(cmdList);
            batch.Transition(irradiance, kProbeReadState);
            batch.Transition(distance, kProbeReadState);
            batch.Transition(probeData, kProbeReadState);
            batch.Transition(rayData, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            batch.Transition(distanceWeights, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }
        cmdList->SetComputeRootSignature(distanceWeightsPipeline_.rootSignature.GetRootSignature());
        cmdList->SetPipelineState(distanceWeightsPipeline_.pipelineState.Get());
        {
            ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
            binder.Set(distanceWeightsPipeline_.bindings[DistanceWeightsBind::DDGIUpdateConstants], constantsAddress);
            binder.Set(distanceWeightsPipeline_.bindings[DistanceWeightsBind::gDDGIVolume], volumeAddress);
            binder.Set(distanceWeightsPipeline_.bindings[DistanceWeightsBind::gDDGIDistanceWeights],
                textures_.GetUAVHandle(kSlotDistanceWeights));
            binder.ValidateBeforeDraw(distanceWeightsPipeline_.bindings);
            cmdList->Dispatch(DivRoundUp(textures_.GetHeight(kSlotDistanceWeights), 64u), 1, 1);
        }
        cmdList->SetComputeRootSignature(tracePipeline_.rootSignature.GetRootSignature());
        cmdList->SetPipelineState(tracePipeline_.pipelineState.Get());
        {
            ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
            binder.Set(tracePipeline_.bindings[TraceBind::DDGIUpdateConstants], constantsAddress);
            binder.Set(tracePipeline_.bindings[TraceBind::gDDGIVolume], volumeAddress);
            binder.Set(tracePipeline_.bindings[TraceBind::RTHitShadingConstants], hitShadingAddress);
            binder.Set(tracePipeline_.bindings[TraceBind::gScene], asMgr_->GetTLASSRVHandle());
            binder.Set(tracePipeline_.bindings[TraceBind::gDDGIIrradiance], textures_.GetSRVHandle(kSlotIrradiance));
            binder.Set(tracePipeline_.bindings[TraceBind::gDDGIDistance], textures_.GetSRVHandle(kSlotDistance));
            binder.Set(tracePipeline_.bindings[TraceBind::gDDGIProbeData], textures_.GetSRVHandle(kSlotProbeData));
            binder.Set(tracePipeline_.bindings[TraceBind::gDDGIRayData], textures_.GetUAVHandle(kSlotRayData));
            binder.ValidateBeforeDraw(tracePipeline_.bindings);
        }
        {
            GpuStageScope stage(cmdList, profiler, "DDGI Trace", GpuTimingCategory::PreLightingDetail);
            cmdList->Dispatch(DivRoundUp(rayCount, 32u), updateCount, 1);
        }

        // レイの結果を点の照り返しと距離へ混ぜる
        {
            BarrierBatch batch(cmdList);
            batch.Transition(rayData, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            batch.Transition(distanceWeights, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            batch.Transition(irradiance, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            batch.Transition(distance, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            batch.Transition(probeData, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }
        cmdList->SetComputeRootSignature(blendIrradiancePipeline_.rootSignature.GetRootSignature());
        cmdList->SetPipelineState(blendIrradiancePipeline_.pipelineState.Get());
        {
            const BindingTable& bindings = blendIrradiancePipeline_.bindings;
            ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
            binder.Set(bindings[BlendIrradianceBind::DDGIUpdateConstants], constantsAddress);
            binder.Set(bindings[BlendIrradianceBind::gDDGIVolume], volumeAddress);
            binder.Set(bindings[BlendIrradianceBind::gDDGIRayData], textures_.GetSRVHandle(kSlotRayData));
            binder.Set(bindings[BlendIrradianceBind::gDDGIOutput], textures_.GetUAVHandle(kSlotIrradiance));
            binder.Set(bindings[BlendIrradianceBind::gDDGIProbeData], textures_.GetUAVHandle(kSlotProbeData));
            binder.ValidateBeforeDraw(bindings);
            GpuStageScope stage(cmdList, profiler, "DDGI Blend Irradiance", GpuTimingCategory::PreLightingDetail);
            cmdList->Dispatch(updateCount, 1, 1);
        }
        {
            // 照り返しが測り直した回数を読み終えてから、距離の段が回数を書く
            BarrierBatch batch(cmdList);
            batch.UAV(probeData);
        }
        cmdList->SetComputeRootSignature(blendDistancePipeline_.rootSignature.GetRootSignature());
        cmdList->SetPipelineState(blendDistancePipeline_.pipelineState.Get());
        {
            const BindingTable& bindings = blendDistancePipeline_.bindings;
            ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
            binder.Set(bindings[BlendDistanceBind::DDGIUpdateConstants], constantsAddress);
            binder.Set(bindings[BlendDistanceBind::gDDGIVolume], volumeAddress);
            binder.Set(bindings[BlendDistanceBind::gDDGIRayData], textures_.GetSRVHandle(kSlotRayData));
            binder.Set(bindings[BlendDistanceBind::gDDGIDistanceWeights], textures_.GetSRVHandle(kSlotDistanceWeights));
            binder.Set(bindings[BlendDistanceBind::gDDGIOutput], textures_.GetUAVHandle(kSlotDistance));
            binder.Set(bindings[BlendDistanceBind::gDDGIProbeData], textures_.GetUAVHandle(kSlotProbeData));
            binder.ValidateBeforeDraw(bindings);
            GpuStageScope stage(cmdList, profiler, "DDGI Blend Distance", GpuTimingCategory::PreLightingDetail);
            cmdList->Dispatch(updateCount, 1, 1);
        }
        {
            BarrierBatch batch(cmdList);
            batch.Transition(irradiance, kProbeReadState);
            batch.Transition(distance, kProbeReadState);
            batch.Transition(probeData, kProbeReadState);
        }

        hasUpdated_ = true;
        dispatchInfo_.status = RayTracingDispatchStatus::Dispatched;
        dispatchInfo_.width = rayCount;
        dispatchInfo_.height = updateCount;
        dispatchInfo_.rayCount = static_cast<uint64_t>(rayCount) * updateCount;
        dispatchInfo_.outputSrvPtr = textures_.GetSRVHandle(kSlotIrradiance).ptr;
        dispatchInfo_.AddExtra("probes", static_cast<float>(totalProbes));
        dispatchInfo_.AddExtra("probes/frame", static_cast<float>(updateCount));
        dispatchInfo_.AddExtra("rays/probe", static_cast<float>(rayCount));
        dispatchInfo_.AddExtra("spacing[m]", appliedSpacing_);
    }

    void RTDynamicDiffuseGI::DrawGBuffer(const RenderContext& context)
    {
        if (!probeDebugPipelineState_ || !HasProbes() || !context.frameViews || !context.cmdList) {
            return;
        }
        const ViewInfo& view = context.frameViews->Get(context.viewSettings.viewType);
        if (!view.isValid) {
            return;
        }

        // 前のフレームのビュー射影は、ちょうど 1 フレーム前に Game ビューを描いたときだけ使う
        const bool isGameView = context.viewSettings.viewType == RenderViewType::GameView;
        const uint64_t frame = Time::FrameCount();
        const bool hasPrevious = isGameView && probeDebugPrevFrame_ + 1 == frame;
        DDGIProbeDebugConstants constants{};
        constants.viewProjection = view.viewProjection;
        constants.prevViewProjection = hasPrevious ? probeDebugPrevViewProjection_ : view.viewProjection;
        constants.probeRadius = cvDebugProbeRadius.Get();
        constants.probeCount = volume_.probeCountX * volume_.probeCountY * volume_.probeCountZ * volume_.cascadeCount;
        if (isGameView) {
            probeDebugPrevViewProjection_ = view.viewProjection;
            probeDebugPrevFrame_ = frame;
        }

        UploadRing& ring = dxCommon_->GetUploadRing();
        const D3D12_GPU_VIRTUAL_ADDRESS constantsAddress = ring.AllocateConstants(constants);
        const D3D12_GPU_VIRTUAL_ADDRESS volumeAddress = ring.AllocateConstants(volume_);
        if (constantsAddress == 0 || volumeAddress == 0) {
            return;
        }

        ID3D12GraphicsCommandList* const cmdList = context.cmdList;
        cmdList->SetGraphicsRootSignature(probeDebugRootSignature_.GetRootSignature());
        cmdList->SetPipelineState(probeDebugPipelineState_);
        cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Graphics);
        binder.Set(probeDebugBindings_[ProbeDebugBind::DDGIProbeDebugConstants], constantsAddress);
        binder.Set(probeDebugBindings_[ProbeDebugBind::gDDGIVolume], volumeAddress);
        binder.Set(probeDebugBindings_[ProbeDebugBind::gDDGIProbeData], textures_.GetSRVHandle(kSlotProbeData));
        binder.Set(probeDebugBindings_[ProbeDebugBind::gDDGIIrradiance], textures_.GetSRVHandle(kSlotIrradiance));
        binder.ValidateBeforeDraw(probeDebugBindings_);

        GpuStageScope stage(cmdList, context.gpuProfiler, "GBuffer DDGI Probes", GpuTimingCategory::GBufferDetail);
        cmdList->DrawInstanced(kProbeSphereVertexCount, constants.probeCount, 0, 0);
    }
}
