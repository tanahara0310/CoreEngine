#include "pch.h"
#include "ManyLights.h"

#include <algorithm>
#include <cstring>
#include <iterator>

#include "Graphics/RHI/Barrier/BarrierBatch.h"
#include "Graphics/RHI/Descriptor/DescriptorAllocator.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RHI/Resource/ResourceFactory.h"
#include "Graphics/RHI/Resource/UploadRing.h"
#include "Graphics/RayTracing/AccelerationStructureManager.h"
#include "Graphics/RayTracing/Debug/RTDebugRegistry.h"
#include "Graphics/RootSignature/RootSignatureConfig.h"
#include "Graphics/RootSignature/ShaderBinder.h"
#include "Graphics/Shader/CBufferLayout.h"
#include "Graphics/Shader/CBufferReflectionCheck.h"
#include "Graphics/Upscaling/Upscaling.h"
#include "Math/IntegerMath.h"
#include "Utility/CVar/CVar.h"
#include "Utility/Logger/Logger.h"

namespace CoreEngine
{
    namespace
    {
        CVar<bool> cvEnabled{
            "r.ManyLights.Enabled", true,
            "点光源・スポット・エリアライトの全部に影を付ける。画素ごとに効いているライトを選んで影を調べるので、"
            "数が増えても重さがほとんど変わらない。切ると、影は近い 4 個だけになる" };

        CVar<bool> cvHalfResolution{
            "r.ManyLights.HalfResolution", true,
            "ライトを選ぶ計算を縦横半分の画素で行い、1 か所で 4 倍の本数を選ぶ。切ると細かい影がくっきりし、重くなる" };

        CVar<int> cvRaysPerPixel{
            "r.ManyLights.RaysPerPixel", 1,
            "1 画素あたりの影のレイの本数。2 にするとざらつきが減り、重くなる",
            CVarRange{ 1.0f, 2.0f } };

        CVar<float> cvMaxDistance{
            "r.ManyLights.MaxDistance", 500.0f,
            "影のレイの長さの上限 [m]。面からこれより遠くにある物は影を落とさない",
            CVarRange{ 1.0f, 5000.0f } };

        CVar<float> cvShadowBias{
            "r.ManyLights.ShadowBias", 0.01f,
            "影のレイの始点を面から離す距離の下限 [m]。小さいほど物の足元まで影が付き、小さすぎると面に黒い点が出る",
            CVarRange{ 0.0f, 0.2f } };

        CVar<int> cvReference{
            "r.ManyLights.Reference", 0,
            "正しい絵と比べるための表示。カメラとライトを止めて使う。0 = 使わない / "
            "1 = 届く全部のライトへ影のレイを撃って重ねる（お手本） / 2 = ふつうに選んだ結果を重ねる（1 と同じ絵になれば正しい）",
            CVarRange{ 0.0f, 2.0f } };

        // ManyLightsCommon.hlsli と同じ値
        constexpr uint32_t kTileSize = 8;
        constexpr uint32_t kRaysPerGroup = 64;

        // 引数のバッファの、先頭からの番号（4 つずつ = グループの数 3 つと、数）
        constexpr uint32_t kSelectArguments = 0;
        constexpr uint32_t kShadeArguments = 4;
        constexpr uint32_t kTraceArguments = 8;
        constexpr uint32_t kArgumentsElementCount = 12;
        constexpr uint32_t kReadbackFrameCount = 4;

        /// @brief ManyLightsCommon.hlsli の ManyLightsConstants
        struct alignas(16) ManyLightsConstants {
            Matrix4x4 invViewProj;          // offset   0
            Vector3 viewPosition;           // offset  64
            uint32_t width;                 // offset  76
            uint32_t height;                // offset  80
            uint32_t sampleScale;           // offset  84
            uint32_t sampleSize[2];         // offset  88
            uint32_t sampleCount;           // offset  96
            uint32_t frameIndex;            // offset 100
            uint32_t whiteNoise;            // offset 104
            uint32_t tileCountX;            // offset 108
            uint32_t hitInstanceTableIndex; // offset 112
            uint32_t hitSubMeshTableIndex;  // offset 116
            float shadowBias;               // offset 120
            float maxRayDistance;           // offset 124
            Vector2 projectionZW;           // offset 128
            uint32_t accumulatedFrames;     // offset 136
            float pad0;                     // offset 140
        };
        constexpr Cb::Field kManyLightsConstantsFields[] = {
            CB_FIELD(ManyLightsConstants, invViewProj), CB_FIELD(ManyLightsConstants, viewPosition),
            CB_FIELD(ManyLightsConstants, width), CB_FIELD(ManyLightsConstants, height),
            CB_FIELD(ManyLightsConstants, sampleScale), CB_FIELD(ManyLightsConstants, sampleSize),
            CB_FIELD(ManyLightsConstants, sampleCount), CB_FIELD(ManyLightsConstants, frameIndex),
            CB_FIELD(ManyLightsConstants, whiteNoise), CB_FIELD(ManyLightsConstants, tileCountX),
            CB_FIELD(ManyLightsConstants, hitInstanceTableIndex), CB_FIELD(ManyLightsConstants, hitSubMeshTableIndex),
            CB_FIELD(ManyLightsConstants, shadowBias), CB_FIELD(ManyLightsConstants, maxRayDistance),
            CB_FIELD(ManyLightsConstants, projectionZW), CB_FIELD(ManyLightsConstants, accumulatedFrames),
            CB_FIELD(ManyLightsConstants, pad0),
        };
        CB_VERIFY_LAYOUT(ManyLightsConstants, kManyLightsConstantsFields);
        CB_BIND_HLSL(ManyLightsConstants, kManyLightsConstantsFields, "ManyLightsConstants");

