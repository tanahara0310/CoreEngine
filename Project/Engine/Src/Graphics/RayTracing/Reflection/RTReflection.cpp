#include "pch.h"
#include "RTReflection.h"

#include <exception>
#include <iterator>
#include <string>

#include "Graphics/Pipeline/ComputePipelineUtil.h"
#include "Graphics/RHI/Barrier/BarrierBatch.h"
#include "Graphics/RHI/Descriptor/DescriptorAllocator.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RHI/Resource/ResourceFactory.h"
#include "Graphics/RHI/Resource/ResourceProfileZone.h"
#include "Graphics/RHI/Resource/UploadRing.h"
#include "Graphics/RayTracing/AccelerationStructureManager.h"
#include "Graphics/RayTracing/Debug/RTDebugRegistry.h"
#include "Graphics/RayTracing/Denoise/RTDenoiser.h"
#include "Graphics/RootSignature/RootSignatureConfig.h"
#include "Graphics/RootSignature/ShaderBinder.h"
#include "Graphics/Shader/CBufferLayout.h"
#include "Graphics/Shader/CBufferReflectionCheck.h"
#include "Graphics/Shader/ShaderProgram.h"
#include "Math/IntegerMath.h"
#include "Utility/CVar/CVar.h"
#include "Utility/Logger/Logger.h"

namespace CoreEngine
{
    namespace
    {
        CVar<bool> cvEnabled{
            "r.RTReflection.Enabled", false,
            "つやのある面に、まわりの物をレイトレーシングで映す。切ると空の映り込みだけになる" };

        CVar<float> cvIntensity{
            "r.RTReflection.Intensity", 1.0f,
            "レイの結果を使う割合。0 で空の映り込みだけ・1 でレイの結果のまま",
            CVarRange{ 0.0f, 1.0f } };

        CVar<float> cvMaxRoughness{
            "r.RTReflection.MaxRoughness", 0.5f,
            "この粗さ以上の面ではレイを撃たず、空の映り込みを使う。大きいほど粗い面にも物が映り、重くなる",
            CVarRange{ 0.05f, 1.0f } };

        CVar<float> cvRoughnessFade{
            "r.RTReflection.RoughnessFade", 0.1f,
            "粗さの上限の手前で、レイの結果から空の映り込みへ移す幅",
            CVarRange{ 0.0f, 0.5f } };

        CVar<float> cvMaxDistance{
            "r.RTReflection.MaxDistance", 500.0f,
            "レイの長さ [m]。これより遠い物は映らず、終わりに近い物は空の色へ溶ける",
            CVarRange{ 1.0f, 5000.0f } };

        CVar<bool> cvDenoise{
            "r.RTReflection.Denoise", true,
            "まわりの画素のレイと前のフレームを使って、粗い面の映り込みのざらざらをならす。切ると撃ったままの絵になる" };

        CVar<int> cvMaxHistoryFrames{
            "r.RTReflection.MaxHistoryFrames", 32,
            "粗い面で前のフレームと重ねる数の上限。大きいほどざらざらが減り、動きへの追いつきが遅くなる（1 = 重ねない）",
            CVarRange{ 1.0f, 64.0f } };

        CVar<float> cvHalfRateRoughness{
            "r.RTReflection.HalfRateRoughness", 0.3f,
            "この粗さ以上の面では、縦横 2 画素に 1 本だけレイを撃ち、足りない分をまわりから借りる（1 = 全部の画素で撃つ）",
            CVarRange{ 0.0f, 1.0f } };

        CVar<bool> cvLocalLights{
            "r.RTReflection.LocalLights", true,
            "映った物を点光源・スポット・エリアライトで照らす。切ると、映った物には太陽と空の光だけが当たる" };

        // RTReflectionCommon.hlsli と同じ値
        constexpr uint32_t kTileSize = 8;             ///< 升の 1 辺 [画素]
        constexpr uint32_t kRayArgumentsOffset = 0;   ///< 撃つ段の引数の場所 [byte]
        constexpr uint32_t kRayCountOffset = 12;      ///< 撃つ画素の数の場所 [byte]
        constexpr uint32_t kTileArgumentsOffset = 16; ///< 後の段の引数の場所 [byte]
        constexpr uint32_t kArgumentsElementCount = 8;
        constexpr uint32_t kReadbackFrameCount = 4;   ///< 読み戻しを何フレーム遅らせるか

        /// @brief RTReflectionCommon.hlsli の RTReflectionConstants
        struct alignas(16) RTReflectionConstants {
            Matrix4x4 invViewProj;   // offset   0
            Vector3 viewPosition;    // offset  64
            uint32_t width;          // offset  76
            uint32_t height;         // offset  80
            float intensity;         // offset  84
            float maxRoughness;      // offset  88
            float roughnessFade;     // offset  92
            float maxRayDistance;    // offset  96
            uint32_t waterEnabled;   // offset 100
            float waterHeight;       // offset 104
            uint32_t frameIndex;     // offset 108
            Vector4 waterRegion;     // offset 112
            Vector4 backgroundColor; // offset 128
            float pixelsPerTangent;  // offset 144
            uint32_t denoise;        // offset 148
            uint32_t historyValid;   // offset 152
            float maxHistoryFrames;  // offset 156
            Matrix4x4 prevViewProj;  // offset 160
            Vector2 jitterDelta;     // offset 224
            Vector2 projectionZW;    // offset 232
            Vector3 rayOrigin;       // offset 240
            float halfRateRoughness; // offset 252
            Vector3 rayStepX;        // offset 256
            uint32_t tileCountX;     // offset 268
            Vector3 rayStepY;        // offset 272
            float pad2;              // offset 284
            Vector3 prevViewPosition; // offset 288
            float pad3;              // offset 300
            Vector3 prevRayOrigin;   // offset 304
            float pad4;              // offset 316
            Vector3 prevRayStepX;    // offset 320
            float pad5;              // offset 332
            Vector3 prevRayStepY;    // offset 336
            float pad6;              // offset 348
            uint32_t pointLightsIndex; // offset 352
            uint32_t spotLightsIndex;  // offset 356
            uint32_t areaLightsIndex;  // offset 360
            uint32_t pointLightCount;  // offset 364
            uint32_t spotLightCount;   // offset 368
            uint32_t areaLightCount;   // offset 372
            uint32_t pointSpotShadowMask; // offset 376
            uint32_t areaShadowMask;   // offset 380
        };
        static_assert(sizeof(RTReflectionConstants) == 384, "RTReflectionConstants と HLSL の cbuffer の大きさが違う");

