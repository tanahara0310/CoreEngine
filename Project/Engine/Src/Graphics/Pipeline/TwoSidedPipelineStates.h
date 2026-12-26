#pragma once

#include "Graphics/Pipeline/PipelineStateManager.h"

#include <d3d12.h>
#include <dxcapi.h>
#include <wrl.h>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>

namespace CoreEngine
{
    /// @brief 裏の面も描く PSO を、使うブレンドのときに初めて組んで持つ
    /// @details 片面の PSO と同じシェーダ・ルートシグネチャ・設定で、裏の面を捨てない所だけが違う。
    class TwoSidedPipelineStates
    {
    public:
        /// @brief ビルダーに片面の PSO と同じ設定をする関数
        using Configure = std::function<void(PipelineStateBuilder&)>;

        TwoSidedPipelineStates() = default;
        TwoSidedPipelineStates(const TwoSidedPipelineStates&) = delete;
        TwoSidedPipelineStates& operator=(const TwoSidedPipelineStates&) = delete;

        /// @brief 組み方を控える（PSO はまだ作らない）
        /// @param debugName     PSO のデバッグ名の頭
        /// @param rootSignature この型より長く生きるルートシグネチャ
        void Prepare(ID3D12Device* device, Microsoft::WRL::ComPtr<IDxcBlob> vertexShader,
            Microsoft::WRL::ComPtr<IDxcBlob> pixelShader, ID3D12RootSignature* rootSignature,
            const std::string& debugName, const Configure& configure);

        /// @brief ブレンドの PSO を引く（初めてなら組む）
        /// @return 組めなければ nullptr
        ID3D12PipelineState* Get(BlendMode mode);

    private:
        ID3D12Device* device_ = nullptr;
        ID3D12RootSignature* rootSignature_ = nullptr;
        Microsoft::WRL::ComPtr<IDxcBlob> vertexShader_;
        Microsoft::WRL::ComPtr<IDxcBlob> pixelShader_;
        PipelineStateManager pipelineStates_;
        std::optional<PipelineStateBuilder> builder_;
        uint32_t attempted_ = 0; ///< 組もうとしたブレンドの印（BlendMode の値のビット）
        uint32_t built_ = 0;     ///< 組めたブレンドの印
    };
}
