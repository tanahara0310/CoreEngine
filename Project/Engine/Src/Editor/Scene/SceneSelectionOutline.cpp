#include "pch.h"
#include "Editor/Scene/SceneSelectionOutline.h"

#ifdef CORE_EDITOR

#include "Camera/Camera.h"
#include "Camera/View/ViewInfo.h"
#include "GameObject/GameObject.h"
#include "GameObject/Component/Render/MeshRendererComponent.h"
#include "Graphics/Model/Model.h"
#include "Graphics/Model/ModelResource.h"
#include "Graphics/Render/Culling/ModelVisibility.h"
#include "Graphics/Render/Pass/RenderPass.h"
#include "Graphics/Render/RenderTarget/RenderTargetManager.h"
#include "Graphics/Render/RenderTarget/RenderTargetNames.h"
#include "Graphics/Render/RenderTarget/SceneDepth.h"
#include "Graphics/RHI/Barrier/BarrierBatch.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Scene/SceneHierarchy.h"
#include "Utility/CVar/CVar.h"
#include "Utility/Logger/Logger.h"

#include <d3dcompiler.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>

namespace CoreEngine::Editor
{
    namespace
    {
        CVar<bool> cvEnabled{
            "d.SelectionOutline.Enabled", true,
            "シーンビューで選んでいる物（子も含む）の縁を線で囲む" };

        CVar<Vector4> cvColor{
            "d.SelectionOutline.Color", Vector4{ 240.0f / 255.0f, 180.0f / 255.0f, 64.0f / 255.0f, 1.0f },
            "線の色（sRGB）" };

        CVar<float> cvWidth{
            "d.SelectionOutline.Width", 2.0f,
            "線の太さ（画面のピクセル）",
            CVarRange{ 1.0f, 4.0f } };

        CVar<float> cvHiddenOpacity{
            "d.SelectionOutline.HiddenOpacity", 0.35f,
            "物に隠れた所の線の濃さ",
            CVarRange{ 0.0f, 1.0f } };

        constexpr const char* kMaskTargetName = "EditorSelectionMask";
        constexpr const char* kOutputTargetName = "EditorSelectionView";
        constexpr DXGI_FORMAT kMaskFormat = DXGI_FORMAT_R8G8_UNORM;
        constexpr DXGI_FORMAT kOutputFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;

        /// 型抜きの物がシーンの深度より奥に出ても、隠れていないと見なす割合
        constexpr float kDepthMargin = 0.01f;

        /// 線の太さの上限 [絵のピクセル]
        constexpr float kMaxWidthPixels = 8.0f;

        /// @brief 型抜きのルート定数（シェーダの Params と同じ並び）
        struct MaskConstants
        {
            Matrix4x4 worldViewProjection;
            float depthParams[4]; ///< x = near、y = far、z = 平行投影なら 1、w = 奥行きの余裕（割合）
            float maskToDepth[4]; ///< xy = 深度の大きさ / 型抜きの絵の大きさ
        };

        /// @brief 線を重ねるルート定数（シェーダの Params と同じ並び）
        struct CompositeConstants
        {
            float color[4];      ///< rgb = 線の色（リニア）
            float width;         ///< 線の太さ [絵のピクセル]
            float hiddenOpacity; ///< 隠れた所の線の濃さ
            float padding[2];
        };

        constexpr UINT kMaskConstantCount = sizeof(MaskConstants) / sizeof(float);
        constexpr UINT kCompositeConstantCount = sizeof(CompositeConstants) / sizeof(float);
        static_assert(kMaskConstantCount == 24);
        static_assert(kCompositeConstantCount == 8);

