#pragma once

#include "Graphics/Shader/CBufferLayout.h"
#include "Graphics/Shader/CBufferReflectionCheck.h"
#include "Math/Vector/Vector2.h"
#include "Math/Vector/Vector3.h"

#include <cstdint>

/// @file
/// @brief デカールのシェーダと共有する型
/// @warning Shaders/Include/Decal/DecalCommon.hlsli の同じ名前の構造体と一致させること

namespace CoreEngine::DecalGpu
{
    /// @brief 画像が無いことを表す番号
    inline constexpr uint32_t kNoTexture = 0xffffffffu;

    /// @brief 貼るデカール 1 枚（位置はカメラから見た差で持つ）
    struct Instance {
        Vector3 boxX{};       ///< 箱の中の x（-0.5〜0.5）= dot(位置, boxX) + boxOffsetX
        float boxOffsetX = 0.0f;
        Vector3 boxY{};
        float boxOffsetY = 0.0f;
        Vector3 boxZ{};
        float boxOffsetZ = 0.0f;
        Vector3 forward{};    ///< 映す向き（長さ 1）
        float opacity = 1.0f; ///< 濃さ（距離で薄くした後）
        Vector3 color{ 1.0f, 1.0f, 1.0f }; ///< 色の画像に掛ける色（リニア）
        uint32_t colorTexture = kNoTexture; ///< 色の画像の番号
        float fadeStartCos = 0.0f; ///< 面の向きと映す向きの角度で薄くし始める所の cos
        float fadeEndCos = 0.0f;   ///< 消える所の cos
        float pad[2]{};
    };
    static constexpr Cb::Field kInstanceFields[] = {
        CB_FIELD(Instance, boxX), CB_FIELD(Instance, boxOffsetX), CB_FIELD(Instance, boxY),
        CB_FIELD(Instance, boxOffsetY), CB_FIELD(Instance, boxZ), CB_FIELD(Instance, boxOffsetZ),
        CB_FIELD(Instance, forward), CB_FIELD(Instance, opacity), CB_FIELD(Instance, color),
        CB_FIELD(Instance, colorTexture), CB_FIELD(Instance, fadeStartCos), CB_FIELD(Instance, fadeEndCos),
        CB_FIELD(Instance, pad),
    };
    CB_VERIFY_STRIDE(Instance, kInstanceFields);

    /// @brief 1 フレームの定数
    struct alignas(16) Constants {
        Vector3 rayOrigin{};       ///< 左上の画素を通る視線（奥行き 1m まで）
        uint32_t decalCount = 0;   ///< 貼る枚数
        Vector3 rayStepX{};        ///< 右へ 1 画素進んだときの視線の変わり方
        uint32_t width = 0;        ///< 画面の幅
        Vector3 rayStepY{};        ///< 下へ 1 画素進んだときの視線の変わり方
        uint32_t height = 0;       ///< 画面の高さ
        Vector2 projectionZW{};    ///< 深度をカメラからの奥行きへ直す値
        Vector2 pad{};
    };
    static constexpr Cb::Field kConstantsFields[] = {
        CB_FIELD(Constants, rayOrigin), CB_FIELD(Constants, decalCount), CB_FIELD(Constants, rayStepX),
        CB_FIELD(Constants, width), CB_FIELD(Constants, rayStepY), CB_FIELD(Constants, height),
        CB_FIELD(Constants, projectionZW), CB_FIELD(Constants, pad),
    };
    CB_VERIFY_LAYOUT(Constants, kConstantsFields);
    CB_BIND_HLSL(Constants, kConstantsFields, "DecalConstants");
}