        constexpr Cb::Field kRTReflectionConstantsFields[] = {
            CB_FIELD(RTReflectionConstants, invViewProj), CB_FIELD(RTReflectionConstants, viewPosition),
            CB_FIELD(RTReflectionConstants, width), CB_FIELD(RTReflectionConstants, height),
            CB_FIELD(RTReflectionConstants, intensity), CB_FIELD(RTReflectionConstants, maxRoughness),
            CB_FIELD(RTReflectionConstants, roughnessFade), CB_FIELD(RTReflectionConstants, maxRayDistance),
            CB_FIELD(RTReflectionConstants, waterEnabled), CB_FIELD(RTReflectionConstants, waterHeight),
            CB_FIELD(RTReflectionConstants, frameIndex), CB_FIELD(RTReflectionConstants, waterRegion),
            CB_FIELD(RTReflectionConstants, backgroundColor), CB_FIELD(RTReflectionConstants, pixelsPerTangent),
            CB_FIELD(RTReflectionConstants, denoise), CB_FIELD(RTReflectionConstants, historyValid),
            CB_FIELD(RTReflectionConstants, maxHistoryFrames), CB_FIELD(RTReflectionConstants, prevViewProj),
            CB_FIELD(RTReflectionConstants, jitterDelta), CB_FIELD(RTReflectionConstants, projectionZW),
            CB_FIELD(RTReflectionConstants, rayOrigin), CB_FIELD(RTReflectionConstants, halfRateRoughness),
            CB_FIELD(RTReflectionConstants, rayStepX), CB_FIELD(RTReflectionConstants, tileCountX),
            CB_FIELD(RTReflectionConstants, rayStepY), CB_FIELD(RTReflectionConstants, pad2),
            CB_FIELD(RTReflectionConstants, prevViewPosition), CB_FIELD(RTReflectionConstants, pad3),
            CB_FIELD(RTReflectionConstants, prevRayOrigin), CB_FIELD(RTReflectionConstants, pad4),
            CB_FIELD(RTReflectionConstants, prevRayStepX), CB_FIELD(RTReflectionConstants, pad5),
            CB_FIELD(RTReflectionConstants, prevRayStepY), CB_FIELD(RTReflectionConstants, pad6),
            CB_FIELD(RTReflectionConstants, pointLightsIndex), CB_FIELD(RTReflectionConstants, spotLightsIndex),
            CB_FIELD(RTReflectionConstants, areaLightsIndex), CB_FIELD(RTReflectionConstants, pointLightCount),
            CB_FIELD(RTReflectionConstants, spotLightCount), CB_FIELD(RTReflectionConstants, areaLightCount),
            CB_FIELD(RTReflectionConstants, pointSpotShadowMask), CB_FIELD(RTReflectionConstants, areaShadowMask),
        };
        CB_VERIFY_LAYOUT(RTReflectionConstants, kRTReflectionConstantsFields);
        CB_BIND_HLSL(RTReflectionConstants, kRTReflectionConstantsFields, "RTReflectionConstants");

        /// @brief RTForwardReflection.hlsli の RTForwardReflectionConstants
        struct alignas(16) RTForwardReflectionConstants {
            Vector3 backgroundColor;
            float intensity;
            float maxRayDistance;
            float pixelAngle;
            uint32_t sceneIndex;
            uint32_t pointLightsIndex;
            uint32_t spotLightsIndex;
            uint32_t areaLightsIndex;
            uint32_t pointLightCount;
            uint32_t spotLightCount;
            uint32_t areaLightCount;
            uint32_t pointSpotShadowMask;
            uint32_t areaShadowMask;
            uint32_t pad;
        };
        constexpr Cb::Field kRTForwardReflectionConstantsFields[] = {
            CB_FIELD(RTForwardReflectionConstants, backgroundColor), CB_FIELD(RTForwardReflectionConstants, intensity),
            CB_FIELD(RTForwardReflectionConstants, maxRayDistance), CB_FIELD(RTForwardReflectionConstants, pixelAngle),
            CB_FIELD(RTForwardReflectionConstants, sceneIndex), CB_FIELD(RTForwardReflectionConstants, pointLightsIndex),
            CB_FIELD(RTForwardReflectionConstants, spotLightsIndex), CB_FIELD(RTForwardReflectionConstants, areaLightsIndex),
            CB_FIELD(RTForwardReflectionConstants, pointLightCount), CB_FIELD(RTForwardReflectionConstants, spotLightCount),
            CB_FIELD(RTForwardReflectionConstants, areaLightCount), CB_FIELD(RTForwardReflectionConstants, pointSpotShadowMask),
            CB_FIELD(RTForwardReflectionConstants, areaShadowMask), CB_FIELD(RTForwardReflectionConstants, pad),
        };
        CB_VERIFY_LAYOUT(RTForwardReflectionConstants, kRTForwardReflectionConstantsFields);
        CB_BIND_HLSL(RTForwardReflectionConstants, kRTForwardReflectionConstantsFields, "gForwardReflection");

        namespace WetnessBind {
            enum Slot : size_t {
                RTReflectionConstants, gWetSurface, gSceneDepth, gNormalRoughness, gGBufferMotion, gSwashWetness,
                gWetNormalRoughness, Count
            };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "RTReflectionConstants", ShaderBindingType::CBV, BindingUsage::Required },
                { "gWetSurface",           ShaderBindingType::CBV, BindingUsage::Required },
                { "gSceneDepth",           ShaderBindingType::SRV, BindingUsage::Required },
                { "gNormalRoughness",      ShaderBindingType::SRV, BindingUsage::Required },
                { "gGBufferMotion",        ShaderBindingType::SRV, BindingUsage::Required },
                { "gSwashWetness",         ShaderBindingType::SRV, BindingUsage::Required },
                { "gWetNormalRoughness",   ShaderBindingType::UAV, BindingUsage::Required },
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }

