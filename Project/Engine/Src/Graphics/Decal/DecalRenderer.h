#pragma once

#include "Graphics/Decal/DecalGpuTypes.h"
#include "Graphics/Pipeline/ComputePass.h"
#include "Graphics/RHI/Resource/GpuStructuredBuffer.h"
#include "Graphics/RHI/Resource/PerFrameStructuredBuffer.h"
#include "Math/MathCore.h"

#include <cstdint>
#include <d3d12.h>
#include <optional>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>
#include <wrl.h>

namespace CoreEngine
{
    class GraphicsCore;
    class ShaderProgramCache;
    struct DecalLook;
    struct ViewInfo;

    /// @brief 貼るデカール 1 枚分の値
    struct DecalDraw {
        Matrix4x4 world{};                  ///< 箱の中心と向き（拡大込み。前 = 映す向き）
        Vector3 size{ 1.0f, 1.0f, 0.2f };   ///< 箱の幅・高さ・奥行き
        const DecalLook* look = nullptr;    ///< 貼る見た目
        Vector3 color{ 1.0f, 1.0f, 1.0f };  ///< 見た目の色に掛ける色（リニア）
        float opacity = 1.0f;               ///< 濃さ（0〜1）
        int32_t cell = 0;                   ///< 並べた絵のうち、使う絵の番号
        float visibleDistance = 100.0f;     ///< この距離で消える [m]
        int32_t order = 0;                  ///< 重ねる順（大きいほど上）
        uint64_t sequence = 0;              ///< 作った順（重ねる順が同じなら、大きいほど上）
    };

    /// @brief デカールが読み書きする画像
    struct DecalTargets {
        D3D12_GPU_DESCRIPTOR_HANDLE sceneDepth{};       ///< 深度（SRV）
        D3D12_GPU_DESCRIPTOR_HANDLE motionVector{};     ///< 動きと印（SRV）
        D3D12_GPU_DESCRIPTOR_HANDLE albedoAO{};         ///< 色と AO（UAV）
        D3D12_GPU_DESCRIPTOR_HANDLE normalRoughness{};  ///< 法線と粗さ（UAV）
        D3D12_GPU_DESCRIPTOR_HANDLE emissiveMetallic{}; ///< 発光と金属度（UAV）
        uint32_t width = 0;
        uint32_t height = 0;
    };

    /// @brief デカールを G バッファへ貼る計算
    class DecalRenderer
    {
    public:
        /// @brief 1 画面で貼れる枚数の上限
        static constexpr uint32_t kMaxVisible = 1024;

        /// @brief シェーダとバッファを作る
        /// @return 使えるなら true
        bool Initialize(GraphicsCore* graphics, ShaderProgramCache* shaderPrograms);
        bool IsInitialized() const { return isInitialized_; }

        /// @brief カメラに映る物だけを選び、重ねる順に並べる。上限を超えたら、小さく映る物から外す
        /// @param screenHeight 画面の高さ [画素]
        /// @return 1 枚でも貼る物があれば true
        bool Select(const ViewInfo& view, uint32_t screenHeight, std::span<const DecalDraw> draws);

        /// @brief 次に描く 1 フレームだけ貼る、置く前の見本を渡す（見た目は渡した側が持ち続ける）
        void SetPreview(const DecalDraw& draw) { preview_ = draw; }

        /// @brief 渡された見本を取り出す（取り出すと無くなる）
        std::optional<DecalDraw> TakePreview() { return std::exchange(preview_, std::nullopt); }

        /// @brief 選んだデカールを貼る
        void Render(ID3D12GraphicsCommandList* cmdList, const ViewInfo& view, const DecalTargets& targets);

    private:
        /// @brief 画面の升の数だけバッファをそろえる
        bool EnsureTileBuffers(uint32_t width, uint32_t height);

        /// @brief 升ごとに届くデカールを選び、貼る計算の起動の引数を書く
        void Classify(ID3D12GraphicsCommandList* cmdList, D3D12_GPU_VIRTUAL_ADDRESS constants,
            const DecalTargets& targets);

        GraphicsCore* graphics_ = nullptr;
        ComputePass classifyPass_; ///< 升ごとに届くデカールを選ぶ
        ComputePass applyPass_;    ///< G バッファを書き換える
        Microsoft::WRL::ComPtr<ID3D12CommandSignature> dispatchSignature_;
        GpuStructuredBuffer tiles_;     ///< 届くデカールがある升の一覧
        GpuStructuredBuffer tileMasks_; ///< 升ごとの、届くデカールの印
        GpuStructuredBuffer arguments_; ///< 貼る計算の起動の引数と、升の数
        uint32_t tileCapacity_ = 0;     ///< tiles_ に入る升の数
        PerFrameStructuredBuffer<DecalGpu::Instance> instances_;
        std::optional<DecalDraw> preview_;        ///< 置く前の見本
        std::vector<DecalGpu::Instance> visible_; ///< 選んだ物（下に重なる物から順）
        std::unordered_map<const DecalLook*, DecalGpu::Instance> lookInstances_; ///< 選んだ物の、見た目だけで決まる値
        bool isInitialized_ = false;
        bool hasWarnedOverflow_ = false; ///< 上限を超えたことを知らせたか
    };
}
