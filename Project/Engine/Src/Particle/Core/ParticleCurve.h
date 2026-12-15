#pragma once
#include "Math/MathCore.h"
#include "externals/nlohmann/single_include/nlohmann/json_fwd.hpp"
#include <cstdint>
#include <vector>

namespace CoreEngine
{
    /// @brief 曲線とグラデーションを焼く表の点の数（CPU と GPU で同じ）
    inline constexpr uint32_t kParticleCurveSamples = 64;

    /// @brief 粒の寿命の下限（秒・HLSL の kMinParticleLifetime と同じ）
    inline constexpr float kMinParticleLifetime = 1.0e-4f;

    /// @brief 数の値の形
    enum class ParticleValueMode : uint8_t {
        Constant,               ///< 1 つの値
        RandomBetweenConstants, ///< 粒ごとに 2 つの値の間
        Curve,                  ///< 時間（0〜1）に合わせた曲線 × 倍率
        RandomBetweenCurves,    ///< 粒ごとに 2 本の曲線の間
    };
    inline constexpr int kParticleValueModeCount = 4;

    /// @brief 粒の数の値（定数・2 つの値の間・曲線・2 本の曲線の間）
    /// @details 形を変えても、ほかの形の値は残す（形を戻したときに前の値に戻る）
    struct ParticleValue {
        ParticleValueMode mode = ParticleValueMode::Constant;
        float constant = 1.0f;     ///< 定数・2 つの値の間の 1 つ目
        float constantMax = 1.0f;  ///< 2 つの値の間の 2 つ目
        float multiplier = 1.0f;   ///< 曲線に掛ける倍率
        std::vector<Vector2> curve = { { 0.0f, 1.0f }, { 1.0f, 1.0f } };     ///< 曲線（2 本の間では 1 本目）
        std::vector<Vector2> curveMax = { { 0.0f, 1.0f }, { 1.0f, 1.0f } };  ///< 2 本の間の 2 本目

        /// @brief 1 つの値
        static ParticleValue MakeConstant(float value);
        /// @brief 2 つの値の間
        static ParticleValue MakeBetween(float a, float b);
        /// @brief 曲線 × 倍率
        static ParticleValue MakeCurve(std::vector<Vector2> keys, float multiplier = 1.0f);

        /// @brief 時間 t での 1 つ目の値（乱数が 0 のときの値）
        float EvaluateMin(float t) const;
        /// @brief 時間 t での 2 つ目の値（乱数が 1 のときの値）
        float EvaluateMax(float t) const;
        /// @brief 時間 t で、粒の乱数 random01 に合わせた値
        float Evaluate(float t, float random01) const;
        /// @brief 粒ごとの乱数で値が変わる形か
        bool UsesRandom() const;
        /// @brief 時間で値が変わる形か
        bool UsesCurve() const;

        bool operator==(const ParticleValue& other) const;
    };

    /// @brief グラデーションの色のキー
    struct ParticleGradientColorKey {
        float time = 0.0f;
        Vector3 color = { 1.0f, 1.0f, 1.0f };  ///< リニアの色（1 を超えてよい）
        bool operator==(const ParticleGradientColorKey& other) const { return time == other.time && color == other.color; }
    };

    /// @brief グラデーションのアルファのキー
    struct ParticleGradientAlphaKey {
        float time = 0.0f;
        float alpha = 1.0f;
        bool operator==(const ParticleGradientAlphaKey& other) const { return time == other.time && alpha == other.alpha; }
    };

    /// @brief 色とアルファのキーを別に持つグラデーション（キーの間は直線でつなぐ）
    struct ParticleGradient {
        std::vector<ParticleGradientColorKey> colorKeys = { { 0.0f, { 1.0f, 1.0f, 1.0f } }, { 1.0f, { 1.0f, 1.0f, 1.0f } } };
        std::vector<ParticleGradientAlphaKey> alphaKeys = { { 0.0f, 1.0f }, { 1.0f, 1.0f } };

        /// @brief 1 色だけのグラデーション
        static ParticleGradient MakeSolid(const Vector4& color);
        /// @brief from から to へ変わるグラデーション
        static ParticleGradient MakeTwoColors(const Vector4& from, const Vector4& to);

        /// @brief 時間 t での色
        Vector4 Evaluate(float t) const;
        /// @brief キーを時間の順に並べ直す
        void SortKeys();

