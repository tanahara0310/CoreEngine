#pragma once

#include <d3d12.h>
#include <wrl.h>
#include <memory>
#include <string>

#include "Graphics/Shader/ShaderCompiler.h"
#include "Graphics/Shader/ShaderReflectionBuilder.h"
#include "Graphics/RootSignature/RootSignatureManager.h"
#include "Graphics/Shader/ShaderBindingContract.h"

namespace CoreEngine {
    class ShaderReflectionData;
    class DeformedVertexBuffers;
    struct SkinCluster;
}

namespace CoreEngine
{
    /// @brief スキニング計算をComputeShaderで実行するディスパッチャー
    /// @details 頂点シェーダーで行っていた4影響ボーン線形ブレンドスキニングをCSへ移し、
    ///          Forward/GBuffer/Shadowの各パスで同一モデルを描画する際に
    ///          スキニング計算をフレームに1回だけ実行できるようにする。
    class SkinningComputeDispatcher {
    public:
        /// @brief CSシェーダーコンパイル・リフレクション・RootSignature・PSOを構築
        /// @param device デバイス
        void Initialize(ID3D12Device* device);

        /// @brief スキニング計算を実行する
        /// @param cmdList コマンドリスト
        /// @param srvHeap CS実行前にバインドするSRV/UAV用ディスクリプタヒープ
        /// @param skinCluster 対象のスキンクラスター（元頂点SRV・Influence SRV・Palette SRVを保持）
        /// @param output 変形した後の頂点の書き先（終わった後は読める状態になる）
        /// @param vertexCount 頂点数
        /// @param moved 前に書いたときから姿勢が変わったか
        void Dispatch(
            ID3D12GraphicsCommandList* cmdList,
            ID3D12DescriptorHeap* srvHeap,
            SkinCluster& skinCluster,
            DeformedVertexBuffers& output,
            UINT vertexCount,
            bool moved);

    private:
        std::unique_ptr<ShaderCompiler> shaderCompiler_ = std::make_unique<ShaderCompiler>();
        std::unique_ptr<ShaderReflectionBuilder> reflectionBuilder_ = std::make_unique<ShaderReflectionBuilder>();
        std::unique_ptr<RootSignatureManager> rootSignatureMg_ = std::make_unique<RootSignatureManager>();
        std::unique_ptr<ShaderReflectionData> reflectionData_;

        Microsoft::WRL::ComPtr<ID3D12PipelineState> computePso_;

        /// @brief 解決済みのルートパラメータ表（SkinningBind::kDecls の並び）
        BindingTable bindings_;
    };
}
