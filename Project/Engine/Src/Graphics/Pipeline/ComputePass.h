#pragma once

#include "Graphics/RootSignature/RootSignatureManager.h"
#include "Graphics/Shader/ShaderBindingContract.h"

#include <cstddef>
#include <d3d12.h>
#include <wrl.h>

namespace CoreEngine
{
    class RootSignatureConfig;
    class ShaderProgramCache;

    /// @brief 計算シェーダ 1 本分のパイプラインと結線
    struct ComputePass {
        RootSignatureManager rootSigMgr;
        Microsoft::WRL::ComPtr<ID3D12PipelineState> pipelineState;
        BindingTable bindings;

        /// @brief シェーダ・ルートシグネチャ・パイプラインを作る（cs_6_6）
        /// @param label ログとデバッグの名前
        /// @param config ルートシグネチャの設定（サンプラーなど）
        /// @param decls 使う名前の一覧（bindings の並びはこの順）
        /// @return 作れなければ false（訳はログに残す）
        bool Create(ID3D12Device* device, ShaderProgramCache& cache, const wchar_t* shaderPath, const char* label,
            const RootSignatureConfig& config, const ShaderBindingDecl* decls, size_t declCount);

        /// @brief ルートシグネチャとパイプラインをコマンドリストへ設定する
        void Bind(ID3D12GraphicsCommandList* cmdList);
    };

    /// @brief 引数がグループの数だけの、間接ディスパッチの署名を作る
    /// @return 作れなければ nullptr（訳はログに残す）
    Microsoft::WRL::ComPtr<ID3D12CommandSignature> CreateDispatchSignature(ID3D12Device* device);
}
