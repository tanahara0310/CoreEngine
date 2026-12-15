#include "pch.h"
#include "ParticleMaterialPipeline.h"

#include "Graphics/Material/ShaderMaterial.h"
#include "Graphics/Material/ShaderMaterialLibrary.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/Render/Particle/ParticleBindings.h"
#include "Graphics/RootSignature/RootSignatureConfig.h"
#include "Graphics/Shader/ShaderCompiler.h"
#include "Graphics/Shader/ShaderReflectionBuilder.h"
#include "Graphics/Shader/ShaderReflectionData.h"
#include "Utility/Logger/Logger.h"

#include <exception>

namespace CoreEngine
{
    bool ParticleMaterialPipeline::Build(ID3D12Device* device, ShaderCompiler& compiler,
        ShaderReflectionBuilder& reflectionBuilder, const std::string& pixelShaderPath)
    {
        Logger& log = Logger::GetInstance();
        if (!IsParticleShaderPath(pixelShaderPath)) {
            log.Logf(LogLevel::Warn, LogCategory::Shader,
                "{} は粒の材質のシェーダではありません（名前を「名前.Particle.hlsl」にします）", pixelShaderPath);
            return false;
        }

        std::string error;
        const Microsoft::WRL::ComPtr<IDxcBlob> vertexBlob =
            compiler.CompileShader(log.Utf8ToPath(kParticleMaterialVertexShader).wstring(), L"vs_6_0", L"main", &error);
        if (!vertexBlob) {
            log.Logf(LogLevel::Error, LogCategory::Shader, "粒の頂点シェーダをコンパイルできません: {}", error);
            return false;
        }
        const std::wstring pixelPath = log.Utf8ToPath(pixelShaderPath).wstring();
        Microsoft::WRL::ComPtr<IDxcBlob> pixelBlobs[std::size(kParticleMaterialPixelEntries)];
        for (size_t index = 0; index < std::size(kParticleMaterialPixelEntries); ++index) {
            pixelBlobs[index] = compiler.CompileShader(pixelPath, L"ps_6_0", kParticleMaterialPixelEntries[index], &error);
            if (!pixelBlobs[index]) {
                log.Logf(LogLevel::Error, LogCategory::Shader, "粒の材質のシェーダ {} をコンパイルできません: {}",
                    pixelShaderPath, error);
                return false;
            }
        }

        const std::string shaderName = "ParticleMaterial " + pixelShaderPath;
        const std::unique_ptr<ShaderReflectionData> reflection =
            reflectionBuilder.BuildFromShaders(vertexBlob.Get(), pixelBlobs[0].Get(), shaderName);
        if (!reflection) {
            return false;
        }

        RootSignatureConfig config;
        config.ConfigureSampler("gSampler", SamplerConfig::Linear());
        config.ConfigureSampler("gPointSampler", SamplerConfig::Point());
        config.ConfigureSampler("gClampSampler", SamplerConfig::LinearClamp());
        auto rootSignature = std::make_unique<RootSignatureManager>();
        const auto rootResult = rootSignature->Build(device, *reflection, config);
        if (!rootResult.success) {
            log.Logf(LogLevel::Error, LogCategory::Shader, "粒の材質のシェーダ {} のルートシグネチャを作れません: {}",
                pixelShaderPath, rootResult.errorMessage);
            return false;
        }

        BindingTable bindings;
        try {
            bindings = BindingTable::Resolve(*reflection, ParticleBind::kMaterialDecls, shaderName, /*warnUndeclared=*/false);
        } catch (const std::exception& exception) {
            log.Logf(LogLevel::Error, LogCategory::Shader, "粒の材質のシェーダ {} の資源が足りません: {}",
                pixelShaderPath, exception.what());
            return false;
        }

        // ブレンドごとに入口を分ける（合成なし・加算・減算・スクリーン／アルファ／乗算）
        auto pipelineStates = std::make_unique<PipelineStateManager>();
        const auto build = [&](IDxcBlob* pixelBlob, const std::vector<BlendMode>& modes) {
            return pipelineStates->CreateBuilder()
                .SetDebugName("ParticleMaterial")
                .SetInputLayoutFromReflection(*reflection)
                .SetRasterizer(D3D12_CULL_MODE_BACK, D3D12_FILL_MODE_SOLID)
                .SetDepthStencil(true, false)
                .SetPrimitiveTopology(D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE)
                .Build(device, vertexBlob.Get(), pixelBlob, rootSignature->GetRootSignature(), modes);
        };
        const bool built =
            build(pixelBlobs[0].Get(), { BlendMode::kBlendModeNone, BlendMode::kBlendModeAdd,
                BlendMode::kBlendModeSubtract, BlendMode::kBlendModeScreen }) &&
            build(pixelBlobs[1].Get(), { BlendMode::kBlendModeNormal }) &&
            build(pixelBlobs[2].Get(), { BlendMode::kBlendModeMultiply });
        if (!built) {
            log.Logf(LogLevel::Error, LogCategory::Shader, "粒の材質のシェーダ {} のパイプラインを作れません", pixelShaderPath);
            return false;
        }

        MaterialParamLayout layout;
        for (const auto& pixelBlob : pixelBlobs) {
            ReadMaterialParamLayout(compiler.GetDxcUtils(), pixelBlob.Get(), layout, shaderName, kParticleMaterialRegisters);
        }

        rootSignature_ = std::move(rootSignature);
        pipelineStates_ = std::move(pipelineStates);
        bindings_ = std::move(bindings);
        layout_ = std::move(layout);
        paramsSlot_ = layout_.bufferName.empty() ? RootSlot{} : rootSignature_->GetRootSlot(layout_.bufferName);
        extraTextureSlots_.clear();
        for (const std::string& texture : layout_.textures) {
            extraTextureSlots_.push_back(rootSignature_->GetRootSlot(texture));
        }
        return true;
    }

