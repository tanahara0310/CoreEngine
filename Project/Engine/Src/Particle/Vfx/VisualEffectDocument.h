#pragma once

#include "Graphics/Pipeline/PipelineStateManager.h"
#include "Math/MathCore.h"
#include "Particle/Core/ParticleDrawSettings.h"
#include "Particle/Core/ParticleEvents.h"
#include "Particle/Core/ParticleRenderDataBuilder.h"
#include "Particle/IParticleSystem.h"
#include "Reflection/PropertyDescriptor.h"
#include "Utility/JsonManager/JsonManager.h"

#include <array>
#include <cstddef>
#include <memory>
#include <string>
#include <vector>

namespace CoreEngine
{
    class EmitterBase;

    /// @brief エフェクトの中の放出元 1 本の設定
    struct VisualEffectEmitterDesc {
        std::string name;                              ///< 放出元の名前（Emit で指す）
        bool enabled = true;                           ///< 使うか
        ParticleBackend backend = ParticleBackend::CPU;///< 計算する所
        float start = 0.0f;                            ///< エフェクトの再生から放出を始めるまでの秒数
        Vector3 offsetPosition = { 0.0f, 0.0f, 0.0f }; ///< エフェクトの原点から見た位置
        Vector3 offsetRotation = { 0.0f, 0.0f, 0.0f }; ///< エフェクトの原点から見た向き（度）
        json modules = json::object();                 ///< モジュールの値（プリセットと同じ形）
        Reflection::AssetRefValue texture;             ///< 粒に貼るテクスチャ（空なら既定）
        Reflection::AssetRefValue model;               ///< 粒として描くモデル（CPU だけ。空なら板ポリ）
        Reflection::AssetRefValue material;            ///< 板ポリの粒の材質（`名前.Particle.hlsl` を指す .mat。空なら既定）
        BlendMode blendMode = BlendMode::kBlendModeAdd;
        BillboardType billboard = BillboardType::ViewFacing;
        ParticleDrawSettings draw;                     ///< 形・連番の絵・柔らかさ・並べ替え・速さの向きに伸ばす倍率
        bool eventOnly = false;                        ///< 1 秒の数とバーストでは出さず、ほかの放出元の出来事でだけ出す（CPU だけ）
        std::vector<ParticleEventDesc> events;         ///< 粒が消えたとき・床に当たったときに、別の放出元から出す（CPU だけ）

        /// @brief エフェクトの原点から見た放出元の行列
        Matrix4x4 MakeOffsetMatrix() const;
    };

    /// @brief 時間軸の出来事の種類
    enum class VisualEffectTrackType : uint8_t {
        Sound,  ///< エフェクトの位置で音を鳴らす
        Shake,  ///< エフェクトの位置からカメラを揺らす
        Light,  ///< 一時的な点光源を灯す
    };

    /// @brief 時間軸の出来事の種類の JSON の名前（VisualEffectTrackType の並び）
    inline constexpr std::array<const char*, 3> kVisualEffectTrackTypeKeys = { "sound", "shake", "light" };

    /// @brief エフェクトの時間軸の出来事 1 つ（ファイルには種類の使う欄だけを書く）
    struct VisualEffectTrackEvent {
        VisualEffectTrackType type = VisualEffectTrackType::Sound;
        float time = 0.0f;                          ///< エフェクトの再生から起こすまでの秒数

        Reflection::AssetRefValue clip;             ///< 音：鳴らす音
        float volume = 1.0f;                        ///< 音：音量（0〜1）
        float pitch = 1.0f;                         ///< 音：高さ（再生の速さの倍率）
        float minDistance = 1.0f;                   ///< 音：この距離までは弱めない（m）
        float maxDistance = 50.0f;                  ///< 音：この距離で聞こえなくなる（m）

        float strength = 1.0f;                      ///< 揺れ：強さ（1 で CameraShakePresets::Explosion と同じ振幅）
        float radius = 30.0f;                       ///< 揺れ：届く距離（m）

        Vector3 color = { 1.0f, 0.6f, 0.3f };       ///< 光：リニアの色
        float intensity = 100000.0f;                ///< 光：光度（cd）
        float range = 8.0f;                         ///< 光：届く距離（m）
        Vector3 offset = { 0.0f, 0.0f, 0.0f };      ///< 光：エフェクトの原点から見た位置
        std::vector<Vector2> curve = { { 0.0f, 1.0f }, { 1.0f, 0.0f } }; ///< 光：長さの割合（0〜1）での強さの倍率

        float duration = 0.4f;                      ///< 揺れと光の長さ（秒）
    };

    /// @brief エフェクトのファイル（.vfx）の中身
    /// @details 放出元を何本も並べ、エフェクトの時間（長さ・ループ）と時間軸の出来事を持つ。
    struct VisualEffectDocument {
        /// @brief 書き出す版
        static constexpr int kVersion = 2;

        /// @brief 1 つのエフェクトに持てる放出元の数
        static constexpr size_t kMaxEmitters = 16;

        /// @brief 放出元 1 本に持てる出来事の数
        static constexpr size_t kMaxEvents = 8;

        /// @brief 出来事 1 つで出す数の上限
        static constexpr uint32_t kMaxEventCount = 64;

        /// @brief 時間軸の出来事の数の上限
        static constexpr size_t kMaxTrackEvents = 32;

        float duration = 2.0f;                         ///< エフェクトの長さ（秒）
        bool loop = false;                             ///< 長さまで来たら頭から繰り返すか
        std::vector<VisualEffectEmitterDesc> emitters;
        std::vector<VisualEffectTrackEvent> track;     ///< 時間軸の出来事（音・揺れ・光）

        /// @brief JSON から読む（放出元は kMaxEmitters 本まで）
        /// @return 形が合わなければ false
        static bool FromJson(const json& data, VisualEffectDocument& out);

        /// @brief JSON にする
        json ToJson() const;

        /// @brief ファイルから読む
        /// @return 開けない・形が合わなければ false
        static bool LoadFile(const std::string& path, VisualEffectDocument& out);

        /// @brief ファイルへ書く
        bool SaveFile(const std::string& path) const;
    };

    /// @brief 放出元の設定から放出元を作る（バッファは作らない。Initialize は呼び手が行う）
    std::unique_ptr<EmitterBase> CreateEmitter(const VisualEffectEmitterDesc& desc);

    /// @brief 放出元の今の設定を、放出元の設定へ書き戻す（名前・開始・置き場所は変えない）
    void CaptureEmitter(EmitterBase& emitter, VisualEffectEmitterDesc& desc);
}
