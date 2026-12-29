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
        float colorStrength = 1.0f;  ///< 色を混ぜる強さ
        Vector3 emissive{};          ///< 発光の画像に掛ける色（強さ込み）
        float keepNormal = 1.0f;     ///< 下の凹凸を残す割合
        uint32_t colorTexture = kNoTexture; ///< 画像の番号（無ければ kNoTexture）
        uint32_t opacityTexture = kNoTexture;
        uint32_t normalTexture = kNoTexture;
        uint32_t surfaceTexture = kNoTexture;
        uint32_t emissiveTexture = kNoTexture;
        uint32_t surfaceMap = 0;     ///< 質感の画像の並び（DecalSurfaceMap）
        float normalScale = 1.0f;    ///< 凹凸の画像の傾きの倍率
        float normalStrength = 0.0f; ///< 凹凸を混ぜる強さ
        float roughness = 0.0f;      ///< 質感の画像に無いときの粗さ
        float metallic = 0.0f;       ///< 質感の画像に無いときの金属度
        float roughnessStrength = 0.0f;
        float metallicStrength = 0.0f;
        Vector2 cellOffset{};        ///< 並べた絵のうち、使う絵の左上（画像の UV）
        Vector2 cellScale{ 1.0f, 1.0f }; ///< 使う絵の大きさ（画像の UV）
        float occlusionStrength = 0.0f;
        float fadeStartCos = 0.0f;   ///< 面の向きと映す向きの角度で薄くし始める所の cos
        float fadeEndCos = 0.0f;     ///< 消える所の cos
        float cellMargin = 0.0f;     ///< 並べた絵の端で止める幅（画像の UV。1 枚だけなら 0）
    };
    static constexpr Cb::Field kInstanceFields[] = {
        CB_FIELD(Instance, boxX), CB_FIELD(Instance, boxOffsetX), CB_FIELD(Instance, boxY),
        CB_FIELD(Instance, boxOffsetY), CB_FIELD(Instance, boxZ), CB_FIELD(Instance, boxOffsetZ),
        CB_FIELD(Instance, forward), CB_FIELD(Instance, opacity), CB_FIELD(Instance, color),
        CB_FIELD(Instance, colorStrength), CB_FIELD(Instance, emissive), CB_FIELD(Instance, keepNormal),
        CB_FIELD(Instance, colorTexture), CB_FIELD(Instance, opacityTexture), CB_FIELD(Instance, normalTexture),
        CB_FIELD(Instance, surfaceTexture), CB_FIELD(Instance, emissiveTexture), CB_FIELD(Instance, surfaceMap),
        CB_FIELD(Instance, normalScale), CB_FIELD(Instance, normalStrength), CB_FIELD(Instance, roughness),
        CB_FIELD(Instance, metallic), CB_FIELD(Instance, roughnessStrength), CB_FIELD(Instance, metallicStrength),
        CB_FIELD(Instance, cellOffset), CB_FIELD(Instance, cellScale), CB_FIELD(Instance, occlusionStrength),
        CB_FIELD(Instance, fadeStartCos), CB_FIELD(Instance, fadeEndCos), CB_FIELD(Instance, cellMargin),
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
        uint32_t debugTiles = 0;   ///< 1 なら、升ごとの枚数を色で見せる
        float textureGradientScale = 1.0f; ///< 絵の上での 1 画素分の動きに掛ける値（小さいほど細かい絵を引く）
    };
    static constexpr Cb::Field kConstantsFields[] = {
        CB_FIELD(Constants, rayOrigin), CB_FIELD(Constants, decalCount), CB_FIELD(Constants, rayStepX),
        CB_FIELD(Constants, width), CB_FIELD(Constants, rayStepY), CB_FIELD(Constants, height),
        CB_FIELD(Constants, projectionZW), CB_FIELD(Constants, debugTiles),
        CB_FIELD(Constants, textureGradientScale),
    };
    CB_VERIFY_LAYOUT(Constants, kConstantsFields);
    CB_BIND_HLSL(Constants, kConstantsFields, "DecalConstants");
}
