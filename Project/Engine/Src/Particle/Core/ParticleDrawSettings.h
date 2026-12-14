#pragma once

#include "Particle/Core/ParticleCurve.h"
#include "externals/nlohmann/single_include/nlohmann/json_fwd.hpp"

#include <cstdint>

namespace CoreEngine
{
    /// @brief 連番の絵のコマの進め方
    enum class ParticleFlipbookMode : uint32_t {
        Lifetime,        ///< 寿命の始めから終わりで全部のコマを 1 回進める
        FramesPerSecond, ///< 1 秒のコマ数で進め、最後のコマの次は頭へ戻る
        RandomFrame,     ///< 生まれたときに乱数で 1 コマ選び、変えない
    };

    /// @brief 粒に貼る画像を列 × 行のコマに分けて、粒ごとにコマを進める設定
    struct ParticleFlipbook {
        uint32_t columns = 1;                                 ///< 横のコマの数
        uint32_t rows = 1;                                    ///< 縦のコマの数
        ParticleFlipbookMode mode = ParticleFlipbookMode::Lifetime;
        float framesPerSecond = 10.0f;                        ///< FramesPerSecond の 1 秒のコマ数
        bool blendFrames = false;                             ///< 次のコマと混ぜて、コマの間をなめらかにする

        /// @brief コマが 2 つ以上あるか
        bool IsEnabled() const { return columns * rows > 1; }

        bool operator==(const ParticleFlipbook& other) const = default;
    };

    /// @brief 板ポリの粒の描き方（連番の絵・柔らかさ・並べ替え・速さの向きに伸ばす倍率・材質へ渡す 2 つの値）
    struct ParticleDrawSettings {
        /// @brief コマの数の上限（列・行それぞれ）
        static constexpr uint32_t kMaxFlipbookCells = 16;

        ParticleFlipbook flipbook;
        float softness = 0.0f;        ///< 後ろの物との距離がこれより近い所を薄くする（m・0 なら薄くしない）
        bool sortByDistance = false;  ///< 粒をカメラから遠い順に描く（CPU の放出元だけ）
        float velocityStretch = 0.05f;///< 速さの向きのビルボードで、速さに掛けて縦に足す長さ（秒）
        ParticleValue custom1 = ParticleValue::MakeConstant(0.0f); ///< 材質の Particle Custom の 1 つ目（寿命で変わる）
        ParticleValue custom2 = ParticleValue::MakeConstant(0.0f); ///< 材質の Particle Custom の 2 つ目（寿命で変わる）

        bool operator==(const ParticleDrawSettings& other) const = default;
    };

    void to_json(nlohmann::json& out, const ParticleDrawSettings& value);
    /// @note 書かれていない欄は既定の値のまま
    void from_json(const nlohmann::json& in, ParticleDrawSettings& value);

    /// @brief 粒の描画のシェーダへ描画ごとに渡す値（Particle.hlsli の ParticleDrawParams と一致させる）
    struct ParticleDrawParams {
        uint32_t flipbookColumns = 1;
        uint32_t flipbookRows = 1;
        uint32_t flipbookMode = 0;
        uint32_t flipbookBlend = 0;
        float flipbookFramesPerSecond = 0.0f;
        float softness = 0.0f;
        float time = 0.0f;
        float unscaledTime = 0.0f;
        float deltaTime = 0.0f;
        float padding[3] = {};

        /// @brief 描き方の設定から作る（柔らかさは深度を読めるときだけ使う。時間は今のフレームの値）
        static ParticleDrawParams From(const ParticleDrawSettings& settings, bool depthReadable);
    };
    static_assert(sizeof(ParticleDrawParams) == 48, "Particle.hlsli の ParticleDrawParams とずれている");
}
