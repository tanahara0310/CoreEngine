#include "pch.h"
#include "ParticleRenderer.h"
#include "Particle/Emitter/CpuEmitter.h"
#include "Graphics/RHI/Resource/ResourceFactory.h"
#include "Camera/Camera.h"
#include <cassert>


namespace CoreEngine
{
    void ParticleRenderer::Initialize(ID3D12Device* device) {
        // 基底クラスの初期化（共通処理）
        BaseParticleRenderer::Initialize(device);

        // ビルボード専用の頂点バッファを作成
        CreateSharedVertexBuffer();
    }

    void ParticleRenderer::OnBeginPass() {
        // 共有頂点バッファを設定
        cmdList_->IASetVertexBuffers(0, 1, &vertexBufferView_);
    }

    void ParticleRenderer::Draw(CpuEmitter* particle) {
        // 基本的な検証
        if (!ValidateDrawCall(particle)) {
            return;
        }

        // テクスチャが無いまま SRV を差すと GPU が不正なアドレスを読むので描かない
        const D3D12_GPU_DESCRIPTOR_HANDLE textureHandle = particle->GetTextureHandle();
        if (textureHandle.ptr == 0) {
            return;
        }

        // リボンは点の間の区間を 1 つずつ描く
        const bool ribbon = particle->IsRibbon();
        const uint32_t instanceCount = particle->GetDrawInstanceCount();
        if (instanceCount == 0) {
            return;
        }

        // 材質を指していれば材質のパイプラインで描く
        const ParticleMaterialPipeline* const material = BeginMaterial(*particle);
        BindDrawResources(particle->GetInstancingSrvHandleGPU(), textureHandle, particle->GetDrawSettings(), material, ribbon);

        // ビルボード描画コマンドを発行
        cmdList_->DrawInstanced(6, instanceCount, 0, 0);
        if (material) {
            EndMaterial();
        }
    }

    void ParticleRenderer::CreatePSO() {
        // パーティクルのシェーダーコンパイル
        auto vertexShaderBlob = shaderCompiler_->CompileShader(L"Engine/Assets/Shaders/Particle/Particle.VS.hlsl", L"vs_6_0");
        assert(vertexShaderBlob != nullptr);

        // ブレンドごとにピクセルシェーダの入口を分ける
        const wchar_t* const psPath = L"Engine/Assets/Shaders/Particle/Particle.PS.hlsl";
        auto pixelShaderBlob = shaderCompiler_->CompileShader(psPath, L"ps_6_0");
        auto alphaPixelShaderBlob = shaderCompiler_->CompileShader(psPath, L"ps_6_0", L"mainAlpha", nullptr);
        auto multiplyPixelShaderBlob = shaderCompiler_->CompileShader(psPath, L"ps_6_0", L"mainMultiply", nullptr);
        assert(pixelShaderBlob != nullptr && alphaPixelShaderBlob != nullptr && multiplyPixelShaderBlob != nullptr);

        const auto build = [&](IDxcBlob* ps, const std::vector<BlendMode>& modes) {
            return psoMg_->CreateBuilder()
                .SetDebugName("Particle")
                .SetInputLayoutFromReflection(*reflectionData_)
                .SetRasterizer(D3D12_CULL_MODE_BACK, D3D12_FILL_MODE_SOLID)
                .SetDepthStencil(true, false)
                .SetPrimitiveTopology(D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE)
                .Build(device_, vertexShaderBlob.Get(), ps, rootSignatureMg_->GetRootSignature(), modes);
        };
        const bool result =
            build(pixelShaderBlob.Get(), { BlendMode::kBlendModeNone, BlendMode::kBlendModeAdd,
                BlendMode::kBlendModeSubtract, BlendMode::kBlendModeScreen }) &&
            build(alphaPixelShaderBlob.Get(), { BlendMode::kBlendModeNormal }) &&
            build(multiplyPixelShaderBlob.Get(), { BlendMode::kBlendModeMultiply });

        if (!result) {
            throw std::runtime_error("Failed to create PSO in ParticleRenderer");
        }
    }

    void ParticleRenderer::CreateSharedVertexBuffer() {
        // パーティクル用の頂点データ（四角形）
        std::vector<VertexData> particleVertices = {
            {.position = { -1.0f,  1.0f, 0.0f, 1.0f }, .texcoord = { 0.0f, 0.0f }, .normal = { 0.0f, 0.0f, -1.0f } }, // 左上
            {.position = {  1.0f,  1.0f, 0.0f, 1.0f }, .texcoord = { 1.0f, 0.0f }, .normal = { 0.0f, 0.0f, -1.0f } }, // 右上
            {.position = {  1.0f, -1.0f, 0.0f, 1.0f }, .texcoord = { 1.0f, 1.0f }, .normal = { 0.0f, 0.0f, -1.0f } }, // 右下

            {.position = { -1.0f,  1.0f, 0.0f, 1.0f }, .texcoord = { 0.0f, 0.0f }, .normal = { 0.0f, 0.0f, -1.0f } }, // 左上
            {.position = {  1.0f, -1.0f, 0.0f, 1.0f }, .texcoord = { 1.0f, 1.0f }, .normal = { 0.0f, 0.0f, -1.0f } }, // 右下
            {.position = { -1.0f, -1.0f, 0.0f, 1.0f }, .texcoord = { 0.0f, 1.0f }, .normal = { 0.0f, 0.0f, -1.0f } }  // 左下
        };

        const std::span<const VertexData> vertices = particleVertices;

        // 頂点バッファのリソースを作成し、データを写す
        vertexBuffer_ = ResourceFactory::CreateStaticBuffer<VertexData>(device_, vertices);

        // 頂点バッファビューの設定
        vertexBufferView_.BufferLocation = vertexBuffer_->GetGPUVirtualAddress();
        vertexBufferView_.SizeInBytes = static_cast<UINT>(vertices.size_bytes());
        vertexBufferView_.StrideInBytes = sizeof(VertexData);
    }
}
