#pragma once

#include "Graphics/Shader/ShaderBindingContract.h"

#include <cstddef>
#include <iterator>

namespace CoreEngine::ModelBind
{
    /// @brief 宣言表で共有する添字
    enum Slot : size_t {
        gCamera,
        gLightCounts,
        gDirectionalLights,
        gLocalLights,
        gLightGridList,
        gLightGridCells,
        gLightProfiles,
        gLightShadowVolume,
        gRTShadowMask,
        gFog,
        gTransformationMatrix,
        gInstanceData,
        gMaterial,
        gTexture,
        gNormalMap,
        gMetallicRoughnessMap,
        gEmissiveMap,
        gAOMap,
        gPrevSkinnedPositions,
        gVertexAnim,
        gVertexColors,
        gSceneDepthTexture,
        gSceneDepthParams,
        gSceneColorTexture,
        gSkyAmbient,
        gSkyIrradianceSH,
        gSkySpecularMap,
        gDDGIVolume,
        gDDGIIrradiance,
        gDDGIDistance,
        gDDGIProbeData,
        gForwardReflection,
        RTHitShadingConstants,
        gVolumetricFogIntegrated,
        gVolumetricFogFarLight,
        gVolumetricFogFarMedia,
        Count
    };

    // 表記を短くするための別名
    constexpr auto kReq = BindingUsage::Required;
    constexpr auto kCond = BindingUsage::Conditional;
    constexpr auto kOpt = BindingUsage::Optional;
    constexpr auto kCBV = ShaderBindingType::CBV;
    constexpr auto kSRV = ShaderBindingType::SRV;

    /// @brief Object3d.VS/PS（通常モデル・フォワード）
    inline constexpr ShaderBindingDecl kForward[] = {
        { "gCamera",               kCBV, kReq  },
        { "gLightCounts",          kCBV, kReq  },
        { "gDirectionalLights",    kSRV, kReq  },
        { "gLocalLights",          kSRV, kReq  },
        { "gLightGridList",        kSRV, kReq  },
        { "gLightGridCells",       kSRV, kReq  },
        { "gLightProfiles",        kSRV, kReq  },
        { "gLightShadowVolume",    kSRV, kCond },  // 影の格子を作ったフレームだけ読む
        { "gRTShadowMask",         kSRV, kCond },  // レイトレ OFF のフレームは差さない
        { "gFog",                  kCBV, kReq  },  // 用途別バリアントを毎ドロー差す
        { "gTransformationMatrix", kCBV, kOpt  },  // スキニング版のみ
        { "gInstanceData",         kSRV, kReq  },
        { "gMaterial",             kCBV, kReq  },
        { "gTexture",              kSRV, kReq  },
        { "gNormalMap",            kSRV, kCond },  // マテリアルが持たなければ差さない
        { "gMetallicRoughnessMap", kSRV, kCond },
        { "gEmissiveMap",          kSRV, kCond },
        { "gAOMap",                kSRV, kCond },
        { "gPrevSkinnedPositions", kSRV, kOpt  },  // スキンの前のフレームの位置（スキンの頂点シェーダだけ）
        { "gVertexAnim",           kCBV, kOpt  },  // 頂点アニメーションの時間・風（ルート定数）
        { "gVertexColors",         kSRV, kOpt  },  // 頂点の色（シェーダーグラフの Vertex Color）
        { "gSceneDepthTexture",    kSRV, kOpt  },  // 画面の深度（シェーダーグラフの Scene Depth）
        { "gSceneDepthParams",     kCBV, kOpt  },  // 深度を直す値
        { "gSceneColorTexture",    kSRV, kOpt  },  // 画面の色（シェーダーグラフの Scene Color）
        { "gSkyAmbient",           kCBV, kReq  },  // 空の環境光の有効状態と強さ（DeferredLightingPass が毎フレーム差す）
        { "gSkyIrradianceSH",      kSRV, kCond },  // 空の環境光が有効なときだけ読む
        { "gSkySpecularMap",       kSRV, kCond },  // 空の映り込みが有効なときだけ読む
        { "gDDGIVolume",           kCBV, kReq  },  // 動く光の照り返しの入れ物（DeferredLightingPass が毎フレーム差す。段の数 0 は読まない）
        { "gDDGIIrradiance",       kSRV, kCond },  // 照り返しの点を測り終えたフレームだけ読む
        { "gDDGIDistance",         kSRV, kCond },
        { "gDDGIProbeData",        kSRV, kCond },
        { "gForwardReflection",    kCBV, kOpt  },  // 半透明の物が自分で撃つレイの設定（RayReflection.Surface.hlsl だけ）
        { "RTHitShadingConstants", kCBV, kOpt  },  // そのレイが当たった面を照らす値
        { "gVolumetricFogIntegrated", kSRV, kCond },  // ボリュメトリックの格子を使うビューだけ読む
        { "gVolumetricFogFarLight",   kSRV, kCond },
        { "gVolumetricFogFarMedia",   kCBV, kCond },
    };