        namespace ClassifyBind {
            enum Slot : size_t {
                RTReflectionConstants, gSceneDepth, gNormalRoughness, gReflectionTrace, gResolvedOutput,
                gHistoryOutput, gHistoryGuideOutput, gReflectionOutput, gReflectionRays, gReflectionTiles,
                gReflectionCounts, gEmptyTileAges, Count
            };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "RTReflectionConstants", ShaderBindingType::CBV, BindingUsage::Required },
                { "gSceneDepth",           ShaderBindingType::SRV, BindingUsage::Required },
                { "gNormalRoughness",      ShaderBindingType::SRV, BindingUsage::Required },
                { "gReflectionTrace",      ShaderBindingType::UAV, BindingUsage::Required },
                { "gResolvedOutput",       ShaderBindingType::UAV, BindingUsage::Required },
                { "gHistoryOutput",        ShaderBindingType::UAV, BindingUsage::Required },
                { "gHistoryGuideOutput",   ShaderBindingType::UAV, BindingUsage::Required },
                { "gReflectionOutput",     ShaderBindingType::UAV, BindingUsage::Required },
                { "gReflectionRays",       ShaderBindingType::UAV, BindingUsage::Required },
                { "gReflectionTiles",      ShaderBindingType::UAV, BindingUsage::Required },
                { "gReflectionCounts",     ShaderBindingType::UAV, BindingUsage::Required },
                { "gEmptyTileAges",        ShaderBindingType::UAV, BindingUsage::Required },
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }

        namespace ArgumentsBind {
            enum Slot : size_t {
                gReflectionRays, gReflectionTiles, gReflectionCounts, gReflectionArguments, Count
            };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "gReflectionRays",      ShaderBindingType::UAV, BindingUsage::Required },
                { "gReflectionTiles",     ShaderBindingType::UAV, BindingUsage::Required },
                { "gReflectionCounts",    ShaderBindingType::UAV, BindingUsage::Required },
                { "gReflectionArguments", ShaderBindingType::UAV, BindingUsage::Required },
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }

        namespace TraceBind {
            enum Slot : size_t {
                RTReflectionConstants, RTHitShadingConstants, gScene, gSceneDepth, gNormalRoughness, gReflectionRays,
                gReflectionTrace, gReflectionDirection, Count
            };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "RTReflectionConstants", ShaderBindingType::CBV, BindingUsage::Required },
                { "RTHitShadingConstants", ShaderBindingType::CBV, BindingUsage::Required },
                { "gScene",                ShaderBindingType::SRV, BindingUsage::Required },
                { "gSceneDepth",           ShaderBindingType::SRV, BindingUsage::Required },
                { "gNormalRoughness",      ShaderBindingType::SRV, BindingUsage::Required },
                { "gReflectionRays",       ShaderBindingType::SRV, BindingUsage::Required },
                { "gReflectionTrace",      ShaderBindingType::UAV, BindingUsage::Required },
                { "gReflectionDirection",  ShaderBindingType::UAV, BindingUsage::Required },
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }

        namespace ResolveBind {
            enum Slot : size_t {
                RTReflectionConstants, gReflectionTrace, gReflectionDirection, gSceneDepth, gNormalRoughness,
                gReflectionTiles, gResolvedOutput, Count
            };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "RTReflectionConstants", ShaderBindingType::CBV, BindingUsage::Required },
                { "gReflectionTrace",      ShaderBindingType::SRV, BindingUsage::Required },
                { "gReflectionDirection",  ShaderBindingType::SRV, BindingUsage::Required },
                { "gSceneDepth",           ShaderBindingType::SRV, BindingUsage::Required },
                { "gNormalRoughness",      ShaderBindingType::SRV, BindingUsage::Required },
                { "gReflectionTiles",      ShaderBindingType::SRV, BindingUsage::Required },
                { "gResolvedOutput",       ShaderBindingType::UAV, BindingUsage::Required },
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }

        namespace TemporalBind {
            enum Slot : size_t {
                RTReflectionConstants, gResolved, gSceneDepth, gNormalRoughness, gMotionVector, gHistory, gHistoryGuide,
                gReflectionTiles, gHistoryOutput, gHistoryGuideOutput, Count
            };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "RTReflectionConstants", ShaderBindingType::CBV, BindingUsage::Required },
                { "gResolved",             ShaderBindingType::SRV, BindingUsage::Required },
                { "gSceneDepth",           ShaderBindingType::SRV, BindingUsage::Required },
                { "gNormalRoughness",      ShaderBindingType::SRV, BindingUsage::Required },
                { "gMotionVector",         ShaderBindingType::SRV, BindingUsage::Required },
                { "gHistory",              ShaderBindingType::SRV, BindingUsage::Required },
                { "gHistoryGuide",         ShaderBindingType::SRV, BindingUsage::Required },
                { "gReflectionTiles",      ShaderBindingType::SRV, BindingUsage::Required },
                { "gHistoryOutput",        ShaderBindingType::UAV, BindingUsage::Required },
                { "gHistoryGuideOutput",   ShaderBindingType::UAV, BindingUsage::Required },
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }

        namespace BlurBind {
            enum Slot : size_t {
                RTReflectionConstants, gReflectionInput, gReflectionDistance, gSceneDepth, gNormalRoughness,
                gReflectionTiles, gReflectionOutput, Count
            };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "RTReflectionConstants", ShaderBindingType::CBV, BindingUsage::Required },
                { "gReflectionInput",      ShaderBindingType::SRV, BindingUsage::Required },
                { "gReflectionDistance",   ShaderBindingType::SRV, BindingUsage::Required },
                { "gSceneDepth",           ShaderBindingType::SRV, BindingUsage::Required },
                { "gNormalRoughness",      ShaderBindingType::SRV, BindingUsage::Required },
                { "gReflectionTiles",      ShaderBindingType::SRV, BindingUsage::Required },
                { "gReflectionOutput",     ShaderBindingType::UAV, BindingUsage::Required },
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }
    }

    bool RTReflection::IsEnabledByCVar()
    {
        return cvEnabled.Get();
    }

    CVar<bool>& RTReflection::EnabledCVar()
    {
        return cvEnabled;
    }

    bool RTReflection::Initialize(const RTEffectInitContext& init)
    {
        dxCommon_ = init.dxCommon;
        descriptorAllocator_ = init.descriptorAllocator;
        asMgr_ = init.asMgr;
        if (!dxCommon_ || !descriptorAllocator_ || !asMgr_ || !init.shaderProgramCache) {
            return false;
        }

#ifdef CORE_EDITOR
        shaderProgramCache_ = init.shaderProgramCache;
#endif
        ShaderProgramCache& cache = *init.shaderProgramCache;
        initialized_ =
            CreatePass(cache, L"RTReflectionWetness.CS.hlsl", "RTReflectionWetness",
                WetnessBind::kDecls, WetnessBind::Count, wetnessPass_)
            && CreatePass(cache, L"RTReflectionClassify.CS.hlsl", "RTReflectionClassify",
                ClassifyBind::kDecls, ClassifyBind::Count, classifyPass_)
            && CreatePass(cache, L"RTReflectionArguments.CS.hlsl", "RTReflectionArguments",
                ArgumentsBind::kDecls, ArgumentsBind::Count, argumentsPass_)
            && CreatePass(cache, L"RTReflection.CS.hlsl", "RTReflection",
                TraceBind::kDecls, TraceBind::Count, tracePass_)
            && CreatePass(cache, L"RTReflectionResolve.CS.hlsl", "RTReflectionResolve",
                ResolveBind::kDecls, ResolveBind::Count, resolvePass_)
            && CreatePass(cache, L"RTReflectionTemporal.CS.hlsl", "RTReflectionTemporal",
                TemporalBind::kDecls, TemporalBind::Count, temporalPass_)
            && CreatePass(cache, L"RTReflectionBlur.CS.hlsl", "RTReflectionBlur",
                BlurBind::kDecls, BlurBind::Count, blurPass_);
        if (!initialized_) {
            return false;
        }

        D3D12_INDIRECT_ARGUMENT_DESC argument{};
        argument.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH;
        D3D12_COMMAND_SIGNATURE_DESC signatureDesc{};
        signatureDesc.ByteStride = sizeof(D3D12_DISPATCH_ARGUMENTS);
        signatureDesc.NumArgumentDescs = 1;
        signatureDesc.pArgumentDescs = &argument;
        initialized_ = SUCCEEDED(dxCommon_->GetDevice()->CreateCommandSignature(
            &signatureDesc, nullptr, IID_PPV_ARGS(&dispatchSignature_)));
        if (!initialized_) {
            Logger::GetInstance().Errorf(LogCategory::Graphics, LogSubCategory::Pipeline,
                "RTReflection: 間接ディスパッチの署名を作れませんでした");
        }
        return initialized_;
    }

    bool RTReflection::CreatePass(ShaderProgramCache& cache, const wchar_t* shaderPath, const char* label,
        const ShaderBindingDecl* decls, size_t declCount, ComputePass& outPass)
    {
        Logger& log = Logger::GetInstance();
        const ShaderProgram* program = cache.GetOrCreateCompute(shaderPath, label, L"cs_6_6");
        if (!program) {
            log.Errorf(LogCategory::Graphics, LogSubCategory::Pipeline, "{}: シェーダーをコンパイルできませんでした", label);
            return false;
        }

        // 物の材質の表とテクスチャをヒープ内の番号で引く（Include/RayTracing/RTSceneTables.hlsli）
        RootSignatureConfig config;
        config.SetFlags(D3D12_ROOT_SIGNATURE_FLAG_CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED);
        config.ConfigureSampler("gLinearWrap", SamplerConfig::Linear());
        config.ConfigureSampler("gSampler", SamplerConfig::LinearClamp());
        const auto buildResult = outPass.rootSigMgr.Build(dxCommon_->GetDevice(), program->GetReflection(), config);
        if (!buildResult.success) {
            log.Errorf(LogCategory::Graphics, LogSubCategory::Pipeline,
                "{}: ルートシグネチャを作れませんでした: {}", label, buildResult.errorMessage);
            return false;
        }

        try {
            outPass.bindings = BindingTable::Resolve(program->GetReflection(), decls, declCount, label);
        }
        catch (const std::exception& e) {
            log.Errorf(LogCategory::Graphics, LogSubCategory::Pipeline,
                "{}: シェーダーの結線が宣言と合いません: {}", label, e.what());
            return false;
        }

        outPass.pipelineState = ComputePipelineUtil::Create(
            dxCommon_->GetDevice(), outPass.rootSigMgr.GetRootSignature(), program->GetCS(), label);
        return outPass.pipelineState != nullptr;
    }

    bool RTReflection::EnsureTextures(uint32_t width, uint32_t height, bool wetSurface)
    {
        struct TextureDesc { TextureSlot slot; const char* name; DXGI_FORMAT format; };
        static constexpr TextureDesc kTextures[] = {
            { kSlotOutput,    "RTReflection_Output",    DXGI_FORMAT_R16G16B16A16_FLOAT },
            { kSlotTrace,     "RTReflection_Trace",     DXGI_FORMAT_R16G16B16A16_FLOAT },
            { kSlotDirection, "RTReflection_Direction", DXGI_FORMAT_R16G16_FLOAT },
            { kSlotResolved,  "RTReflection_Resolved",  DXGI_FORMAT_R16G16B16A16_FLOAT },
            { kSlotHistoryA,  "RTReflection_HistoryA",  DXGI_FORMAT_R16G16B16A16_FLOAT },
            { kSlotHistoryB,  "RTReflection_HistoryB",  DXGI_FORMAT_R16G16B16A16_FLOAT },
            { kSlotGuideA,    "RTReflection_GuideA",    DXGI_FORMAT_R16G16B16A16_FLOAT },
            { kSlotGuideB,    "RTReflection_GuideB",    DXGI_FORMAT_R16G16B16A16_FLOAT },
            { kSlotWetSurface, "RTReflection_WetSurface", DXGI_FORMAT_R16G16B16A16_FLOAT },
        };
        static_assert(std::size(kTextures) == kSlotCount, "画像の一覧とスロットの数が違う");
        // 大きさが変わったら、前の大きさの結果は使わない
        if (!textures_.HasTexture(kSlotOutput)
            || textures_.GetWidth(kSlotOutput) != width || textures_.GetHeight(kSlotOutput) != height) {
            hasHistory_ = false;
        }
        for (const TextureDesc& desc : kTextures) {
            if (desc.slot == kSlotWetSurface && !wetSurface) {
                continue;
            }
            RayTracingOutputViewSet::TextureOptions options{};
            options.format = desc.format;
            if (!textures_.EnsureTexture(
                    dxCommon_, descriptorAllocator_, width, height, desc.slot, "RTReflection", desc.name, options)) {
                return false;
            }
        }
        return true;
    }

    void RTReflection::ReleaseTextures(uint32_t width, uint32_t height)
    {
        for (uint32_t slot = 0; slot < kSlotCount; ++slot) {
            textures_.ReleaseIfSizeMismatch(dxCommon_, descriptorAllocator_, width, height, slot);
        }
    }

    bool RTReflection::EnsureWorkBuffers(uint32_t width, uint32_t height)
    {
        if (workBuffers_[kBufferRays].resource && workBufferWidth_ == width && workBufferHeight_ == height) {
            return true;
        }
        ReleaseWorkBuffers();

        const uint32_t tileCount = DivRoundUp(width, kTileSize) * DivRoundUp(height, kTileSize);
        struct BufferDesc { WorkBufferSlot slot; const char* name; uint32_t elementCount; };
        const BufferDesc kBuffers[] = {
            { kBufferRays,      "RTReflection_Rays",      width * height + 1 },
            { kBufferTiles,     "RTReflection_Tiles",     tileCount + 1 },
            { kBufferCounts,    "RTReflection_Counts",    2 },
            { kBufferTileAges,  "RTReflection_TileAges",  tileCount },
            { kBufferArguments, "RTReflection_Arguments", kArgumentsElementCount },
        };
        static_assert(std::size(kBuffers) == kWorkBufferCount, "バッファの一覧とスロットの数が違う");

        ID3D12Device* const device = dxCommon_->GetDevice();
        for (const BufferDesc& desc : kBuffers) {
            D3D12_HEAP_PROPERTIES heapProperties{};
            heapProperties.Type = D3D12_HEAP_TYPE_DEFAULT;
            const D3D12_RESOURCE_DESC resourceDesc = ResourceFactory::MakeBufferDesc(
                static_cast<UINT64>(desc.elementCount) * sizeof(uint32_t), D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
            Microsoft::WRL::ComPtr<ID3D12Resource> resource;
            CORE_PROFILE_CREATE_RESOURCE("CreateBuffer", device, resourceDesc);
            if (FAILED(device->CreateCommittedResource(&heapProperties, D3D12_HEAP_FLAG_NONE, &resourceDesc,
                    D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&resource)))) {
                Logger::GetInstance().Errorf(LogCategory::Graphics, LogSubCategory::RenderTarget,
                    "RTReflection: {} を作れませんでした", desc.name);
                ReleaseWorkBuffers();
                return false;
            }

            D3D12_UNORDERED_ACCESS_VIEW_DESC uavDesc{};
            uavDesc.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
            uavDesc.Buffer.NumElements = desc.elementCount;
            uavDesc.Buffer.StructureByteStride = sizeof(uint32_t);
            D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
            srvDesc.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
            srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srvDesc.Buffer.NumElements = desc.elementCount;
            srvDesc.Buffer.StructureByteStride = sizeof(uint32_t);

            WorkBuffer& buffer = workBuffers_[desc.slot];
            buffer.uav = UniqueDescriptor(*descriptorAllocator_,
                descriptorAllocator_->CreateUAV(resource.Get(), uavDesc, std::string(desc.name) + "_UAV"));
            buffer.srv = UniqueDescriptor(*descriptorAllocator_,
                descriptorAllocator_->CreateSRV(resource.Get(), srvDesc, std::string(desc.name) + "_SRV"));
            buffer.resource.Reset(std::move(resource), D3D12_RESOURCE_STATE_COMMON);
        }

        if (!rayCountReadback_) {
            rayCountReadback_ = ResourceFactory::CreateBufferResource(
                device, sizeof(uint32_t) * kReadbackFrameCount, D3D12_HEAP_TYPE_READBACK);
            void* mapped = nullptr;
            if (rayCountReadback_ && SUCCEEDED(rayCountReadback_->Map(0, nullptr, &mapped))) {
                rayCountData_ = static_cast<const uint32_t*>(mapped);
            }
        }
        workBufferWidth_ = width;
        workBufferHeight_ = height;
        return true;
    }

    void RTReflection::ReleaseWorkBuffers()
    {
        for (WorkBuffer& buffer : workBuffers_) {
            if (buffer.resource) {
                dxCommon_->DeferRelease(buffer.resource.Get());
                buffer.resource.Release();
            }
            buffer.uav.Reset();
            buffer.srv.Reset();
        }
        workBufferWidth_ = 0;
        workBufferHeight_ = 0;
    }

    RTReflection::ViewRays RTReflection::BuildViewRays(const RTReflectionInput& input)
    {
        // ビュー行列の列が、カメラの右・上・前の向き
        const auto& view = input.viewMatrix.m;
        const auto& projection = input.projection.m;
        const float width = static_cast<float>(input.width);
        const float height = static_cast<float>(input.height);
        const float originX = (-1.0f + 1.0f / width - projection[2][0]) / projection[0][0];
        const float originY = (1.0f - 1.0f / height - projection[2][1]) / projection[1][1];
        const float stepX = 2.0f / width / projection[0][0];
        const float stepY = -2.0f / height / projection[1][1];

        ViewRays rays;
        rays.position = input.viewPosition;
        rays.rayOrigin = { view[0][0] * originX + view[0][1] * originY + view[0][2],
            view[1][0] * originX + view[1][1] * originY + view[1][2],
            view[2][0] * originX + view[2][1] * originY + view[2][2] };
        rays.rayStepX = { view[0][0] * stepX, view[1][0] * stepX, view[2][0] * stepX };
        rays.rayStepY = { view[0][1] * stepY, view[1][1] * stepY, view[2][1] * stepY };
        return rays;
    }

    void RTReflection::BeginFrame()
    {
        dispatchedThisFrame_ = false;
        forwardBinding_ = {};
        // 切っている間は画像を持たない
        if (initialized_ && !cvEnabled.Get() && textures_.HasTexture(kSlotOutput)) {
            ReleaseTextures(0, 0);
            ReleaseWorkBuffers();
        }
    }

    void RTReflection::OnResize(uint32_t width, uint32_t height)
    {
        if (initialized_) {
            ReleaseTextures(width, height);
            if (workBufferWidth_ != width || workBufferHeight_ != height) {
                ReleaseWorkBuffers();
            }
        }
    }

    void RTReflection::SyncSettingsFromCVars()
    {
        settings_.intensity = cvIntensity.Get();
        settings_.maxRoughness = cvMaxRoughness.Get();
        settings_.roughnessFade = cvRoughnessFade.Get();
        settings_.maxDistance = cvMaxDistance.Get();
        settings_.denoise = cvDenoise.Get();
        settings_.maxHistoryFrames = cvMaxHistoryFrames.Get();
        settings_.halfRateRoughness = cvHalfRateRoughness.Get();
        settings_.localLights = cvLocalLights.Get();
    }

    bool RTReflection::Trace(ID3D12GraphicsCommandList* cmdList, const RTReflectionInput& input)
    {
        SyncSettingsFromCVars();

        // 失敗した経路でも状態がデバッグ窓に出るように、先に埋める
        dispatchInfo_ = {};
        dispatchInfo_.passName = "RTReflection";
        dispatchInfo_.width = input.width;
        dispatchInfo_.height = input.height;
        dispatchInfo_.blasCount = asMgr_ ? asMgr_->GetBLASCount() : 0;
        dispatchInfo_.AddExtra("maxRoughness", settings_.maxRoughness);
        dispatchInfo_.AddExtra("maxDistance[m]", settings_.maxDistance);

        if (!initialized_) {
            dispatchInfo_.status = RayTracingDispatchStatus::NotInitialized;
            return false;
        }
        if (!asMgr_->IsSupported()) {
            dispatchInfo_.status = RayTracingDispatchStatus::RayTracingUnsupported;
            return false;
        }
        if (!asMgr_->IsTLASReady()) {
            dispatchInfo_.status = RayTracingDispatchStatus::NoTLAS;
            return false;
        }
        if (!cmdList) {
            dispatchInfo_.status = RayTracingDispatchStatus::InvalidCommandList;
            return false;
        }
        // 材質の表が無いフレームは当たった面を照らせないので撃たない
        if (!input.hitShading.enabled || input.sceneDepthSRV.ptr == 0 || input.normalRoughnessSRV.ptr == 0
            || input.width == 0 || input.height == 0) {
            dispatchInfo_.status = RayTracingDispatchStatus::Skipped;
            return false;
        }
        if (!EnsureTextures(input.width, input.height, input.wetSurfaceConstants != 0) || !EnsureWorkBuffers(input.width, input.height)) {
            dispatchInfo_.status = RayTracingDispatchStatus::OutputAllocationFailed;
            return false;
        }
        dispatchInfo_.outputSrvPtr = GetOutputSRV().ptr;

        RTReflectionConstants constants{};
        constants.invViewProj = input.invViewProjection;
        constants.viewPosition = input.viewPosition;
        constants.width = input.width;
        constants.height = input.height;
        constants.intensity = settings_.intensity;
        constants.maxRoughness = settings_.maxRoughness;
        constants.roughnessFade = settings_.roughnessFade;
        constants.maxRayDistance = settings_.maxDistance;
        constants.waterEnabled = input.waterEnabled ? 1u : 0u;
        constants.waterHeight = input.waterHeight;
        constants.waterRegion = { input.waterRegionCenterXZ[0], input.waterRegionCenterXZ[1],
            input.waterRegionHalfExtentXZ[0], input.waterRegionHalfExtentXZ[1] };
        constants.backgroundColor = input.backgroundColor;
        constants.frameIndex = RTDebug::NoiseFrame(frameCount_++);
        constants.pixelsPerTangent = 0.5f * static_cast<float>(input.height) * input.projection.m[1][1];
        constants.denoise = settings_.denoise ? 1u : 0u;
        // ならさないときは、まわりから借りられないので全部の画素で撃つ
        constants.halfRateRoughness = settings_.denoise ? settings_.halfRateRoughness : 2.0f;
        constants.tileCountX = DivRoundUp(input.width, kTileSize);

        if (settings_.localLights) {
            constants.pointLightsIndex = input.localLights.pointLightsIndex;
            constants.spotLightsIndex = input.localLights.spotLightsIndex;
            constants.areaLightsIndex = input.localLights.areaLightsIndex;
            constants.pointLightCount = input.localLights.pointLightCount;
            constants.spotLightCount = input.localLights.spotLightCount;
            constants.areaLightCount = input.localLights.areaLightCount;
            constants.pointSpotShadowMask = input.localLights.pointSpotShadowMask;
            constants.areaShadowMask = input.localLights.areaShadowMask;
        }

        // 前のフレームで重ねていなければ、前の結果は使わない
        const bool historyValid = hasHistory_ && lastHistoryFrame_ + 1 == dxCommon_->Frame().FrameNumber();
        const ViewRays rays = BuildViewRays(input);
        const ViewRays& previousRays = historyValid ? previousRays_ : rays;
        constants.historyValid = historyValid ? 1u : 0u;
        constants.maxHistoryFrames = static_cast<float>(settings_.maxHistoryFrames);
        constants.prevViewProj = historyValid ? previousViewProjection_ : input.viewProjection;
        constants.jitterDelta = historyValid
            ? Vector2{ input.jitterNdc.x - previousJitter_.x, input.jitterNdc.y - previousJitter_.y } : Vector2{};
        constants.projectionZW = { input.projection.m[2][2], input.projection.m[3][2] };
        constants.rayOrigin = rays.rayOrigin;
        constants.rayStepX = rays.rayStepX;
        constants.rayStepY = rays.rayStepY;
        constants.prevViewPosition = previousRays.position;
        constants.prevRayOrigin = previousRays.rayOrigin;
        constants.prevRayStepX = previousRays.rayStepX;
        constants.prevRayStepY = previousRays.rayStepY;
        previousRays_ = rays;
        previousViewProjection_ = input.viewProjection;
        previousJitter_ = input.jitterNdc;
        constantsAddress_ = dxCommon_->GetUploadRing().AllocateConstants(constants);
        BuildForwardBinding(input, constants.pixelsPerTangent);

        surfaceSRV_ = input.normalRoughnessSRV;
        if (input.wetSurfaceConstants != 0) {
            ApplyWetness(cmdList, input);
        }
        Classify(cmdList, input);

        GpuResource& trace = GetTrace();
        GpuResource& direction = textures_.Resource(kSlotDirection);
        {
            BarrierBatch batch(cmdList);
            batch.UAV(trace);
            batch.Transition(direction, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }

        cmdList->SetComputeRootSignature(tracePass_.rootSigMgr.GetRootSignature());
        ID3D12PipelineState* pipelineState = tracePass_.pipelineState.Get();
#ifdef CORE_EDITOR
        // 画素デバッガが記録するフレームは記録版で撃つ
        if (RTDebug::IsRecordingRays()) {
            if (ID3D12PipelineState* recordPipelineState = GetRayRecordPipeline()) {
                RTDebug::BeginRayRecordDispatch(cmdList, "物の映り込み", "RTReflection.CS.hlsl");
                pipelineState = recordPipelineState;
            }
        }
#endif
        cmdList->SetPipelineState(pipelineState);
        {
            ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
            const BindingTable& table = tracePass_.bindings;
            binder.Set(table[TraceBind::RTReflectionConstants], constantsAddress_);
            binder.Set(table[TraceBind::RTHitShadingConstants], forwardBinding_.hitShading);
            binder.Set(table[TraceBind::gScene], asMgr_->GetTLASSRVHandle());
            binder.Set(table[TraceBind::gSceneDepth], input.sceneDepthSRV);
            binder.Set(table[TraceBind::gNormalRoughness], surfaceSRV_);
            binder.Set(table[TraceBind::gReflectionRays], workBuffers_[kBufferRays].srv.Gpu());
            binder.Set(table[TraceBind::gReflectionTrace], textures_.GetUAVHandle(kSlotTrace));
            binder.Set(table[TraceBind::gReflectionDirection], textures_.GetUAVHandle(kSlotDirection));
            binder.ValidateBeforeDraw(table);
            cmdList->ExecuteIndirect(dispatchSignature_.Get(), 1,
                workBuffers_[kBufferArguments].resource.Get(), kRayArgumentsOffset, nullptr, 0);
        }
        {
            BarrierBatch batch(cmdList);
            batch.Transition(trace, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            batch.Transition(direction, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        }

        dispatchedThisFrame_ = true;
        dispatchInfo_.status = RayTracingDispatchStatus::Dispatched;
        return true;
    }

    void RTReflection::BuildForwardBinding(const RTReflectionInput& input, float pixelsPerTangent)
    {
        RTForwardReflectionConstants constants{};
        constants.backgroundColor = { input.backgroundColor.x, input.backgroundColor.y, input.backgroundColor.z };
        constants.intensity = settings_.intensity;
        constants.maxRayDistance = settings_.maxDistance;
        constants.pixelAngle = 1.0f / (std::max)(pixelsPerTangent, 1.0f);
        constants.sceneIndex = descriptorAllocator_->GetSRVHeapIndex(asMgr_->GetTLASSRVHandle());
        if (settings_.localLights) {
            constants.pointLightsIndex = input.localLights.pointLightsIndex;
            constants.spotLightsIndex = input.localLights.spotLightsIndex;
            constants.areaLightsIndex = input.localLights.areaLightsIndex;
            constants.pointLightCount = input.localLights.pointLightCount;
            constants.spotLightCount = input.localLights.spotLightCount;
            constants.areaLightCount = input.localLights.areaLightCount;
            constants.pointSpotShadowMask = input.localLights.pointSpotShadowMask;
            constants.areaShadowMask = input.localLights.areaShadowMask;
        }
        forwardBinding_.constants = dxCommon_->GetUploadRing().AllocateConstants(constants);
        forwardBinding_.hitShading = UploadRTHitShadingConstants(*dxCommon_, input.hitShading);
    }

    void RTReflection::ApplyWetness(ID3D12GraphicsCommandList* cmdList, const RTReflectionInput& input)
    {
        GpuResource& surface = textures_.Resource(kSlotWetSurface);
        {
            BarrierBatch batch(cmdList);
            batch.Transition(surface, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }
        cmdList->SetComputeRootSignature(wetnessPass_.rootSigMgr.GetRootSignature());
        cmdList->SetPipelineState(wetnessPass_.pipelineState.Get());
        {
            ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
            const BindingTable& table = wetnessPass_.bindings;
            binder.Set(table[WetnessBind::RTReflectionConstants], constantsAddress_);
            binder.Set(table[WetnessBind::gWetSurface], input.wetSurfaceConstants);
            binder.Set(table[WetnessBind::gSceneDepth], input.sceneDepthSRV);
            binder.Set(table[WetnessBind::gNormalRoughness], input.normalRoughnessSRV);
            binder.Set(table[WetnessBind::gGBufferMotion], input.motionVectorSRV);
            // 浜の濡れ跡が無いときは読まないので、代わりの画像を差す
            binder.Set(table[WetnessBind::gSwashWetness],
                input.swashWetnessSRV.ptr != 0 ? input.swashWetnessSRV : input.motionVectorSRV);
            binder.Set(table[WetnessBind::gWetNormalRoughness], textures_.GetUAVHandle(kSlotWetSurface));
            binder.ValidateBeforeDraw(table);
            cmdList->Dispatch(DivRoundUp(input.width, 8u), DivRoundUp(input.height, 8u), 1);
        }
        {
            BarrierBatch batch(cmdList);
            batch.Transition(surface, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        }
        surfaceSRV_ = textures_.GetSRVHandle(kSlotWetSurface);
    }

    void RTReflection::Classify(ID3D12GraphicsCommandList* cmdList, const RTReflectionInput& input)
    {
        GpuResource& rays = workBuffers_[kBufferRays].resource;
        GpuResource& tiles = workBuffers_[kBufferTiles].resource;
        GpuResource& arguments = workBuffers_[kBufferArguments].resource;
        // 今フレームに重ねた結果を書く側の履歴
        const uint32_t nextHistory = historyIndex_ ^ 1u;
        {
            BarrierBatch batch(cmdList);
            for (WorkBuffer& buffer : workBuffers_) {
                batch.Transition(buffer.resource, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            }
            for (const uint32_t slot : { static_cast<uint32_t>(kSlotTrace), static_cast<uint32_t>(kSlotResolved),
                     HistorySlot(nextHistory), GuideSlot(nextHistory), static_cast<uint32_t>(kSlotOutput) }) {
                batch.Transition(textures_.Resource(slot), D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            }
        }

        cmdList->SetComputeRootSignature(classifyPass_.rootSigMgr.GetRootSignature());
        cmdList->SetPipelineState(classifyPass_.pipelineState.Get());
        {
            ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
            const BindingTable& table = classifyPass_.bindings;
            binder.Set(table[ClassifyBind::RTReflectionConstants], constantsAddress_);
            binder.Set(table[ClassifyBind::gSceneDepth], input.sceneDepthSRV);
            binder.Set(table[ClassifyBind::gNormalRoughness], surfaceSRV_);
            binder.Set(table[ClassifyBind::gReflectionTrace], textures_.GetUAVHandle(kSlotTrace));
            binder.Set(table[ClassifyBind::gResolvedOutput], textures_.GetUAVHandle(kSlotResolved));
            binder.Set(table[ClassifyBind::gHistoryOutput], textures_.GetUAVHandle(HistorySlot(nextHistory)));
            binder.Set(table[ClassifyBind::gHistoryGuideOutput], textures_.GetUAVHandle(GuideSlot(nextHistory)));
            binder.Set(table[ClassifyBind::gReflectionOutput], textures_.GetUAVHandle(kSlotOutput));
            binder.Set(table[ClassifyBind::gReflectionRays], workBuffers_[kBufferRays].uav.Gpu());
            binder.Set(table[ClassifyBind::gReflectionTiles], workBuffers_[kBufferTiles].uav.Gpu());
            binder.Set(table[ClassifyBind::gReflectionCounts], workBuffers_[kBufferCounts].uav.Gpu());
            binder.Set(table[ClassifyBind::gEmptyTileAges], workBuffers_[kBufferTileAges].uav.Gpu());
            binder.ValidateBeforeDraw(table);
            cmdList->Dispatch(DivRoundUp(input.width, kTileSize), DivRoundUp(input.height, kTileSize), 1);
        }
        {
            BarrierBatch batch(cmdList);
            batch.UAV(rays);
            batch.UAV(tiles);
            batch.UAV(workBuffers_[kBufferCounts].resource);
        }

        cmdList->SetComputeRootSignature(argumentsPass_.rootSigMgr.GetRootSignature());
        cmdList->SetPipelineState(argumentsPass_.pipelineState.Get());
        {
            ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
            const BindingTable& table = argumentsPass_.bindings;
            binder.Set(table[ArgumentsBind::gReflectionRays], workBuffers_[kBufferRays].uav.Gpu());
            binder.Set(table[ArgumentsBind::gReflectionTiles], workBuffers_[kBufferTiles].uav.Gpu());
            binder.Set(table[ArgumentsBind::gReflectionCounts], workBuffers_[kBufferCounts].uav.Gpu());
            binder.Set(table[ArgumentsBind::gReflectionArguments], workBuffers_[kBufferArguments].uav.Gpu());
            binder.ValidateBeforeDraw(table);
            cmdList->Dispatch(1, 1, 1);
        }
        {
            BarrierBatch batch(cmdList);
            batch.Transition(rays, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            batch.Transition(tiles, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            batch.Transition(arguments, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT | D3D12_RESOURCE_STATE_COPY_SOURCE);
        }

        // 撃った本数は、同じ場所へ前に写した値（kReadbackFrameCount フレーム前）を表示する
        if (rayCountData_) {
            const uint32_t slot = static_cast<uint32_t>(dxCommon_->Frame().FrameNumber() % kReadbackFrameCount);
            dispatchInfo_.rayCount = rayCountData_[slot];
            cmdList->CopyBufferRegion(rayCountReadback_.Get(), slot * sizeof(uint32_t),
                arguments.Get(), kRayCountOffset, sizeof(uint32_t));
        }
    }

    void RTReflection::DispatchTiles(ID3D12GraphicsCommandList* cmdList)
    {
        cmdList->ExecuteIndirect(dispatchSignature_.Get(), 1,
            workBuffers_[kBufferArguments].resource.Get(), kTileArgumentsOffset, nullptr, 0);
    }

    void RTReflection::Resolve(ID3D12GraphicsCommandList* cmdList, const RTDenoiseGuides& guides)
    {
        if (!cmdList || !dispatchedThisFrame_ || !settings_.denoise) {
            return;
        }
        GpuResource& resolved = GetResolved();
        {
            BarrierBatch batch(cmdList);
            batch.Transition(resolved, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }
        cmdList->SetComputeRootSignature(resolvePass_.rootSigMgr.GetRootSignature());
        cmdList->SetPipelineState(resolvePass_.pipelineState.Get());
        {
            ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
            const BindingTable& table = resolvePass_.bindings;
            binder.Set(table[ResolveBind::RTReflectionConstants], constantsAddress_);
            binder.Set(table[ResolveBind::gReflectionTrace], GetTraceSRV());
            binder.Set(table[ResolveBind::gReflectionDirection], textures_.GetSRVHandle(kSlotDirection));
            binder.Set(table[ResolveBind::gSceneDepth], guides.sceneDepthSRV);
            binder.Set(table[ResolveBind::gNormalRoughness], surfaceSRV_);
            binder.Set(table[ResolveBind::gReflectionTiles], workBuffers_[kBufferTiles].srv.Gpu());
            binder.Set(table[ResolveBind::gResolvedOutput], textures_.GetUAVHandle(kSlotResolved));
            binder.ValidateBeforeDraw(table);
            DispatchTiles(cmdList);
        }
        {
            BarrierBatch batch(cmdList);
            batch.Transition(resolved, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        }
    }

    void RTReflection::Accumulate(ID3D12GraphicsCommandList* cmdList, const RTDenoiseGuides& guides)
    {
        if (!cmdList || !dispatchedThisFrame_ || !settings_.denoise) {
            return;
        }
        const uint32_t previous = historyIndex_;
        historyIndex_ ^= 1u;
        GpuResource& history = textures_.Resource(HistorySlot(historyIndex_));
        GpuResource& guide = textures_.Resource(GuideSlot(historyIndex_));
        {
            BarrierBatch batch(cmdList);
            batch.Transition(textures_.Resource(HistorySlot(previous)), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            batch.Transition(textures_.Resource(GuideSlot(previous)), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            batch.Transition(history, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            batch.Transition(guide, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }
        cmdList->SetComputeRootSignature(temporalPass_.rootSigMgr.GetRootSignature());
        cmdList->SetPipelineState(temporalPass_.pipelineState.Get());
        {
            ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
            const BindingTable& table = temporalPass_.bindings;
            binder.Set(table[TemporalBind::RTReflectionConstants], constantsAddress_);
            binder.Set(table[TemporalBind::gResolved], GetResolvedSRV());
            binder.Set(table[TemporalBind::gSceneDepth], guides.sceneDepthSRV);
            binder.Set(table[TemporalBind::gNormalRoughness], surfaceSRV_);
            binder.Set(table[TemporalBind::gReflectionTiles], workBuffers_[kBufferTiles].srv.Gpu());
            binder.Set(table[TemporalBind::gMotionVector], guides.motionVectorSRV);
            binder.Set(table[TemporalBind::gHistory], textures_.GetSRVHandle(HistorySlot(previous)));
            binder.Set(table[TemporalBind::gHistoryGuide], textures_.GetSRVHandle(GuideSlot(previous)));
            binder.Set(table[TemporalBind::gHistoryOutput], textures_.GetUAVHandle(HistorySlot(historyIndex_)));
            binder.Set(table[TemporalBind::gHistoryGuideOutput], textures_.GetUAVHandle(GuideSlot(historyIndex_)));
            binder.ValidateBeforeDraw(table);
            DispatchTiles(cmdList);
        }
        {
            BarrierBatch batch(cmdList);
            batch.Transition(history, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            batch.Transition(guide, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        }
        hasHistory_ = true;
        lastHistoryFrame_ = dxCommon_->Frame().FrameNumber();
    }

    void RTReflection::Blur(ID3D12GraphicsCommandList* cmdList, const RTDenoiseGuides& guides)
    {
        if (!cmdList || !dispatchedThisFrame_) {
            return;
        }
        GpuResource& output = GetOutput();
        {
            BarrierBatch batch(cmdList);
            batch.Transition(output, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }
        cmdList->SetComputeRootSignature(blurPass_.rootSigMgr.GetRootSignature());
        cmdList->SetPipelineState(blurPass_.pipelineState.Get());
        {
            ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
            const BindingTable& table = blurPass_.bindings;
            binder.Set(table[BlurBind::RTReflectionConstants], constantsAddress_);
            binder.Set(table[BlurBind::gReflectionInput], settings_.denoise ? GetHistorySRV() : GetTraceSRV());
            binder.Set(table[BlurBind::gReflectionDistance], settings_.denoise ? GetResolvedSRV() : GetTraceSRV());
            binder.Set(table[BlurBind::gSceneDepth], guides.sceneDepthSRV);
            binder.Set(table[BlurBind::gNormalRoughness], surfaceSRV_);
            binder.Set(table[BlurBind::gReflectionTiles], workBuffers_[kBufferTiles].srv.Gpu());
            binder.Set(table[BlurBind::gReflectionOutput], textures_.GetUAVHandle(kSlotOutput));
            binder.ValidateBeforeDraw(table);
            DispatchTiles(cmdList);
        }
        {
            BarrierBatch batch(cmdList);
            batch.Transition(output, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        }
    }

#ifdef CORE_EDITOR
    ID3D12PipelineState* RTReflection::GetRayRecordPipeline()
    {
        if (recordPipelineState_ || recordPipelineFailed_ || !shaderProgramCache_ || !dxCommon_) {
            return recordPipelineState_.Get();
        }
        // 作れなかったら次から試さない
        recordPipelineFailed_ = true;
        const std::wstring path =
            RTDebug::WriteRayRecordShader(shaderProgramCache_->GetCompiler(), L"RTReflection.CS.hlsl");
        if (path.empty()) {
            return nullptr;
        }
        const ShaderProgram* program = shaderProgramCache_->GetOrCreateCompute(path, "RTReflection.Record", L"cs_6_6");
        if (!program) {
            Logger::GetInstance().Errorf(LogCategory::Graphics, LogSubCategory::Pipeline,
                "RTReflection: 画素デバッガの記録版をコンパイルできませんでした");
            return nullptr;
        }
        recordPipelineState_ = ComputePipelineUtil::Create(
            dxCommon_->GetDevice(), tracePass_.rootSigMgr.GetRootSignature(), program->GetCS(), "RTReflection.Record");
        recordPipelineFailed_ = !recordPipelineState_;
        return recordPipelineState_.Get();
    }
#endif
}
