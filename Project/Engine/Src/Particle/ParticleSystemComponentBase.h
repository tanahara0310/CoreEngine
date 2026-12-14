#pragma once

#include "GameObject/Component/Core/IComponent.h"
#include "GameObject/Component/Render/IRenderableComponent.h"
#include "Particle/Emitter/EmitterBase.h"
#include "Particle/IParticleSystem.h"

#include <memory>
#include <string>

namespace CoreEngine
{
    class ParticlePresetManager;

    /// @brief CPU 版と GPU 版のパーティクルのコンポーネントの土台
    /// @details 放出元を 1 本持ち、放出位置は兄弟のトランスフォームのワールド位置を渡す。
    ///          モジュール・再生・見た目の操作は放出元へそのまま渡す。
    class ParticleSystemComponentBase : public IComponent, public IRenderableComponent, public IParticleSystem
    {
    public:
        ~ParticleSystemComponentBase() override;

        /// @brief 放出位置を取るトランスフォームを使う
        bool RequiresComponent(const IComponent& other) const override;

        /// @brief トランスフォームを確保し、放出元のバッファとレンダラーとテクスチャを用意する
        void Awake() override;

        /// @brief 「起動時に再生」なら再生を始める
        void Start() override;

        /// @brief 放出元を持ち主の位置へ置き、ゲームの時間で進める
        void Update() override;

        // ===== IRenderableComponent =====

        RenderPassType GetRenderPassType() const override { return emitter_->GetRenderPassType(); }

        /// @brief 放出元を今のパスのレンダラーで描く
        void Render(const DrawViewInfo& view) override;

        /// @brief 持っている放出元
        EmitterBase& GetEmitter() { return *emitter_; }
        const EmitterBase& GetEmitter() const { return *emitter_; }

        /// @brief モジュールの値をプリセットと同じ形で書き出す（ビルボードとブレンドは記述子が保存する）
        void SaveModulesToJson(json& parameters) const { emitter_->SaveModulesToJson(parameters); }

        /// @brief モジュールの値を読む
        void LoadModulesFromJson(const json& parameters) { emitter_->LoadModulesFromJson(parameters); }

        // ===== 再生 =====

        /// @brief 最初から再生する（経過時間とバーストを戻す）
        void Play() override { emitter_->Play(); }

        /// @brief 放出だけを止める（生きている粒は寿命まで更新する）
        void Stop() override { emitter_->Stop(); }

        bool IsPlaying() const override { return emitter_->IsPlaying(); }
        const EmitterPlayback& GetPlayback() const override { return emitter_->GetPlayback(); }

        // ===== プリセット =====

        /// @brief プリセットを読み込んで各モジュールへ反映する
        bool LoadPreset(const std::string& filePath);

        /// @brief 今の設定をプリセットとして書き出す
        bool SavePreset(const std::string& filePath);

        ParticlePresetManager& GetPresetManager() { return *presetManager_; }

        // ===== 見た目 =====

        void SetTexture(const std::string& texturePath) override { emitter_->SetTexture(texturePath); }
        Reflection::AssetRefValue GetTextureAsset() const { return emitter_->GetTextureAsset(); }
        void SetTextureAsset(const Reflection::AssetRefValue& value) { emitter_->SetTextureAsset(value); }

        /// @brief 粒に貼るテクスチャ（読み込む前は 0）
        D3D12_GPU_DESCRIPTOR_HANDLE GetTextureHandle() const { return emitter_->GetTextureHandle(); }

        BlendMode GetBlendMode() const override { return emitter_->GetBlendMode(); }
        void SetBlendMode(BlendMode mode) override { emitter_->SetBlendMode(mode); }
        void SetBillboardType(BillboardType type) override { emitter_->SetBillboardType(type); }
        BillboardType GetBillboardType() const override { return emitter_->GetBillboardType(); }

        /// @brief 放出位置（兄弟のトランスフォームのワールド位置）
        Vector3 GetEmitterPosition() const override;

        // ===== モジュール =====

        MainModule& GetMainModule() override { return emitter_->GetMainModule(); }
        EmissionModule& GetEmissionModule() override { return emitter_->GetEmissionModule(); }
        ShapeModule& GetShapeModule() override { return emitter_->GetShapeModule(); }
        VelocityModule& GetVelocityModule() override { return emitter_->GetVelocityModule(); }
        ColorModule& GetColorModule() override { return emitter_->GetColorModule(); }
        ForceModule& GetForceModule() override { return emitter_->GetForceModule(); }
        SizeModule& GetSizeModule() override { return emitter_->GetSizeModule(); }
        RotationModule& GetRotationModule() override { return emitter_->GetRotationModule(); }
        NoiseModule& GetNoiseModule() override { return emitter_->GetNoiseModule(); }
        CollisionModule* GetCollisionModule() override { return emitter_->GetCollisionModule(); }

    protected:
        /// @param emitter 持つ放出元
        explicit ParticleSystemComponentBase(std::unique_ptr<EmitterBase> emitter);

        /// @brief 放出位置を取るトランスフォームが無ければ足す
        /// @return 持ち主（付いていなければ nullptr）
        GameObject* EnsureEmitterTransform();

        /// @brief テクスチャを指していないときにテクスチャの欄へ出す文字
        static std::string DescribeDefaultTexture(const void* instance);

        std::unique_ptr<EmitterBase> emitter_;

    private:
        /// @brief 放出元のワールド行列を持ち主の位置の平行移動にする
        void SyncEmitterTransform();

        std::unique_ptr<ParticlePresetManager> presetManager_;
    };
}
