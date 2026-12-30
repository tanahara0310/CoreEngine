#pragma once

#include <d3d12.h>
#include <cstdint>

#include "Graphics/RayTracing/GI/DDGIVolumeGpu.h"
#include "Graphics/Water/WaterSurfaceData.h"
#include "Math/Vector/Vector2.h"

namespace CoreEngine
{
    class GraphicsCore;
    struct RenderContext;

    /// @brief レイが当たった点を照らすための入力（番号はすべてシェーダー可視ヒープ内のインデックス）
    /// @details HLSL 側 Include/RayTracing/RTHitShading.hlsli の RTHitShadingConstants に詰める。
    ///          照らし方は DeferredLighting と同じ（ライト・空の光・雲の影・濡れ跡）。
    struct RTHitShadingInput {
        bool enabled = false;                         ///< false なら当たった点を照らさない
        uint32_t instanceTableIndex = UINT32_MAX;     ///< RTHitInstance の表
        uint32_t subMeshTableIndex = UINT32_MAX;      ///< RTHitSubMesh の表
        uint32_t directionalLightsIndex = UINT32_MAX; ///< DirectionalLightData の配列
        uint32_t directionalLightCount = 0;
        uint32_t skyIrradianceSHIndex = UINT32_MAX;   ///< 空の放射照度の SH9
        bool skyAmbientEnabled = false;
        float skyAmbientScale = 0.0f;                 ///< 空の輝度単位 → サーフェス光単位
        uint32_t skySpecularMapIndex = UINT32_MAX;    ///< 空のスペキュラキューブマップ
        bool skySpecularEnabled = false;
        uint32_t cloudShadowMapIndex = UINT32_MAX;    ///< 雲の影のマップ（UINT32_MAX = 雲の影なし）
        float cloudShadowStrength = 0.0f;             ///< 雲の影の強さ
        float cloudShadowRegionCenterXZ[2] = {};      ///< 雲の影のマップが覆う範囲の中心
        float cloudShadowRegionSize = 0.0f;           ///< 雲の影のマップが覆う範囲の幅 [m]
        float cloudShadowAnchorY = 0.0f;              ///< 雲の影のマップを置く高さ（雲底）
        float cloudShadowEdgeFadeStart = 1.0f;        ///< 範囲の端で雲の影を消し始める正規化半径
        WaterWetnessBinding wetSurface{};             ///< 濡れ跡の表（enabled = 0 なら濡れ跡なし）
        float wetSurfaceRegionCenterXZ[2] = {};       ///< 濡れ跡を付ける範囲（水面の範囲）の中心
        float wetSurfaceRegionHalfExtentXZ[2] = {};   ///< 濡れ跡を付ける範囲の半分の幅
        uint32_t ddgiIrradianceIndex = UINT32_MAX;    ///< 動く光の照り返し（DDGI）の点の照り返し
        uint32_t ddgiDistanceIndex = UINT32_MAX;      ///< DDGI の点から見た距離
        uint32_t ddgiProbeDataIndex = UINT32_MAX;     ///< DDGI の点の状態
        DDGIVolumeGpu ddgiVolume{};                   ///< DDGI の点の入れ物（段の数が 0 なら読まない）
        uint32_t rainMapIndex = UINT32_MAX;           ///< 雨が当たる所の地図（UINT32_MAX = 地図なし）
        Vector2 rainSlope{};                          ///< 1 m 上がるごとに、雨の筋が横へずれる量
        Vector2 rainMapCenter{};                      ///< 雨の地図の真ん中の XZ（高さ 0 の所）[m]
        float rainMapHalfExtent = 0.0f;               ///< 雨の地図の半分の広さ [m]
        float rainWetness = 0.0f;                     ///< 雨の濡れ具合（0 なら濡らさない）
        float rainWetRoughness = 1.0f;                ///< 濡れきった面の粗さの上限
        float rainWetAlbedoScale = 1.0f;              ///< いちばんしみ込む面が濡れきったときの色の倍率
    };

    /// @brief レイが当たった点を照らす点光源・スポット・エリアの表と、まわり用の格子（番号はシェーダー可視ヒープ内のインデックス）
    /// @details HLSL 側 Include/RayTracing/RTHitLocalLights.hlsli の RTLocalLightTables に渡す
    struct RTLocalLightInput {
        uint32_t lightsIndex = UINT32_MAX;    ///< ライトの表
        uint32_t gridListIndex = UINT32_MAX;  ///< 格子に入っているライトの、表の行の番号
        uint32_t gridCellsIndex = UINT32_MAX; ///< 格子の升ごとの、届くライトの印
        uint32_t gridLightCount = 0;          ///< 格子に入っているライトの数（0 = 照らさない）
        Vector3 gridCenter{};                 ///< 格子の中心
        uint32_t profilesIndex = UINT32_MAX;  ///< 配光の表
    };

    /// @brief このフレームの点光源・スポット・エリアの表と格子を集める（LightGridPass の後に呼ぶ）
    RTLocalLightInput BuildRTLocalLightInput(const RenderContext& context);

    /// @brief このフレームの、レイが当たった点を照らすための入力を集める（材質の表が無いフレームは enabled = false）
    RTHitShadingInput BuildRTHitShadingInput(const RenderContext& context);

    /// @brief 入力を RTHitShadingConstants に詰めて記録中のフレームの UploadRing に置き、GPU アドレスを返す
    D3D12_GPU_VIRTUAL_ADDRESS UploadRTHitShadingConstants(GraphicsCore& dx, const RTHitShadingInput& input);
}
