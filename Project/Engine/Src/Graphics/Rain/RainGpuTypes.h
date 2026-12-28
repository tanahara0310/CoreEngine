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
        Vector3 pad{};
    };
    static constexpr Cb::Field kSurfaceConstantsFields[] = {
        CB_FIELD(SurfaceConstants, rayOrigin), CB_FIELD(SurfaceConstants, width),
        CB_FIELD(SurfaceConstants, rayStepX), CB_FIELD(SurfaceConstants, height),
        CB_FIELD(SurfaceConstants, rayStepY), CB_FIELD(SurfaceConstants, wetness),
        CB_FIELD(SurfaceConstants, cameraPosition), CB_FIELD(SurfaceConstants, wetRoughness),
        CB_FIELD(SurfaceConstants, projectionZW), CB_FIELD(SurfaceConstants, wetAlbedoScale),
        CB_FIELD(SurfaceConstants, waterEnabled), CB_FIELD(SurfaceConstants, waterRegion),
        CB_FIELD(SurfaceConstants, waterHeight), CB_FIELD(SurfaceConstants, pad),
    };
    CB_VERIFY_LAYOUT(SurfaceConstants, kSurfaceConstantsFields);
    CB_BIND_HLSL(SurfaceConstants, kSurfaceConstantsFields, "RainSurfaceConstants");
}
