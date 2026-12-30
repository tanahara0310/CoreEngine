#include "pch.h"
#include "ManyLights.h"

#include <algorithm>
#include <cmath>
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
#include "Graphics/Shader/ShaderProgram.h"
#include "Graphics/Texture/TextureManager.h"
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
            "数が増えても重さが増えにくい。切ると、点光源・スポット・エリアの影が無くなる" };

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

        CVar<bool> cvGuideByHistory{
            "r.ManyLights.GuideByHistory", true,
            "前のフレームで光が届いたライトを覚えて、選ばれやすくする。壁の向こうの明るいライトに影のレイを使わなくなり、ざらつきが減る" };

        CVar<bool> cvDenoise{
            "r.ManyLights.Denoise", true,
            "ざらつきを、前のフレームと重ね、まわりの画素とならして消す" };

        CVar<int> cvMaxHistoryFrames{
            "r.ManyLights.MaxHistoryFrames", 12,
            "前のフレームと重ねる数の上限。大きいほどなめらかになり、動く影の遅れが増える。動いたライトの光が多い所は、自動で少なくなる",
            CVarRange{ 1.0f, 64.0f } };

        CVar<float> cvSpatialRadius{
            "r.ManyLights.SpatialRadius", 8.0f,
            "まわりの画素とならす半径の上限 [画素]。大きいほどなめらかになり、細かい影がぼける",
            CVarRange{ 0.0f, 24.0f } };

        CVar<int> cvReference{
            "r.ManyLights.Reference", 0,
            "正しい絵と比べるための表示。カメラとライトを止めて使う。0 = 使わない / "
            "1 = 届く全部のライトへ影のレイを撃って重ねる（お手本） / 2 = ふつうに選んだ結果を重ねる（1 と同じ絵になれば正しい） / "
            "3 = 光る面の上の点を 1 つずつ選び、その点だけの光で照らして重ねる（光る面の形の式の確かめ。1 と同じ絵になれば正しい）",
            CVarRange{ 0.0f, 3.0f } };

        /// @brief どの段のシェーダにも使うルートシグネチャの設定
        /// @details 物の材質の表とテクスチャをヒープ内の番号で引く（Include/RayTracing/RTSceneTables.hlsli）
        RootSignatureConfig MakePassRootConfig()
        {
            RootSignatureConfig config;
            config.SetFlags(D3D12_ROOT_SIGNATURE_FLAG_CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED);
            config.ConfigureSampler("gLinearWrap", SamplerConfig::Linear());
            config.ConfigureSampler("gSampler", SamplerConfig::LinearClamp());
            return config;
        }

        /// @brief 露出を掛けた後の明るさがこれより弱い光は、くじで選ばない
        constexpr float kMinDisplayedLight = 3.0e-4f;

        /// @brief 発光面の照明に使う表（Project/Tools/AreaLightTables で作る）
        constexpr const char* kAreaLightMatrixPath = "Engine/Assets/Textures/Lighting/AreaLightMatrix.dds";
        constexpr const char* kAreaLightAmplitudePath = "Engine/Assets/Textures/Lighting/AreaLightAmplitude.dds";

        // ManyLightsCommon.hlsli と同じ値
        constexpr uint32_t kTileSize = 8;
        constexpr uint32_t kRaysPerGroup = 64;

        // 引数のバッファの、先頭からの番号（4 つずつ = グループの数 3 つと、数）
        constexpr uint32_t kSelectArguments = 0;
        constexpr uint32_t kShadeArguments = 4;
        constexpr uint32_t kTraceArguments = 8;
        constexpr uint32_t kArgumentsElementCount = 12;
        constexpr uint32_t kReadbackFrameCount = 4;
        constexpr uint32_t kLightHistoryWords = 8; // ManyLightsCommon.hlsli と同じ値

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
            uint32_t historyValid;          // offset 140
            Vector3 rayOrigin;              // offset 144
            float maxHistoryFrames;         // offset 156
            Vector3 rayStepX;               // offset 160
            uint32_t lightHistoryValid;     // offset 172
            Vector3 rayStepY;               // offset 176
            float cameraMove;               // offset 188
            Vector3 prevRayOrigin;          // offset 192
            float spatialRadius;            // offset 204
            Vector3 prevRayStepX;           // offset 208
            uint32_t areaLightMatrixIndex;  // offset 220
            Vector3 prevRayStepY;           // offset 224
            uint32_t areaLightAmplitudeIndex; // offset 236
            Vector3 prevViewPosition;       // offset 240
            uint32_t referencePoints;       // offset 252
            Vector2 jitterDelta;            // offset 256
            float minLightWeight;           // offset 264
            float pad3;                     // offset 268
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
            CB_FIELD(ManyLightsConstants, historyValid), CB_FIELD(ManyLightsConstants, rayOrigin),
            CB_FIELD(ManyLightsConstants, maxHistoryFrames), CB_FIELD(ManyLightsConstants, rayStepX),
            CB_FIELD(ManyLightsConstants, lightHistoryValid), CB_FIELD(ManyLightsConstants, rayStepY),
            CB_FIELD(ManyLightsConstants, cameraMove), CB_FIELD(ManyLightsConstants, prevRayOrigin),
            CB_FIELD(ManyLightsConstants, spatialRadius), CB_FIELD(ManyLightsConstants, prevRayStepX),
            CB_FIELD(ManyLightsConstants, areaLightMatrixIndex), CB_FIELD(ManyLightsConstants, prevRayStepY),
            CB_FIELD(ManyLightsConstants, areaLightAmplitudeIndex), CB_FIELD(ManyLightsConstants, prevViewPosition),
            CB_FIELD(ManyLightsConstants, referencePoints), CB_FIELD(ManyLightsConstants, jitterDelta),
            CB_FIELD(ManyLightsConstants, minLightWeight), CB_FIELD(ManyLightsConstants, pad3),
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
                gEmissiveMetallic, gGBufferMotion, gSwashWetness, gLocalLights, gLightGridList, gLightGridCells,
                gLightProfiles, Count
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
                { "gLightProfiles",      ShaderBindingType::SRV, BindingUsage::Required },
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
            enum Slot : size_t {
                gTiles = SurfaceBind::Count, gLightHistory, gVisibleShare, gSamples, gRays, gCounts, gDiffuseRest, gSpecularRest,
                Count
            };
            inline constexpr auto kDecls = WithSurfaceDecls({
                { "gTiles",        ShaderBindingType::SRV, BindingUsage::Required },
                { "gLightHistory", ShaderBindingType::SRV, BindingUsage::Required },
                { "gVisibleShare", ShaderBindingType::SRV, BindingUsage::Required },
                { "gSamples",      ShaderBindingType::UAV, BindingUsage::Required },
                { "gRays",         ShaderBindingType::UAV, BindingUsage::Required },
                { "gCounts",       ShaderBindingType::UAV, BindingUsage::Required },
                { "gDiffuseRest",  ShaderBindingType::UAV, BindingUsage::Required },
                { "gSpecularRest", ShaderBindingType::UAV, BindingUsage::Required },
            });
            static_assert(kDecls.size() == Slot::Count, "kDecls と Slot の並びがずれている");
        }

        namespace ShadeBind {
            enum Slot : size_t {
                gTiles = SurfaceBind::Count, gSamples, gDiffuseRest, gSpecularRest, gDiffuseOutput, gSpecularOutput, Count
            };
            inline constexpr auto kDecls = WithSurfaceDecls({
                { "gTiles",          ShaderBindingType::SRV, BindingUsage::Required },
                { "gSamples",        ShaderBindingType::SRV, BindingUsage::Required },
                { "gDiffuseRest",    ShaderBindingType::SRV, BindingUsage::Required },
                { "gSpecularRest",   ShaderBindingType::SRV, BindingUsage::Required },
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
                gDiffuseOutput, gSpecularOutput, gTiles, gCounts, gSamples, gLightHistory, gHistoryGuide, gDiffuseRest,
                gSpecularRest, Count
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
                { "gSamples",            ShaderBindingType::UAV, BindingUsage::Required },
                { "gLightHistory",       ShaderBindingType::UAV, BindingUsage::Required },
                { "gHistoryGuide",       ShaderBindingType::UAV, BindingUsage::Required },
                { "gDiffuseRest",        ShaderBindingType::UAV, BindingUsage::Required },
                { "gSpecularRest",       ShaderBindingType::UAV, BindingUsage::Required },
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

        namespace LearnBind {
            enum Slot : size_t {
                ManyLightsConstants, gTiles, gSamples, gLightGridList, gGBufferMotion, gPreviousLightHistory,
                gPreviousVisibleShare, gLightHistory, gVisibleShare, Count
            };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "ManyLightsConstants",   ShaderBindingType::CBV, BindingUsage::Required },
                { "gTiles",                ShaderBindingType::SRV, BindingUsage::Required },
                { "gSamples",              ShaderBindingType::SRV, BindingUsage::Required },
                { "gLightGridList",        ShaderBindingType::SRV, BindingUsage::Required },
                { "gGBufferMotion",        ShaderBindingType::SRV, BindingUsage::Required },
                { "gPreviousLightHistory", ShaderBindingType::SRV, BindingUsage::Required },
                { "gPreviousVisibleShare", ShaderBindingType::SRV, BindingUsage::Required },
                { "gLightHistory",         ShaderBindingType::UAV, BindingUsage::Required },
                { "gVisibleShare",         ShaderBindingType::UAV, BindingUsage::Required },
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }

        namespace TemporalBind {
            enum Slot : size_t {
                ManyLightsConstants, gTiles, gDiffuse, gSpecular, gSceneDepth, gNormalRoughness, gGBufferMotion,
                gPreviousDiffuse, gPreviousSpecular, gPreviousDeviation, gPreviousGuide, gDiffuseRest,
                gDiffuseHistory, gSpecularHistory, gDeviation, gHistoryGuide, Count
            };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "ManyLightsConstants", ShaderBindingType::CBV, BindingUsage::Required },
                { "gTiles",              ShaderBindingType::SRV, BindingUsage::Required },
                { "gDiffuse",            ShaderBindingType::SRV, BindingUsage::Required },
                { "gSpecular",           ShaderBindingType::SRV, BindingUsage::Required },
                { "gSceneDepth",         ShaderBindingType::SRV, BindingUsage::Required },
                { "gNormalRoughness",    ShaderBindingType::SRV, BindingUsage::Required },
                { "gGBufferMotion",      ShaderBindingType::SRV, BindingUsage::Required },
                { "gPreviousDiffuse",    ShaderBindingType::SRV, BindingUsage::Required },
                { "gPreviousSpecular",   ShaderBindingType::SRV, BindingUsage::Required },
                { "gPreviousDeviation",  ShaderBindingType::SRV, BindingUsage::Required },
                { "gPreviousGuide",      ShaderBindingType::SRV, BindingUsage::Required },
                { "gDiffuseRest",        ShaderBindingType::SRV, BindingUsage::Required },
                { "gDiffuseHistory",     ShaderBindingType::UAV, BindingUsage::Required },
                { "gSpecularHistory",    ShaderBindingType::UAV, BindingUsage::Required },
                { "gDeviation",          ShaderBindingType::UAV, BindingUsage::Required },
                { "gHistoryGuide",       ShaderBindingType::UAV, BindingUsage::Required },
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }

        namespace SpatialBind {
            enum Slot : size_t {
                ManyLightsConstants, gTiles, gDiffuseHistory, gSpecularHistory, gDeviation, gHistoryGuide, gNormalRoughness,
                gDiffuseOutput, gSpecularOutput, Count
            };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "ManyLightsConstants", ShaderBindingType::CBV, BindingUsage::Required },
                { "gTiles",              ShaderBindingType::SRV, BindingUsage::Required },
                { "gDiffuseHistory",     ShaderBindingType::SRV, BindingUsage::Required },
                { "gSpecularHistory",    ShaderBindingType::SRV, BindingUsage::Required },
                { "gDeviation",          ShaderBindingType::SRV, BindingUsage::Required },
                { "gHistoryGuide",       ShaderBindingType::SRV, BindingUsage::Required },
                { "gNormalRoughness",    ShaderBindingType::SRV, BindingUsage::Required },
                { "gDiffuseOutput",      ShaderBindingType::UAV, BindingUsage::Required },
                { "gSpecularOutput",     ShaderBindingType::UAV, BindingUsage::Required },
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

    float ManyLights::GetMaxRayDistance()
    {
        return cvMaxDistance.Get();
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
            { kPassLearn,      L"ManyLightsLearn.CS.hlsl",      "ManyLightsLearn",      LearnBind::kDecls,             LearnBind::Count },
            { kPassTemporal,   L"ManyLightsTemporal.CS.hlsl",   "ManyLightsTemporal",   TemporalBind::kDecls,          TemporalBind::Count },
            { kPassSpatial,    L"ManyLightsSpatial.CS.hlsl",    "ManyLightsSpatial",    SpatialBind::kDecls,           SpatialBind::Count },
            { kPassShade,      L"ManyLightsShade.CS.hlsl",      "ManyLightsShade",      ShadeBind::kDecls.data(),      ShadeBind::Count },
            { kPassReference,  L"ManyLightsReference.CS.hlsl",  "ManyLightsReference",  ReferenceBind::kDecls.data(),  ReferenceBind::Count },
            { kPassAccumulate, L"ManyLightsAccumulate.CS.hlsl", "ManyLightsAccumulate", AccumulateBind::kDecls,        AccumulateBind::Count },
        };
        static_assert(std::size(kPasses) == kPassCount, "シェーダの一覧とスロットの数が違う");

        RootSignatureConfig config = MakePassRootConfig();
        for (const PassDesc& pass : kPasses) {
            if (!passes_[pass.slot].Create(dxCommon_->GetDevice(), *init.shaderProgramCache, pass.path, pass.label,
                    config, pass.decls, pass.count)) {
                return false;
            }
        }
        areaLightMatrixSRV_ = TextureManager::GetInstance().Load(kAreaLightMatrixPath, TextureColorSpace::Linear).gpuHandle;
        areaLightAmplitudeSRV_ = TextureManager::GetInstance().Load(kAreaLightAmplitudePath, TextureColorSpace::Linear).gpuHandle;
        dispatchSignature_ = CreateDispatchSignature(dxCommon_->GetDevice());
#ifdef CORE_EDITOR
        shaderProgramCache_ = init.shaderProgramCache;
#endif
        initialized_ = dispatchSignature_ != nullptr;
        return initialized_;
    }

    bool ManyLights::EnsureTextures(uint32_t width, uint32_t height, uint32_t sampleWidth, uint32_t sampleHeight)
    {
        constexpr DXGI_FORMAT kColor = DXGI_FORMAT_R16G16B16A16_FLOAT;
        constexpr DXGI_FORMAT kMean = DXGI_FORMAT_R32G32B32A32_FLOAT;
        constexpr TextureExtent kScreen = TextureExtent::Screen;
        constexpr TextureExtent kSample = TextureExtent::Sample;
        static constexpr TextureDesc kTextures[] = {
            { kSlotDiffuse,             "ManyLights_Diffuse",          kColor,                  kScreen, TextureUse::Always },
            { kSlotSpecular,            "ManyLights_Specular",         kColor,                  kScreen, TextureUse::Always },
            { kSlotDiffuseMean,         "ManyLights_DiffuseMean",      kMean,                   kScreen, TextureUse::Reference },
            { kSlotSpecularMean,        "ManyLights_SpecularMean",     kMean,                   kScreen, TextureUse::Reference },
            { kSlotDiffuseRest,         "ManyLights_DiffuseRest",      kColor,                  kSample, TextureUse::Always },
            { kSlotSpecularRest,        "ManyLights_SpecularRest",     kColor,                  kSample, TextureUse::Always },
            { kSlotVisibleShare,        "ManyLights_VisibleShare0",    DXGI_FORMAT_R8_UNORM,    kSample, TextureUse::Always },
            { kSlotVisibleShare + 1,    "ManyLights_VisibleShare1",    DXGI_FORMAT_R8_UNORM,    kSample, TextureUse::Always },
            { kSlotDiffuseHistory,      "ManyLights_DiffuseHistory0",  kColor,                  kScreen, TextureUse::Denoise },
            { kSlotDiffuseHistory + 1,  "ManyLights_DiffuseHistory1",  kColor,                  kScreen, TextureUse::Denoise },
            { kSlotSpecularHistory,     "ManyLights_SpecularHistory0", kColor,                  kScreen, TextureUse::Denoise },
            { kSlotSpecularHistory + 1, "ManyLights_SpecularHistory1", kColor,                  kScreen, TextureUse::Denoise },
            { kSlotDeviation,           "ManyLights_Deviation0",       kColor,                  kScreen, TextureUse::Denoise },
            { kSlotDeviation + 1,       "ManyLights_Deviation1",       kColor,                  kScreen, TextureUse::Denoise },
            { kSlotHistoryGuide,        "ManyLights_HistoryGuide0",    DXGI_FORMAT_R32_UINT,    kScreen, TextureUse::Always },
            { kSlotHistoryGuide + 1,    "ManyLights_HistoryGuide1",    DXGI_FORMAT_R32_UINT,    kScreen, TextureUse::Always },
        };
        static_assert(std::size(kTextures) == kSlotCount, "画像の一覧とスロットの数が違う");
        for (const TextureDesc& desc : kTextures) {
            const bool used = desc.use == TextureUse::Always
                || (desc.use == TextureUse::Reference && settings_.reference != ManyLightsReference::Off)
                || (desc.use == TextureUse::Denoise && denoises_);
            if (!used) {
                textures_.ReleaseIfSizeMismatch(dxCommon_, descriptorAllocator_, 0, 0, desc.slot);
                continue;
            }
            const bool isSample = desc.extent == TextureExtent::Sample;
            RayTracingOutputViewSet::TextureOptions options{};
            options.format = desc.format;
            if (!textures_.EnsureTexture(dxCommon_, descriptorAllocator_, isSample ? sampleWidth : width,
                    isSample ? sampleHeight : height, desc.slot, "ManyLights", desc.name, options)) {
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
        lastHistoryFrame_ = 0;
        lastLearnFrame_ = 0;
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
        struct BufferDesc { uint32_t slot; const char* name; uint32_t elementCount; };
        const BufferDesc kBuffers[] = {
            { kBufferTiles,     "ManyLights_Tiles",     tileCount + 1 },
            { kBufferSamples,   "ManyLights_Samples",   totalSamples },
            { kBufferRays,      "ManyLights_Rays",      totalSamples + 1 },
            { kBufferCounts,    "ManyLights_Counts",    2 },
            { kBufferArguments, "ManyLights_Arguments", kArgumentsElementCount },
            { kBufferLightHistory,     "ManyLights_LightHistory0", tileCount * kLightHistoryWords },
            { kBufferLightHistory + 1, "ManyLights_LightHistory1", tileCount * kLightHistoryWords },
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
        lastLearnFrame_ = 0;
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
        settings_.guideByHistory = cvGuideByHistory.Get();
        settings_.denoise = cvDenoise.Get();
        settings_.maxHistoryFrames = std::max(cvMaxHistoryFrames.Get(), 1);
        settings_.spatialRadius = cvSpatialRadius.Get();
        settings_.reference = static_cast<ManyLightsReference>(std::clamp(cvReference.Get(), 0, 3));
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
        denoises_ = settings_.denoise && settings_.reference == ManyLightsReference::Off && !whiteNoise;
        if (input.width != input_.width || input.height != input_.height) {
            lastHistoryFrame_ = 0;
        }
        if (!EnsureTextures(input.width, input.height, sampleWidth, sampleHeight)
            || !EnsureWorkBuffers(sampleWidth, sampleHeight, sampleCount)) {
            dispatchInfo_.status = RayTracingDispatchStatus::OutputAllocationFailed;
            return false;
        }
        dispatchInfo_.outputSrvPtr = GetDiffuseSRV().ptr;

        // 前のフレームも同じ段を通っていれば、その結果を使う
        const uint64_t frameNumber = dxCommon_->Frame().FrameNumber();
        const bool lightHistoryValid = settings_.guideByHistory && lastLearnFrame_ != 0 && lastLearnFrame_ + 1 == frameNumber;
        const bool historyValid = denoises_ && lastHistoryFrame_ != 0 && lastHistoryFrame_ + 1 == frameNumber;
        const ViewRays rays =
            ViewRays::Build(input.viewMatrix, input.projection, input.viewPosition, input.width, input.height);
        const bool usesPreviousView = lightHistoryValid || historyValid;
        const ViewRays previousRays = usesPreviousView ? previousRays_ : rays;
        historyIndex_ ^= 1u;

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
        constants.minLightWeight = kMinDisplayedLight / input.exposureScale;
        constants.accumulatedFrames = UpdateAccumulation(input);
        constants.referencePoints = settings_.reference == ManyLightsReference::AllLightPoints ? 1u : 0u;
        constants.areaLightMatrixIndex = descriptorAllocator_->GetSRVHeapIndex(areaLightMatrixSRV_);
        constants.areaLightAmplitudeIndex = descriptorAllocator_->GetSRVHeapIndex(areaLightAmplitudeSRV_);
        constants.historyValid = historyValid ? 1u : 0u;
        constants.lightHistoryValid = lightHistoryValid ? 1u : 0u;
        constants.maxHistoryFrames = static_cast<float>(settings_.maxHistoryFrames);
        constants.spatialRadius = settings_.spatialRadius;
        constants.rayOrigin = rays.rayOrigin;
        constants.rayStepX = rays.rayStepX;
        constants.rayStepY = rays.rayStepY;
        constants.prevRayOrigin = previousRays.rayOrigin;
        constants.prevRayStepX = previousRays.rayStepX;
        constants.prevRayStepY = previousRays.rayStepY;
        constants.prevViewPosition = previousRays.position;
        const Vector3 cameraMove = rays.position - previousRays.position;
        constants.cameraMove = std::sqrt(
            cameraMove.x * cameraMove.x + cameraMove.y * cameraMove.y + cameraMove.z * cameraMove.z);
        constants.jitterDelta = usesPreviousView
            ? Vector2{ input.jitterNdc.x - previousJitter_.x, input.jitterNdc.y - previousJitter_.y } : Vector2{};
        previousRays_ = rays;
        previousJitter_ = input.jitterNdc;
        constantsAddress_ = dxCommon_->GetUploadRing().AllocateConstants(constants);
        lightCountsAddress_ = dxCommon_->GetUploadRing().AllocateConstants(input.lightCounts);

        dispatchedThisFrame_ = true;
        dispatchInfo_.status = RayTracingDispatchStatus::Dispatched;
        if (UsesAllLights(settings_.reference)) {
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
            batch.Transition(workBuffers_[Previous(kBufferLightHistory)].resource, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            batch.Transition(textures_.Resource(Previous(kSlotVisibleShare)), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            batch.UAV(workBuffers_[kBufferSamples].resource);
            batch.UAV(textures_.Resource(kSlotDiffuseRest));
            batch.UAV(textures_.Resource(kSlotSpecularRest));
        }

        BindSurfacePass(cmdList, kPassSelect);
        {
            ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
            const BindingTable& table = passes_[kPassSelect].bindings;
            binder.Set(table[SelectBind::gTiles], workBuffers_[kBufferTiles].srv.Gpu());
            binder.Set(table[SelectBind::gLightHistory], workBuffers_[Previous(kBufferLightHistory)].srv.Gpu());
            binder.Set(table[SelectBind::gVisibleShare], textures_.GetSRVHandle(Previous(kSlotVisibleShare)));
            binder.Set(table[SelectBind::gDiffuseRest], textures_.GetUAVHandle(kSlotDiffuseRest));
            binder.Set(table[SelectBind::gSpecularRest], textures_.GetUAVHandle(kSlotSpecularRest));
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
            batch.Transition(textures_.Resource(kSlotDiffuseRest), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            batch.Transition(textures_.Resource(kSlotSpecularRest), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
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
        binder.Set(table[SurfaceBind::gLightProfiles], input_.lightProfilesSRV);
    }

    void ManyLights::Classify(ID3D12GraphicsCommandList* cmdList)
    {
        {
            BarrierBatch batch(cmdList);
            for (GpuStructuredBuffer& buffer : workBuffers_) {
                batch.Transition(buffer.resource, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            }
            for (const uint32_t slot : { static_cast<uint32_t>(kSlotDiffuse), static_cast<uint32_t>(kSlotSpecular),
                     static_cast<uint32_t>(kSlotDiffuseRest), static_cast<uint32_t>(kSlotSpecularRest),
                     Current(kSlotVisibleShare), Current(kSlotHistoryGuide) }) {
                batch.Transition(textures_.Resource(slot), D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            }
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
            binder.Set(table[ClassifyBind::gSamples], workBuffers_[kBufferSamples].uav.Gpu());
            binder.Set(table[ClassifyBind::gLightHistory], workBuffers_[Current(kBufferLightHistory)].uav.Gpu());
            binder.Set(table[ClassifyBind::gHistoryGuide], textures_.GetUAVHandle(Current(kSlotHistoryGuide)));
            binder.Set(table[ClassifyBind::gDiffuseRest], textures_.GetUAVHandle(kSlotDiffuseRest));
            binder.Set(table[ClassifyBind::gSpecularRest], textures_.GetUAVHandle(kSlotSpecularRest));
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

#ifdef CORE_EDITOR
    ComputePass* ManyLights::FindRecordTracePass()
    {
        // 作れなかったら次から試さない
        if (!triedRecordTrace_ && shaderProgramCache_) {
            triedRecordTrace_ = true;
            const std::wstring path =
                RTDebug::WriteRayRecordShader(shaderProgramCache_->GetCompiler(), L"ManyLightsTrace.CS.hlsl");
            RootSignatureConfig config = MakePassRootConfig();
            hasRecordTrace_ = !path.empty() && recordTrace_.Create(dxCommon_->GetDevice(), *shaderProgramCache_,
                path.c_str(), "ManyLightsTrace.Record", config, TraceBind::kDecls, TraceBind::Count);
        }
        return hasRecordTrace_ ? &recordTrace_ : nullptr;
    }
#endif

    void ManyLights::Trace(ID3D12GraphicsCommandList* cmdList)
    {
        if (!cmdList || !dispatchedThisFrame_ || UsesAllLights(settings_.reference)) {
            return;
        }
        ComputePass* pass = &passes_[kPassTrace];
#ifdef CORE_EDITOR
        // 画素デバッガが記録するフレームは記録版で撃つ
        if (RTDebug::IsRecordingRays()) {
            if (ComputePass* const recordPass = FindRecordTracePass()) {
                RTDebug::BeginRayRecordDispatch(cmdList, "大量のライトの影", "ManyLightsTrace.CS.hlsl");
                pass = recordPass;
            }
        }
#endif
        pass->Bind(cmdList);
        {
            ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
            const BindingTable& table = pass->bindings;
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
        {
            BarrierBatch batch(cmdList);
            batch.Transition(workBuffers_[kBufferSamples].resource, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        }
        Learn(cmdList);
    }

    void ManyLights::Learn(ID3D12GraphicsCommandList* cmdList)
    {
        {
            BarrierBatch batch(cmdList);
            batch.UAV(workBuffers_[Current(kBufferLightHistory)].resource);
        }
        passes_[kPassLearn].Bind(cmdList);
        ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
        const BindingTable& table = passes_[kPassLearn].bindings;
        binder.Set(table[LearnBind::ManyLightsConstants], constantsAddress_);
        binder.Set(table[LearnBind::gTiles], workBuffers_[kBufferTiles].srv.Gpu());
        binder.Set(table[LearnBind::gSamples], workBuffers_[kBufferSamples].srv.Gpu());
        binder.Set(table[LearnBind::gLightGridList], input_.lightGridListSRV);
        binder.Set(table[LearnBind::gGBufferMotion], input_.motionVectorSRV);
        binder.Set(table[LearnBind::gPreviousLightHistory], workBuffers_[Previous(kBufferLightHistory)].srv.Gpu());
        binder.Set(table[LearnBind::gPreviousVisibleShare], textures_.GetSRVHandle(Previous(kSlotVisibleShare)));
        binder.Set(table[LearnBind::gLightHistory], workBuffers_[Current(kBufferLightHistory)].uav.Gpu());
        binder.Set(table[LearnBind::gVisibleShare], textures_.GetUAVHandle(Current(kSlotVisibleShare)));
        binder.ValidateBeforeDraw(table);
        DispatchIndirect(cmdList, kSelectArguments);
        lastLearnFrame_ = dxCommon_->Frame().FrameNumber();
    }

    void ManyLights::Shade(ID3D12GraphicsCommandList* cmdList)
    {
        if (!cmdList || !dispatchedThisFrame_) {
            return;
        }
        if (UsesAllLights(settings_.reference)) {
            ShadeReference(cmdList);
        } else {
            BindSurfacePass(cmdList, kPassShade);
            ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
            const BindingTable& table = passes_[kPassShade].bindings;
            binder.Set(table[ShadeBind::gTiles], workBuffers_[kBufferTiles].srv.Gpu());
            binder.Set(table[ShadeBind::gSamples], workBuffers_[kBufferSamples].srv.Gpu());
            binder.Set(table[ShadeBind::gDiffuseRest], textures_.GetSRVHandle(kSlotDiffuseRest));
            binder.Set(table[ShadeBind::gSpecularRest], textures_.GetSRVHandle(kSlotSpecularRest));
            binder.Set(table[ShadeBind::gDiffuseOutput], textures_.GetUAVHandle(kSlotDiffuse));
            binder.Set(table[ShadeBind::gSpecularOutput], textures_.GetUAVHandle(kSlotSpecular));
            DispatchIndirect(cmdList, kShadeArguments);
        }
    }

    void ManyLights::Denoise(ID3D12GraphicsCommandList* cmdList)
    {
        if (!cmdList || !dispatchedThisFrame_) {
            return;
        }
        if (settings_.reference != ManyLightsReference::Off) {
            Accumulate(cmdList);
        } else if (denoises_) {
            Temporal(cmdList);
            Spatial(cmdList);
        }
        BarrierBatch batch(cmdList);
        batch.Transition(GetDiffuse(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        batch.Transition(GetSpecular(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }

    void ManyLights::Temporal(ID3D12GraphicsCommandList* cmdList)
    {
        {
            BarrierBatch batch(cmdList);
            batch.Transition(GetDiffuse(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            batch.Transition(GetSpecular(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            for (const uint32_t slot : { kSlotDiffuseHistory, kSlotSpecularHistory, kSlotDeviation, kSlotHistoryGuide }) {
                batch.Transition(textures_.Resource(Previous(slot)), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                batch.Transition(textures_.Resource(Current(slot)), D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            }
            batch.UAV(textures_.Resource(Current(kSlotHistoryGuide)));
        }
        passes_[kPassTemporal].Bind(cmdList);
        ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
        const BindingTable& table = passes_[kPassTemporal].bindings;
        binder.Set(table[TemporalBind::ManyLightsConstants], constantsAddress_);
        binder.Set(table[TemporalBind::gTiles], workBuffers_[kBufferTiles].srv.Gpu());
        binder.Set(table[TemporalBind::gDiffuse], textures_.GetSRVHandle(kSlotDiffuse));
        binder.Set(table[TemporalBind::gSpecular], textures_.GetSRVHandle(kSlotSpecular));
        binder.Set(table[TemporalBind::gSceneDepth], input_.sceneDepthSRV);
        binder.Set(table[TemporalBind::gNormalRoughness], input_.normalRoughnessSRV);
        binder.Set(table[TemporalBind::gGBufferMotion], input_.motionVectorSRV);
        binder.Set(table[TemporalBind::gPreviousDiffuse], textures_.GetSRVHandle(Previous(kSlotDiffuseHistory)));
        binder.Set(table[TemporalBind::gPreviousSpecular], textures_.GetSRVHandle(Previous(kSlotSpecularHistory)));
        binder.Set(table[TemporalBind::gPreviousDeviation], textures_.GetSRVHandle(Previous(kSlotDeviation)));
        binder.Set(table[TemporalBind::gPreviousGuide], textures_.GetSRVHandle(Previous(kSlotHistoryGuide)));
        binder.Set(table[TemporalBind::gDiffuseRest], textures_.GetSRVHandle(kSlotDiffuseRest));
        binder.Set(table[TemporalBind::gDiffuseHistory], textures_.GetUAVHandle(Current(kSlotDiffuseHistory)));
        binder.Set(table[TemporalBind::gSpecularHistory], textures_.GetUAVHandle(Current(kSlotSpecularHistory)));
        binder.Set(table[TemporalBind::gDeviation], textures_.GetUAVHandle(Current(kSlotDeviation)));
        binder.Set(table[TemporalBind::gHistoryGuide], textures_.GetUAVHandle(Current(kSlotHistoryGuide)));
        binder.ValidateBeforeDraw(table);
        DispatchIndirect(cmdList, kShadeArguments);
        lastHistoryFrame_ = dxCommon_->Frame().FrameNumber();
    }

    void ManyLights::Spatial(ID3D12GraphicsCommandList* cmdList)
    {
        {
            BarrierBatch batch(cmdList);
            for (const uint32_t slot : { kSlotDiffuseHistory, kSlotSpecularHistory, kSlotDeviation, kSlotHistoryGuide }) {
                batch.Transition(textures_.Resource(Current(slot)), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            }
            batch.Transition(GetDiffuse(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            batch.Transition(GetSpecular(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }
        passes_[kPassSpatial].Bind(cmdList);
        ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
        const BindingTable& table = passes_[kPassSpatial].bindings;
        binder.Set(table[SpatialBind::ManyLightsConstants], constantsAddress_);
        binder.Set(table[SpatialBind::gTiles], workBuffers_[kBufferTiles].srv.Gpu());
        binder.Set(table[SpatialBind::gDiffuseHistory], textures_.GetSRVHandle(Current(kSlotDiffuseHistory)));
        binder.Set(table[SpatialBind::gSpecularHistory], textures_.GetSRVHandle(Current(kSlotSpecularHistory)));
        binder.Set(table[SpatialBind::gDeviation], textures_.GetSRVHandle(Current(kSlotDeviation)));
        binder.Set(table[SpatialBind::gHistoryGuide], textures_.GetSRVHandle(Current(kSlotHistoryGuide)));
        binder.Set(table[SpatialBind::gNormalRoughness], input_.normalRoughnessSRV);
        binder.Set(table[SpatialBind::gDiffuseOutput], textures_.GetUAVHandle(kSlotDiffuse));
        binder.Set(table[SpatialBind::gSpecularOutput], textures_.GetUAVHandle(kSlotSpecular));
        binder.ValidateBeforeDraw(table);
        DispatchIndirect(cmdList, kShadeArguments);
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
