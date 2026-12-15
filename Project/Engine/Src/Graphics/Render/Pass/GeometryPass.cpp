#include "pch.h"
#include "GeometryPass.h"
#include "Graphics/Fog/FogManager.h"
#include "Graphics/Render/FrameBlackboard.h"
#include "Graphics/Render/Render.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/Render/RenderManager.h"
#include "Graphics/Render/RenderTarget/RenderTarget.h"
#include "Graphics/Render/RenderTarget/RenderTargetManager.h"
#include "Scene/SceneManager.h"
#include "Graphics/Render/RenderGraph.h"
#include <cassert>

namespace CoreEngine
{
    void ForwardQueuePassBase::DeclareResources(RenderGraphBuilder& builder, [[maybe_unused]] const RenderContext& context)
    {
        // SceneColor に上乗せしつつ、SceneDepth へは書き込む。
        //
        // 以前はここを read-only（DEPTH_READ | PIXEL_SHADER_RESOURCE）として宣言していたが、
        // このパスで描かれる物は実際には深度を書く必要がある。GeometryPass の後段には
        // SkyBoxQueuePass(Sky,10) と VolumetricCloudPass(Sky,20) が並んでおり、どちらも
        // SceneDepth を見て「ジオメトリが居ない画素だけ描く」判断をするため、
        // フォワードで描いた物が深度を残さないと空と雲に塗り潰されて消える。
        // 同じパス内でもモデルパーティクル(400)の後にグリッド(450)・ライン(500)が来るので、
        // 深度を書かないと床のラインが粒を突き抜けて見える。
        //
        // 宣言と実態が食い違っていたため、リソース状態が実際に DEPTH_READ へ遷移した
        // フレームでは深度書き込み付き PSO の Draw が
        // D3D12 ERROR #538 INVALID_SUBRESOURCE_STATE で落ちていた。
        // このパスは SceneDepth をテクスチャとしては読まない（Grid / Line / Particle の
        // どのシェーダーも深度をサンプルしない）ので、SRV 状態を兼ねる必要もない。
        builder.Read(FrameBlackboard::SceneColor, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        builder.Write(FrameBlackboard::SceneDepth, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        builder.Write(FrameBlackboard::SceneColor, D3D12_RESOURCE_STATE_RENDER_TARGET);
    }

    void ForwardQueuePassBase::ConfigureForView(const RenderContext& context)
    {
        SetRenderTargetName(context.viewSettings.sceneColorTargetName);
    }

    void ForwardQueuePassBase::Execute(const RenderContext& context)
    {
        if (!context.renderTargetManager) {
#ifdef _DEBUG
            OutputDebugStringA("ERROR: ForwardQueuePass: RenderTargetManager is null in RenderContext!\n");
#endif
            assert(false && "ForwardQueuePass requires RenderTargetManager in RenderContext");
            return;
        }

        RenderTarget* targetToUse = context.renderTargetManager->GetRenderTarget(targetName_);
        if (!targetToUse) {
#ifdef _DEBUG
            std::string msg = "ERROR: ForwardQueuePass: RenderTarget '" + targetName_ + "' not found!\n";
            OutputDebugStringA(msg.c_str());
#endif
            assert(false && "ForwardQueuePass requires a valid RenderTarget.");
            return;
        }

        if (!context.dxCommon) {
            assert(false && "ForwardQueuePass requires GraphicsCore in RenderContext");
            return;
        }

        auto* cmdList = context.cmdList;

        // DeferredLightingPass が先に書き込んでいる場合はクリアしない
        targetToUse->Begin(cmdList, { .clear = ShouldClear() });

        if (context.renderManager) {
            // パス分離契約 2: 描画に必要な状態は先行パスに依存せず自分で設定する。
            // 描画に使うビューは EngineSystem がフレーム先頭で RenderManager へ渡し済み
            // （FrameViews）。パスごとにカメラを差し込む必要はない。
            context.renderManager->SetDebugLineRenderingEnabled(true);

            DrawQueue(context);
        }

        targetToUse->End(cmdList);

        // SceneColor は RegisterFrameResources で同一の実体が登録済みのため、
        // 実行中の Blackboard 再登録は行わない（パス分離契約 3）。
    }

    void GeometryPass::DrawQueue(const RenderContext& context)
    {
        context.renderManager->DrawMainQueuePass(context.cmdList, context.viewSettings.viewType);
    }

    void SkyBoxQueuePass::DrawQueue(const RenderContext& context)
    {
        context.renderManager->DrawSkyQueuePass(context.cmdList, context.viewSettings.viewType);
    }

    void TransparentQueuePass::DeclareResources(RenderGraphBuilder& builder, const RenderContext& context)
    {
        ForwardQueuePassBase::DeclareResources(builder, context);
        // シェーダーグラフの Scene Color が読む画面の色の写し
        if (context.sceneColorRead) {
            builder.Read(FrameBlackboard::SceneColorSnapshot, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        }
        if (context.viewSettings.viewType == RenderViewType::GameView
            && context.fogManager && context.fogManager->IsVolumetricRequested()) {
            builder.Read(FrameBlackboard::VolumetricFog,
                D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        }
    }

    void TransparentQueuePass::DrawQueue(const RenderContext& context)
    {
        context.renderManager->DrawTransparentQueuePass(context.cmdList, context.viewSettings.viewType);
    }

    void LineQueuePass::DrawQueue(const RenderContext& context)
    {
        context.renderManager->DrawLineQueuePass(context.cmdList, context.viewSettings.viewType);
    }
}
