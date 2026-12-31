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
#include "Graphics/RayTracing/RTScene.h"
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

        CVar<float> cvProbeSpacing{
            "r.DDGI.Volume.Spacing", 1.5f,
            "いちばん細かい段（段 0）の点の間隔 [m]。小さいほど細かい照り返しを拾えるが、覆う広さが狭くなる。"
            "入れ物はカメラを中心に置き、1 段の大きさは点の間隔 × 点の数（24 × 12 × 24）",
            CVarRange{ 0.25f, 16.0f } };

        CVar<int> cvCascadeCount{
            "r.DDGI.Volume.Cascades", 3,
            "カメラに付いて動く入れ物の段の数。外の段ほど点の間隔が広く、遠くまで覆う",
            CVarRange{ 1.0f, 3.0f } };

        CVar<float> cvCascadeRatio{
            "r.DDGI.Volume.CascadeRatio", 3.0f,
            "1 つ外の段の点の間隔が、内の段の何倍か",
            CVarRange{ 1.5f, 4.0f } };

        CVar<Vector3> cvUpdateFrames{
            "r.DDGI.Volume.UpdateFrames", Vector3{ 3.0f, 8.0f, 8.0f },
            "段ごとに、全部の点を測り直すのにかけるフレームの数（x = 段 0・y = 段 1・z = 段 2。1〜64）。"
            "全段で r.DDGI.ProbesPerFrame を超えるときは、割合を保って減らす" };

        CVar<int> cvRaysPerProbe{
            "r.DDGI.RaysPerProbe", 128,
            "1 点から 1 回に撃つレイの本数。多いほど点の値のざわつきが減り、重くなる",
            CVarRange{ 32.0f, 256.0f } };

        CVar<int> cvProbesPerFrame{
            "r.DDGI.ProbesPerFrame", 4096,
            "1 フレームに測る点の数の上限（全段の合計）。測り終えていない点は次のフレームへ回す",
            CVarRange{ 64.0f, 8192.0f } };

        CVar<float> cvHysteresis{
            "r.DDGI.Hysteresis", 0.97f,
            "前の値を残す割合。大きいほどなめらかだが、光が変わったときの追従が遅れる",
            CVarRange{ 0.0f, 0.995f } };

        CVar<float> cvChangeThreshold{
            "r.DDGI.ChangeThreshold", 0.03f,
            "点の画素ごとに、明るさの最近の数回の平均と前の値の差を足し、明るさの和のこの割合を超えたら"
            "大きく変わったとみなして、r.DDGI.ChangeHysteresis の割合で速く混ぜる（0 = 見ない）",
            CVarRange{ 0.0f, 0.5f } };

        CVar<float> cvChangeHysteresis{
            "r.DDGI.ChangeHysteresis", 0.75f,
            "大きく変わった点で前の値を残す割合。最近の数回の平均もこの割合で混ぜる",
            CVarRange{ 0.0f, 0.95f } };

        CVar<int> cvResetPasses{
            "r.DDGI.ResetPasses", 2,
            "点を全部戻したフレーム（シーンの切り替え・点の間隔を変えたときなど）に、全部の点を測る回数。"
            "0 なら決まった順番で測り、測るまでの所は空の光で照らす",
            CVarRange{ 0.0f, 4.0f } };

        CVar<int> cvCatchUpFrames{
            "r.DDGI.CatchUp.Frames", 180,
            "ライトの向き・位置・色×強さか、光る物（材質の光る色が 0 でない物）の位置・大きさ・光る色が r.DDGI.CatchUp.* の量より"
            "変わったら、このフレームの間だけ点を多く測り、"
            "照り返しを早く追いつかせる。変わり続ける間は延び続ける（0 = 追いつかない）",
            CVarRange{ 0.0f, 600.0f } };

        CVar<Vector3> cvCatchUpUpdateFrames{
            "r.DDGI.CatchUp.UpdateFrames", Vector3{ 1.0f, 2.0f, 2.0f },
            "追いつく間に、段ごとに全部の点を測り直すのにかけるフレームの数（x = 段 0・y = 段 1・z = 段 2。1〜64）。"
            "r.DDGI.Volume.UpdateFrames と比べて小さい方を使う" };

        CVar<int> cvCatchUpProbesPerFrame{
            "r.DDGI.CatchUp.ProbesPerFrame", 8192,
            "追いつく間に、1 フレームに測る点の数の上限（全段の合計）。r.DDGI.ProbesPerFrame と比べて大きい方を使う",
            CVarRange{ 64.0f, 8192.0f } };

        CVar<float> cvCatchUpHysteresis{
            "r.DDGI.CatchUp.Hysteresis", 0.75f,
            "追いつく間に、前の値を残す割合。r.DDGI.Hysteresis と比べて小さい方を使う",
            CVarRange{ 0.0f, 0.995f } };

        CVar<float> cvCatchUpAngleDegrees{
            "r.DDGI.CatchUp.AngleDegrees", 1.0f,
            "平行光源・スポット・エリアの向きが、この角度 [度] より変わったら追いつく",
            CVarRange{ 0.05f, 45.0f } };

        CVar<float> cvCatchUpDistance{
            "r.DDGI.CatchUp.Distance", 0.25f,
            "点光源・スポット・エリアの位置か届く距離、光る物の位置か大きさが、この長さ [m] より変わったら追いつく",
            CVarRange{ 0.01f, 10.0f } };

        CVar<float> cvCatchUpRadianceRatio{
            "r.DDGI.CatchUp.RadianceRatio", 0.05f,
            "ライトの色×強さか光る物の光る色が、この割合より変わったら追いつく。入り切りとライト・光る物の数が変わったときも追いつく",
            CVarRange{ 0.005f, 1.0f } };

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

        CVar<bool> cvLocalLights{
            "r.DDGI.LocalLights", true,
            "点光源・スポット・エリアの光も照り返しに入れる。レイの当たった面ごとに、くじで選んだ 1 個のライトへ影のレイを撃つ。"
            "切ると、太陽と月・空の光・光る物だけが照り返す" };

        CVar<bool> cvVisibilityRays{
            "r.DDGI.VisibilityRays", true,
            "読む位置から見て壁の向こうか言い切れない点だけ、点へレイを撃って見えるかを決める。"
            "外すと点の距離の画像だけで決め、部屋の角や壁と床の継ぎ目に外の光が漏れることがある" };

        CVar<bool> cvHalfResolution{
            "r.DDGI.HalfResolution", true,
            "画面の画素ごとに読む照り返しを、縦横半分の解像度で読む。"
            "遅延ライティングは、画素に写っている面と同じ面の値だけを混ぜて広げる" };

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

        CVar<int> cvDebugProbeCascade{
            "r.DDGI.Debug.ProbeCascade", 0,
            "点の球を描く段（0 = いちばん細かい段）",
            CVarRange{ 0.0f, 2.0f }, CVarFlags::NoSave };

        CVar<bool> cvDebugProbeChange{
            "r.DDGI.Debug.ProbeChange", false,
            "点の球のうち、大きく変わって速く混ぜている点を黄色で描く（入れた直後の点と、新しく入った端の点も黄色になる）",
            CVarRange{}, CVarFlags::NoSave };

        CVar<int> cvDebugView{
            "r.DDGI.Debug.View", 0,
            "画面の表示。0 = 通常 / 1 = 白い面が環境光の拡散で受ける明るさだけ（入れ物の中は点の値、外は空の光）"
            " / 2 = 読んでいる段（赤 = 段 0・緑 = 段 1・青 = 段 2・灰色 = どの段の外。明るさは空の光の拡散）",
            CVarRange{ 0.0f, 2.0f }, CVarFlags::NoSave };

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
        /// @brief 画面の画素ごとの照り返しの画像の形式（照り返しと使った割合）
        constexpr DXGI_FORMAT kScreenFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
        /// @brief 点の画像を読み書きしない間の状態（描く段もライティングも読める）
        constexpr D3D12_RESOURCE_STATES kProbeReadState = D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE;
        /// @brief 点の球の頂点の数（DDGIProbeDebug.hlsli の kDDGIProbeSphereVertexCount と同じ）
        constexpr UINT kProbeSphereVertexCount = 16 * 8 * 6;

        /// @brief DDGIUpdate.hlsli の DDGIUpdateConstants
        struct alignas(16) DDGIUpdateConstants {
            Matrix4x4 rayRotation;           // offset   0
            uint32_t cascadeUpdateStart[4];  // offset  64
            uint32_t cascadeUpdateEnd[4];    // offset  80
            uint32_t updateCount;            // offset  96
            float hysteresis;                // offset 100
            float maxRayDistance;            // offset 104
            float backfaceRatio;             // offset 108
            float minSurfaceRatio;           // offset 112
            uint32_t relocation;             // offset 116
            uint32_t classification;         // offset 120
            float changeThreshold;           // offset 124
            float changeHysteresis;          // offset 128
            uint32_t randomSeed;             // offset 132
            uint32_t pad1;                   // offset 136
            uint32_t pad2;                   // offset 140
        };
        static_assert(sizeof(DDGIUpdateConstants) == 144, "DDGIUpdateConstants と HLSL の cbuffer の大きさが違う");

        constexpr Cb::Field kDDGIUpdateConstantsFields[] = {
            CB_FIELD(DDGIUpdateConstants, rayRotation),
            CB_FIELD_AS(DDGIUpdateConstants, cascadeUpdateStart, Cb::Uint4),
            CB_FIELD_AS(DDGIUpdateConstants, cascadeUpdateEnd, Cb::Uint4),
            CB_FIELD(DDGIUpdateConstants, updateCount), CB_FIELD(DDGIUpdateConstants, hysteresis),
            CB_FIELD(DDGIUpdateConstants, maxRayDistance), CB_FIELD(DDGIUpdateConstants, backfaceRatio),
            CB_FIELD(DDGIUpdateConstants, minSurfaceRatio),
            CB_FIELD(DDGIUpdateConstants, relocation), CB_FIELD(DDGIUpdateConstants, classification),
            CB_FIELD(DDGIUpdateConstants, changeThreshold), CB_FIELD(DDGIUpdateConstants, changeHysteresis),
            CB_FIELD(DDGIUpdateConstants, randomSeed), CB_FIELD(DDGIUpdateConstants, pad1),
            CB_FIELD(DDGIUpdateConstants, pad2),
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

        /// @brief DDGIResetProbes.CS.hlsl の DDGIResetConstants
        struct alignas(16) DDGIResetConstants {
            Vector4 keepMin[DDGIVolumeGpu::kMaxCascades]; // offset  0
            Vector4 keepMax[DDGIVolumeGpu::kMaxCascades]; // offset 48
            uint32_t atlasWidth;                          // offset 96
            uint32_t atlasHeight;                         // offset 100
            uint32_t pad0;                                // offset 104
            uint32_t pad1;                                // offset 108
        };
        static_assert(sizeof(DDGIResetConstants) == 112, "DDGIResetConstants と HLSL の cbuffer の大きさが違う");

        constexpr Cb::Field kDDGIResetConstantsFields[] = {
            CB_FIELD(DDGIResetConstants, keepMin), CB_FIELD(DDGIResetConstants, keepMax),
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
            uint32_t firstProbe;          // offset 136
            float highlightCount;         // offset 140
        };
        static_assert(sizeof(DDGIProbeDebugConstants) == 144, "DDGIProbeDebugConstants と HLSL の cbuffer の大きさが違う");

        constexpr Cb::Field kDDGIProbeDebugConstantsFields[] = {
            CB_FIELD(DDGIProbeDebugConstants, viewProjection), CB_FIELD(DDGIProbeDebugConstants, prevViewProjection),
            CB_FIELD(DDGIProbeDebugConstants, probeRadius), CB_FIELD(DDGIProbeDebugConstants, probeCount),
            CB_FIELD(DDGIProbeDebugConstants, firstProbe), CB_FIELD(DDGIProbeDebugConstants, highlightCount),
        };
        CB_VERIFY_LAYOUT(DDGIProbeDebugConstants, kDDGIProbeDebugConstantsFields);
        CB_BIND_HLSL(DDGIProbeDebugConstants, kDDGIProbeDebugConstantsFields, "DDGIProbeDebugConstants");

        /// @brief DDGIScreenIrradiance.CS.hlsl の DDGIScreenConstants
        struct alignas(16) DDGIScreenConstants {
            Matrix4x4 invViewProjection;    // offset   0
            Vector3 viewPosition;           // offset  64
            uint32_t width;                 // offset  76（画像の幅）
            uint32_t height;                // offset  80（画像の高さ）
            uint32_t visibilityRays;        // offset  84
            uint32_t debugView;             // offset  88
            uint32_t hitInstanceTableIndex; // offset  92
            uint32_t hitSubMeshTableIndex;  // offset  96
            uint32_t fullWidth;             // offset 100（画面の幅）
            uint32_t fullHeight;            // offset 104（画面の高さ）
            uint32_t traceScale;            // offset 108（画像の 1 画素が受け持つ画面の画素の 1 辺の数）
        };
        static_assert(sizeof(DDGIScreenConstants) == 112, "DDGIScreenConstants と HLSL の cbuffer の大きさが違う");

        constexpr Cb::Field kDDGIScreenConstantsFields[] = {
            CB_FIELD(DDGIScreenConstants, invViewProjection), CB_FIELD(DDGIScreenConstants, viewPosition),
            CB_FIELD(DDGIScreenConstants, width), CB_FIELD(DDGIScreenConstants, height),
            CB_FIELD(DDGIScreenConstants, visibilityRays), CB_FIELD(DDGIScreenConstants, debugView),
            CB_FIELD(DDGIScreenConstants, hitInstanceTableIndex), CB_FIELD(DDGIScreenConstants, hitSubMeshTableIndex),
            CB_FIELD(DDGIScreenConstants, fullWidth), CB_FIELD(DDGIScreenConstants, fullHeight),
            CB_FIELD(DDGIScreenConstants, traceScale),
        };
        CB_VERIFY_LAYOUT(DDGIScreenConstants, kDDGIScreenConstantsFields);
        CB_BIND_HLSL(DDGIScreenConstants, kDDGIScreenConstantsFields, "DDGIScreenConstants");

        namespace ProbeStateBind {
            enum Slot : size_t { DDGIUpdateConstants, gDDGIVolume, RTHitShadingConstants, gScene, gDDGIProbeData, Count };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "DDGIUpdateConstants",     ShaderBindingType::CBV, BindingUsage::Required },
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
            enum Slot : size_t { DDGIResetConstants, gDDGIVolume, gDDGIProbeData, Count };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "DDGIResetConstants", ShaderBindingType::CBV, BindingUsage::Required },
                { "gDDGIVolume",        ShaderBindingType::CBV, BindingUsage::Required },
                { "gDDGIProbeData",     ShaderBindingType::UAV, BindingUsage::Required },
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }

        namespace ScreenBind {
            enum Slot : size_t {
                DDGIScreenConstants, gDDGIVolume, gScene, gSceneDepth, gNormalRoughness,
                gDDGIIrradiance, gDDGIDistance, gDDGIProbeData, gDDGIScreen, Count
            };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "DDGIScreenConstants", ShaderBindingType::CBV, BindingUsage::Required },
                { "gDDGIVolume",         ShaderBindingType::CBV, BindingUsage::Required },
                { "gScene",              ShaderBindingType::SRV, BindingUsage::Required },
                { "gSceneDepth",         ShaderBindingType::SRV, BindingUsage::Required },
                { "gNormalRoughness",    ShaderBindingType::SRV, BindingUsage::Required },
                { "gDDGIIrradiance",     ShaderBindingType::SRV, BindingUsage::Required },
                { "gDDGIDistance",       ShaderBindingType::SRV, BindingUsage::Required },
                { "gDDGIProbeData",      ShaderBindingType::SRV, BindingUsage::Required },
                { "gDDGIScreen",         ShaderBindingType::UAV, BindingUsage::Required },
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

        /// @brief 正の剰余（負の数も 0 〜 n-1 へ）
        int32_t PositiveMod(int32_t value, int32_t n)
        {
            return ((value % n) + n) % n;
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

    CVar<bool>& RTDynamicDiffuseGI::EnabledCVar()
    {
        return cvEnabled;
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
                ResetBind::kDecls, ResetBind::Count, false, resetPipeline_)
            && CreateComputePipeline(init, L"DDGIScreenIrradiance.CS.hlsl", "DDGIScreenIrradiance",
                ScreenBind::kDecls, ScreenBind::Count, true, screenPipeline_);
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
        settings_.probeSpacing = cvProbeSpacing.Get();
        settings_.cascadeCount = cvCascadeCount.Get();
        settings_.cascadeRatio = cvCascadeRatio.Get();
        settings_.updateFrames = cvUpdateFrames.Get();
        settings_.raysPerProbe = cvRaysPerProbe.Get();
        settings_.probesPerFrame = cvProbesPerFrame.Get();
        settings_.hysteresis = cvHysteresis.Get();
        settings_.changeThreshold = cvChangeThreshold.Get();
        settings_.changeHysteresis = cvChangeHysteresis.Get();
        settings_.resetPasses = cvResetPasses.Get();
        settings_.catchUpFrames = cvCatchUpFrames.Get();
        settings_.catchUpUpdateFrames = cvCatchUpUpdateFrames.Get();
        settings_.catchUpProbesPerFrame = cvCatchUpProbesPerFrame.Get();
        settings_.catchUpHysteresis = cvCatchUpHysteresis.Get();
        settings_.catchUpAngleDegrees = cvCatchUpAngleDegrees.Get();
        settings_.catchUpDistance = cvCatchUpDistance.Get();
        settings_.catchUpRadianceRatio = cvCatchUpRadianceRatio.Get();
        settings_.maxRayDistance = cvMaxRayDistance.Get();
        settings_.normalBias = cvNormalBias.Get();
        settings_.viewBias = cvViewBias.Get();
        settings_.intensity = cvIntensity.Get();
        settings_.localLights = cvLocalLights.Get();
        settings_.visibilityRays = cvVisibilityRays.Get();
        settings_.halfResolution = cvHalfResolution.Get();
        settings_.backfaceRatio = cvBackfaceRatio.Get();
        settings_.relocation = cvProbeRelocation.Get();
        settings_.classification = cvProbeClassification.Get();
        settings_.minSurfaceRatio = cvProbeMinSurfaceDistance.Get();
        settings_.debugProbes = cvDebugProbes.Get();
        settings_.debugProbeRadius = cvDebugProbeRadius.Get();
        settings_.debugProbeCascade = cvDebugProbeCascade.Get();
        settings_.debugProbeChange = cvDebugProbeChange.Get();
        settings_.debugView = cvDebugView.Get();
    }

    void RTDynamicDiffuseGI::BuildVolume(const Vector3* viewPosition)
    {
        const float spacing = (std::max)(settings_.probeSpacing, 0.01f);
        const float cascadeRatio = (std::max)(settings_.cascadeRatio, 1.0f);
        const uint32_t cascadeCount = static_cast<uint32_t>(
            std::clamp(settings_.cascadeCount, 1, static_cast<int>(DDGIVolumeGpu::kMaxCascades)));
        // 点の間隔か段の数を変えたら、点の値を持ち越さずに測り直す
        if (spacing != appliedSpacing_ || cascadeRatio != appliedCascadeRatio_ || cascadeCount != appliedCascadeCount_) {
            appliedSpacing_ = spacing;
            appliedCascadeRatio_ = cascadeRatio;
            appliedCascadeCount_ = cascadeCount;
            cascadesPlaced_ = false;
            needsReset_ = true;
        }

        volume_ = {};
        volume_.probeCountX = kProbeCountX;
        volume_.probeCountY = kProbeCountY;
        volume_.probeCountZ = kProbeCountZ;
        volume_.cascadeCount = cascadeCount;

        // 段ごとに、カメラを含む格子のマスが入れ物の中心になるよう格子を置く。
        // カメラが中心から 1 マスを超えて離れた軸だけ置き直し、残す範囲は前の格子と重なる所にする
        const int32_t counts[3] = {
            static_cast<int32_t>(kProbeCountX), static_cast<int32_t>(kProbeCountY), static_cast<int32_t>(kProbeCountZ) };
        const Vector3 view = viewPosition ? *viewPosition : Vector3{ 0.0f, 0.0f, 0.0f };
        const float viewAxes[3] = { view.x, view.y, view.z };
        const bool place = !cascadesPlaced_ || viewPosition != nullptr;
        float cascadeSpacing = spacing;
        for (uint32_t c = 0; c < cascadeCount; ++c) {
            CascadeState& cascade = cascades_[c];
            int32_t shift[3] = { 0, 0, 0 };
            for (int axis = 0; axis < 3 && place; ++axis) {
                const float cell = viewAxes[axis] / cascadeSpacing;
                const int32_t centered = static_cast<int32_t>(std::floor(cell)) - (counts[axis] - 1) / 2;
                const float fromCenter = cell - (static_cast<float>(cascade.base[axis]) + static_cast<float>(counts[axis] - 1) * 0.5f);
                if (!cascadesPlaced_ || std::fabs(fromCenter) > 1.0f) {
                    shift[axis] = centered - cascade.base[axis];
                    cascade.base[axis] = centered;
                }
            }
            if (shift[0] != 0 || shift[1] != 0 || shift[2] != 0) {
                needsScrollReset_ = true;
            }
            const auto keepMin = [&](int axis) { return static_cast<float>((std::max)(0, -shift[axis])); };
            const auto keepMax = [&](int axis) { return static_cast<float>((std::min)(counts[axis], counts[axis] - shift[axis])); };
            cascade.keepMin = Vector4{ keepMin(0), keepMin(1), keepMin(2), 0.0f };
            cascade.keepMax = Vector4{ keepMax(0), keepMax(1), keepMax(2), 0.0f };

            volume_.cascadeOriginSpacing[c] = Vector4{
                static_cast<float>(cascade.base[0]) * cascadeSpacing,
                static_cast<float>(cascade.base[1]) * cascadeSpacing,
                static_cast<float>(cascade.base[2]) * cascadeSpacing, cascadeSpacing };
            volume_.cascadeScroll[c] = Vector4{
                static_cast<float>(PositiveMod(cascade.base[0], counts[0])),
                static_cast<float>(PositiveMod(cascade.base[1], counts[1])),
                static_cast<float>(PositiveMod(cascade.base[2], counts[2])), 0.0f };
            cascadeSpacing *= cascadeRatio;
        }
        cascadesPlaced_ = true;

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
        const UINT updateRows = static_cast<UINT>((std::max)(MaxProbesPerFrame(), 1));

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

    void RTDynamicDiffuseGI::ResetProbes(ID3D12GraphicsCommandList* cmdList, bool all)
    {
        GpuResource& probeData = textures_.Resource(kSlotProbeData);
        {
            BarrierBatch batch(cmdList);
            batch.Transition(probeData, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }

        // 全部を戻すときは残す範囲を空にする
        DDGIResetConstants constants{};
        for (uint32_t c = 0; c < DDGIVolumeGpu::kMaxCascades; ++c) {
            constants.keepMin[c] = all ? Vector4{} : cascades_[c].keepMin;
            constants.keepMax[c] = all ? Vector4{} : cascades_[c].keepMax;
        }
        constants.atlasWidth = textures_.GetWidth(kSlotProbeData);
        constants.atlasHeight = textures_.GetHeight(kSlotProbeData);

        UploadRing& ring = dxCommon_->GetUploadRing();
        cmdList->SetComputeRootSignature(resetPipeline_.rootSignature.GetRootSignature());
        cmdList->SetPipelineState(resetPipeline_.pipelineState.Get());
        ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
        binder.Set(resetPipeline_.bindings[ResetBind::DDGIResetConstants], ring.AllocateConstants(constants));
        binder.Set(resetPipeline_.bindings[ResetBind::gDDGIVolume], ring.AllocateConstants(volume_));
        binder.Set(resetPipeline_.bindings[ResetBind::gDDGIProbeData], textures_.GetUAVHandle(kSlotProbeData));
        binder.ValidateBeforeDraw(resetPipeline_.bindings);
        cmdList->Dispatch(DivRoundUp(constants.atlasWidth, 8u), DivRoundUp(constants.atlasHeight, 8u), 1);

        BarrierBatch batch(cmdList);
        batch.UAV(probeData);

        needsScrollReset_ = false;
        if (all) {
            needsReset_ = false;
            hasUpdated_ = false;
            for (CascadeState& cascade : cascades_) {
                cascade.nextProbe = 0;
            }
        }
    }

    int RTDynamicDiffuseGI::MaxProbesPerFrame() const
    {
        return (settings_.catchUpFrames > 0)
            ? (std::max)(settings_.probesPerFrame, settings_.catchUpProbesPerFrame)
            : settings_.probesPerFrame;
    }

    bool RTDynamicDiffuseGI::AdvanceCatchUp(const LightManager* lights, const RTScene* scene, bool fullReset)
    {
        if (!lights || settings_.catchUpFrames <= 0) {
            lightTracker_.Reset();
            catchUpFramesLeft_ = 0;
            return false;
        }
        const LightChangeTracker::Thresholds thresholds{
            settings_.catchUpAngleDegrees, settings_.catchUpDistance, settings_.catchUpRadianceRatio };
        if (scene) {
            scene->CollectEmissiveSources(emissiveSources_);
        } else {
            emissiveSources_.clear();
        }
        if (lightTracker_.Update(*lights, emissiveSources_, thresholds)) {
            catchUpFramesLeft_ = static_cast<uint32_t>(settings_.catchUpFrames);
        }
        if (fullReset) {
            catchUpFramesLeft_ = 0;
        }
        if (catchUpFramesLeft_ == 0) {
            return false;
        }
        --catchUpFramesLeft_;
        return true;
    }

    void RTDynamicDiffuseGI::Update(ID3D12GraphicsCommandList* cmdList, uint64_t frameNumber, const Vector3* viewPosition,
        uint64_t sceneLoadCount, const LightManager* lights, const RTScene* scene, const RTHitShadingInput& hitShading,
        GpuTimestampProfiler* profiler)
    {
        if (lastUpdateFrame_ == frameNumber) {
            return;
        }
        // 切っていた間があれば、点の値を持ち越さずに測り直す
        if (lastUpdateFrame_ + 1 != frameNumber) {
            needsReset_ = true;
        }
        lastUpdateFrame_ = frameNumber;
        // シーンを組み直したら、前のシーンの点の値を持ち越さずに測り直す
        if (sceneLoadCount != appliedSceneLoadCount_) {
            appliedSceneLoadCount_ = sceneLoadCount;
            needsReset_ = true;
        }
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

        BuildVolume(viewPosition);
        if (!EnsureTextures()) {
            dispatchInfo_.status = RayTracingDispatchStatus::OutputAllocationFailed;
            return;
        }
        const bool fullReset = needsReset_;
        if (fullReset) {
            ResetProbes(cmdList, true);
        }
        else if (needsScrollReset_) {
            ResetProbes(cmdList, false);
        }

        // ライトが基準から変わったら、決めたフレームの間は段ごとに点を多く測る
        const bool catchingUp = AdvanceCatchUp(lights, scene, fullReset);
        const Vector3& catchUpFrames = settings_.catchUpUpdateFrames;
        const float updateFrames[3] = {
            catchingUp ? (std::min)(settings_.updateFrames.x, catchUpFrames.x) : settings_.updateFrames.x,
            catchingUp ? (std::min)(settings_.updateFrames.y, catchUpFrames.y) : settings_.updateFrames.y,
            catchingUp ? (std::min)(settings_.updateFrames.z, catchUpFrames.z) : settings_.updateFrames.z,
        };
        const int probeLimit = catchingUp ? MaxProbesPerFrame() : settings_.probesPerFrame;

        // 段ごとに、決めたフレームの数で全部の点を回る数を測る。合計が上限を超えるときは割合を保って減らす
        const uint32_t perCascade = volume_.probeCountX * volume_.probeCountY * volume_.probeCountZ;
        const uint32_t totalProbes = perCascade * volume_.cascadeCount;
        const uint32_t updateLimit = (std::max)((std::min)(static_cast<uint32_t>(textures_.GetHeight(kSlotRayData)),
            static_cast<uint32_t>((std::max)(probeLimit, 1))), volume_.cascadeCount);
        uint32_t cascadeUpdateCounts[DDGIVolumeGpu::kMaxCascades] = {};
        uint32_t desiredTotal = 0;
        for (uint32_t c = 0; c < volume_.cascadeCount; ++c) {
            const uint32_t frames = static_cast<uint32_t>(std::clamp(std::lround(updateFrames[c]), 1L, 64L));
            cascadeUpdateCounts[c] = DivRoundUp(perCascade, frames);
            desiredTotal += cascadeUpdateCounts[c];
        }
        if (desiredTotal > updateLimit) {
            const uint64_t budget = updateLimit - volume_.cascadeCount;
            for (uint32_t c = 0; c < volume_.cascadeCount; ++c) {
                cascadeUpdateCounts[c] = (std::max)(1u,
                    static_cast<uint32_t>(static_cast<uint64_t>(cascadeUpdateCounts[c]) * budget / desiredTotal));
            }
        }

        DDGIUpdateConstants constants{};
        constants.randomSeed = rotationSeed_;
        constants.rayRotation = MakeRandomRotation(rotationSeed_++);
        uint32_t updateCount = 0;
        for (uint32_t c = 0; c < DDGIVolumeGpu::kMaxCascades; ++c) {
            CascadeState& cascade = cascades_[c];
            constants.cascadeUpdateStart[c] = cascade.nextProbe;
            updateCount += cascadeUpdateCounts[c];
            constants.cascadeUpdateEnd[c] = updateCount;
            cascade.nextProbe = (cascade.nextProbe + cascadeUpdateCounts[c]) % perCascade;
        }
        constants.updateCount = updateCount;
        constants.hysteresis = catchingUp
            ? (std::min)(settings_.hysteresis, settings_.catchUpHysteresis) : settings_.hysteresis;
        constants.maxRayDistance = settings_.maxRayDistance;
        constants.backfaceRatio = settings_.backfaceRatio;
        constants.minSurfaceRatio = settings_.minSurfaceRatio;
        constants.relocation = settings_.relocation ? 1u : 0u;
        constants.classification = settings_.classification ? 1u : 0u;
        constants.changeThreshold = settings_.changeThreshold;
        constants.changeHysteresis = settings_.changeHysteresis;
        const uint32_t rayCount = volume_.raysPerProbe;

        UploadRing& ring = dxCommon_->GetUploadRing();
        const D3D12_GPU_VIRTUAL_ADDRESS volumeAddress = ring.AllocateConstants(volume_);
        RTHitShadingInput traceShading = hitShading;
        if (!settings_.localLights) {
            traceShading.localLights.gridLightCount = 0;
        }
        const D3D12_GPU_VIRTUAL_ADDRESS hitShadingAddress = UploadRTHitShadingConstants(*dxCommon_, traceShading);

        // 全部の点を戻したフレームは、全部の点を決まった回数だけ測り、毎回の値で置き換える
        // （2 回目からは前の回の点の値で跳ね返りを重ねる）
        const uint32_t resetPasses = fullReset
            ? static_cast<uint32_t>(std::clamp(settings_.resetPasses, 0, 4)) : 0u;
        uint32_t measuredProbes = 0;
        if (resetPasses > 0) {
            GpuStageScope stage(cmdList, profiler, "DDGI Reset Passes", GpuTimingCategory::PreLightingDetail);
            DDGIUpdateConstants resetConstants = constants;
            resetConstants.hysteresis = 0.0f;
            resetConstants.changeThreshold = 0.0f;
            for (uint32_t pass = 0; pass < resetPasses; ++pass) {
                resetConstants.randomSeed = rotationSeed_;
                resetConstants.rayRotation = MakeRandomRotation(rotationSeed_++);
                for (uint32_t first = 0; first < totalProbes; first += updateLimit) {
                    const uint32_t last = (std::min)(first + updateLimit, totalProbes);
                    // 全段の通し番号の [first, last) を、段ごとの受け持ちに分ける
                    uint32_t slotEnd = 0;
                    for (uint32_t c = 0; c < DDGIVolumeGpu::kMaxCascades; ++c) {
                        const uint32_t cascadeBegin = (std::min)(c, volume_.cascadeCount) * perCascade;
                        const uint32_t cascadeEnd = (c < volume_.cascadeCount) ? cascadeBegin + perCascade : cascadeBegin;
                        const uint32_t begin = std::clamp(first, cascadeBegin, cascadeEnd);
                        const uint32_t end = std::clamp(last, cascadeBegin, cascadeEnd);
                        resetConstants.cascadeUpdateStart[c] = begin - cascadeBegin;
                        slotEnd += end - begin;
                        resetConstants.cascadeUpdateEnd[c] = slotEnd;
                    }
                    resetConstants.updateCount = last - first;
                    DispatchProbeUpdate(cmdList, ring.AllocateConstants(resetConstants), volumeAddress,
                        hitShadingAddress, last - first, nullptr);
                }
            }
            measuredProbes = totalProbes * resetPasses;
        }
        else {
            DispatchProbeUpdate(cmdList, ring.AllocateConstants(constants), volumeAddress, hitShadingAddress,
                updateCount, profiler);
            measuredProbes = updateCount;
        }

        hasUpdated_ = true;
        dispatchInfo_.status = RayTracingDispatchStatus::Dispatched;
        dispatchInfo_.width = rayCount;
        dispatchInfo_.height = measuredProbes;
        dispatchInfo_.rayCount = static_cast<uint64_t>(rayCount) * measuredProbes;
        dispatchInfo_.outputSrvPtr = textures_.GetSRVHandle(kSlotIrradiance).ptr;
        dispatchInfo_.AddExtra("probes", static_cast<float>(totalProbes));
        dispatchInfo_.AddExtra("probes/frame", static_cast<float>(measuredProbes));
        dispatchInfo_.AddExtra("reset passes", static_cast<float>(resetPasses));
        dispatchInfo_.AddExtra("rays/probe", static_cast<float>(rayCount));
        dispatchInfo_.AddExtra("cascades", static_cast<float>(volume_.cascadeCount));
        dispatchInfo_.AddExtra("spacing[m]", appliedSpacing_);
    }

    void RTDynamicDiffuseGI::DispatchProbeUpdate(ID3D12GraphicsCommandList* cmdList,
        D3D12_GPU_VIRTUAL_ADDRESS constantsAddress, D3D12_GPU_VIRTUAL_ADDRESS volumeAddress,
        D3D12_GPU_VIRTUAL_ADDRESS hitShadingAddress, uint32_t updateCount, GpuTimestampProfiler* profiler)
    {
        const uint32_t rayCount = volume_.raysPerProbe;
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
            const BindingTable& bindings = probeStatePipeline_.bindings;
            ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
            binder.Set(bindings[ProbeStateBind::DDGIUpdateConstants], constantsAddress);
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
    }

    DDGILightingResources RTDynamicDiffuseGI::GetLightingResources(uint64_t frameNumber) const
    {
        DDGILightingResources resources{};
        if (!IsReadyForLighting(frameNumber)) {
            return resources;
        }
        resources.volume = volume_;
        resources.irradiance = textures_.GetSRVHandle(kSlotIrradiance);
        resources.distance = textures_.GetSRVHandle(kSlotDistance);
        resources.probeData = textures_.GetSRVHandle(kSlotProbeData);
        return resources;
    }

    bool RTDynamicDiffuseGI::SampleScreen(ID3D12GraphicsCommandList* cmdList, uint64_t frameNumber,
        D3D12_GPU_DESCRIPTOR_HANDLE sceneDepthSRV, D3D12_GPU_DESCRIPTOR_HANDLE normalRoughnessSRV,
        const Matrix4x4& invViewProjection, const Vector3& viewPosition, uint32_t width, uint32_t height,
        const RTHitTableIndices& hitTables)
    {
        if (!cmdList || !IsReadyForLighting(frameNumber) || !screenPipeline_.pipelineState
            || sceneDepthSRV.ptr == 0 || normalRoughnessSRV.ptr == 0 || width == 0 || height == 0
            || !asMgr_ || !asMgr_->IsTLASReady()) {
            return false;
        }
        // 半分の解像度では、画像の 1 画素が画面の 2 × 2 の画素を受け持つ
        const uint32_t traceScale = cvHalfResolution.Get() ? 2u : 1u;
        const uint32_t traceWidth = DivRoundUp(width, traceScale);
        const uint32_t traceHeight = DivRoundUp(height, traceScale);
        RayTracingOutputViewSet::TextureOptions options{};
        options.format = kScreenFormat;
        if (!textures_.EnsureTexture(dxCommon_, descriptorAllocator_, traceWidth, traceHeight, kSlotScreen,
                "DDGI", "DDGI_Screen", options)) {
            return false;
        }

        DDGIScreenConstants constants{};
        constants.invViewProjection = invViewProjection;
        constants.viewPosition = viewPosition;
        constants.width = traceWidth;
        constants.height = traceHeight;
        constants.fullWidth = width;
        constants.fullHeight = height;
        constants.traceScale = traceScale;
        constants.visibilityRays = settings_.visibilityRays ? 1u : 0u;
        constants.debugView = static_cast<uint32_t>((std::max)(settings_.debugView, 0));
        constants.hitInstanceTableIndex = hitTables.IsValid() ? hitTables.instanceTable : kRTHitNoTexture;
        constants.hitSubMeshTableIndex = hitTables.IsValid() ? hitTables.subMeshTable : kRTHitNoTexture;

        GpuResource& screen = textures_.Resource(kSlotScreen);
        {
            BarrierBatch batch(cmdList);
            batch.Transition(screen, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }
        UploadRing& ring = dxCommon_->GetUploadRing();
        cmdList->SetComputeRootSignature(screenPipeline_.rootSignature.GetRootSignature());
        cmdList->SetPipelineState(screenPipeline_.pipelineState.Get());
        {
            const BindingTable& bindings = screenPipeline_.bindings;
            ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
            binder.Set(bindings[ScreenBind::DDGIScreenConstants], ring.AllocateConstants(constants));
            binder.Set(bindings[ScreenBind::gDDGIVolume], ring.AllocateConstants(volume_));
            binder.Set(bindings[ScreenBind::gScene], asMgr_->GetTLASSRVHandle());
            binder.Set(bindings[ScreenBind::gSceneDepth], sceneDepthSRV);
            binder.Set(bindings[ScreenBind::gNormalRoughness], normalRoughnessSRV);
            binder.Set(bindings[ScreenBind::gDDGIIrradiance], textures_.GetSRVHandle(kSlotIrradiance));
            binder.Set(bindings[ScreenBind::gDDGIDistance], textures_.GetSRVHandle(kSlotDistance));
            binder.Set(bindings[ScreenBind::gDDGIProbeData], textures_.GetSRVHandle(kSlotProbeData));
            binder.Set(bindings[ScreenBind::gDDGIScreen], textures_.GetUAVHandle(kSlotScreen));
            binder.ValidateBeforeDraw(bindings);
            cmdList->Dispatch(DivRoundUp(traceWidth, 8u), DivRoundUp(traceHeight, 8u), 1);
        }
        {
            BarrierBatch batch(cmdList);
            batch.Transition(screen, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        }
        return true;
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
        constants.probeCount = volume_.probeCountX * volume_.probeCountY * volume_.probeCountZ;
        const uint32_t cascade = (std::min)(
            static_cast<uint32_t>((std::max)(cvDebugProbeCascade.Get(), 0)), volume_.cascadeCount - 1);
        constants.firstProbe = cascade * constants.probeCount;
        // 大きく変わって測り直した回数を戻した点を、戻してから 4 回測るまで黄色で描く
        const float changeHysteresis = std::clamp(cvChangeHysteresis.Get(), 0.0f, 0.95f);
        constants.highlightCount = cvDebugProbeChange.Get()
            ? changeHysteresis / (1.0f - changeHysteresis) + 4.0f : 0.0f;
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