        /// @brief ManyLightsArguments.CS.hlsl の ManyLightsArgumentsConstants
        struct alignas(16) ManyLightsArgumentsConstants {
            uint32_t counterIndex;
            uint32_t itemsPerGroup;
            uint32_t groupsPerItem;
            uint32_t argumentOffset;
            uint32_t resetsCounters;
            float pad1[3];
        };
        constexpr Cb::Field kManyLightsArgumentsConstantsFields[] = {
            CB_FIELD(ManyLightsArgumentsConstants, counterIndex), CB_FIELD(ManyLightsArgumentsConstants, itemsPerGroup),
            CB_FIELD(ManyLightsArgumentsConstants, groupsPerItem), CB_FIELD(ManyLightsArgumentsConstants, argumentOffset),
            CB_FIELD(ManyLightsArgumentsConstants, resetsCounters), CB_FIELD(ManyLightsArgumentsConstants, pad1),
        };
        CB_VERIFY_LAYOUT(ManyLightsArgumentsConstants, kManyLightsArgumentsConstantsFields);
        CB_BIND_HLSL(ManyLightsArgumentsConstants, kManyLightsArgumentsConstantsFields, "ManyLightsArgumentsConstants");

        // ===== 面を読むシェーダ（ManyLightsSurface.hlsli）が共通で使う入力。各シェーダの並びの先頭に置く =====
        namespace SurfaceBind {
            enum Slot : size_t {
                ManyLightsConstants, gLightCounts, gWetSurface, gSceneDepth, gNormalRoughness, gAlbedoAO,
                gEmissiveMetallic, gGBufferMotion, gSwashWetness, gLocalLights, gLightGridList, gLightGridCells, Count
            };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "ManyLightsConstants", ShaderBindingType::CBV, BindingUsage::Required },
                { "gLightCounts",        ShaderBindingType::CBV, BindingUsage::Optional }, // 照らす段は格子を引かない
                { "gWetSurface",         ShaderBindingType::CBV, BindingUsage::Required },
                { "gSceneDepth",         ShaderBindingType::SRV, BindingUsage::Required },
                { "gNormalRoughness",    ShaderBindingType::SRV, BindingUsage::Required },
                { "gAlbedoAO",           ShaderBindingType::SRV, BindingUsage::Required },
                { "gEmissiveMetallic",   ShaderBindingType::SRV, BindingUsage::Required },
                { "gGBufferMotion",      ShaderBindingType::SRV, BindingUsage::Required },
                { "gSwashWetness",       ShaderBindingType::SRV, BindingUsage::Required },
                { "gLocalLights",        ShaderBindingType::SRV, BindingUsage::Required },
                { "gLightGridList",      ShaderBindingType::SRV, BindingUsage::Required },
                { "gLightGridCells",     ShaderBindingType::SRV, BindingUsage::Optional }, // 照らす段は格子を引かない
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }

        /// @brief 面を読むシェーダの結線に、そのシェーダだけの結線を続ける
        template <size_t N>
        constexpr std::array<ShaderBindingDecl, SurfaceBind::Count + N> WithSurfaceDecls(const ShaderBindingDecl (&own)[N])
        {
            std::array<ShaderBindingDecl, SurfaceBind::Count + N> decls{};
            for (size_t i = 0; i < SurfaceBind::Count; ++i) {
                decls[i] = SurfaceBind::kDecls[i];
            }
            for (size_t i = 0; i < N; ++i) {
                decls[SurfaceBind::Count + i] = own[i];
            }
            return decls;
        }

        namespace SelectBind {
            enum Slot : size_t { gTiles = SurfaceBind::Count, gSamples, gRays, gCounts, Count };
            inline constexpr auto kDecls = WithSurfaceDecls({
                { "gTiles",   ShaderBindingType::SRV, BindingUsage::Required },
                { "gSamples", ShaderBindingType::UAV, BindingUsage::Required },
                { "gRays",    ShaderBindingType::UAV, BindingUsage::Required },
                { "gCounts",  ShaderBindingType::UAV, BindingUsage::Required },
            });
            static_assert(kDecls.size() == Slot::Count, "kDecls と Slot の並びがずれている");
        }

