#pragma once

#include "Graphics/RootSignature/RootSlot.h"

#include <d3d12.h>
#include <wrl.h>

#include <cstdint>
#include <map>
#include <memory>
#include <utility>

namespace CoreEngine
{
    class GraphicsCore;
    class RootSignatureManager;
    class ShaderProgramCache;

    /// @brief 大量配置の見える個体を GPU で選ぶ CS と、間接描画の署名（全部の大量配置で共用）
    /// @details 数を 0 に戻す → 1 個ずつ調べて入れ物ごとに数える → 置き場を決めて引数を書く → 行列を書く、の 4 本を順に回す
    class ScatterRenderPipeline {
    public:
        /// @brief 1 個の行列（モデルの TransformationMatrix）の大きさ
        static constexpr uint32_t kMatrixBytes = 256;
        /// @brief 間接描画の引数 1 回分の大きさ
        static constexpr uint32_t kArgsStride = 32;

        /// @brief 1 回の選び出しで使うバッファ（どれも GPU のアドレス）
        struct DispatchInput
        {
            D3D12_GPU_VIRTUAL_ADDRESS params = 0;     ///< ScatterParamsGpu（定数）
            D3D12_GPU_VIRTUAL_ADDRESS instances = 0;  ///< 記録（SRV）
            D3D12_GPU_VIRTUAL_ADDRESS types = 0;      ///< 種類の表（SRV）
            D3D12_GPU_VIRTUAL_ADDRESS drawables = 0;  ///< モデルの表（SRV）
            D3D12_GPU_VIRTUAL_ADDRESS commands = 0;   ///< 間接描画の表（SRV）
            D3D12_GPU_VIRTUAL_ADDRESS counts = 0;     ///< 入れ物ごとの数（UAV）
            D3D12_GPU_VIRTUAL_ADDRESS offsets = 0;    ///< 入れ物ごとの置き場の始まり（UAV）
            D3D12_GPU_VIRTUAL_ADDRESS visible = 0;    ///< 個体ごとの (入れ物, 入れ物の中の番号)（UAV）
            D3D12_GPU_VIRTUAL_ADDRESS args = 0;       ///< 間接描画の引数（UAV）
            D3D12_GPU_VIRTUAL_ADDRESS matrices = 0;   ///< 行列の置き場（UAV）
            uint32_t instanceCount = 0;
            uint32_t bucketCount = 0;
        };

        /// @brief 共用の物を取る（無ければ作る。作れなければ nullptr）
        static std::shared_ptr<ScatterRenderPipeline> Acquire(GraphicsCore& graphics, ShaderProgramCache& shaders);

        ~ScatterRenderPipeline();
        ScatterRenderPipeline(const ScatterRenderPipeline&) = delete;
        ScatterRenderPipeline& operator=(const ScatterRenderPipeline&) = delete;

        /// @brief 4 本の CS を順に積む（間に UAV のバリアを張る。PSO は CS のものに変わる）
        /// @note 書き込むバッファは呼ぶ前に UNORDERED_ACCESS にしておく
        void Dispatch(ID3D12GraphicsCommandList* cmdList, const DispatchInput& input) const;

        /// @brief 行列のルート SRV と DrawIndexedInstanced を引数で渡す署名（ルートシグネチャと行列の場所ごとに作って持つ）
        /// @return 作れなければ nullptr
        ID3D12CommandSignature* GetDrawSignature(ID3D12RootSignature* rootSignature, uint32_t matrixParameterIndex);

    private:
        /// @brief CS 1 本
        struct Compute
        {
            std::shared_ptr<RootSignatureManager> rootSignature;
            Microsoft::WRL::ComPtr<ID3D12PipelineState> pipelineState;
            RootSlot params{};
            RootSlot instances{};
            RootSlot types{};
            RootSlot drawables{};
            RootSlot commands{};
            RootSlot counts{};
            RootSlot offsets{};
            RootSlot visible{};
            RootSlot args{};
            RootSlot matrices{};
        };

        ScatterRenderPipeline() = default;
        bool Initialize(GraphicsCore& graphics, ShaderProgramCache& shaders);
        bool BuildCompute(ShaderProgramCache& shaders, const wchar_t* path, const char* name, Compute& out);
        void Bind(ID3D12GraphicsCommandList* cmdList, const Compute& compute, const DispatchInput& input) const;

        GraphicsCore* graphics_ = nullptr;
        Compute reset_;
        Compute count_;
        Compute args_;
        Compute write_;
        std::map<std::pair<ID3D12RootSignature*, uint32_t>, Microsoft::WRL::ComPtr<ID3D12CommandSignature>> drawSignatures_;
    };
}
