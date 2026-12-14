#pragma once

#ifdef CORE_EDITOR

#include <cstdint>

namespace CoreEngine
{
    // 前方宣言
    class ParticleSystemComponent;
    class GpuParticleSystemComponent;
    class EmitterBase;
    class CpuEmitter;
    class IParticleSystem;
    class ParticlePresetManager;

    /// @brief パーティクルのコンポーネントのインスペクタ（CPU/GPU共通）
    /// @details Unity の Particle System インスペクターに近い構成:
    ///          ステータス → 再生コントロール → プリセット → モジュール一覧
    ///          モジュールの有効/無効はヘッダー右端のトグルで切り替える。
    ///          テクスチャ・ブレンド・ビルボードは記述子の欄が描く。
    class ParticleSystemDebugUI {
    public:
        ParticleSystemDebugUI() = default;
        ~ParticleSystemDebugUI() = default;

        /// @brief CPU パーティクルのインスペクタ
        /// @return モジュールの値を変えたら true
        static bool ShowImGui(ParticleSystemComponent& particleSystem);

        /// @brief GPU パーティクルのインスペクタ
        /// @return モジュールの値を変えたら true
        static bool ShowImGui(GpuParticleSystemComponent& particleSystem);

        /// @brief 放出元 1 本の状態・再生・モジュール（CPU 版なら床との衝突と統計も）
        /// @param presets プリセットの欄を出すなら渡す（出さないなら nullptr）
        /// @return モジュールの値を変えたら true
        static bool ShowEmitter(EmitterBase& emitter, ParticlePresetManager* presets);

        /// @brief 放出元 1 本のモジュールの欄（CPU 版なら床との衝突も）
        /// @return モジュールの値を変えたら true
        static bool ShowEmitterModules(EmitterBase& emitter);

    private:
        /// @brief ステータスヘッダー（バックエンド・再生状態・粒子数バー）
        static void ShowStatusHeader(IParticleSystem& system, bool isGpu,
                                     uint32_t aliveCount, uint32_t capacity);

        /// @brief 再生コントロール
        static void ShowTransport(EmitterBase& emitter);

        /// @brief モジュール一覧（有効トグル付きヘッダー）
        static bool ShowModules(IParticleSystem& system);

        /// @brief 統計情報（CPU版のみ）
        static void ShowStatistics(CpuEmitter& emitter);
    };

} // namespace CoreEngine

#endif // CORE_EDITOR