        bool operator==(const ParticleGradient& other) const { return colorKeys == other.colorKeys && alphaKeys == other.alphaKeys; }
    };

    /// @brief 色の値の形
    enum class ParticleColorMode : uint8_t {
        Color,                  ///< 1 色
        RandomBetweenColors,    ///< 粒ごとに 2 色の間
        Gradient,               ///< 時間（0〜1）に合わせたグラデーション
        RandomBetweenGradients, ///< 粒ごとに 2 本のグラデーションの間
    };
    inline constexpr int kParticleColorModeCount = 4;

    /// @brief 粒の色の値（1 色・2 色の間・グラデーション・2 本のグラデーションの間）
    struct ParticleColorValue {
        ParticleColorMode mode = ParticleColorMode::Color;
        Vector4 color = { 1.0f, 1.0f, 1.0f, 1.0f };     ///< 1 色・2 色の間の 1 色目
        Vector4 colorMax = { 1.0f, 1.0f, 1.0f, 1.0f };  ///< 2 色の間の 2 色目
        ParticleGradient gradient;     ///< グラデーション（2 本の間では 1 本目）
        ParticleGradient gradientMax;  ///< 2 本の間の 2 本目

        /// @brief 1 色
        static ParticleColorValue MakeColor(const Vector4& color);
        /// @brief グラデーション
        static ParticleColorValue MakeGradient(ParticleGradient gradient);

        /// @brief 時間 t での 1 つ目の色
        Vector4 EvaluateMin(float t) const;
        /// @brief 時間 t での 2 つ目の色
        Vector4 EvaluateMax(float t) const;
        /// @brief 時間 t で、粒の乱数 random01 に合わせた色
        Vector4 Evaluate(float t, float random01) const;
        /// @brief 粒ごとの乱数で色が変わる形か
        bool UsesRandom() const;

        bool operator==(const ParticleColorValue& other) const;
    };

    /// @brief 粒の乱数を値ごとにずらす番号（HLSL の kRandom〜 と同じ）
    namespace ParticleRandomChannel
    {
        inline constexpr uint32_t kStartLifetime = 0;
        inline constexpr uint32_t kStartSpeed = 1;
        inline constexpr uint32_t kStartSizeX = 2;
        inline constexpr uint32_t kStartSizeY = 3;
        inline constexpr uint32_t kStartSizeZ = 4;
        inline constexpr uint32_t kStartColor = 5;
        inline constexpr uint32_t kSizeOverLifetime = 6;
        inline constexpr uint32_t kColorOverLifetime = 7;
        inline constexpr uint32_t kSpeedOverLifetime = 8;
        inline constexpr uint32_t kRotationOverLifetime = 9;
        inline constexpr uint32_t kColorJitter = 10;  ///< 10〜13 を色の 4 つのチャンネルに使う
        inline constexpr uint32_t kDraw = 14;         ///< 描画が使う乱数（連番の絵の始めのコマなど）
        inline constexpr uint32_t kCustom1 = 15;      ///< 材質へ渡す 1 本目
        inline constexpr uint32_t kCustom2 = 16;      ///< 材質へ渡す 2 本目
    }

    /// @brief 粒の乱数 seed と値の番号から 0〜1 の数を作る（HLSL の ParticleRandom01 と同じ値）
    inline float ParticleRandom01(uint32_t seed, uint32_t channel)
    {
        uint32_t h = seed + channel * 0x9E3779B9u;
        h = (h ^ 61u) ^ (h >> 16u);
        h *= 9u;
        h = h ^ (h >> 4u);
        h *= 0x27d4eb2du;
        h = h ^ (h >> 15u);
        return static_cast<float>(h >> 8u) * (1.0f / 16777216.0f);
    }

    void to_json(nlohmann::json& out, const ParticleValue& value);
    /// @note 数だけの欄は 1 つの値として読む
    void from_json(const nlohmann::json& in, ParticleValue& value);
    void to_json(nlohmann::json& out, const ParticleGradient& value);
    void from_json(const nlohmann::json& in, ParticleGradient& value);
    void to_json(nlohmann::json& out, const ParticleColorValue& value);
    /// @note 4 つの数の配列は 1 色として読む
    void from_json(const nlohmann::json& in, ParticleColorValue& value);
}
