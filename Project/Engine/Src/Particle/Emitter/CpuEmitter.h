#pragma once

#include "Particle/Core/Particle.h"
#include "Particle/Core/ParticleEvents.h"
#include "Particle/Emitter/EmitterBase.h"
#include "Particle/Modules/CollisionModule.h"

#include <d3d12.h>
#include <memory>
#include <string>
#include <vector>

namespace CoreEngine
{
    class BaseParticleRenderer;
    class Model;
    class ModelResource;
    class ParticleEmitter;
    class ParticleRenderDataBuilder;
    class ParticleResourceManager;
    class ParticleUpdater;

    /// @brief CPU で粒を出して動かす放出元
    /// @details モデルを指すと、板ポリの代わりにそのモデルを粒として描く。
    class CpuEmitter : public EmitterBase
    {
    public:
        /// @brief インスタンスバッファの容量（生存数の上限はメインモジュールの最大数でさらに絞る）
        static constexpr uint32_t kNumMaxInstance = 1028;

        /// @brief 稼働統計（インスペクタに出す）
        struct Statistics {
            uint32_t totalParticlesCreated = 0;
            uint32_t totalParticlesDestroyed = 0;
            uint32_t peakParticleCount = 0;
            float systemRuntime = 0.0f;
        };

        CpuEmitter();
        ~CpuEmitter() override;

        ParticleBackend GetBackend() const override { return ParticleBackend::CPU; }

        bool Initialize(const EmitterServices& services) override;
        void Tick(float deltaTime) override;
        void Draw(const DrawViewInfo& view) override;

        /// @brief モデルを指していればモデルの粒のパス、でなければ板ポリの粒のパス
        RenderPassType GetRenderPassType() const override;

        void Clear() override;
        void Emit(uint32_t count) override;
        uint32_t GetAliveCount() const override { return static_cast<uint32_t>(particles_.size()); }
        bool IsFinished() const override;

        CollisionModule* GetCollisionModule() override { return collisionModule_.get(); }

        // ===== 出来事 =====

        /// @brief 指した位置から粒を出す（向きと大きさは放出元の行列のまま。速さに velocity を足す）
        void EmitAt(uint32_t count, const Vector3& position, const Vector3& velocity);

        /// @brief 1 秒の数とバーストでは出さず、EmitAt と Emit でだけ出すか
        void SetEventOnly(bool eventOnly) { eventOnly_ = eventOnly; }
        bool IsEventOnly() const { return eventOnly_; }

        /// @brief 消えた粒・床に当たった粒の位置と速さを記録するか
        void SetEventRecording(bool deaths, bool floorHits);

        /// @brief 前の Tick で消えた粒の位置と速さ
        const std::vector<ParticleEventRecord>& GetDeathEvents() const { return deathEvents_; }

        /// @brief 前の Tick で床に当たった粒の位置と速さ
        const std::vector<ParticleEventRecord>& GetFloorHitEvents() const { return floorHitEvents_; }

        // ===== リボン =====

        /// @brief 粒を生まれた順につないだ帯として描くか（モデルの粒は帯にしない）
        bool IsRibbon() const;

        /// @brief 描くインスタンスの数（リボンは点の間の区間の数）
        uint32_t GetDrawInstanceCount() const;

        // ===== 放出形状の線 =====

        /// @brief 放出形状の線を描くか（デバッグ版だけ描く）
        void SetDrawShapeEnabled(bool enabled) { drawShape_ = enabled; }

        // ===== モデル =====

        /// @brief 粒として描くモデルをパスかファイル名で指す（空なら板ポリに戻す）
        void SetModel(const std::string& modelPath);

        Reflection::AssetRefValue GetModelAsset() const { return modelAsset_.GetValue(); }
        void SetModelAsset(const Reflection::AssetRefValue& value);

        /// @brief 粒として描くモデル（板ポリなら nullptr）
        ModelResource* GetModelResource() const;

        /// @brief モデルを粒として描くか
        bool IsModelParticle() const { return GetModelResource() != nullptr; }

        // ===== レンダラーが読む値 =====

        uint32_t GetInstanceCount() const { return instanceCount_; }
        D3D12_GPU_DESCRIPTOR_HANDLE GetInstancingSrvHandleGPU() const;

        /// @brief 生存中の粒のワールド行列を書き出す（モデルの粒だけ。レイトレーシングに使う）
        /// @return 書き出した数
        uint32_t CollectWorldMatrices(Matrix4x4* outMatrices, uint32_t maxCount) const;

        // ===== 統計 =====

        /// @brief 生存数の上限（メインモジュールの最大数とバッファ容量の小さい方）
        uint32_t GetMaxParticleCount() const;

        const Statistics& GetStatistics() const { return statistics_; }
        void ResetStatistics() { statistics_ = Statistics{}; }

    private:
        /// @brief 指しているモデルを読み込む（無ければ外す）
        void LoadModel();

        /// @brief 行列 world の位置・向き・大きさで粒を出す
        void EmitWithMatrix(uint32_t count, const Matrix4x4& world);

        /// @brief 行列で、新しく出した粒を放出元の向きと大きさへ置く
        /// @param first 新しく出した粒の先頭の番号
        void PlaceNewParticles(size_t first, const Matrix4x4& world);

        /// @brief 新しく出した粒を、前のフレームの放出元から今の放出元までの間へ並べる（位置は前の動きからつながる曲線・幅の向き・年齢）
        /// @param position 今の放出元の位置
        /// @param side 今の放出元の Y 軸
        void SpreadAlongMove(size_t first, const Vector3& position, const Vector3& side, float deltaTime);

        std::unique_ptr<CollisionModule> collisionModule_;

        std::unique_ptr<ParticleEmitter> particleEmitter_;
        std::unique_ptr<ParticleUpdater> particleUpdater_;
        std::unique_ptr<ParticleRenderDataBuilder> renderDataBuilder_;
        std::unique_ptr<ParticleResourceManager> resourceManager_;

        BaseParticleRenderer* billboardRenderer_ = nullptr;
        BaseParticleRenderer* modelRenderer_ = nullptr;
        RenderManager* renderManager_ = nullptr;
        ModelManager* models_ = nullptr;

        std::vector<Particle> particles_;
        std::vector<uint32_t> drawOrder_;  ///< 遠い順に並べた粒の番号（並べ替えるときだけ使う）
        uint32_t instanceCount_ = 0;
        bool ribbonDrawn_ = false;         ///< 描画データをリボンの点で作ったか

        bool eventOnly_ = false;
        bool recordDeaths_ = false;
        bool recordFloorHits_ = false;
        std::vector<ParticleEventRecord> deathEvents_;
        std::vector<ParticleEventRecord> floorHitEvents_;

        Vector3 lastEmitterPosition_ = { 0.0f, 0.0f, 0.0f };
        Vector3 lastEmitterMove_ = { 0.0f, 0.0f, 0.0f }; ///< 前のフレームに放出元が動いた量
        Vector3 lastEmitterSide_ = { 0.0f, 1.0f, 0.0f }; ///< 前のフレームの放出元の Y 軸
        bool hasLastEmitterPosition_ = false;

        AssetRef<ModelAsset> modelAsset_;
        std::unique_ptr<Model> model_;

        Statistics statistics_;
        bool drawShape_ = true;
    };
}