    ID3D12PipelineState* ParticleMaterialPipeline::GetPipelineState(BlendMode mode) const
    {
        return pipelineStates_ ? pipelineStates_->GetPipelineState(mode) : nullptr;
    }

    ID3D12RootSignature* ParticleMaterialPipeline::GetRootSignature() const
    {
        return rootSignature_ ? rootSignature_->GetRootSignature() : nullptr;
    }

    const ParticleMaterialPipeline* ParticleMaterialPipelineCache::Get(GraphicsCore& graphics, ShaderCompiler& compiler,
        ShaderReflectionBuilder& reflectionBuilder, const std::string& shaderPath)
    {
        if (shaderPath.empty()) {
            return nullptr;
        }
        if (const ParticleMaterialPipeline* const pipeline = Find(graphics, compiler, reflectionBuilder, shaderPath)) {
            return pipeline;
        }
        return Find(graphics, compiler, reflectionBuilder, kErrorParticleShader);
    }

    const ParticleMaterialPipeline* ParticleMaterialPipelineCache::Find(GraphicsCore& graphics, ShaderCompiler& compiler,
        ShaderReflectionBuilder& reflectionBuilder, const std::string& shaderPath)
    {
        const bool engineShader = shaderPath == kErrorParticleShader;
        const uint64_t revision = ShaderMaterialLibrary::GetInstance().GetShaderRevision();
        return pipelines_.Get(graphics.DeferredRelease(), shaderPath, revision,
            [&](const ParticleMaterialPipeline*) -> std::unique_ptr<ParticleMaterialPipeline> {
                auto pipeline = std::make_unique<ParticleMaterialPipeline>();
                if (!pipeline->Build(graphics.GetDevice(), compiler, reflectionBuilder, shaderPath)) {
                    return nullptr;
                }
                return pipeline;
            },
            engineShader ? PipelineRebuild::Once : PipelineRebuild::OnRevision);
    }
}
