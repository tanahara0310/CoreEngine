#pragma once

#include "Graphics/Shader/CBufferLayout.h"
#include "Graphics/Shader/CBufferReflectionCheck.h"
#include "Math/Vector/Vector2.h"
#include "Math/Vector/Vector3.h"
#include "Math/Vector/Vector4.h"

#include <cstdint>

/// @file
/// @brief 雨のシェーダと共有する型

namespace CoreEngine::RainGpu
{
    /// @brief 濡れの工程の定数（HLSL 側 Rain/RainSurface.CS.hlsl の RainSurfaceConstants と一致させること）
    struct alignas(16) SurfaceConstants {
        Vector3 rayOrigin{};         ///< 左上の画素を通る視線（奥行き 1m まで）
        uint32_t width = 0;          ///< 画面の幅
        Vector3 rayStepX{};          ///< 右へ 1 画素進んだときの視線の変わり方
        uint32_t height = 0;         ///< 画面の高さ
        Vector3 rayStepY{};          ///< 下へ 1 画素進んだときの視線の変わり方
        float wetness = 0.0f;        ///< 面の濡れ [0,1]
        Vector3 cameraPosition{};
        float wetRoughness = 0.0f;   ///< 濡れきった面の粗さの上限
        Vector2 projectionZW{};      ///< 深度をカメラからの奥行きへ直す値
        float wetAlbedoScale = 1.0f; ///< いちばんしみ込む面が濡れきったときに、色へ掛ける倍率
        uint32_t waterEnabled = 0;   ///< 1 = 水面がある
        Vector4 waterRegion{};       ///< 水面の範囲（xy = 中心の XZ・zw = 半分の広さ）[m]
        float waterHeight = 0.0f;    ///< 静かなときの水面の高さ [m]
        uint32_t debugView = 0;      ///< 確かめの表示（RainCVars::DebugView）
        float puddleShare = 0.0f;    ///< 平らな地面のうち、水たまりになる広さの割合 [0,1]
        float puddleSize = 1.0f;     ///< 水たまりの大きさの目安 [m]
        float puddleRoughness = 0.0f; ///< 水たまりの粗さ
        uint32_t puddleVolumeCount = 0; ///< 水たまりの範囲の数
        float amount = 0.0f;         ///< 雨の強さ [0,1]
        float time = 0.0f;           ///< 時刻 [秒]
    };
    static constexpr Cb::Field kSurfaceConstantsFields[] = {
        CB_FIELD(SurfaceConstants, rayOrigin), CB_FIELD(SurfaceConstants, width),
        CB_FIELD(SurfaceConstants, rayStepX), CB_FIELD(SurfaceConstants, height),
        CB_FIELD(SurfaceConstants, rayStepY), CB_FIELD(SurfaceConstants, wetness),
        CB_FIELD(SurfaceConstants, cameraPosition), CB_FIELD(SurfaceConstants, wetRoughness),
        CB_FIELD(SurfaceConstants, projectionZW), CB_FIELD(SurfaceConstants, wetAlbedoScale),
        CB_FIELD(SurfaceConstants, waterEnabled), CB_FIELD(SurfaceConstants, waterRegion),
        CB_FIELD(SurfaceConstants, waterHeight), CB_FIELD(SurfaceConstants, debugView),
        CB_FIELD(SurfaceConstants, puddleShare), CB_FIELD(SurfaceConstants, puddleSize),
        CB_FIELD(SurfaceConstants, puddleRoughness), CB_FIELD(SurfaceConstants, puddleVolumeCount),
        CB_FIELD(SurfaceConstants, amount), CB_FIELD(SurfaceConstants, time),
    };
    CB_VERIFY_LAYOUT(SurfaceConstants, kSurfaceConstantsFields);
    CB_BIND_HLSL(SurfaceConstants, kSurfaceConstantsFields, "RainSurfaceConstants");