    /// @brief GBuffer.VS/PS（通常モデル・G-Buffer）
    /// @note カメラとライトは G-Buffer では不要（ライティングは DeferredLighting が行う）
    inline constexpr ShaderBindingDecl kGBuffer[] = {
        { "gCamera",               kCBV, kOpt  },
        { "gLightCounts",          kCBV, kOpt  },
        { "gDirectionalLights",    kSRV, kOpt  },
        { "gLocalLights",          kSRV, kOpt  },
        { "gLightGridList",        kSRV, kOpt  },
        { "gLightGridCells",       kSRV, kOpt  },
        { "gLightProfiles",        kSRV, kOpt  },
        { "gLightShadowVolume",    kSRV, kOpt  },
        { "gRTShadowMask",         kSRV, kOpt  },
        { "gFog",                  kCBV, kOpt  },  // G-Buffer には無い（全画面パスが掛ける）
        { "gTransformationMatrix", kCBV, kOpt  },
        { "gInstanceData",         kSRV, kReq  },
        { "gMaterial",             kCBV, kReq  },
        { "gTexture",              kSRV, kReq  },
        { "gNormalMap",            kSRV, kCond },
        { "gMetallicRoughnessMap", kSRV, kCond },
        { "gEmissiveMap",          kSRV, kCond },
        { "gAOMap",                kSRV, kCond },
        { "gPrevSkinnedPositions", kSRV, kOpt  },
        { "gVertexAnim",           kCBV, kOpt  },  // 頂点アニメーションの時間・風（ルート定数）
        { "gVertexColors",         kSRV, kOpt  },  // 頂点の色（シェーダーグラフの Vertex Color）
        { "gSceneDepthTexture",    kSRV, kOpt  },  // 画面の深度（シェーダーグラフの Scene Depth）
        { "gSceneDepthParams",     kCBV, kOpt  },  // 深度を直す値
        { "gSceneColorTexture",    kSRV, kOpt  },  // 画面の色（シェーダーグラフの Scene Color）
        { "gSkyAmbient",           kCBV, kOpt  },
        { "gSkyIrradianceSH",      kSRV, kOpt  },
        { "gSkySpecularMap",       kSRV, kOpt  },
        { "gDDGIVolume",           kCBV, kOpt  },
        { "gDDGIIrradiance",       kSRV, kOpt  },
        { "gDDGIDistance",         kSRV, kOpt  },
        { "gDDGIProbeData",        kSRV, kOpt  },
        { "gForwardReflection",    kCBV, kOpt  },  // 半透明の物が自分で撃つレイの設定（RayReflection.Surface.hlsl だけ）
        { "RTHitShadingConstants", kCBV, kOpt  },  // そのレイが当たった面を照らす値
        { "gVolumetricFogIntegrated", kSRV, kOpt },  // G-Buffer には無い（全画面パスが掛ける）
        { "gVolumetricFogFarLight",   kSRV, kOpt },
        { "gVolumetricFogFarMedia",   kCBV, kOpt },
    };

