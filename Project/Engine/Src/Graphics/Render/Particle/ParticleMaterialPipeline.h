#pragma once

#include "Graphics/Material/RevisionedPipelineCache.h"
#include "Graphics/Material/ShaderMaterialPipeline.h"
#include "Graphics/Pipeline/PipelineStateManager.h"
#include "Graphics/RootSignature/RootSignatureManager.h"
#include "Graphics/RootSignature/RootSlot.h"
#include "Graphics/Shader/ShaderBindingContract.h"

#include <d3d12.h>
#include <memory>
#include <string>
#include <vector>

namespace CoreEngine
{
    class GraphicsCore;
    class ShaderCompiler;
    class ShaderReflectionBuilder;

    /// @brief 粒の材質を描けないとき（シェーダの誤り）に使うシェーダ
    inline constexpr const char* kErrorParticleShader = "Engine/Assets/Shaders/Particle/ErrorParticle.Particle.hlsl";

    /// @brief 粒の材質の頂点シェーダ（入口は main）
    inline constexpr const char* kParticleMaterialVertexShader = "Engine/Assets/Shaders/Particle/Particle.VS.hlsl";

    /// @brief 粒の材質の値とテクスチャ（`ParticleSurface.hlsli`。値は b10・テクスチャは t11 から）
    inline constexpr MaterialParamRegisters kParticleMaterialRegisters{ 10, 11 };

    /// @brief シェーダーグラフのプレビューの頂点シェーダとピクセルシェーダの入口（`ParticleSurface.hlsli`）
    inline constexpr const wchar_t* kParticlePreviewVertexEntry = L"ParticlePreviewVertexMain";
    inline constexpr const wchar_t* kParticlePreviewPixelEntry = L"ParticlePreviewMain";

    /// @brief 粒の材質のピクセルシェーダの入口（合成なし・加算・減算・スクリーン／アルファ／乗算）
    inline constexpr const wchar_t* kParticleMaterialPixelEntries[] = { L"main", L"mainAlpha", L"mainMultiply" };

    /// @brief 板ポリの粒の材質のシェーダ（`名前.Particle.hlsl`）で組んだパイプライン
    /// @details 頂点シェーダはエンジンの Particle.VS.hlsl。ブレンドごとの PSO はエンジンの粒と同じ分け方で組む。
    class ParticleMaterialPipeline
    {
    public:
        /// @brief シェーダをコンパイルして組む
        /// @return 組めなければ false
        bool Build(ID3D12Device* device, ShaderCompiler& compiler, ShaderReflectionBuilder& reflectionBuilder,
            const std::string& pixelShaderPath);

        ID3D12PipelineState* GetPipelineState(BlendMode mode) const;
        ID3D12RootSignature* GetRootSignature() const;

        /// @brief エンジンが差す資源の結線（添字は ParticleBind::Slot）
        const BindingTable& GetBindings() const { return bindings_; }

        /// @brief 材質の値の並び
        const MaterialParamLayout& GetLayout() const { return layout_; }
        /// @brief 材質の値の定数バッファ（無ければ無効）
        RootSlot GetParamsSlot() const { return paramsSlot_; }
        /// @brief `GetLayout().textures` と同じ並びのルートパラメータ
        const std::vector<RootSlot>& GetExtraTextureSlots() const { return extraTextureSlots_; }

    private:
        std::unique_ptr<RootSignatureManager> rootSignature_;
        std::unique_ptr<PipelineStateManager> pipelineStates_;
        BindingTable bindings_;
        MaterialParamLayout layout_;
        RootSlot paramsSlot_;
        std::vector<RootSlot> extraTextureSlots_;
    };

    /// @brief 粒の材質のシェーダごとにパイプラインを 1 つずつ持つ
    /// @details シェーダのファイルが変わったら（`ShaderMaterialLibrary` の番号が進んだら）組み直す。
    ///          組めないシェーダには、描けないときのシェーダのパイプラインを返す。
    class ParticleMaterialPipelineCache
    {
    public:
        /// @brief シェーダのパイプラインを引く（無ければ組む）
        /// @return 組めなければ描けないときのパイプライン（それも組めなければ nullptr）
        const ParticleMaterialPipeline* Get(GraphicsCore& graphics, ShaderCompiler& compiler,
            ShaderReflectionBuilder& reflectionBuilder, const std::string& shaderPath);

    private:
        /// @brief 1 つのシェーダのパイプラインを引く（組めなければ nullptr）
        const ParticleMaterialPipeline* Find(GraphicsCore& graphics, ShaderCompiler& compiler,
            ShaderReflectionBuilder& reflectionBuilder, const std::string& shaderPath);

        RevisionedPipelineCache<ParticleMaterialPipeline> pipelines_;
    };
}
