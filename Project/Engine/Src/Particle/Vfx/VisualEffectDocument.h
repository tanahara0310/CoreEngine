#pragma once

#include "Graphics/Pipeline/PipelineStateManager.h"
#include "Math/MathCore.h"
#include "Particle/Core/ParticleDrawSettings.h"
#include "Particle/Core/ParticleEvents.h"
#include "Particle/Core/ParticleRenderDataBuilder.h"
#include "Particle/IParticleSystem.h"
#include "Reflection/PropertyDescriptor.h"
#include "Utility/JsonManager/JsonManager.h"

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

    /// @brief エフェクトのファイル（.vfx）の中身
    /// @details 放出元を何本も並べ、エフェクトの時間（長さ・ループ）と時間軸の出来事を持つ。
    struct VisualEffectDocument {
        /// @brief 書き出す版
        static constexpr int kVersion = 1;

        /// @brief 1 つのエフェクトに持てる放出元の数
        static constexpr size_t kMaxEmitters = 16;

        /// @brief 放出元 1 本に持てる出来事の数
        static constexpr size_t kMaxEvents = 8;

        /// @brief 出来事 1 つで出す数の上限
        static constexpr uint32_t kMaxEventCount = 64;

        float duration = 2.0f;                         ///< エフェクトの長さ（秒）
        bool loop = false;                             ///< 長さまで来たら頭から繰り返すか
        std::vector<VisualEffectEmitterDesc> emitters;
        json track = json::array();                    ///< 時間軸の出来事（音・揺れ・光）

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