        namespace ShadeBind {
            enum Slot : size_t { gTiles = SurfaceBind::Count, gSamples, gDiffuseOutput, gSpecularOutput, Count };
            inline constexpr auto kDecls = WithSurfaceDecls({
                { "gTiles",          ShaderBindingType::SRV, BindingUsage::Required },
                { "gSamples",        ShaderBindingType::SRV, BindingUsage::Required },
                { "gDiffuseOutput",  ShaderBindingType::UAV, BindingUsage::Required },
                { "gSpecularOutput", ShaderBindingType::UAV, BindingUsage::Required },
            });
            static_assert(kDecls.size() == Slot::Count, "kDecls と Slot の並びがずれている");
        }

        namespace ReferenceBind {
            enum Slot : size_t { gScene = SurfaceBind::Count, gDiffuseOutput, gSpecularOutput, Count };
            inline constexpr auto kDecls = WithSurfaceDecls({
                { "gScene",          ShaderBindingType::SRV, BindingUsage::Required },
                { "gDiffuseOutput",  ShaderBindingType::UAV, BindingUsage::Required },
                { "gSpecularOutput", ShaderBindingType::UAV, BindingUsage::Required },
            });
            static_assert(kDecls.size() == Slot::Count, "kDecls と Slot の並びがずれている");
        }

