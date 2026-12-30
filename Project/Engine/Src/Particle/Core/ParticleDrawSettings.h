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

    /// @brief 粒の形
    enum class ParticleRenderMode : uint32_t {
        Billboard, ///< 粒ごとの板ポリ
        Ribbon,    ///< 生きている粒を生まれた順につないだ帯（CPU の放出元だけ）
    };

    /// @brief リボンの UV の長さの向きの貼り方
    enum class ParticleRibbonUV : uint32_t {
        Stretch, ///< 帯の頭（新しい粒）から尻尾（古い粒）までで 0〜1
        Tile,    ///< 決まった長さごとに繰り返す
    };

    /// @brief リボンの幅の向き
    enum class ParticleRibbonFacing : uint32_t {
        Camera,  ///< 帯の面をカメラへ向ける
        Emitter, ///< 粒が生まれたときの放出元の Y 軸に合わせる（剣の刃が通った面など）
    };

    /// @brief リボンの設定
    struct ParticleRibbon {
        ParticleRibbonFacing facing = ParticleRibbonFacing::Camera;
        ParticleRibbonUV uv = ParticleRibbonUV::Stretch;
        float tileLength = 1.0f; ///< Tile で、画像 1 枚を貼る長さ（m）

        bool operator==(const ParticleRibbon& other) const = default;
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

    /// @brief 板ポリの粒の描き方（形・連番の絵・柔らかさ・光を受けるか・並べ替え・速さの向きに伸ばす倍率・材質へ渡す 2 つの値）
    struct ParticleDrawSettings {
        /// @brief コマの数の上限（列・行それぞれ）
        static constexpr uint32_t kMaxFlipbookCells = 16;

        ParticleRenderMode renderMode = ParticleRenderMode::Billboard;
        ParticleRibbon ribbon;
        ParticleFlipbook flipbook;
        float softness = 0.0f;        ///< 後ろの物との距離がこれより近い所を薄くする（m・0 なら薄くしない）
        bool receiveLight = false;    ///< シーンのライトと空の光で照らす（切れば、粒の色のまま光って見える）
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
        uint32_t ribbon = 0;
        uint32_t receiveLight = 0;
        float padding = 0.0f;

        /// @brief 描き方の設定から作る（柔らかさは深度を読めるときだけ使う。時間は今のフレームの値）
        /// @param lightReadable ライトの表を差しているか（差していなければ光を受けない）
        /// @param ribbon リボンとして描くか（リボンは連番の絵を使わない）
        static ParticleDrawParams From(const ParticleDrawSettings& settings, bool depthReadable, bool lightReadable, bool ribbon = false);
    };
    static_assert(sizeof(ParticleDrawParams) == 48, "Particle.hlsli の ParticleDrawParams とずれている");
}
