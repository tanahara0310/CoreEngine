#pragma once

#include "Graphics/Asset/AssetRef.h"
#include "Graphics/Material/ShaderMaterialSlot.h"
#include "Graphics/Render/RenderPassType.h"
#include "Graphics/Texture/TextureManager.h"
#include "Math/MathCore.h"
#include "Particle/Core/EmitterPlayback.h"
#include "Particle/Core/ParticleDrawSettings.h"
#include "Particle/Core/ParticleLifetimeTable.h"
#include "Particle/IParticleSystem.h"
#include "Particle/Modules/ColorModule.h"
#include "Particle/Modules/EmissionModule.h"
#include "Particle/Modules/ForceModule.h"
#include "Particle/Modules/MainModule.h"
#include "Particle/Modules/NoiseModule.h"
#include "Particle/Modules/RotationModule.h"
#include "Particle/Modules/ShapeModule.h"
#include "Particle/Modules/SizeModule.h"
#include "Particle/Modules/VelocityModule.h"
#include "Utility/JsonManager/JsonManager.h"

#include <cstdint>
#include <memory>
#include <string>

namespace CoreEngine
{
    class GraphicsCore;
    class ModelManager;
    class RenderManager;
    struct DrawViewInfo;

    /// @brief 放出元が使うエンジンの仕組み
    struct EmitterServices {
        GraphicsCore* graphics = nullptr;
        RenderManager* renderManager = nullptr;
        ModelManager* models = nullptr;
    };

    /// @brief 粒を出して動かして描く 1 本の放出元（CPU 版と GPU 版の土台）
    /// @details 9 つのモジュール・再生の時間・テクスチャ・ビルボード・ブレンドを持つ。
    ///          経過時間と放出元のワールド行列は持ち主が毎フレーム渡す。
    class EmitterBase : public IParticleSystem
    {
    public:
        ~EmitterBase() override;

        /// @brief 計算する所（CPU か GPU か）
        virtual ParticleBackend GetBackend() const = 0;

        /// @brief バッファとレンダラーを用意し、テクスチャを読み込む
        /// @return 用意できたら true
        virtual bool Initialize(const EmitterServices& services) = 0;

        /// @brief `Initialize()` が済んだか
        bool IsInitialized() const { return initialized_; }

        /// @brief 時間を進めて粒を出し、動かす
        /// @param deltaTime 経過時間（秒。0 なら粒は止まる）
        virtual void Tick(float deltaTime) = 0;

        /// @brief 今のパスのレンダラーで粒を描く（パスの開始はキューを流す側が済ませている）
        virtual void Draw(const DrawViewInfo& view) = 0;

        /// @brief 描くパス
        virtual RenderPassType GetRenderPassType() const = 0;

        /// @brief 生きている粒を全部消す
        virtual void Clear() = 0;

        /// @brief 指定した数の粒をすぐに出す
        virtual void Emit(uint32_t count) = 0;

        /// @brief 生きている粒の数（GPU 版は数フレーム遅れ）
        virtual uint32_t GetAliveCount() const = 0;

        /// @brief 放出が止まり、粒が全部消えたか
        virtual bool IsFinished() const = 0;

        // ===== 置き場所 =====

        /// @brief 放出元のワールド行列を渡す（粒の出る位置・向き・大きさ）
        void SetWorldMatrix(const Matrix4x4& world);

        /// @brief 放出元のワールド行列
        const Matrix4x4& GetWorldMatrix() const { return world_; }

        /// @brief 放出する位置（ワールド行列の平行移動）
        Vector3 GetEmitterPosition() const override;

        // ===== 倍率 =====

        /// @brief 放出の数に掛ける倍率
        void SetCountScale(float scale) { countScale_ = scale; }
        float GetCountScale() const { return countScale_; }

        /// @brief 全部の粒の色に掛ける倍率
        void SetColorScale(const Vector4& scale) { colorScale_ = scale; }
        const Vector4& GetColorScale() const { return colorScale_; }

        // ===== 再生 =====

        void Play() override { playback_.Play(); countRemainder_ = 0.0f; }
        void Stop() override { playback_.Stop(); }
        bool IsPlaying() const override { return playback_.IsPlaying(); }
        const EmitterPlayback& GetPlayback() const override { return playback_; }

        // ===== 見た目 =====

        void SetTexture(const std::string& texturePath) override;
        Reflection::AssetRefValue GetTextureAsset() const { return textureAsset_.GetValue(); }
        void SetTextureAsset(const Reflection::AssetRefValue& value);

        /// @brief 粒に貼るテクスチャ（読み込む前は 0）
        D3D12_GPU_DESCRIPTOR_HANDLE GetTextureHandle() const { return texture_.gpuHandle; }

