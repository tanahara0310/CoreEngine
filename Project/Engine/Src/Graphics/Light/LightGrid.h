#pragma once

#include "Graphics/Pipeline/ComputePass.h"
#include "Graphics/RHI/Resource/GpuStructuredBuffer.h"
#include "Graphics/RHI/Resource/PerFrameStructuredBuffer.h"
#include "LightData.h"
#include "Math/MathCore.h"

#include <cstdint>
#include <d3d12.h>
#include <span>
#include <vector>

namespace CoreEngine
{
    class GraphicsCore;
    class ShaderProgramCache;
    struct ViewInfo;

    /// @brief 空間を升に分け、升ごとに届く点光源・スポット・エリアを印で持つ格子
    /// @details 画面用（画面の升 × 奥行きの段）と、まわり用（カメラを囲む立方体を外側ほど粗く重ねた物）の 2 組を、
    ///          毎フレーム GPU で作る。シェーダは Include/Lighting/LightGrid.hlsli で引く。
    class LightGrid
    {
    public:
        // Include/Lighting/LightGrid.hlsli と同じ値
        static constexpr uint32_t kMaxLights = 1024;             ///< 1 組の格子に入るライトの数の上限
        static constexpr uint32_t kCellStride = kMaxLights / 32 + 1; ///< 升 1 つの語の数
        static constexpr uint32_t kWorldSize = 16;               ///< まわり用の 1 辺の升の数
        static constexpr uint32_t kWorldLevels = 6;              ///< まわり用の段の数
        static constexpr float kWorldCellSize = 2.0f;            ///< まわり用のいちばん細かい段の升の 1 辺 [m]

        /// @brief シェーダが引く格子 1 組
        struct Set {
            uint32_t lightCount = 0;            ///< 入っているライトの数（0 なら格子を読まない）
            D3D12_GPU_DESCRIPTOR_HANDLE list{};  ///< 入っているライトの、表の行の番号
            D3D12_GPU_DESCRIPTOR_HANDLE cells{}; ///< 升ごとの、届くライトの印
        };

        /// @brief 置き場を作る（計算シェーダは、ライトが初めて届いたフレームに作る）
        void Initialize(GraphicsCore& graphics, ShaderProgramCache* shaderPrograms);

        /// @brief このフレームの 2 組の格子を作る
        /// @param width 描画の幅 [画素]
        /// @param height 描画の高さ [画素]
        /// @param lights 点光源・スポット・エリアの表
        void Build(ID3D12GraphicsCommandList* cmdList, const ViewInfo& view, uint32_t width, uint32_t height,
            std::span<const LocalLightData> lights);

        /// @brief このフレームは格子を使わない
        void Clear();

        const Set& GetScreen() const { return screen_.set; }
        const Set& GetWorld() const { return world_.set; }

        /// @brief まわり用の格子の中心
        const Vector3& GetWorldCenter() const { return worldCenter_; }

        /// @brief 画面用の格子の引き方（平行光源の数は 0）
        const LightCounts& GetScreenConstants() const { return screenConstants_; }

    private:
        /// @brief ライト 1 灯の光が届く範囲（LightGridBuild.hlsli の LightGridBounds と一致）
        struct Bounds {
            Vector3 center;
            float radius;
            Vector3 direction;
            float cosOuter;
            float sinOuter;
            uint32_t type;
            Vector2 padding;
        };

        /// @brief LightGridBuild.hlsli の LightGridBuildConstants
        struct BuildConstants {
            uint32_t gridSize[3];
            uint32_t lightCount;
            Vector2 tileToNdc;
            float sliceScale;
            float sliceBias;
            Vector4 projection0;
            Vector4 projection1;
            float farthest;
            float padding[3];
        };

        static constexpr Cb::Field kBoundsFields[] = {
            CB_FIELD(Bounds, center), CB_FIELD(Bounds, radius), CB_FIELD(Bounds, direction), CB_FIELD(Bounds, cosOuter),
            CB_FIELD(Bounds, sinOuter), CB_FIELD(Bounds, type), CB_FIELD(Bounds, padding),
        };
        CB_VERIFY_STRIDE(Bounds, kBoundsFields);

        static constexpr Cb::Field kBuildConstantsFields[] = {
            CB_FIELD(BuildConstants, gridSize), CB_FIELD(BuildConstants, lightCount), CB_FIELD(BuildConstants, tileToNdc),
            CB_FIELD(BuildConstants, sliceScale), CB_FIELD(BuildConstants, sliceBias), CB_FIELD(BuildConstants, projection0),
            CB_FIELD(BuildConstants, projection1), CB_FIELD(BuildConstants, farthest), CB_FIELD(BuildConstants, padding),
        };
        CB_VERIFY_LAYOUT(BuildConstants, kBuildConstantsFields);
        CB_BIND_HLSL(BuildConstants, kBuildConstantsFields, "gLightGridBuild");

        /// @brief 格子に入れるライトの候補
        struct Candidate {
            uint32_t row;
            float priority; ///< 小さいほど先に入れる
        };

        /// @brief 格子 1 組の置き場
        struct Storage {
            Set set;
            ComputePass pass;
            PerFrameStructuredBuffer<uint32_t> list;
            PerFrameStructuredBuffer<Bounds> bounds;
            GpuStructuredBuffer cells;
            uint32_t cellCapacity = 0;
            std::vector<Candidate> candidates;
            bool hasWarnedOverflow = false; ///< 上限を超えたことを知らせたか
        };

        bool EnsurePipelines();
        bool EnsureCells(Storage& storage, uint32_t cellCount, const char* debugName);

        /// @brief 候補が上限を超えたら遠い物から外し、行の番号の順に並べる
        void LimitCandidates(Storage& storage, const char* gridName);

        /// @brief 候補の番号の列と範囲を置き、升の印を書く計算を起動する
        /// @param toGrid ワールドの座標から格子の座標への行列
        void Dispatch(ID3D12GraphicsCommandList* cmdList, Storage& storage, BuildConstants constants,
            const Matrix4x4& toGrid, std::span<const LocalLightData> lights);

        GraphicsCore* graphics_ = nullptr;
        ShaderProgramCache* shaderPrograms_ = nullptr;
        Storage screen_;
        Storage world_;
        Vector3 worldCenter_{};
        LightCounts screenConstants_{};
        std::vector<uint32_t> rows_;
        std::vector<Bounds> bounds_;
        bool pipelinesReady_ = false;
        bool pipelinesFailed_ = false;
    };
}