    /// @brief スキニングモデル・フォワード（gInstanceData の代わりに gTransformationMatrix）
    inline constexpr ShaderBindingDecl kSkinnedForward[] = {
        { "gCamera",               kCBV, kReq  },
        { "gLightCounts",          kCBV, kReq  },
        { "gDirectionalLights",    kSRV, kReq  },
        { "gLocalLights",          kSRV, kReq  },
        { "gLightGridList",        kSRV, kReq  },
        { "gLightGridCells",       kSRV, kReq  },
        { "gLightProfiles",        kSRV, kReq  },
        { "gLightShadowVolume",    kSRV, kCond },  // 影の格子を作ったフレームだけ読む
        { "gRTShadowMask",         kSRV, kCond },
        { "gFog",                  kCBV, kReq  },  // 用途別バリアントを毎ドロー差す
        { "gTransformationMatrix", kCBV, kReq  },
        { "gInstanceData",         kSRV, kOpt  },  // 通常モデル版のみ
        { "gMaterial",             kCBV, kReq  },
        { "gTexture",              kSRV, kReq  },
        { "gNormalMap",            kSRV, kCond },
        { "gMetallicRoughnessMap", kSRV, kCond },
        { "gEmissiveMap",          kSRV, kCond },
        { "gAOMap",                kSRV, kCond },
        { "gPrevSkinnedPositions", kSRV, kOpt  },
        { "gVertexAnim",           kCBV, kOpt  },  // 頂点アニメーションの時間・風（ルート定数）
        { "gVertexColors",         kSRV, kOpt  },  // 頂点の色（シェーダーグラフの Vertex Color）
        { "gSceneDepthTexture",    kSRV, kOpt  },  // 画面の深度（シェーダーグラフの Scene Depth）
        { "gSceneDepthParams",     kCBV, kOpt  },  // 深度を直す値
        { "gSceneColorTexture",    kSRV, kOpt  },  // 画面の色（シェーダーグラフの Scene Color）
        { "gSkyAmbient",           kCBV, kReq  },  // 空の環境光の有効状態と強さ（DeferredLightingPass が毎フレーム差す）
        { "gSkyIrradianceSH",      kSRV, kCond },  // 空の環境光が有効なときだけ読む
        { "gSkySpecularMap",       kSRV, kCond },  // 空の映り込みが有効なときだけ読む
        { "gDDGIVolume",           kCBV, kReq  },  // 動く光の照り返しの入れ物（DeferredLightingPass が毎フレーム差す。段の数 0 は読まない）
        { "gDDGIIrradiance",       kSRV, kCond },  // 照り返しの点を測り終えたフレームだけ読む
        { "gDDGIDistance",         kSRV, kCond },
        { "gDDGIProbeData",        kSRV, kCond },
        { "gForwardReflection",    kCBV, kOpt  },  // 半透明の物が自分で撃つレイの設定（RayReflection.Surface.hlsl だけ）
        { "RTHitShadingConstants", kCBV, kOpt  },  // そのレイが当たった面を照らす値
        { "gVolumetricFogIntegrated", kSRV, kCond },  // ボリュメトリックの格子を使うビューだけ読む
        { "gVolumetricFogFarLight",   kSRV, kCond },
        { "gVolumetricFogFarMedia",   kCBV, kCond },
    };

    /// @brief スキニングモデル・G-Buffer
    inline constexpr ShaderBindingDecl kSkinnedGBuffer[] = {
        { "gCamera",               kCBV, kOpt  },
        { "gLightCounts",          kCBV, kOpt  },
        { "gDirectionalLights",    kSRV, kOpt  },
        { "gLocalLights",          kSRV, kOpt  },
        { "gLightGridList",        kSRV, kOpt  },
        { "gLightGridCells",       kSRV, kOpt  },
        { "gLightProfiles",        kSRV, kOpt  },
        { "gLightShadowVolume",    kSRV, kOpt  },
        { "gRTShadowMask",         kSRV, kOpt  },
        { "gFog",                  kCBV, kOpt  },  // G-Buffer には無い（全画面パスが掛ける）
        { "gTransformationMatrix", kCBV, kReq  },
        { "gInstanceData",         kSRV, kOpt  },
        { "gMaterial",             kCBV, kReq  },
        { "gTexture",              kSRV, kReq  },
        { "gNormalMap",            kSRV, kCond },
        { "gMetallicRoughnessMap", kSRV, kCond },
        { "gEmissiveMap",          kSRV, kCond },
        { "gAOMap",                kSRV, kCond },
        { "gPrevSkinnedPositions", kSRV, kReq  },  // スキンの前のフレームの位置（モーションベクター用）
        { "gVertexAnim",           kCBV, kOpt  },  // 頂点アニメーションの時間・風（ルート定数）
        { "gVertexColors",         kSRV, kOpt  },  // 頂点の色（シェーダーグラフの Vertex Color）
        { "gSceneDepthTexture",    kSRV, kOpt  },  // 画面の深度（シェーダーグラフの Scene Depth）
        { "gSceneDepthParams",     kCBV, kOpt  },  // 深度を直す値
        { "gSceneColorTexture",    kSRV, kOpt  },  // 画面の色（シェーダーグラフの Scene Color）
        { "gSkyAmbient",           kCBV, kOpt  },
        { "gSkyIrradianceSH",      kSRV, kOpt  },
        { "gSkySpecularMap",       kSRV, kOpt  },
        { "gDDGIVolume",           kCBV, kOpt  },
        { "gDDGIIrradiance",       kSRV, kOpt  },
        { "gDDGIDistance",         kSRV, kOpt  },
        { "gDDGIProbeData",        kSRV, kOpt  },
        { "gForwardReflection",    kCBV, kOpt  },  // 半透明の物が自分で撃つレイの設定（RayReflection.Surface.hlsl だけ）
        { "RTHitShadingConstants", kCBV, kOpt  },  // そのレイが当たった面を照らす値
        { "gVolumetricFogIntegrated", kSRV, kOpt },
        { "gVolumetricFogFarLight",   kSRV, kOpt },
        { "gVolumetricFogFarMedia",   kCBV, kOpt },
    };

