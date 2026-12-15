#pragma once

#include "GameObject/Component/Core/IComponent.h"
#include "GameObject/Component/Render/IRenderableComponent.h"
#include "Graphics/Asset/AssetRef.h"
#include "Graphics/Light/Light.h"
#include "Math/MathCore.h"
#include "Particle/Emitter/EmitterBase.h"
#include "Particle/Vfx/VisualEffectDocument.h"
#include "Reflection/Reflect.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace CoreEngine
{
    class AudioSystem;
    class LightManager;

    /// @brief エフェクト（.vfx）を再生する部品
    /// @details ファイルの放出元を 1 本ずつ作り、エフェクトの時間で放出を始める。
    ///          放出元の行列は、オブジェクトのワールド行列にファイルの置き場所を掛けたもの。
    ///          描画は放出元ごとの項目に分け、放出元ごとのパスとブレンドで描く。
    class VisualEffectComponent : public IComponent, public IRenderableComponent
    {
    public:
        VisualEffectComponent();
        ~VisualEffectComponent() override;

        const char* GetTypeName() const override { return "VisualEffect"; }

        REFLECT_DECLARE(VisualEffectComponent)

        bool RequiresComponent(const IComponent& other) const override;

        void Awake() override;
        void Start() override;
        /// @brief 全部のオブジェクトの Update とソケット追従の後の位置で、エフェクトを進める
        void LateUpdate() override;
        void OnDestroy() override;
        void OnPropertyChanged(const Reflection::PropertyDescriptor& property) override;

        // ===== IRenderableComponent =====

        RenderPassType GetRenderPassType() const override { return RenderPassType::Particle; }
        BlendMode GetBlendMode() const override { return BlendMode::kBlendModeAdd; }
        void Render(const DrawViewInfo& view) override;
        uint32_t GetRenderItemCount() const override;
        void DescribeRenderItem(uint32_t index, RenderItem& item) const override;
        void RenderItemAt(const DrawViewInfo& view, uint32_t index) override;

        // ===== エフェクト =====

        /// @brief 再生するエフェクトをパスかファイル名で指す（空なら外す）
        void SetEffect(const std::string& path);

        /// @brief 指しているエフェクトのパス（指していなければ空）
        std::string GetEffectPath() const { return effect_.GetPath(); }

        /// @brief 指しているエフェクト（guid と パス）
        Reflection::AssetRefValue GetEffectRef() const { return effect_.GetValue(); }

        /// @brief 指しているファイルを読み直す（再生していたか、最初から再生なら頭から再生する）
        void ReloadEffect();

        /// @brief ファイルを通さずに中身を渡す（放出元を作り直す）
        void SetDocument(const VisualEffectDocument& document);

        /// @brief 中身を差し替える。放出元の並び・計算の所・テクスチャ・モデルが同じなら、放出元を残して値だけ移す
        /// @return 放出元を残せたら true（作り直したら false）
        bool UpdateDocument(const VisualEffectDocument& document);

        const VisualEffectDocument& GetDocument() const { return document_; }

        // ===== 再生 =====

        /// @brief 先頭から再生する（出ている粒は残す）
        void Play();

        /// @brief 放出を止める（出た粒は寿命まで残す）
        void Stop();

        /// @brief 出ている粒を全部消す
        void Clear();

        /// @brief 粒を消して先頭から再生する
        void Restart();

        /// @brief エフェクトの時間が進んでいるか
        bool IsPlaying() const { return playing_; }

        /// @brief 全部の放出元が止まり、粒と時間軸の光が全部消えたか
        bool IsFinished() const;

        /// @brief 時間軸の音を先に読み込む
        void PreloadSounds();

        /// @brief 名前の放出元から、指定した数の粒をすぐに出す
        void Emit(const std::string& emitterName, int count);

        /// @brief エフェクトの経過時間（秒）
        float GetTime() const { return time_; }

        /// @brief 渡した秒数だけエフェクトを進める（速さの倍率を掛ける）
        void Advance(float deltaTime);

        /// @brief 外から Advance で進めるか（true の間は LateUpdate で進めない）
        void SetExternalDrive(bool external) { externalDrive_ = external; }
        bool IsExternalDrive() const { return externalDrive_; }

        // ===== 倍率 =====

        float GetPlayRate() const { return playRate_; }
        void SetPlayRate(float rate) { playRate_ = (std::max)(rate, 0.0f); }

        const Vector4& GetColorScale() const { return colorScale_; }
        void SetColorScale(const Vector4& color) { colorScale_ = color; }

        float GetIntensity() const { return intensity_; }
        void SetIntensity(float intensity) { intensity_ = (std::max)(intensity, 0.0f); }

        float GetCountScale() const { return countScale_; }
        void SetCountScale(float scale) { countScale_ = (std::max)(scale, 0.0f); }

        bool GetPlayOnAwake() const { return playOnAwake_; }
        void SetPlayOnAwake(bool play) { playOnAwake_ = play; }

        // ===== 放出元 =====

        /// @brief 作った放出元の数（ファイルで無効にした放出元は数えない）
        size_t GetEmitterCount() const { return slots_.size(); }

        /// @brief 番号の放出元（範囲外なら nullptr）
        EmitterBase* GetEmitter(size_t index);

        /// @brief 番号の放出元の名前
        const std::string& GetEmitterName(size_t index) const;

        /// @brief 中身の放出元の番号（無効にした放出元も数える）から、作った放出元を引く（無ければ nullptr）
        EmitterBase* FindEmitterOfDesc(size_t descIndex);

        /// @brief 放出元の今のモジュールの値を、作ったときの値として控える（中身を差し替えたときに読み直さない）
        void MarkModulesApplied(size_t descIndex, const json& modules);

    private:
        /// @brief 放出元の出来事 1 つ（出す放出元は slots_ の番号）
        struct SlotEvent {
            ParticleEventTrigger on = ParticleEventTrigger::Death;
            size_t target = 0;
            uint32_t count = 1;
            float inheritVelocity = 0.0f;
        };

        /// @brief 放出元 1 本と、エフェクトの中での置き場所・開始の時刻
        struct Slot {
            std::unique_ptr<EmitterBase> emitter;
            std::string name;
            Matrix4x4 offset = MathCore::Matrix::Identity();
            float start = 0.0f;
            bool started = false;
            size_t descIndex = 0;  ///< 中身の放出元の番号
            json modules;          ///< 放出元へ読み込んだモジュールの値
            std::vector<SlotEvent> events;
        };

        /// @brief 指しているファイルを読み直して放出元を作り直す
        void LoadFromAsset();

        /// @brief 今の中身から放出元を作り直す（Awake の後ならバッファも作る）
        void RebuildEmitters();

        /// @brief 放出元へ行列・倍率を渡す
        void SyncEmitters();

        /// @brief 開始の時刻を過ぎた放出元の再生を始める
        void StartDueEmitters();

        /// @brief 出来事の出す放出元を名前から引き、CPU の放出元に「出来事でだけ出す」と記録の有無を渡す
        void ResolveEvents();

        /// @brief 前の Tick で起きた出来事の位置から、出す放出元の粒を出す
        void DispatchEvents();

        /// @brief 灯している時間軸の光
        struct ActiveLight {
            LightHandle handle;
            VisualEffectTrackEvent event;
            float age = 0.0f;
        };

        /// @brief 今の時刻までの、まだ起こしていない時間軸の出来事を起こす
        void FireDueTrackEvents();
        /// @brief 時間軸の出来事を 1 つ起こす
        void FireTrackEvent(const VisualEffectTrackEvent& event);
        /// @brief 灯している光の強さと位置を進め、長さを過ぎた光を消す
        void UpdateLights(float deltaTime);
        /// @brief 光の今の値を書く
        void ApplyLight(const ActiveLight& light);
        /// @brief 灯している光を全部消す
        void ClearLights();
        /// @brief 時間軸の出来事の印を中身の数に合わせ、今の時刻より前の出来事は起こした扱いにする
        void SyncTrackFlags();

        /// @brief オブジェクトのワールド行列（無ければ単位行列）
        Matrix4x4 GetOwnerWorldMatrix() const;

        AssetRef<VisualEffectAsset> effect_;
        bool playOnAwake_ = true;
        float playRate_ = 1.0f;
        Vector4 colorScale_ = { 1.0f, 1.0f, 1.0f, 1.0f };
        float intensity_ = 1.0f;
        float countScale_ = 1.0f;

        VisualEffectDocument document_;
        std::vector<Slot> slots_;
        EmitterServices services_;
        bool awake_ = false;
        bool playing_ = false;
        bool externalDrive_ = false;
        float time_ = 0.0f;

        std::vector<uint8_t> trackFired_;  ///< 時間軸の出来事ごとの、この周で起こしたかの印
        std::vector<ActiveLight> lights_;
        AudioSystem* audio_ = nullptr;
        LightManager* lightManager_ = nullptr;
    };
}
