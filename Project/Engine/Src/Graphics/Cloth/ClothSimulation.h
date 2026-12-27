#pragma once

#include "Collision/CollisionLayer.h"
#include "Graphics/Cloth/ClothColliderCollector.h"
#include "Graphics/Cloth/ClothGpuTypes.h"
#include "Graphics/Cloth/ClothMeasurement.h"
#include "Graphics/Cloth/ClothMesh.h"
#include "Graphics/Cloth/ClothScheduler.h"
#include "Graphics/RHI/Resource/GpuResource.h"
#include "Graphics/RHI/Resource/ReadbackRing.h"
#include "Graphics/RootSignature/RootSignatureManager.h"
#include "Graphics/Shader/ShaderBindingContract.h"
#include "Math/Geometry/Shapes.h"
#include "Math/Matrix/Matrix4x4.h"
#include "Math/Vector/Vector3.h"

#include <d3d12.h>
#include <wrl.h>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace CoreEngine
{
    class CollisionWorld;
    class DeformedVertexBuffers;
    class GameObject;
    class GraphicsCore;
    class ShaderBinder;
    class ShaderProgramCache;

    /// @brief 布 1 枚の動き方
    struct ClothSettings {
        float density = 0.2f;      ///< 重さ [kg/m²]
        float stretchiness = 0.0f; ///< 伸びやすさ（0 で伸びない・1 でゴム）
        float stiffness = 0.2f;    ///< 曲がりにくさ（0 で絹・1 で革）
        float damping = 0.4f;      ///< 揺れの収まる速さ [1/s]
        float windScale = 0.4f;    ///< シーンの風の速さに掛ける倍率
        float inertia = 1.0f;      ///< 持ち主の動きに遅れる量（0 で持ち主に付いたまま運ばれる）
        float gravityScale = 1.0f; ///< 重力の倍率
        float thickness = 0.01f;   ///< 当たる物の表面から浮かせる距離 [m]
        float friction = 0.3f;     ///< 当たった物の上での滑りにくさ
        float clothGap = 0.0f;     ///< ほかの布と、自分の折り重なりから離れる距離 [m]（0 で、すり抜ける）
        float maxDistance = 0.0f;  ///< 骨と持ち主の動きだけで決まる位置から離れてよい距離の上限 [m]（0 で制限なし）
        float insideDistance = 0.15f; ///< その位置の面より裏へ入ってよい距離 [m]（骨で動くモデルだけ）
    };

    /// @brief 1 点から外へ布を吹き飛ばす力
    struct ClothImpulse {
        Vector3 center{};    ///< 中心（ワールド）
        float radius = 0.0f; ///< 届く距離 [m]
        float speed = 0.0f;  ///< 中心で足す速さ [m/s]（届く距離の端で 0 になる。負なら吸い寄せる）
    };

    /// @brief 布 1 枚の、1 フレーム分の入力
    struct ClothFrameInput {
        uint64_t id = 0;                        ///< 布の番号（同じ番号と同じ形なら、前のフレームの続きを計算する）
        std::shared_ptr<const ClothMesh> mesh;
        ClothSettings settings;
        ClothRate rate = ClothRate::Full;        ///< 計算の細かさ（続きの無い布には Rest を渡さない）
        float motionScale = 1.0f;                ///< 動ける距離に掛ける倍率（骨で動くモデルだけ。0 で骨だけの形になる）
        Vector3 gravity{};                       ///< シーンの重力 [m/s²]（布ごとの倍率を掛ける前）
        Matrix4x4 world{};                       ///< 持ち主のワールド行列
        const GameObject* owner = nullptr;       ///< 持ち主（自分に付いたコライダーには当たらない）
        const GameObject* character = nullptr;   ///< 布を身に着けたキャラクター（移動用のコライダーには当たらない。いなければ nullptr）
        CollisionLayer layer = CollisionLayer::Default; ///< 当たる相手を決めるレイヤー
        DeformedVertexBuffers* output = nullptr; ///< 計算した頂点を書く先
        D3D12_GPU_VIRTUAL_ADDRESS sourceVertices = 0; ///< モデルの元の頂点
        D3D12_GPU_VIRTUAL_ADDRESS skinnedVertices = 0; ///< このフレームの骨の動きで変形した頂点（骨で動かないモデルは 0）
        bool resetShape = false;                 ///< 前のフレームの続きをやめて、最初の形から始めるか
        std::vector<ClothImpulse> impulses;      ///< このフレームに布が受ける、吹き飛ばす力（休む布には効かない）
    };

    /// @brief 布の揺れを GPU で計算する
    /// @details 全部の布を 1 組のバッファにつなぎ、フレームを細かい回数に分けて、
    ///          位置を進める → 制約をグループの順に解く → 当たる物の外へ押し出して速度を求める、を繰り返す（XPBD）。
    ///          粒子と制約は 64 個までのブロックに分け、このフレームに進める布のブロックだけを処理する。
    ///          最後に布ごとに、描く頂点を DeformedVertexBuffers へ書く。粗い布では、頂点を粒子の面に付いて行かせる。
    class ClothSimulation {
    public:
        /// @brief 計算のパイプラインを作る
        bool Initialize(GraphicsCore* graphics, ShaderProgramCache* shaderPrograms);
        bool IsInitialized() const { return isInitialized_; }

        /// @brief 布を 1 フレーム分進め、頂点を書く
        /// @param frameNumber 同じフレームで 2 回進めないための番号
        /// @param inputs 今あるすべての布。前のフレームにあって今回無い布は忘れる
        /// @param bodies 布に当たる体
        /// @param world 布が当たるコライダーのある世界（無ければコライダーには当たらない）
        /// @param deltaSeconds 進める時間 [s]。0 なら進めず、動きが止まったことだけを頂点へ書く
        void Simulate(ID3D12GraphicsCommandList* cmdList, uint64_t frameNumber,
            std::span<const ClothFrameInput> inputs, std::span<const ClothBodyInput> bodies,
            const CollisionWorld* world, float deltaSeconds);

        /// @brief 計算中の布があるか
        bool HasCloths() const { return !cloths_.empty(); }

        /// @brief 布の形の読み戻しを頼む（最後に頼んでからしばらくの間、毎フレーム読み戻す）
        void RequestMeasurement();

        /// @brief 最後に読み戻した全部の布の形（数フレーム前のもの）
        const std::vector<ClothMeasurement>& GetMeasurements() const { return measurements_; }
        /// @brief 番号で引く（まだ読み戻していなければ nullptr）
        const ClothMeasurement* FindMeasurement(uint64_t id) const;

        /// @brief 前のフレームからの続き
        struct Progress {
            ClothRate rate = ClothRate::Full; ///< 今の計算の細かさ
            float seconds = 0.0f;             ///< これまでに進めた時間の合計 [s]
        };
        /// @brief 布の、前のフレームからの続き（無ければ値なし）
        std::optional<Progress> FindProgress(const ClothFrameInput& input) const;
        /// @brief 布が動きうる範囲（ワールド。GPU で測った数フレーム前の値から見積もる。続きが無ければ無効な箱）
        BoundingBox FindReach(const ClothFrameInput& input) const;

        /// @brief 最後の計算で布が当たった球・カプセル・箱（全部の布の分）
        std::span<const ClothGpu::Collider> GetColliders() const { return colliders_; }
        /// @brief 最後の計算で布が当たった三角形（全部の布の分）
        std::span<const ClothGpu::CollisionTriangle> GetCollisionTriangles() const { return collisionTriangles_; }

    private:
        /// @brief シェーダの段
        enum StageIndex : size_t {
            kTarget, kBegin, kNear, kPredict, kSolve, kSolveOverflow, kFinish, kBounds, kWriteVertices,
            kNormals, kWriteFollowers, kClearGrid, kFillGrid, kNearCloth, kAgreeSides, kSeparate, kStageCount
        };

        struct Stage {
            RootSignatureManager rootSignature;
            Microsoft::WRL::ComPtr<ID3D12PipelineState> pipeline;
            BindingTable bindings;
        };

        /// @brief 連続した要素の範囲
        struct Range {
            uint32_t begin = 0;
            uint32_t count = 0;
        };

        /// @brief 細かく分けた 1 回で処理するブロック（毎回進める布が先で、半分の回数で進める布が後ろ）
        struct StepRange {
            Range all;
            uint32_t fullCount = 0; ///< 毎回進める布だけの数
        };

        /// @brief 布が 1 フレームに受けた、吹き飛ばす力の合計
        struct Push {
            double seconds = 0.0; ///< 受けた時刻（simulatedSeconds_）
            float speed = 0.0f;   ///< 粒子に足す速さの上限 [m/s]
        };

        /// @brief 布がある範囲（GPU で測った、数フレーム前のもの）
        struct Extent {
            BoundingBox box;       ///< 粒子を囲む箱（ワールド）
            float speed = 0.0f;    ///< いちばん速い粒子の速さ [m/s]
            Matrix4x4 world{};     ///< 測ったときの持ち主のワールド行列
            double seconds = 0.0;  ///< 測ったときの時刻（simulatedSeconds_）
            uint32_t version = 0;  ///< 布を置き直すたびに進む番号（置き直す前に測った値を捨てるため）
            std::vector<Push> pushes; ///< 測った後に受けた、吹き飛ばす力
        };

        struct Cloth {
            uint64_t id = 0;
            std::shared_ptr<const ClothMesh> mesh;
            uint32_t particleBegin = 0;
            uint32_t constraintBegin = 0;
            uint32_t vertexBegin = 0;
            uint32_t followerBegin = 0;
            Range particleBlocks;          ///< このフレームに処理する粒子のブロック（進めなければ空）
            ClothRate rate = ClothRate::Full; ///< 計算の細かさ（Rest の間は、最後の形のまま持ち主と一緒に動く）
            bool isActive = false;         ///< このフレームに処理するか
            Matrix4x4 world{};             ///< 最後に計算したときの持ち主のワールド行列
            ClothGpu::Instance constants{};
            float gustPhase = 0.0f;        ///< 突風の揺らぎの位相 [rad]
            bool hasState = false;         ///< 前のフレームの続きがあるか
            bool hasWritten = false;       ///< 頂点を書いたことがあるか
            bool hasFollowerHistory = false; ///< 付いて行く頂点の、前に書いた位置があるか
            float steppedSeconds = 0.0f;   ///< これまでに進めた時間の合計 [s]
            Vector3 ownerVelocity{};       ///< 布へ伝えた持ち主の速度 [m/s]
            float ownerSpin = 0.0f;        ///< 布へ伝えた持ち主の回る速さ [rad/s]
            bool needsSettle = false;      ///< 止まったことを、まだ頂点へ書いていないか
            Extent extent;
            ClothColliderCollector collector;
            bool warnedTriangles = false;  ///< 三角形が多すぎることをもうログに出したか
        };

        struct Buffers {
            GpuResource particles;
            GpuResource triangles;
            GpuResource constraints;
            GpuResource vertices;
            GpuResource followers;
            std::array<GpuResource, 2> positions; ///< 回ごとに「始めの位置」と「解いている位置」を入れ替える（フレームの間は 0 番が今の位置）
            GpuResource velocities;
            GpuResource targets;        ///< 粒子が付いていく先
            GpuResource previousLocals; ///< 1 フレーム前の粒子の位置（モデルのローカル座標）
            GpuResource normals;        ///< 粒子の法線（粗い布だけ書く）
            GpuResource followerPositions; ///< 付いて行く頂点の、最後に書いた位置（モデルのローカル座標）
            GpuResource overflow;
            GpuResource counters;
            GpuResource blocks;             ///< スレッドグループごとに処理する範囲（進める布が変わったときだけ書き換える）
            GpuResource instances;          ///< 布ごとの値（毎フレーム書き換える）
            GpuResource impulses;           ///< 布を吹き飛ばす力（毎フレーム書き換える）
            GpuResource colliders;          ///< 布が当たる球・カプセル・箱（毎フレーム書き換える）
            GpuResource collisionTriangles; ///< 布が当たる三角形（変わったときだけ書き換える）
            GpuResource nearTriangles;      ///< 粒子ごとの、近くの三角形の番号
            GpuResource gridHeads;     ///< 近くの布を探す格子の、マスごとの最初の粒子
            GpuResource gridNodes;     ///< 近くの布を探す格子に入れた粒子
            GpuResource nearParticles; ///< 粒子ごとの、近くの布の面
            GpuResource separations;   ///< 粒子ごとの、近くの布から離れる動き
            GpuResource bounds;      ///< 布ごとの、粒子を囲む箱
            GpuResource boundsClear; ///< bounds の始めの値
        };

        /// @brief 読み戻した枠の中身
        struct MeasuredFrame {
            std::vector<ClothMeasurementSource> cloths;
            uint32_t particleCount = 0;
        };

        /// @brief 読み戻した布の範囲の枠の中身
        struct BoundsFrame {
            struct Entry {
                uint64_t id = 0;
                uint32_t version = 0;
                Matrix4x4 world{};
            };
            std::vector<Entry> cloths;
            double seconds = 0.0;
        };

        bool CreateStage(StageIndex index, ShaderProgramCache& shaderPrograms);
        bool Matches(std::span<const ClothFrameInput> inputs) const;
        /// @brief input の、前のフレームの続き（無ければ nullptr）
        const Cloth* FindState(const ClothFrameInput& input) const;
        /// @brief 布の組が変わったとき、全部の布をつないだバッファを作り直す（続きのある布の位置と速度は写す）
        void Rebuild(ID3D12GraphicsCommandList* cmdList, std::span<const ClothFrameInput> inputs);
        void ReleaseBuffers(Buffers& buffers);
        /// @brief このフレームに進める布の粒子と制約を、ブロックに分ける
        /// @return ブロックの中身が変わったら true
        bool UpdateBlocks();
        /// @brief 進める布ごとに近くの当たる物を集め、布の値へ始まりと数を書く
        /// @return collisionTriangles_ の中身が変わったら true
        bool GatherColliders(std::span<const ClothFrameInput> inputs, std::span<const ClothBodyInput> bodies,
            const CollisionWorld* world);
        /// @brief 布が、測ったときから今のフレームの終わりまでに動きうる範囲
        BoundingBox EstimateReach(const Extent& extent, const ClothFrameInput& input) const;
        void UpdateConstants(Cloth& cloth, const ClothFrameInput& input, float deltaSeconds) const;
        /// @brief 布が受ける、吹き飛ばす力を GPU へ渡す一覧に足す
        void QueueImpulses(Cloth& cloth, const ClothFrameInput& input);
        /// @brief 布を進めずに休ませる
        void Rest(Cloth& cloth, const ClothFrameInput& input) const;
        /// @brief 粒子が付いていく先を求める
        void UpdateTargets(ID3D12GraphicsCommandList* cmdList, std::span<const ClothFrameInput> inputs);
        /// @brief 進める布を、細かく分けた回数だけ進める
        void Step(ID3D12GraphicsCommandList* cmdList, float deltaSeconds);
        /// @brief 近くの布を探す格子の、表の大きさ（2 の累乗）
        uint32_t GetGridSize() const;
        /// @brief 進める布の中に、ほかの布から離れる布があるか
        bool HasSeparation() const;
        /// @brief ほかの布から離れる布の、近くの面を選ぶ
        void FindNearCloth(ID3D12GraphicsCommandList* cmdList, float deltaSeconds);
        void WriteVertices(ID3D12GraphicsCommandList* cmdList, std::span<const ClothFrameInput> inputs, bool advance);
        /// @brief 頂点が粒子の面に付いて行く布があるか
        bool HasFollowers() const;
        /// @brief 頂点が面に付いて行く布の、粒子の法線を求める
        void UpdateNormals(ID3D12GraphicsCommandList* cmdList);
        /// @brief 段のパイプラインと、段が使うバッファを差す
        /// @param startIndex buffers_.positions のうち、回の始めの位置が入っている方
        ShaderBinder BindStage(ID3D12GraphicsCommandList* cmdList, StageIndex index, size_t startIndex = 0);
        /// @brief ブロックごとに処理する段を動かす（constants の begin と count は blocks で決まる）
        void DispatchBlocks(ID3D12GraphicsCommandList* cmdList, ShaderBinder& binder, StageIndex index,
            const Range& blocks, ClothGpu::PassConstants constants = {}) const;
        /// @brief 連続した要素を処理する段を動かす
        void DispatchElements(ID3D12GraphicsCommandList* cmdList, ShaderBinder& binder, StageIndex index,
            const ClothGpu::PassConstants& constants) const;
        /// @brief 布ごとの粒子を囲む箱を求め、読み戻しを頼む
        void MeasureBounds(ID3D12GraphicsCommandList* cmdList);
        void CollectBounds();
        void CopyForMeasurement(ID3D12GraphicsCommandList* cmdList);
        void CollectMeasurements();

        GraphicsCore* graphics_ = nullptr;
        bool isInitialized_ = false;
        std::array<Stage, kStageCount> stages_;

        std::vector<Cloth> cloths_;
        Buffers buffers_;
        uint32_t particleCount_ = 0;
        std::vector<ClothGpu::Block> blocks_;
        std::vector<ClothRate> blockRates_; ///< blocks_ を作ったときの、布ごとの細かさ
        StepRange particleBlocks_;
        std::vector<StepRange> groupBlocks_; ///< 制約のグループごと
        StepRange overflowBlocks_;           ///< どのグループにも入らない制約

        ClothColliderCandidates candidates_;
        std::vector<ClothGpu::Impulse> impulses_;
        std::vector<ClothGpu::Collider> colliders_;
        std::vector<ClothGpu::CollisionTriangle> collisionTriangles_;

        uint64_t lastFrameNumber_ = UINT64_MAX;
        double simulatedSeconds_ = 0.0; ///< これまでに進めた時間の合計 [s]
        bool hasSides_ = false;         ///< 前のフレームで、ほかの布のどちら側に居るかを決めたか
        float turbulenceTravel_ = 0.0f; ///< 風の乱れの模様が流れた距離 [m]

        ReadbackRing<BoundsFrame> boundsReadback_;
        size_t boundsReadbackBytes_ = 0;
        ReadbackRing<MeasuredFrame> readback_;
        size_t readbackBytes_ = 0;
        uint32_t measureFrames_ = 0; ///< 読み戻しを続ける残りのフレーム数
        std::vector<ClothMeasurement> measurements_;
    };
}