        void SetBillboardType(BillboardType type) override { billboardType_ = type; }
        BillboardType GetBillboardType() const override { return billboardType_; }
        void SetBlendMode(BlendMode mode) override { blendMode_ = mode; }
        BlendMode GetBlendMode() const override { return blendMode_; }

        /// @brief 板ポリの粒の描き方（連番の絵・柔らかさ・並べ替え・速さの向きに伸ばす倍率・材質へ渡す 2 つの値）
        void SetDrawSettings(const ParticleDrawSettings& settings) { drawSettings_ = settings; }
        const ParticleDrawSettings& GetDrawSettings() const { return drawSettings_; }

        /// @brief 板ポリの粒の材質（`名前.Particle.hlsl` を指す .mat。空ならエンジンの粒のシェーダ）
        Reflection::AssetRefValue GetMaterialAsset() const { return material_.GetAsset(); }
        void SetMaterialAsset(const Reflection::AssetRefValue& value);

        /// @brief 材質の欄（値とテクスチャを差す。指していなければ IsSet() が false）
        ShaderMaterialSlot& GetMaterialSlot() { return material_; }

        // ===== モジュール =====

        MainModule& GetMainModule() override { return *mainModule_; }
        EmissionModule& GetEmissionModule() override { return *emissionModule_; }
        ShapeModule& GetShapeModule() override { return *shapeModule_; }
        VelocityModule& GetVelocityModule() override { return *velocityModule_; }
        ColorModule& GetColorModule() override { return *colorModule_; }
        ForceModule& GetForceModule() override { return *forceModule_; }
        SizeModule& GetSizeModule() override { return *sizeModule_; }
        RotationModule& GetRotationModule() override { return *rotationModule_; }
        NoiseModule& GetNoiseModule() override { return *noiseModule_; }

        const MainModule& GetMainModule() const { return *mainModule_; }

        // ===== 保存 =====

        /// @brief モジュールの値をプリセットと同じ形で書き出す（ビルボードとブレンドは書かない）
        void SaveModulesToJson(json& out) const;

        /// @brief モジュールの値を読む（書かれていないモジュールは触らない）
        void LoadModulesFromJson(const json& data);

    protected:
        EmitterBase();

        /// @brief 用意が済んだ印を付け、指しているテクスチャ（無ければ既定）を読み込む
        void FinishInitialize();

        /// @brief 再生の時間を進め、数の倍率を掛けてこのフレームに出す数を返す
        uint32_t AdvancePlayback(float deltaTime);

        /// @brief 放出元の周期の今の割合（0〜1）
        float GetCycleRatio() const;

        /// @brief 寿命で変わる値の表を、今のモジュールの値で焼き直す（値が変わったときだけ焼く）
        void RefreshLifetimeTable();

        /// @brief ローカルの空間で、前のフレームから今のフレームまでに放出元が動いた分の行列
        /// @param outDelta 動いた分（前のワールド座標から今のワールド座標へ写す行列）
        /// @return ローカルの空間で、前のフレームの行列があれば true
        bool ConsumeLocalDelta(Matrix4x4& outDelta);

        /// @brief ワールド行列の大きさ（3 軸の長さの平均）
        float GetWorldScale() const;

        std::unique_ptr<MainModule> mainModule_;
        std::unique_ptr<EmissionModule> emissionModule_;
        std::unique_ptr<ShapeModule> shapeModule_;
        std::unique_ptr<VelocityModule> velocityModule_;
        std::unique_ptr<ColorModule> colorModule_;
        std::unique_ptr<ForceModule> forceModule_;
        std::unique_ptr<SizeModule> sizeModule_;
        std::unique_ptr<RotationModule> rotationModule_;
        std::unique_ptr<NoiseModule> noiseModule_;

        EmitterPlayback playback_;
        ParticleLifetimeTable lifetimeTable_;
        BillboardType billboardType_ = BillboardType::ViewFacing;
        BlendMode blendMode_ = BlendMode::kBlendModeAdd;
        ParticleDrawSettings drawSettings_;
        ShaderMaterialSlot material_;

        Vector4 colorScale_ = { 1.0f, 1.0f, 1.0f, 1.0f };

    private:
        /// @brief 指しているテクスチャ（無ければ既定）を読み込む（用意の前は何もしない）
        void LoadTexture();

        Matrix4x4 world_ = MathCore::Matrix::Identity();
        Matrix4x4 previousWorld_ = MathCore::Matrix::Identity();
        bool hasPreviousWorld_ = false;

        float countScale_ = 1.0f;
        float countRemainder_ = 0.0f;

        AssetRef<TextureAsset> textureAsset_;
        TextureManager::LoadedTexture texture_{};

        bool initialized_ = false;
    };
}
