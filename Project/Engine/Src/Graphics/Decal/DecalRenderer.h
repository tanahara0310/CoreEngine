#pragma once

#include "Graphics/Decal/DecalGpuTypes.h"
#include "Graphics/RHI/Resource/PerFrameStructuredBuffer.h"
#include "Graphics/RootSignature/RootSignatureManager.h"
#include "Graphics/Shader/ShaderBindingContract.h"
#include "Math/MathCore.h"

#include <cstdint>
#include <d3d12.h>
#include <span>
#include <vector>
#include <wrl.h>

namespace CoreEngine
{
    class GraphicsCore;
    class ShaderProgramCache;
    struct ViewInfo;

    /// @brief 貼るデカール 1 枚分の値
    struct DecalDraw {
        Matrix4x4 world{};                  ///< 箱の中心と向き（拡大込み。前 = 映す向き）
        Vector3 size{ 1.0f, 1.0f, 0.2f };   ///< 箱の幅・高さ・奥行き
        Vector3 color{ 1.0f, 1.0f, 1.0f };  ///< 色の画像に掛ける色（リニア）
        float opacity = 1.0f;               ///< 濃さ（0〜1）
        D3D12_GPU_DESCRIPTOR_HANDLE colorTexture{}; ///< 色の画像（無ければ 0）
        float fadeStartDegrees = 45.0f;     ///< 面が映す向きからこの角度より傾くと薄くなる
        float fadeEndDegrees = 70.0f;       ///< この角度で消える
        float visibleDistance = 100.0f;     ///< この距離で消える [m]
        int32_t order = 0;                  ///< 重ねる順（大きいほど上）
        uint64_t sequence = 0;              ///< 作った順（重ねる順が同じなら、大きいほど上）
    };

    /// @brief デカールが読み書きする画像
    struct DecalTargets {
        D3D12_GPU_DESCRIPTOR_HANDLE sceneDepth{};       ///< 深度（SRV）
        D3D12_GPU_DESCRIPTOR_HANDLE motionVector{};     ///< 動きと印（SRV）
        D3D12_GPU_DESCRIPTOR_HANDLE normalRoughness{};  ///< 法線と粗さ（SRV）
        D3D12_GPU_DESCRIPTOR_HANDLE albedoAO{};         ///< 色と AO（UAV）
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

        /// @brief カメラに映る物だけを選び、重ねる順に並べる
        /// @return 1 枚でも貼る物があれば true
        bool Select(const ViewInfo& view, std::span<const DecalDraw> draws);

        /// @brief 選んだデカールを貼る
        void Render(ID3D12GraphicsCommandList* cmdList, const ViewInfo& view, const DecalTargets& targets);

    private:
        GraphicsCore* graphics_ = nullptr;
        RootSignatureManager rootSignature_;
        Microsoft::WRL::ComPtr<ID3D12PipelineState> pipeline_;
        BindingTable bindings_;
        PerFrameStructuredBuffer<DecalGpu::Instance> instances_;
        std::vector<DecalGpu::Instance> visible_; ///< 選んだ物（下に重なる物から順）
        bool isInitialized_ = false;
    };
}