        constexpr const char* kMaskShader = R"(
cbuffer Params : register(b0)
{
    row_major float4x4 WorldViewProjection;
    float4 DepthParams;
    float4 MaskToDepth;
};
Texture2D<float> SceneDepth : register(t0);

float4 VSMain(float3 position : POSITION) : SV_Position
{
    return mul(float4(position, 1.0f), WorldViewProjection);
}

float LinearDepth(float depth)
{
    if (DepthParams.z > 0.5f) {
        return lerp(DepthParams.x, DepthParams.y, depth);
    }
    return DepthParams.x * DepthParams.y / (DepthParams.y - depth * (DepthParams.y - DepthParams.x));
}

float2 PSMain(float4 position : SV_Position) : SV_Target
{
    const float scene = SceneDepth.Load(int3(int2(position.xy * MaskToDepth.xy), 0));
    const bool visible = LinearDepth(position.z) <= LinearDepth(scene) * (1.0f + DepthParams.w);
    return float2(1.0f, visible ? 1.0f : 0.0f);
}
)";

        constexpr const char* kCompositeShader = R"(
cbuffer Params : register(b0)
{
    float4 OutlineColor;
    float Width;
    float HiddenOpacity;
    float2 Padding;
};
Texture2D<float4> SceneColor : register(t0);
Texture2D<float2> Mask : register(t1);

float4 VSMain(uint id : SV_VertexID) : SV_Position
{
    const float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
}

float4 PSMain(float4 position : SV_Position) : SV_Target
{
    const int2 texel = int2(position.xy);
    const float4 color = SceneColor.Load(int3(texel, 0));
    if (Mask.Load(int3(texel, 0)).r > 0.5f) {
        return color;
    }

    uint width;
    uint height;
    Mask.GetDimensions(width, height);
    const int2 last = int2(width, height) - 1;
    const int radius = (int)ceil(Width);
    const float reach = Width + 1.0f;

    float visibleDistance = reach;
    float hiddenDistance = reach;
    [loop]
    for (int y = -radius; y <= radius; ++y) {
        [loop]
        for (int x = -radius; x <= radius; ++x) {
            const float distance = length(float2(x, y));
            if (distance >= reach) {
                continue;
            }
            const float2 mask = Mask.Load(int3(clamp(texel + int2(x, y), int2(0, 0), last), 0));
            if (mask.r > 0.5f) {
                if (mask.g > 0.5f) {
                    visibleDistance = min(visibleDistance, distance);
                } else {
                    hiddenDistance = min(hiddenDistance, distance);
                }
            }
        }
    }

    const float visible = saturate(reach - visibleDistance);
    const float hidden = saturate(reach - hiddenDistance) * HiddenOpacity;
    return float4(lerp(color.rgb, OutlineColor.rgb, max(visible, hidden)), color.a);
}
)";

        /// @brief sRGB の 0-1 をリニアの 0-1 にする
        float SrgbToLinear(float value)
        {
            const float c = std::clamp(value, 0.0f, 1.0f);
            return (c <= 0.04045f) ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
        }

        Microsoft::WRL::ComPtr<ID3DBlob> Compile(const char* source, const char* entry, const char* profile)
        {
            Microsoft::WRL::ComPtr<ID3DBlob> blob;
            Microsoft::WRL::ComPtr<ID3DBlob> errors;
            if (FAILED(D3DCompile(source, std::strlen(source), "SceneSelectionOutline", nullptr, nullptr, entry, profile,
                    0, 0, &blob, &errors))) {
                Logger::GetInstance().Warnf(LogCategory::Graphics,
                    "[SceneSelectionOutline] シェーダをコンパイルできません: {}",
                    errors ? static_cast<const char*>(errors->GetBufferPointer()) : "");
                return nullptr;
            }
            return blob;
        }

        Microsoft::WRL::ComPtr<ID3D12RootSignature> CreateRootSignature(ID3D12Device* device,
            const D3D12_ROOT_PARAMETER* parameters, UINT parameterCount, D3D12_ROOT_SIGNATURE_FLAGS flags)
        {
            D3D12_ROOT_SIGNATURE_DESC desc{};
            desc.NumParameters = parameterCount;
            desc.pParameters = parameters;
            desc.Flags = flags;

            Microsoft::WRL::ComPtr<ID3DBlob> blob;
            Microsoft::WRL::ComPtr<ID3DBlob> errors;
            Microsoft::WRL::ComPtr<ID3D12RootSignature> rootSignature;
            if (FAILED(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors))
                || FAILED(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                    IID_PPV_ARGS(&rootSignature)))) {
                return nullptr;
            }
            return rootSignature;
        }

        /// @brief b0 のルート定数と、t0 から並ぶ SRV を 1 つずつ差すテーブルのルートシグネチャ
        Microsoft::WRL::ComPtr<ID3D12RootSignature> CreateRootSignature(ID3D12Device* device, UINT constantCount,
            const D3D12_DESCRIPTOR_RANGE* ranges, UINT tableCount, D3D12_ROOT_SIGNATURE_FLAGS flags)
        {
            D3D12_ROOT_PARAMETER parameters[3]{};
            parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
            parameters[0].Constants.ShaderRegister = 0;
            parameters[0].Constants.Num32BitValues = constantCount;
            parameters[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            for (UINT i = 0; i < tableCount; ++i) {
                D3D12_ROOT_PARAMETER& table = parameters[1 + i];
                table.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                table.DescriptorTable.NumDescriptorRanges = 1;
                table.DescriptorTable.pDescriptorRanges = &ranges[i];
                table.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
            }
            return CreateRootSignature(device, parameters, 1 + tableCount, flags);
        }

        D3D12_DESCRIPTOR_RANGE MakeSrvRange(UINT shaderRegister)
        {
            D3D12_DESCRIPTOR_RANGE range{};
            range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
            range.NumDescriptors = 1;
            range.BaseShaderRegister = shaderRegister;
            range.OffsetInDescriptorsFromTableStart = 0;
            return range;
        }

        /// @brief 深度を使わず、裏も表も描く PSO の記述
        D3D12_GRAPHICS_PIPELINE_STATE_DESC MakePipelineDesc(ID3D12RootSignature* rootSignature, ID3DBlob* vertexShader,
            ID3DBlob* pixelShader, DXGI_FORMAT format)
        {
            D3D12_GRAPHICS_PIPELINE_STATE_DESC desc{};
            desc.pRootSignature = rootSignature;
            desc.VS = { vertexShader->GetBufferPointer(), vertexShader->GetBufferSize() };
            desc.PS = { pixelShader->GetBufferPointer(), pixelShader->GetBufferSize() };
            desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            desc.SampleMask = UINT_MAX;
            desc.NumRenderTargets = 1;
            desc.RTVFormats[0] = format;
            desc.SampleDesc.Count = 1;
            desc.NodeMask = 1;
            desc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
            desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
            desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
            desc.RasterizerState.DepthClipEnable = TRUE;
            desc.DepthStencilState.DepthEnable = FALSE;
            desc.DepthStencilState.StencilEnable = FALSE;
            return desc;
        }

        /// @brief 名前の描画先を引き、無ければ画面の大きさに追従するものを作る
        RenderTarget* EnsureTarget(RenderTargetManager& targets, const char* name, DXGI_FORMAT format)
        {
            if (RenderTarget* const target = targets.GetRenderTarget(name)) {
                return target;
            }
            RenderTargetDescriptor desc(name);
            desc.format = format;
            desc.sizeBase = RenderTargetSizeBase::Display;
            desc.needsDepthStencil = false;
            std::fill(std::begin(desc.clearColor), std::end(desc.clearColor), 0.0f);
            return targets.CreateRenderTarget(desc);
        }

        bool SameSize(const RenderTarget& a, const RenderTarget& b)
        {
            return a.GetWidth() == b.GetWidth() && a.GetHeight() == b.GetHeight();
        }
    }

    void SceneSelectionOutline::Initialize(GraphicsCore& graphics)
    {
        Finalize();
        ID3D12Device* const device = graphics.GetDevice();
        const Microsoft::WRL::ComPtr<ID3DBlob> maskVertex = Compile(kMaskShader, "VSMain", "vs_5_0");
        const Microsoft::WRL::ComPtr<ID3DBlob> maskPixel = Compile(kMaskShader, "PSMain", "ps_5_0");
        const Microsoft::WRL::ComPtr<ID3DBlob> compositeVertex = Compile(kCompositeShader, "VSMain", "vs_5_0");
        const Microsoft::WRL::ComPtr<ID3DBlob> compositePixel = Compile(kCompositeShader, "PSMain", "ps_5_0");
        if (!device || !maskVertex || !maskPixel || !compositeVertex || !compositePixel) {
            return;
        }

        const D3D12_DESCRIPTOR_RANGE maskRanges[] = { MakeSrvRange(0) };
        maskRootSignature_ = CreateRootSignature(device, kMaskConstantCount, maskRanges,
            static_cast<UINT>(std::size(maskRanges)), D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT);
        const D3D12_DESCRIPTOR_RANGE compositeRanges[] = { MakeSrvRange(0), MakeSrvRange(1) };
        compositeRootSignature_ = CreateRootSignature(device, kCompositeConstantCount, compositeRanges,
            static_cast<UINT>(std::size(compositeRanges)), D3D12_ROOT_SIGNATURE_FLAG_NONE);
        if (!maskRootSignature_ || !compositeRootSignature_) {
            Finalize();
            return;
        }

        // 型抜き：位置だけを読み、重なった面は大きい方（手前と判定した方）を残す
        static const D3D12_INPUT_ELEMENT_DESC kMaskLayout[] = {
            { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        };
        D3D12_GRAPHICS_PIPELINE_STATE_DESC maskDesc =
            MakePipelineDesc(maskRootSignature_.Get(), maskVertex.Get(), maskPixel.Get(), kMaskFormat);
        maskDesc.InputLayout = { kMaskLayout, static_cast<UINT>(std::size(kMaskLayout)) };
        D3D12_RENDER_TARGET_BLEND_DESC& maskBlend = maskDesc.BlendState.RenderTarget[0];
        maskBlend.BlendEnable = TRUE;
        maskBlend.SrcBlend = D3D12_BLEND_ONE;
        maskBlend.DestBlend = D3D12_BLEND_ONE;
        maskBlend.BlendOp = D3D12_BLEND_OP_MAX;
        maskBlend.SrcBlendAlpha = D3D12_BLEND_ONE;
        maskBlend.DestBlendAlpha = D3D12_BLEND_ONE;
        maskBlend.BlendOpAlpha = D3D12_BLEND_OP_MAX;
        maskBlend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN;

        const D3D12_GRAPHICS_PIPELINE_STATE_DESC compositeDesc =
            MakePipelineDesc(compositeRootSignature_.Get(), compositeVertex.Get(), compositePixel.Get(), kOutputFormat);

        if (FAILED(device->CreateGraphicsPipelineState(&maskDesc, IID_PPV_ARGS(&maskPipeline_)))
            || FAILED(device->CreateGraphicsPipelineState(&compositeDesc, IID_PPV_ARGS(&compositePipeline_)))) {
            Logger::GetInstance().Warnf(LogCategory::Graphics, "[SceneSelectionOutline] PSO を作れません");
            Finalize();
        }
    }

    void SceneSelectionOutline::Finalize()
    {
        maskPipeline_.Reset();
        compositePipeline_.Reset();
        maskRootSignature_.Reset();
        compositeRootSignature_.Reset();
        targets_ = nullptr;
        sceneDepth_ = nullptr;
        camera_ = nullptr;
        frameValid_ = false;
        outputHandle_ = {};
    }

    void SceneSelectionOutline::BeginFrame(const RenderContext& context)
    {
        frameValid_ = false;
        targets_ = context.renderTargetManager;
        sceneDepth_ = context.sceneDepth;
        if (!context.frameViews) {
            return;
        }
        const ViewInfo& view = context.frameViews->GameView();
        if (!view.isValid || !view.camera) {
            return;
        }
        camera_ = view.camera;
        viewProjection_ = view.viewMatrix * view.camera->GetUnjitteredProjectionMatrix();
        frustum_ = view.frustum;
        nearZ_ = view.nearZ;
        farZ_ = view.farZ;
        orthographic_ = view.camera->IsOrthographic();
        frameValid_ = true;
    }

    bool SceneSelectionOutline::Record(ID3D12GraphicsCommandList* cmdList, const GameObject* selected,
        const GameObjectManager* objects, float displayedWidth)
    {
        outputHandle_ = {};
        const bool ready = maskPipeline_ && compositePipeline_ && targets_ && sceneDepth_ && sceneDepth_->GetResource()
            && frameValid_;
        frameValid_ = false;
        if (!cmdList || !selected || !ready || !cvEnabled.Get()) {
            return false;
        }

        std::vector<MaskDraw> draws = CollectMaskDraws(*selected, objects);
        if (draws.empty()) {
            return false;
        }

        RenderTarget* const scene = targets_->GetPostEffectFinalTarget();
        RenderTarget* const mask = EnsureTarget(*targets_, kMaskTargetName, kMaskFormat);
        RenderTarget* const output = EnsureTarget(*targets_, kOutputTargetName, kOutputFormat);
        if (!scene || !mask || !output || !scene->GetResource() || !SameSize(*scene, *mask) || !SameSize(*scene, *output)) {
            return false;
        }

        // スキニングの CS は描画先を束ねる前に済ませる
        for (MaskDraw& draw : draws) {
            draw.vertexBuffer = draw.model->PrepareCurrentVertexBuffer(cmdList);
        }

        RecordMask(cmdList, *mask, draws);
        RecordComposite(cmdList, *scene, *mask, *output, displayedWidth);
        outputHandle_ = output->GetSRVHandle();

        // この後の ImGui はバックバッファへ描くので、描画先をバックバッファへ戻す
        if (RenderTarget* const backBuffer = targets_->GetRenderTarget(RenderTargetNames::BackBuffer)) {
            backBuffer->Begin(cmdList, { .clear = false, .depth = DepthBinding::None });
        }
        return true;
    }

    std::vector<SceneSelectionOutline::MaskDraw> SceneSelectionOutline::CollectMaskDraws(
        const GameObject& selected, const GameObjectManager* objects) const
    {
        std::vector<const GameObject*> candidates{ &selected };
        if (objects) {
            for (const GameObject* const descendant : SceneHierarchy::CollectDescendants(*objects, selected)) {
                candidates.push_back(descendant);
            }
        }

        // 描画の登録と同じ条件（オブジェクトが有効・削除の印なし・部品が有効）で、画面に入るものだけを描く
        std::vector<MaskDraw> draws;
        for (const GameObject* const object : candidates) {
            if (!object->IsActive() || object->IsMarkedForDestroy()) {
                continue;
            }
            MeshRendererComponent* const mesh = object->GetComponent<MeshRendererComponent>();
            if (!mesh || !mesh->IsEnabled()) {
                continue;
            }
            Model* const model = mesh->GetModel();
            TransformComponent* const transform = mesh->GetTransformComponent();
            if (!model || !model->IsInitialized() || !model->GetModelResource() || !transform) {
                continue;
            }
            if (!ModelVisibility::IsModelInView(frustum_, mesh->GetWorldBoundingBox())) {
                continue;
            }

            // 頂点を変形しないモデルはシーンと同じ LOD の形で描く
            MaskDraw draw;
            draw.model = model;
            draw.world = transform->Get().GetWorldMatrix();
            draw.lodIndex = model->HasDeformedVertices()
                ? 0u
                : ModelVisibility::SelectLod(*model->GetModelResource(), draw.world, camera_, mesh->GetBoundsPadding());
            draws.push_back(draw);
        }
        return draws;
    }

    void SceneSelectionOutline::RecordMask(ID3D12GraphicsCommandList* cmdList, RenderTarget& mask,
        const std::vector<MaskDraw>& draws)
    {
        Barrier::Transition(cmdList, sceneDepth_->Resource(),
            D3D12_RESOURCE_STATE_DEPTH_READ | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);

        static constexpr float kClearColor[4] = {};
        mask.Begin(cmdList, { .clear = true, .depth = DepthBinding::None, .clearColor = kClearColor });

        cmdList->SetGraphicsRootSignature(maskRootSignature_.Get());
        cmdList->SetPipelineState(maskPipeline_.Get());
        cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        cmdList->SetGraphicsRootDescriptorTable(1, sceneDepth_->GetDepthSRVHandle());

        MaskConstants constants{};
        constants.depthParams[0] = nearZ_;
        constants.depthParams[1] = farZ_;
        constants.depthParams[2] = orthographic_ ? 1.0f : 0.0f;
        constants.depthParams[3] = kDepthMargin;
        constants.maskToDepth[0] = static_cast<float>(sceneDepth_->GetWidth()) / static_cast<float>(mask.GetWidth());
        constants.maskToDepth[1] = static_cast<float>(sceneDepth_->GetHeight()) / static_cast<float>(mask.GetHeight());

        for (const MaskDraw& draw : draws) {
            const ModelResource& resource = *draw.model->GetModelResource();
            constants.worldViewProjection = draw.world * viewProjection_;
            cmdList->SetGraphicsRoot32BitConstants(0, kMaskConstantCount, &constants, 0);
            cmdList->IASetVertexBuffers(0, 1, &draw.vertexBuffer);
            cmdList->IASetIndexBuffer(&resource.GetIndexBufferView());
            for (const SubMeshData& subMesh : resource.GetSubMeshes()) {
                const SubMeshLodRange& range = subMesh.GetLod(draw.lodIndex);
                cmdList->DrawIndexedInstanced(range.indexCount, 1, range.startIndex, 0, 0);
            }
        }

        mask.End(cmdList);
    }

    void SceneSelectionOutline::RecordComposite(ID3D12GraphicsCommandList* cmdList, RenderTarget& scene,
        RenderTarget& mask, RenderTarget& output, float displayedWidth)
    {
        Barrier::Transition(cmdList, scene.Resource(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        output.Begin(cmdList, { .clear = false, .depth = DepthBinding::None });

        cmdList->SetGraphicsRootSignature(compositeRootSignature_.Get());
        cmdList->SetPipelineState(compositePipeline_.Get());
        cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

        // 線の太さは画面のピクセルで決め、絵が縮めて出されるぶん太くする
        const float pixelScale = (displayedWidth > 0.0f)
            ? static_cast<float>(output.GetWidth()) / displayedWidth
            : 1.0f;
        const Vector4& color = cvColor.Get();
        CompositeConstants constants{};
        constants.color[0] = SrgbToLinear(color.x);
        constants.color[1] = SrgbToLinear(color.y);
        constants.color[2] = SrgbToLinear(color.z);
        constants.color[3] = 1.0f;
        constants.width = std::clamp(cvWidth.Get() * pixelScale, 1.0f, kMaxWidthPixels);
        constants.hiddenOpacity = std::clamp(cvHiddenOpacity.Get(), 0.0f, 1.0f);
        cmdList->SetGraphicsRoot32BitConstants(0, kCompositeConstantCount, &constants, 0);
        cmdList->SetGraphicsRootDescriptorTable(1, scene.GetSRVHandle());
        cmdList->SetGraphicsRootDescriptorTable(2, mask.GetSRVHandle());
        cmdList->DrawInstanced(3, 1, 0, 0);

        output.End(cmdList);
    }
}

#endif // CORE_EDITOR
