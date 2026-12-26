#pragma once

#include "Graphics/Cloth/ClothGpuTypes.h"
#include "Graphics/Cloth/ClothMesh.h"
#include "Graphics/RHI/Resource/GpuResource.h"
#include "Graphics/RHI/Resource/ReadbackRing.h"
#include "Graphics/RootSignature/RootSignatureManager.h"
#include "Graphics/Shader/ShaderBindingContract.h"
#include "Math/Matrix/Matrix4x4.h"
#include "Math/Vector/Vector3.h"
#include "Math/Vector/Vector4.h"

#include <d3d12.h>
#include <wrl.h>

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace CoreEngine
{
    class DeformedVertexBuffers;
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
    };

    /// @brief 布 1 枚の、1 フレーム分の入力
    struct ClothFrameInput {
        uint64_t id = 0;                        ///< 布の番号（同じ番号と同じ形なら、前のフレームの続きを計算する）
        std::shared_ptr<const ClothMesh> mesh;
        ClothSettings settings;
        Vector3 gravity{};                       ///< シーンの重力 [m/s²]（布ごとの倍率を掛ける前）
        Matrix4x4 world{};                       ///< 持ち主のワールド行列
        DeformedVertexBuffers* output = nullptr; ///< 計算した頂点を書く先
        D3D12_GPU_VIRTUAL_ADDRESS sourceVertices = 0; ///< モデルの元の頂点
    };

    /// @brief GPU から読み戻した布 1 枚の形と、伸びの測り
    struct ClothMeasurement {
        uint64_t id = 0;
        std::shared_ptr<const ClothMesh> mesh;
        std::vector<Vector3> positions;  ///< 粒子の位置（ワールド）
        float averageStretch = 0.0f;     ///< 縦横の制約の伸びの平均（0.01 = 1%。縮みは 0 と数える）
        float maxStretch = 0.0f;         ///< いちばん伸びた縦横の制約の伸び
        uint32_t maxStretchParticle = 0; ///< その制約の粒子の番号
        float maxPinError = 0.0f;        ///< 固定した粒子が持ち主の動きからずれた距離の最大 [m]
        uint32_t brokenCount = 0;        ///< 数でない値になって最初の形へ戻した粒子の数の合計
    };

    /// @brief 布の揺れを GPU で計算する
    /// @details 全部の布を 1 組のバッファにつなぎ、フレームを細かい回数に分けて、
    ///          位置を進める → 制約をグループの順に解く → 速度を求める、を繰り返す（XPBD）。
    ///          最後に布ごとに、描く頂点を DeformedVertexBuffers へ書く。
    class ClothSimulation {
    public:
        /// @brief 計算のパイプラインを作る
        bool Initialize(GraphicsCore* graphics, ShaderProgramCache* shaderPrograms);
        bool IsInitialized() const { return isInitialized_; }

        /// @brief 布を 1 フレーム分進め、頂点を書く
        /// @param frameNumber 同じフレームで 2 回進めないための番号
        /// @param inputs 今あるすべての布。前のフレームにあって今回無い布は忘れる
        /// @param deltaSeconds 進める時間 [s]。0 なら進めず、動きが止まったことだけを頂点へ書く
        void Simulate(ID3D12GraphicsCommandList* cmdList, uint64_t frameNumber,
            std::span<const ClothFrameInput> inputs, float deltaSeconds);

        /// @brief 計算中の布があるか
        bool HasCloths() const { return !cloths_.empty(); }

        /// @brief 布の形の読み戻しを頼む（最後に頼んでからしばらくの間、毎フレーム読み戻す）
        void RequestMeasurement();

        /// @brief 最後に読み戻した全部の布の形（数フレーム前のもの）
        const std::vector<ClothMeasurement>& GetMeasurements() const { return measurements_; }
        /// @brief 番号で引く（まだ読み戻していなければ nullptr）
        const ClothMeasurement* FindMeasurement(uint64_t id) const;

    private:
        /// @brief シェーダの段
        enum StageIndex : size_t { kBegin, kPredict, kSolve, kSolveOverflow, kFinish, kWriteVertices, kStageCount };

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

        struct Cloth {
            uint64_t id = 0;
            std::shared_ptr<const ClothMesh> mesh;
            uint32_t particleBegin = 0;
            uint32_t vertexBegin = 0;
            Matrix4x4 world{};             ///< 最後に計算したときの持ち主のワールド行列
            ClothGpu::Instance constants{};
            float gustPhase = 0.0f;        ///< 突風の揺らぎの位相 [rad]
            bool hasState = false;         ///< 前のフレームの続きがあるか
            bool needsSettle = false;      ///< 止まったことを、まだ頂点へ書いていないか
        };

        struct Buffers {
            GpuResource particles;
            GpuResource triangles;
            GpuResource constraints;
            GpuResource vertices;
            std::array<GpuResource, 2> positions; ///< 回ごとに「始めの位置」と「解いている位置」を入れ替える
            GpuResource velocities;
            GpuResource overflow;
            GpuResource counters;
        };

        /// @brief 読み戻した枠の中身
        struct MeasuredFrame {
            struct Entry {
                uint64_t id = 0;
                std::shared_ptr<const ClothMesh> mesh;
                uint32_t particleBegin = 0;
                Matrix4x4 world{};
            };
            std::vector<Entry> cloths;
            uint32_t particleCount = 0;
        };

        bool CreateStage(StageIndex index, ShaderProgramCache& shaderPrograms);
        bool Matches(std::span<const ClothFrameInput> inputs) const;
        /// @brief 布の組が変わったとき、全部の布をつないだバッファを作り直す（続きのある布の位置と速度は写す）
        void Rebuild(ID3D12GraphicsCommandList* cmdList, std::span<const ClothFrameInput> inputs);
        void ReleaseBuffers(Buffers& buffers);
        void UpdateConstants(Cloth& cloth, const ClothFrameInput& input, float deltaSeconds) const;
        void RunSubsteps(ID3D12GraphicsCommandList* cmdList, float deltaSeconds);
        void WriteVertices(ID3D12GraphicsCommandList* cmdList, std::span<const ClothFrameInput> inputs, bool moved);
        /// @brief 段のパイプラインと、段が使うバッファを差す
        ShaderBinder BindStage(ID3D12GraphicsCommandList* cmdList, StageIndex index);
        void Dispatch(ID3D12GraphicsCommandList* cmdList, ShaderBinder& binder, StageIndex index,
            const ClothGpu::PassConstants& constants) const;
        void CopyForMeasurement(ID3D12GraphicsCommandList* cmdList);
        void CollectMeasurements();
        static ClothMeasurement Measure(const MeasuredFrame::Entry& entry, const Vector4* positions);

        GraphicsCore* graphics_ = nullptr;
        bool isInitialized_ = false;
        std::array<Stage, kStageCount> stages_;

        std::vector<Cloth> cloths_;
        Buffers buffers_;
        std::vector<Range> groups_; ///< 全部の布をまたいだグループ
        Range overflowConstraints_; ///< どのグループにも入らない制約
        uint32_t particleCount_ = 0;
        size_t startIndex_ = 0;     ///< buffers_.positions のうち、今の位置が入っている方
        D3D12_GPU_VIRTUAL_ADDRESS instances_ = 0; ///< このフレームの布ごとの値

        uint64_t lastFrameNumber_ = UINT64_MAX;
        float turbulenceTravel_ = 0.0f; ///< 風の乱れの模様が流れた距離 [m]

        ReadbackRing<MeasuredFrame> readback_;
        size_t readbackBytes_ = 0;
        uint32_t measureFrames_ = 0; ///< 読み戻しを続ける残りのフレーム数
        std::vector<ClothMeasurement> measurements_;
    };
}