        namespace ClassifyBind {
            enum Slot : size_t {
                ManyLightsConstants, gLightCounts, gSceneDepth, gNormalRoughness, gLightGridCells,
                gDiffuseOutput, gSpecularOutput, gTiles, gCounts, Count
            };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "ManyLightsConstants", ShaderBindingType::CBV, BindingUsage::Required },
                { "gLightCounts",        ShaderBindingType::CBV, BindingUsage::Required },
                { "gSceneDepth",         ShaderBindingType::SRV, BindingUsage::Required },
                { "gNormalRoughness",    ShaderBindingType::SRV, BindingUsage::Required },
                { "gLightGridCells",     ShaderBindingType::SRV, BindingUsage::Required },
                { "gDiffuseOutput",      ShaderBindingType::UAV, BindingUsage::Required },
                { "gSpecularOutput",     ShaderBindingType::UAV, BindingUsage::Required },
                { "gTiles",              ShaderBindingType::UAV, BindingUsage::Required },
                { "gCounts",             ShaderBindingType::UAV, BindingUsage::Required },
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }

        namespace ArgumentsBind {
            enum Slot : size_t { ManyLightsArgumentsConstants, gList, gCounts, gArguments, Count };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "ManyLightsArgumentsConstants", ShaderBindingType::CBV, BindingUsage::Required },
                { "gList",                        ShaderBindingType::UAV, BindingUsage::Required },
                { "gCounts",                      ShaderBindingType::UAV, BindingUsage::Required },
                { "gArguments",                   ShaderBindingType::UAV, BindingUsage::Required },
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }

        namespace TraceBind {
            enum Slot : size_t {
                ManyLightsConstants, gScene, gSceneDepth, gNormalRoughness, gLocalLights, gLightGridList, gRays, gSamples,
                Count
            };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "ManyLightsConstants", ShaderBindingType::CBV, BindingUsage::Required },
                { "gScene",              ShaderBindingType::SRV, BindingUsage::Required },
                { "gSceneDepth",         ShaderBindingType::SRV, BindingUsage::Required },
                { "gNormalRoughness",    ShaderBindingType::SRV, BindingUsage::Required },
                { "gLocalLights",        ShaderBindingType::SRV, BindingUsage::Required },
                { "gLightGridList",      ShaderBindingType::SRV, BindingUsage::Required },
                { "gRays",               ShaderBindingType::SRV, BindingUsage::Required },
                { "gSamples",            ShaderBindingType::UAV, BindingUsage::Required },
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }

        namespace AccumulateBind {
            enum Slot : size_t {
                ManyLightsConstants, gDiffuseMean, gSpecularMean, gDiffuseOutput, gSpecularOutput, Count
            };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "ManyLightsConstants", ShaderBindingType::CBV, BindingUsage::Required },
                { "gDiffuseMean",        ShaderBindingType::UAV, BindingUsage::Required },
                { "gSpecularMean",       ShaderBindingType::UAV, BindingUsage::Required },
                { "gDiffuseOutput",      ShaderBindingType::UAV, BindingUsage::Required },
                { "gSpecularOutput",     ShaderBindingType::UAV, BindingUsage::Required },
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }

        constexpr D3D12_RESOURCE_STATES kArgumentsState =
            D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT | D3D12_RESOURCE_STATE_COPY_SOURCE;
    }

    bool ManyLights::IsEnabledByCVar()
    {
        return cvEnabled.Get();
    }

    bool ManyLights::Initialize(const RTEffectInitContext& init)
    {
        dxCommon_ = init.dxCommon;
        descriptorAllocator_ = init.descriptorAllocator;
        asMgr_ = init.asMgr;
        if (!dxCommon_ || !descriptorAllocator_ || !asMgr_ || !init.shaderProgramCache) {
            return false;
        }

        struct PassDesc { PassSlot slot; const wchar_t* path; const char* label; const ShaderBindingDecl* decls; size_t count; };
        const PassDesc kPasses[] = {
            { kPassClassify,   L"ManyLightsClassify.CS.hlsl",   "ManyLightsClassify",   ClassifyBind::kDecls,          ClassifyBind::Count },
            { kPassArguments,  L"ManyLightsArguments.CS.hlsl",  "ManyLightsArguments",  ArgumentsBind::kDecls,         ArgumentsBind::Count },
            { kPassSelect,     L"ManyLightsSelect.CS.hlsl",     "ManyLightsSelect",     SelectBind::kDecls.data(),     SelectBind::Count },
            { kPassTrace,      L"ManyLightsTrace.CS.hlsl",      "ManyLightsTrace",      TraceBind::kDecls,             TraceBind::Count },
            { kPassShade,      L"ManyLightsShade.CS.hlsl",      "ManyLightsShade",      ShadeBind::kDecls.data(),      ShadeBind::Count },
            { kPassReference,  L"ManyLightsReference.CS.hlsl",  "ManyLightsReference",  ReferenceBind::kDecls.data(),  ReferenceBind::Count },
            { kPassAccumulate, L"ManyLightsAccumulate.CS.hlsl", "ManyLightsAccumulate", AccumulateBind::kDecls,        AccumulateBind::Count },
        };
        static_assert(std::size(kPasses) == kPassCount, "シェーダの一覧とスロットの数が違う");

        // 物の材質の表とテクスチャをヒープ内の番号で引く（Include/RayTracing/RTSceneTables.hlsli）
        RootSignatureConfig config;
        config.SetFlags(D3D12_ROOT_SIGNATURE_FLAG_CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED);
        config.ConfigureSampler("gLinearWrap", SamplerConfig::Linear());
        config.ConfigureSampler("gSampler", SamplerConfig::LinearClamp());
        for (const PassDesc& pass : kPasses) {
            if (!passes_[pass.slot].Create(dxCommon_->GetDevice(), *init.shaderProgramCache, pass.path, pass.label,
                    config, pass.decls, pass.count)) {
                return false;
            }
        }
        dispatchSignature_ = CreateDispatchSignature(dxCommon_->GetDevice());
        initialized_ = dispatchSignature_ != nullptr;
        return initialized_;
    }

    bool ManyLights::EnsureTextures(uint32_t width, uint32_t height, bool reference)
    {
        struct TextureDesc { TextureSlot slot; const char* name; DXGI_FORMAT format; bool referenceOnly; };
        static constexpr TextureDesc kTextures[] = {
            { kSlotDiffuse,      "ManyLights_Diffuse",      DXGI_FORMAT_R16G16B16A16_FLOAT, false },
            { kSlotSpecular,     "ManyLights_Specular",     DXGI_FORMAT_R16G16B16A16_FLOAT, false },
            { kSlotDiffuseMean,  "ManyLights_DiffuseMean",  DXGI_FORMAT_R32G32B32A32_FLOAT, true },
            { kSlotSpecularMean, "ManyLights_SpecularMean", DXGI_FORMAT_R32G32B32A32_FLOAT, true },
        };
        static_assert(std::size(kTextures) == kSlotCount, "画像の一覧とスロットの数が違う");
        for (const TextureDesc& desc : kTextures) {
            if (desc.referenceOnly && !reference) {
                textures_.ReleaseIfSizeMismatch(dxCommon_, descriptorAllocator_, 0, 0, desc.slot);
                continue;
            }
            RayTracingOutputViewSet::TextureOptions options{};
            options.format = desc.format;
            if (!textures_.EnsureTexture(
                    dxCommon_, descriptorAllocator_, width, height, desc.slot, "ManyLights", desc.name, options)) {
                return false;
            }
        }
        return true;
    }

    void ManyLights::ReleaseTextures(uint32_t width, uint32_t height)
    {
        for (uint32_t slot = 0; slot < kSlotCount; ++slot) {
            textures_.ReleaseIfSizeMismatch(dxCommon_, descriptorAllocator_, width, height, slot);
        }
        accumulatedFrames_ = 0;
    }

    bool ManyLights::EnsureWorkBuffers(uint32_t sampleWidth, uint32_t sampleHeight, uint32_t sampleCount)
    {
        if (workBuffers_[kBufferTiles].resource && workSampleWidth_ == sampleWidth
            && workSampleHeight_ == sampleHeight && workSampleCount_ == sampleCount) {
            return true;
        }
        ReleaseWorkBuffers();

        const uint32_t tileCount = DivRoundUp(sampleWidth, kTileSize) * DivRoundUp(sampleHeight, kTileSize);
        const uint32_t totalSamples = sampleWidth * sampleHeight * sampleCount;
        struct BufferDesc { WorkBufferSlot slot; const char* name; uint32_t elementCount; };
        const BufferDesc kBuffers[] = {
            { kBufferTiles,     "ManyLights_Tiles",     tileCount + 1 },
            { kBufferSamples,   "ManyLights_Samples",   totalSamples },
            { kBufferRays,      "ManyLights_Rays",      totalSamples + 1 },
            { kBufferCounts,    "ManyLights_Counts",    2 },
            { kBufferArguments, "ManyLights_Arguments", kArgumentsElementCount },
        };
        static_assert(std::size(kBuffers) == kWorkBufferCount, "バッファの一覧とスロットの数が違う");
        for (const BufferDesc& desc : kBuffers) {
            if (!workBuffers_[desc.slot].Create(*dxCommon_, sizeof(uint32_t), desc.elementCount, desc.name)) {
                ReleaseWorkBuffers();
                return false;
            }
        }

        if (!rayCountReadback_) {
            rayCountReadback_ = ResourceFactory::CreateBufferResource(
                dxCommon_->GetDevice(), sizeof(uint32_t) * kReadbackFrameCount, D3D12_HEAP_TYPE_READBACK);
            void* mapped = nullptr;
            if (rayCountReadback_ && SUCCEEDED(rayCountReadback_->Map(0, nullptr, &mapped))) {
                rayCountData_ = static_cast<const uint32_t*>(mapped);
            }
        }
        workSampleWidth_ = sampleWidth;
        workSampleHeight_ = sampleHeight;
        workSampleCount_ = sampleCount;
        return true;
    }

    void ManyLights::ReleaseWorkBuffers()
    {
        for (GpuStructuredBuffer& buffer : workBuffers_) {
            buffer.Release(*dxCommon_);
        }
        workSampleWidth_ = 0;
        workSampleHeight_ = 0;
        workSampleCount_ = 0;
    }

    void ManyLights::BeginFrame()
    {
        dispatchedThisFrame_ = false;
        // 切っている間は画像を持たない
        if (initialized_ && !cvEnabled.Get() && textures_.HasTexture(kSlotDiffuse)) {
            ReleaseTextures(0, 0);
            ReleaseWorkBuffers();
        }
    }

    void ManyLights::OnResize(uint32_t width, uint32_t height)
    {
        if (initialized_) {
            ReleaseTextures(width, height);
            ReleaseWorkBuffers();
        }
    }

    void ManyLights::SyncSettingsFromCVars()
    {
        settings_.halfResolution = cvHalfResolution.Get();
        settings_.raysPerPixel = std::clamp(cvRaysPerPixel.Get(), 1, 2);
        settings_.maxDistance = cvMaxDistance.Get();
        settings_.shadowBias = cvShadowBias.Get();
        settings_.reference = static_cast<ManyLightsReference>(std::clamp(cvReference.Get(), 0, 2));
    }

    uint32_t ManyLights::UpdateAccumulation(const ManyLightsInput& input)
    {
        const float zoom[2] = { input.projection.m[0][0], input.projection.m[1][1] };
        const bool keeps = settings_.reference == accumulatedReference_
            && std::memcmp(&input.viewMatrix, &accumulatedView_, sizeof(accumulatedView_)) == 0
            && std::memcmp(zoom, accumulatedZoom_, sizeof(zoom)) == 0;
        if (!keeps) {
            accumulatedFrames_ = 0;
            accumulatedReference_ = settings_.reference;
            accumulatedView_ = input.viewMatrix;
            std::memcpy(accumulatedZoom_, zoom, sizeof(zoom));
        }
        return settings_.reference != ManyLightsReference::Off ? accumulatedFrames_++ : 0u;
    }

    bool ManyLights::Select(ID3D12GraphicsCommandList* cmdList, const ManyLightsInput& input)
    {
        SyncSettingsFromCVars();

        // 失敗した経路でも状態がデバッグ窓に出るように、先に埋める
        dispatchInfo_ = {};
        dispatchInfo_.passName = "ManyLights";
        dispatchInfo_.width = input.width;
        dispatchInfo_.height = input.height;
        dispatchInfo_.blasCount = asMgr_ ? asMgr_->GetBLASCount() : 0;
        dispatchInfo_.AddExtra("画面に届くライト", static_cast<float>(input.lightCounts.gridLightCount));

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
        if (input.lightCounts.gridLightCount == 0 || input.sceneDepthSRV.ptr == 0 || input.width == 0 || input.height == 0) {
            dispatchInfo_.status = RayTracingDispatchStatus::Skipped;
            return false;
        }

        // ざらつき取りを DLSS に任せるときは、画素どうしで同じ結果を分け合わない
        const bool whiteNoise = Upscaling::IsRayReconstructionActive();
        sampleScale_ = settings_.halfResolution && !whiteNoise ? 2u : 1u;
        const uint32_t sampleWidth = DivRoundUp(input.width, sampleScale_);
        const uint32_t sampleHeight = DivRoundUp(input.height, sampleScale_);
        const uint32_t sampleCount = static_cast<uint32_t>(settings_.raysPerPixel) * sampleScale_ * sampleScale_;
        if (!EnsureTextures(input.width, input.height, settings_.reference != ManyLightsReference::Off)
            || !EnsureWorkBuffers(sampleWidth, sampleHeight, sampleCount)) {
            dispatchInfo_.status = RayTracingDispatchStatus::OutputAllocationFailed;
            return false;
        }
        dispatchInfo_.outputSrvPtr = GetDiffuseSRV().ptr;

        input_ = input;
        ManyLightsConstants constants{};
        constants.invViewProj = input.invViewProjection;
        constants.viewPosition = input.viewPosition;
        constants.width = input.width;
        constants.height = input.height;
        constants.sampleScale = sampleScale_;
        constants.sampleSize[0] = sampleWidth;
        constants.sampleSize[1] = sampleHeight;
        constants.sampleCount = sampleCount;
        constants.frameIndex = RTDebug::NoiseFrame(frameCount_++);
        constants.whiteNoise = whiteNoise ? 1u : 0u;
        constants.tileCountX = DivRoundUp(sampleWidth, kTileSize);
        constants.hitInstanceTableIndex = input.hitTables.IsValid() ? input.hitTables.instanceTable : kRTHitNoTexture;
        constants.hitSubMeshTableIndex = input.hitTables.IsValid() ? input.hitTables.subMeshTable : kRTHitNoTexture;
        constants.shadowBias = settings_.shadowBias;
        constants.maxRayDistance = settings_.maxDistance;
        constants.projectionZW = { input.projection.m[2][2], input.projection.m[3][2] };
        constants.accumulatedFrames = UpdateAccumulation(input);
        constantsAddress_ = dxCommon_->GetUploadRing().AllocateConstants(constants);
        lightCountsAddress_ = dxCommon_->GetUploadRing().AllocateConstants(input.lightCounts);

        dispatchedThisFrame_ = true;
        dispatchInfo_.status = RayTracingDispatchStatus::Dispatched;
        if (settings_.reference == ManyLightsReference::AllLights) {
            return true;
        }

        Classify(cmdList);
        GpuResource& tiles = workBuffers_[kBufferTiles].resource;
        GpuResource& arguments = workBuffers_[kBufferArguments].resource;
        WriteArguments(cmdList, { kBufferTiles, 0, 1, 1, kSelectArguments, false });
        WriteArguments(cmdList, { kBufferTiles, 0, 1, sampleScale_ * sampleScale_, kShadeArguments, false });
        {
            BarrierBatch batch(cmdList);
            batch.Transition(tiles, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            batch.Transition(arguments, kArgumentsState);
        }

        BindSurfacePass(cmdList, kPassSelect);
        {
            ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
            const BindingTable& table = passes_[kPassSelect].bindings;
            binder.Set(table[SelectBind::gTiles], workBuffers_[kBufferTiles].srv.Gpu());
            binder.Set(table[SelectBind::gSamples], workBuffers_[kBufferSamples].uav.Gpu());
            binder.Set(table[SelectBind::gRays], workBuffers_[kBufferRays].uav.Gpu());
            binder.Set(table[SelectBind::gCounts], workBuffers_[kBufferCounts].uav.Gpu());
            DispatchIndirect(cmdList, kSelectArguments);
        }
        {
            BarrierBatch batch(cmdList);
            batch.UAV(workBuffers_[kBufferRays].resource);
            batch.UAV(workBuffers_[kBufferCounts].resource);
            batch.UAV(workBuffers_[kBufferSamples].resource);
            batch.Transition(arguments, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }
        WriteArguments(cmdList, { kBufferRays, 1, kRaysPerGroup, 1, kTraceArguments, true });
        {
            BarrierBatch batch(cmdList);
            batch.Transition(workBuffers_[kBufferRays].resource, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            batch.Transition(arguments, kArgumentsState);
        }

        // 撃った本数は、同じ場所へ前に写した値（kReadbackFrameCount フレーム前）を表示する
        if (rayCountData_) {
            const uint32_t slot = static_cast<uint32_t>(dxCommon_->Frame().FrameNumber() % kReadbackFrameCount);
            dispatchInfo_.rayCount = rayCountData_[slot];
            cmdList->CopyBufferRegion(rayCountReadback_.Get(), slot * sizeof(uint32_t),
                arguments.Get(), (kTraceArguments + 3) * sizeof(uint32_t), sizeof(uint32_t));
        }
        return true;
    }

    void ManyLights::BindSurfacePass(ID3D12GraphicsCommandList* cmdList, PassSlot pass)
    {
        passes_[pass].Bind(cmdList);
        ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
        const BindingTable& table = passes_[pass].bindings;
        binder.Set(table[SurfaceBind::ManyLightsConstants], constantsAddress_);
        binder.Set(table[SurfaceBind::gLightCounts], lightCountsAddress_);
        binder.Set(table[SurfaceBind::gWetSurface], input_.wetSurfaceConstants);
        binder.Set(table[SurfaceBind::gSceneDepth], input_.sceneDepthSRV);
        binder.Set(table[SurfaceBind::gNormalRoughness], input_.normalRoughnessSRV);
        binder.Set(table[SurfaceBind::gAlbedoAO], input_.albedoAOSRV);
        binder.Set(table[SurfaceBind::gEmissiveMetallic], input_.emissiveMetallicSRV);
        binder.Set(table[SurfaceBind::gGBufferMotion], input_.motionVectorSRV);
        // 浜の濡れ跡が無いときは読まないので、代わりの画像を差す
        binder.Set(table[SurfaceBind::gSwashWetness],
            input_.swashWetnessSRV.ptr != 0 ? input_.swashWetnessSRV : input_.motionVectorSRV);
        binder.Set(table[SurfaceBind::gLocalLights], input_.localLightsSRV);
        binder.Set(table[SurfaceBind::gLightGridList], input_.lightGridListSRV);
        binder.Set(table[SurfaceBind::gLightGridCells], input_.lightGridCellsSRV);
    }

    void ManyLights::Classify(ID3D12GraphicsCommandList* cmdList)
    {
        {
            BarrierBatch batch(cmdList);
            for (GpuStructuredBuffer& buffer : workBuffers_) {
                batch.Transition(buffer.resource, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            }
            batch.Transition(GetDiffuse(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            batch.Transition(GetSpecular(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }
        passes_[kPassClassify].Bind(cmdList);
        {
            ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
            const BindingTable& table = passes_[kPassClassify].bindings;
            binder.Set(table[ClassifyBind::ManyLightsConstants], constantsAddress_);
            binder.Set(table[ClassifyBind::gLightCounts], lightCountsAddress_);
            binder.Set(table[ClassifyBind::gSceneDepth], input_.sceneDepthSRV);
            binder.Set(table[ClassifyBind::gNormalRoughness], input_.normalRoughnessSRV);
            binder.Set(table[ClassifyBind::gLightGridCells], input_.lightGridCellsSRV);
            binder.Set(table[ClassifyBind::gDiffuseOutput], textures_.GetUAVHandle(kSlotDiffuse));
            binder.Set(table[ClassifyBind::gSpecularOutput], textures_.GetUAVHandle(kSlotSpecular));
            binder.Set(table[ClassifyBind::gTiles], workBuffers_[kBufferTiles].uav.Gpu());
            binder.Set(table[ClassifyBind::gCounts], workBuffers_[kBufferCounts].uav.Gpu());
            binder.ValidateBeforeDraw(table);
            cmdList->Dispatch(DivRoundUp(workSampleWidth_, kTileSize), DivRoundUp(workSampleHeight_, kTileSize), 1);
        }
        {
            BarrierBatch batch(cmdList);
            batch.UAV(workBuffers_[kBufferTiles].resource);
            batch.UAV(workBuffers_[kBufferCounts].resource);
        }
    }

    void ManyLights::WriteArguments(ID3D12GraphicsCommandList* cmdList, const ArgumentsRequest& request)
    {
        ManyLightsArgumentsConstants constants{};
        constants.counterIndex = request.counterIndex;
        constants.itemsPerGroup = request.itemsPerGroup;
        constants.groupsPerItem = request.groupsPerItem;
        constants.argumentOffset = request.argumentOffset;
        constants.resetsCounters = request.resetsCounters ? 1u : 0u;

        passes_[kPassArguments].Bind(cmdList);
        ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
        const BindingTable& table = passes_[kPassArguments].bindings;
        binder.Set(table[ArgumentsBind::ManyLightsArgumentsConstants],
            dxCommon_->GetUploadRing().AllocateConstants(constants));
        binder.Set(table[ArgumentsBind::gList], workBuffers_[request.list].uav.Gpu());
        binder.Set(table[ArgumentsBind::gCounts], workBuffers_[kBufferCounts].uav.Gpu());
        binder.Set(table[ArgumentsBind::gArguments], workBuffers_[kBufferArguments].uav.Gpu());
        binder.ValidateBeforeDraw(table);
        cmdList->Dispatch(1, 1, 1);

        BarrierBatch batch(cmdList);
        batch.UAV(workBuffers_[request.list].resource);
        batch.UAV(workBuffers_[kBufferCounts].resource);
        batch.UAV(workBuffers_[kBufferArguments].resource);
    }

    void ManyLights::DispatchIndirect(ID3D12GraphicsCommandList* cmdList, uint32_t argumentOffset)
    {
        cmdList->ExecuteIndirect(dispatchSignature_.Get(), 1, workBuffers_[kBufferArguments].resource.Get(),
            argumentOffset * sizeof(uint32_t), nullptr, 0);
    }

    void ManyLights::Trace(ID3D12GraphicsCommandList* cmdList)
    {
        if (!cmdList || !dispatchedThisFrame_ || settings_.reference == ManyLightsReference::AllLights) {
            return;
        }
        passes_[kPassTrace].Bind(cmdList);
        {
            ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
            const BindingTable& table = passes_[kPassTrace].bindings;
            binder.Set(table[TraceBind::ManyLightsConstants], constantsAddress_);
            binder.Set(table[TraceBind::gScene], asMgr_->GetTLASSRVHandle());
            binder.Set(table[TraceBind::gSceneDepth], input_.sceneDepthSRV);
            binder.Set(table[TraceBind::gNormalRoughness], input_.normalRoughnessSRV);
            binder.Set(table[TraceBind::gLocalLights], input_.localLightsSRV);
            binder.Set(table[TraceBind::gLightGridList], input_.lightGridListSRV);
            binder.Set(table[TraceBind::gRays], workBuffers_[kBufferRays].srv.Gpu());
            binder.Set(table[TraceBind::gSamples], workBuffers_[kBufferSamples].uav.Gpu());
            binder.ValidateBeforeDraw(table);
            DispatchIndirect(cmdList, kTraceArguments);
        }
        BarrierBatch batch(cmdList);
        batch.Transition(workBuffers_[kBufferSamples].resource, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    }

    void ManyLights::Shade(ID3D12GraphicsCommandList* cmdList)
    {
        if (!cmdList || !dispatchedThisFrame_) {
            return;
        }
        if (settings_.reference == ManyLightsReference::AllLights) {
            ShadeReference(cmdList);
        } else {
            BindSurfacePass(cmdList, kPassShade);
            ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
            const BindingTable& table = passes_[kPassShade].bindings;
            binder.Set(table[ShadeBind::gTiles], workBuffers_[kBufferTiles].srv.Gpu());
            binder.Set(table[ShadeBind::gSamples], workBuffers_[kBufferSamples].srv.Gpu());
            binder.Set(table[ShadeBind::gDiffuseOutput], textures_.GetUAVHandle(kSlotDiffuse));
            binder.Set(table[ShadeBind::gSpecularOutput], textures_.GetUAVHandle(kSlotSpecular));
            DispatchIndirect(cmdList, kShadeArguments);
        }
        if (settings_.reference != ManyLightsReference::Off) {
            Accumulate(cmdList);
        }
        BarrierBatch batch(cmdList);
        batch.Transition(GetDiffuse(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        batch.Transition(GetSpecular(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }

    void ManyLights::ShadeReference(ID3D12GraphicsCommandList* cmdList)
    {
        {
            BarrierBatch batch(cmdList);
            batch.Transition(GetDiffuse(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            batch.Transition(GetSpecular(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }
        BindSurfacePass(cmdList, kPassReference);
        ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
        const BindingTable& table = passes_[kPassReference].bindings;
        binder.Set(table[ReferenceBind::gScene], asMgr_->GetTLASSRVHandle());
        binder.Set(table[ReferenceBind::gDiffuseOutput], textures_.GetUAVHandle(kSlotDiffuse));
        binder.Set(table[ReferenceBind::gSpecularOutput], textures_.GetUAVHandle(kSlotSpecular));
        cmdList->Dispatch(DivRoundUp(input_.width, 8u), DivRoundUp(input_.height, 8u), 1);
    }

    void ManyLights::Accumulate(ID3D12GraphicsCommandList* cmdList)
    {
        {
            BarrierBatch batch(cmdList);
            batch.UAV(GetDiffuse());
            batch.UAV(GetSpecular());
            for (const TextureSlot slot : { kSlotDiffuseMean, kSlotSpecularMean }) {
                batch.Transition(textures_.Resource(slot), D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
                batch.UAV(textures_.Resource(slot));
            }
        }
        passes_[kPassAccumulate].Bind(cmdList);
        ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
        const BindingTable& table = passes_[kPassAccumulate].bindings;
        binder.Set(table[AccumulateBind::ManyLightsConstants], constantsAddress_);
        binder.Set(table[AccumulateBind::gDiffuseMean], textures_.GetUAVHandle(kSlotDiffuseMean));
        binder.Set(table[AccumulateBind::gSpecularMean], textures_.GetUAVHandle(kSlotSpecularMean));
        binder.Set(table[AccumulateBind::gDiffuseOutput], textures_.GetUAVHandle(kSlotDiffuse));
        binder.Set(table[AccumulateBind::gSpecularOutput], textures_.GetUAVHandle(kSlotSpecular));
        binder.ValidateBeforeDraw(table);
        cmdList->Dispatch(DivRoundUp(input_.width, 8u), DivRoundUp(input_.height, 8u), 1);
    }
}