    /// @brief 波紋の画像を作る計算の定数（HLSL 側 Rain/RainRipple.CS.hlsl の RainRippleConstants と一致させること）
    struct alignas(16) RippleConstants {
        float time = 0.0f;   ///< 時刻 [秒]
        float amount = 0.0f; ///< 雨の強さ [0,1]
        Vector2 pad{};
    };
    static constexpr Cb::Field kRippleConstantsFields[] = {
        CB_FIELD(RippleConstants, time), CB_FIELD(RippleConstants, amount), CB_FIELD(RippleConstants, pad),
    };
    CB_VERIFY_LAYOUT(RippleConstants, kRippleConstantsFields);
    CB_BIND_HLSL(RippleConstants, kRippleConstantsFields, "RainRippleConstants");

    /// @brief 雨粒と水はねを照らすライトの数の上限（HLSL 側の kRainLocalLightCount と同じ）
    inline constexpr uint32_t kMaxDropLights = 8;
    /// @brief 雨粒が見える範囲の半径 [m]（光がここまで届くライトだけを使う）
    inline constexpr float kDropLightReach = 12.0f;

    /// @brief 雨粒と水はねを照らすライト（HLSL 側 Include/Rain/RainDropCommon.hlsli の RainLight と一致させること）
    struct alignas(16) DropLight {
        Vector3 position{};
        float range = 0.0f;     ///< 光の届く距離 [m]
        Vector3 color{};        ///< 色と強さ
        float cosOuter = -2.0f; ///< スポットの外の角度（点光源は、どの向きにも届く値）
        Vector3 direction{};
        float cosInner = -1.0f; ///< スポットの内の角度
    };

    /// @brief 雨粒と水はねを描く定数（HLSL 側 Include/Rain/RainDropCommon.hlsli の RainDropConstants と一致させること）
    struct alignas(16) DropConstants {
        Matrix4x4 viewProjection{};
        Vector3 cameraPosition{};
        float time = 0.0f;           ///< 時刻 [秒]
        Vector3 cameraForward{};
        float pixelAngle = 0.0f;     ///< 1 画素が見込む角度（1m 先での大きさ [m]）
        Vector3 cameraRight{};
        float skyLightScale = 0.0f;  ///< 空の光の倍率（0 = 空の光が無い）
        Vector3 cameraUp{};
        uint32_t lightCount = 0;     ///< ライトの数
        Vector3 rainDirection{};     ///< 雨の落ちる向き（長さ 1）
        uint32_t waterEnabled = 0;   ///< 1 = 水面がある
        Vector4 waterRegion{};       ///< 水面の範囲（xy = 中心の XZ・zw = 半分の広さ）[m]
        float waterHeight = 0.0f;    ///< 静かなときの水面の高さ [m]
        Vector3 ambientLight{};      ///< 平行光源がまわりから回り込んで、雨粒を照らす光
        DropLight lights[kMaxDropLights] = {};
    };
    static constexpr Cb::Field kDropConstantsFields[] = {
        CB_FIELD(DropConstants, viewProjection), CB_FIELD(DropConstants, cameraPosition),
        CB_FIELD(DropConstants, time), CB_FIELD(DropConstants, cameraForward), CB_FIELD(DropConstants, pixelAngle),
        CB_FIELD(DropConstants, cameraRight), CB_FIELD(DropConstants, skyLightScale),
        CB_FIELD(DropConstants, cameraUp), CB_FIELD(DropConstants, lightCount),
        CB_FIELD(DropConstants, rainDirection), CB_FIELD(DropConstants, waterEnabled),
        CB_FIELD(DropConstants, waterRegion), CB_FIELD(DropConstants, waterHeight), CB_FIELD(DropConstants, ambientLight),
        CB_FIELD(DropConstants, lights),
    };
    CB_VERIFY_LAYOUT(DropConstants, kDropConstantsFields);
    CB_BIND_HLSL(DropConstants, kDropConstantsFields, "RainDropConstants");

    /// @brief 1 つの画面で使える、水たまりの範囲の数
    inline constexpr uint32_t kMaxPuddleVolumes = 32;