    /// @brief カスタムシェーダー用。宣言されているものだけエンジンが差すのですべて Optional
    inline constexpr ShaderBindingDecl kCustom[] = {
        { "gCamera",               kCBV, kOpt },
        { "gLightCounts",          kCBV, kOpt },
        { "gDirectionalLights",    kSRV, kOpt },
        { "gLocalLights",          kSRV, kOpt },
        { "gLightGridList",        kSRV, kOpt },
        { "gLightGridCells",       kSRV, kOpt },
        { "gLightProfiles",        kSRV, kOpt },
        { "gLightShadowVolume",    kSRV, kOpt  },
        { "gRTShadowMask",         kSRV, kOpt },
        { "gFog",                  kCBV, kOpt },
        { "gTransformationMatrix", kCBV, kOpt },
        { "gInstanceData",         kSRV, kOpt },
        { "gMaterial",             kCBV, kOpt },
        { "gTexture",              kSRV, kOpt },
        { "gNormalMap",            kSRV, kOpt },
        { "gMetallicRoughnessMap", kSRV, kOpt },
        { "gEmissiveMap",          kSRV, kOpt },
        { "gAOMap",                kSRV, kOpt },
        { "gPrevSkinnedPositions", kSRV, kOpt },
        { "gVertexAnim",           kCBV, kOpt  },  // 頂点アニメーションの時間・風（ルート定数）
        { "gVertexColors",         kSRV, kOpt  },  // 頂点の色（シェーダーグラフの Vertex Color）
        { "gSceneDepthTexture",    kSRV, kOpt  },  // 画面の深度（シェーダーグラフの Scene Depth）
        { "gSceneDepthParams",     kCBV, kOpt  },  // 深度を直す値
        { "gSceneColorTexture",    kSRV, kOpt  },  // 画面の色（シェーダーグラフの Scene Color）
        { "gSkyAmbient",           kCBV, kOpt  },
        { "gSkyIrradianceSH",      kSRV, kOpt  },
        { "gSkySpecularMap",       kSRV, kOpt  },
        { "gDDGIVolume",           kCBV, kOpt  },
        { "gDDGIIrradiance",       kSRV, kOpt  },
        { "gDDGIDistance",         kSRV, kOpt  },
        { "gDDGIProbeData",        kSRV, kOpt  },
        { "gForwardReflection",    kCBV, kOpt  },  // 半透明の物が自分で撃つレイの設定（RayReflection.Surface.hlsl だけ）
        { "RTHitShadingConstants", kCBV, kOpt  },  // そのレイが当たった面を照らす値
        { "gVolumetricFogIntegrated", kSRV, kOpt },
        { "gVolumetricFogFarLight",   kSRV, kOpt },
        { "gVolumetricFogFarMedia",   kCBV, kOpt },
    };

    static_assert(std::size(kCustom) == Slot::Count, "kCustom と Slot の並びがずれている");
    static_assert(std::size(kForward) == Slot::Count, "kForward と Slot の並びがずれている");
    static_assert(std::size(kGBuffer) == Slot::Count, "kGBuffer と Slot の並びがずれている");
    static_assert(std::size(kSkinnedForward) == Slot::Count, "kSkinnedForward と Slot の並びがずれている");
    static_assert(std::size(kSkinnedGBuffer) == Slot::Count, "kSkinnedGBuffer と Slot の並びがずれている");
}