    /// @brief 水たまりの量を変える箱（HLSL 側 Include/Rain/RainPuddleVolume.hlsli の PuddleVolume と一致させること）
    struct PuddleVolume {
        Vector3 center{};      ///< 箱の中心
        float amount = 1.0f;   ///< 水たまりの量に掛ける倍率
        Vector3 axisX{};       ///< 箱の横の向き（長さ 1）
        float pad0 = 0.0f;
        Vector3 axisY{};       ///< 箱の縦の向き（長さ 1）
        float pad1 = 0.0f;
        Vector3 axisZ{};       ///< 箱の奥の向き（長さ 1）
        float pad2 = 0.0f;
        Vector3 halfSize{};    ///< 箱の半分の大きさ [m]
        float pad3 = 0.0f;
    };
    static_assert(sizeof(PuddleVolume) == 80);

    /// @brief 雨の地図で、1 度にまとめて作り直せる区画の数
    inline constexpr uint32_t kMaxMapTilesPerBatch = 32;

    /// @brief 雨の地図を作り直す計算の定数（HLSL 側 Include/Rain/RainMapUpdate.hlsli の RainMapUpdateConstants と一致させること）
    struct alignas(16) MapUpdateConstants {
        Vector2 slope{};                   ///< 1 m 上がるごとに、雨の筋が横へずれる量
        float rayTopHeight = 0.0f;         ///< レイの始点の高さ [m]
        float rayLength = 0.0f;            ///< レイの長さ [m]
        Vector3 rainDirection{};           ///< 雨の落ちる向き（長さ 1）
        uint32_t instanceMask = 0;         ///< 当てる物の印（RTInstanceMask）
        int32_t filterStep[2] = {};        ///< 整える向きに 1 つ進む量
        uint32_t filterMax = 0;            ///< 1 = 大きい値を取る / 0 = 小さい値を取る
        uint32_t pad = 0;
        int32_t tiles[kMaxMapTilesPerBatch][2] = {}; ///< 作り直す区画の番号（ワールドの格子の XZ）
    };
    static constexpr Cb::Field kMapUpdateConstantsFields[] = {
        CB_FIELD(MapUpdateConstants, slope), CB_FIELD(MapUpdateConstants, rayTopHeight),
        CB_FIELD(MapUpdateConstants, rayLength), CB_FIELD(MapUpdateConstants, rainDirection),
        CB_FIELD(MapUpdateConstants, instanceMask), CB_FIELD(MapUpdateConstants, filterStep),
        CB_FIELD(MapUpdateConstants, filterMax), CB_FIELD(MapUpdateConstants, pad),
        CB_FIELD_AS(MapUpdateConstants, tiles, Cb::Array(Cb::Int4, kMaxMapTilesPerBatch / 2)),
    };
    CB_VERIFY_LAYOUT(MapUpdateConstants, kMapUpdateConstantsFields);
    CB_BIND_HLSL(MapUpdateConstants, kMapUpdateConstantsFields, "RainMapUpdateConstants");

    /// @brief 雨の地図の置き方（HLSL 側 Include/Rain/RainMapView.hlsli の RainMapView と一致させること）
    struct alignas(16) MapView {
        Vector2 slope{};         ///< 1 m 上がるごとに、雨の筋が横へずれる量
        Vector2 center{};        ///< 地図の真ん中の XZ（高さ 0 の所）[m]
        float halfExtent = 0.0f; ///< 地図の半分の広さ [m]
        uint32_t enabled = 0;    ///< 1 = 地図がある
        Vector2 pad{};
    };
    static constexpr Cb::Field kMapViewFields[] = {
        CB_FIELD(MapView, slope), CB_FIELD(MapView, center), CB_FIELD(MapView, halfExtent),
        CB_FIELD(MapView, enabled), CB_FIELD(MapView, pad),
    };
    CB_VERIFY_LAYOUT(MapView, kMapViewFields);
    CB_BIND_HLSL(MapView, kMapViewFields, "gRainMapView");
}
