#include "pch.h"
#include "Utility/CVar/CVar.h"
#include "Editor/ImGui/CVarPanel.h"
#include "TAATechnique.h"
#include "Graphics/RHI/Resource/ResourceFactory.h"
#include "Graphics/Render/GBuffer/GBufferManager.h"
#include "Graphics/Render/RenderTarget/RenderTargetManager.h"
#include "Graphics/Render/RenderTarget/RenderTarget.h"
#include "Graphics/Render/RenderTarget/RenderTargetNames.h"
#include "Graphics/Render/Pass/RenderPass.h"
#include "Graphics/RootSignature/ShaderBinder.h"
#include "Camera/View/ViewInfo.h"
#include <cassert>
#include <cstring>
#include <iterator>

#ifdef CORE_EDITOR
#include "Editor/ImGui/ImguiManager.h"
#endif

namespace CoreEngine
{
    namespace
    {
        CVar<bool> cvEnabled{
            "r.TAA.Enabled", true,
            "TAA（テンポラル アンチエイリアシング）を有効にする",
            CVarRange{}, CVarFlags::NoUI };

        CVar<float> cvBlendAlpha{
            "r.TAA.BlendAlpha", 0.1f,
            "現フレームの寄与率。小さいほど滑らかだが残像寄りになる",
            CVarRange{ 0.01f, 1.0f } };

        CVar<float> cvBlendAlphaMax{
            "r.TAA.BlendAlphaMax", 0.9f,
            "水面と鏡のような面の画素で、履歴と現フレームが食い違うときに使う寄与率の上限"
            "（ほかの画素は BlendAlpha 固定。BlendAlpha と同値にすると全部固定になる）",
            CVarRange{ 0.01f, 1.0f } };

        CVar<float> cvMirrorRoughness{
            "r.TAA.MirrorRoughness", 0.2f,
            "レイトレーシングで物が映る面のうち、粗さがこの値より小さい面を鏡として扱い、"
            "映った像が動いたときに現フレームを多く使う（0 = 扱わない）",
            CVarRange{ 0.0f, 1.0f } };

        CVar<float> cvClampScale{
            "r.TAA.ClampScale", 1.0f,
            "近傍 AABB の拡張率。大きいほどゴーストが出やすく、小さいほどちらつく",
            CVarRange{ 0.1f, 4.0f } };

        constexpr const char* kCVarPrefix = "r.TAA";

        /// @brief TAA.PS.hlsl の契約
        namespace TAABind {
            enum Slot : size_t {
                gSceneColor, gHistoryColor, gMotionVector, gSceneDepth, gRTReflection, gNormalRoughness, TAAParams, Count };
            inline constexpr ShaderBindingDecl kDecls[] = {
                // FrameBlackboard から取れたフレームだけ差す
                { "gSceneColor",   ShaderBindingType::SRV, BindingUsage::Conditional }, // t0
                { "gHistoryColor", ShaderBindingType::SRV, BindingUsage::Required },    // t1
                // FrameBlackboard から取れたフレームだけ差す
                { "gMotionVector", ShaderBindingType::SRV, BindingUsage::Conditional }, // t2
                // FrameBlackboard から取れたフレームだけ差す
                { "gSceneDepth",   ShaderBindingType::SRV, BindingUsage::Conditional }, // t3
                { "gRTReflection",    ShaderBindingType::SRV, BindingUsage::Required }, // t4
                { "gNormalRoughness", ShaderBindingType::SRV, BindingUsage::Required }, // t5
                { "TAAParams",     ShaderBindingType::CBV, BindingUsage::Required },    // b0
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }
    }

    void TAATechnique::Initialize(GraphicsCore* dxCommon)
    {
        RenderingTechniqueBase::Initialize(dxCommon);
        bindings_ = ResolveBindingTable(TAABind::kDecls);
    }

    const char* TAATechnique::GetHistoryTargetName(uint32_t index)
    {
        return (index == 0) ? RenderTargetNames::TAAHistoryA : RenderTargetNames::TAAHistoryB;
    }

    void TAATechnique::Execute(const RenderContext& context, D3D12_GPU_DESCRIPTOR_HANDLE& outputSrvHandle)
    {
        outputSrvHandle = {};

        // 調整値は CVar が保持する。UI・設定復元のどの経路で変わってもここで取り込む
        params_.blendAlpha = cvBlendAlpha.Get();
        params_.blendAlphaMax = (std::max)(cvBlendAlphaMax.Get(), params_.blendAlpha);
        params_.clampScale = cvClampScale.Get();

        if (!IsEnabled() || !context.renderTargetManager || !context.frameBlackboard
            || !context.gBufferManager || !context.dxCommon) {
            return;
        }

        auto* renderTargetManager = context.renderTargetManager;
        auto* cmdList = context.cmdList;

        // 書き込み先は frameNumber の偶奇だけで決まる（RenderPipeline の論理名登録と同じ基準）
        const uint32_t writeIndex = GetWriteHistoryIndex(context.frameNumber);
        const uint32_t readIndex = 1u - writeIndex;

        RenderTarget* writeTarget = renderTargetManager->GetRenderTarget(GetHistoryTargetName(writeIndex));
        RenderTarget* readTarget = renderTargetManager->GetRenderTarget(GetHistoryTargetName(readIndex));
        if (!writeTarget || !readTarget) {
            return;
        }

        // 前フレームから連続して実行されていなければ履歴は信用できない。
        // （TAA を途中で有効化した / シーンを切り替えた / リサイズした 直後）
        const bool continuous = historyValid_ && (context.frameNumber == lastExecutedFrame_ + 1ull);
        params_.disableHistory = continuous ? 0.0f : 1.0f;

        params_.screenSize[0] = static_cast<float>(context.gBufferManager->GetWidth());
        params_.screenSize[1] = static_cast<float>(context.gBufferManager->GetHeight());

        // 背景（空）の画素の動きを求めるための今フレームの逆行列と前フレームの行列
        const ViewInfo* gameView = nullptr;
        if (context.frameViews && context.frameViews->GameView().isValid) {
            gameView = &context.frameViews->GameView();
        }
        if (gameView) {
            std::memcpy(params_.invViewProj, &gameView->invViewProjection, sizeof(params_.invViewProj));
            const void* prevSource = hasPrevViewProj_
                ? static_cast<const void*>(prevViewProj_)
                : static_cast<const void*>(&gameView->viewProjection);
            std::memcpy(params_.prevViewProj, prevSource, sizeof(params_.prevViewProj));
        }

        // 物の映り込みがあるフレームだけ、鏡のような面を見分ける
        D3D12_GPU_DESCRIPTOR_HANDLE reflectionHandle{};
        const bool hasReflection =
            context.frameBlackboard->TryGetSrvHandle(FrameBlackboard::RTReflection, reflectionHandle);
        params_.mirrorRoughness = hasReflection ? cvMirrorRoughness.Get() : 0.0f;

        // 今フレームのスライスへ書き込む（フレームオーバーラップ対応）
        const D3D12_GPU_VIRTUAL_ADDRESS cbAddress =
            context.dxCommon->GetUploadRing().AllocateConstants(params_);

        writeTarget->Begin(cmdList);

        cmdList->SetGraphicsRootSignature(rootSignatureManager_->GetRootSignature());
        cmdList->SetPipelineState(pipelineStateManager_.GetPipelineState(BlendMode::kBlendModeNone));

        ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Graphics);

        // t0: 現フレームの SceneColor（ビュー依存のため Blackboard 経由で取る）
        D3D12_GPU_DESCRIPTOR_HANDLE sceneColorHandle{};
        if (context.frameBlackboard->TryGetSrvHandle(FrameBlackboard::SceneColor, sceneColorHandle)) {
            binder.Set(bindings_[TAABind::gSceneColor], sceneColorHandle);
        }

        // t1: 前フレームの TAA 出力
        binder.Set(bindings_[TAABind::gHistoryColor], readTarget->GetSRVHandle());

        // t2: モーションベクター（GBuffer 産の NDC 差分）
        D3D12_GPU_DESCRIPTOR_HANDLE motionHandle{};
        if (context.frameBlackboard->TryGetSrvHandle(FrameBlackboard::GBufferMotionVector, motionHandle)) {
            binder.Set(bindings_[TAABind::gMotionVector], motionHandle);
        }

        // t3: SceneDepth（背景画素の判定と再投影）
        D3D12_GPU_DESCRIPTOR_HANDLE depthHandle{};
        if (context.frameBlackboard->TryGetSrvHandle(FrameBlackboard::SceneDepth, depthHandle)) {
            binder.Set(bindings_[TAABind::gSceneDepth], depthHandle);
        }

        // t4・t5: 物の映り込みと粗さ（映り込みが無いフレームは読まれないので、代わりに履歴を差す）
        binder.Set(bindings_[TAABind::gRTReflection], hasReflection ? reflectionHandle : readTarget->GetSRVHandle());
        binder.Set(bindings_[TAABind::gNormalRoughness],
            context.gBufferManager->GetSRVHandle(GBufferManager::Target::NormalRoughness));

        if (cbAddress != 0) {
            binder.Set(bindings_[TAABind::TAAParams], cbAddress);
        }

        binder.ValidateBeforeDraw(bindings_);
        DrawFullscreenQuad(cmdList);

        writeTarget->End(cmdList);

        if (gameView) {
            std::memcpy(prevViewProj_, &gameView->viewProjection, sizeof(prevViewProj_));
            hasPrevViewProj_ = true;
        }

        historyValid_ = true;
        lastExecutedFrame_ = context.frameNumber;

        outputSrvHandle = writeTarget->GetSRVHandle();
    }

    void TAATechnique::OnResize(uint32_t width, uint32_t height)
    {
        params_.screenSize[0] = static_cast<float>(width);
        params_.screenSize[1] = static_cast<float>(height);

        // 解像度が変わると履歴の画素対応が崩れるため破棄する
        historyValid_ = false;
    }

    void TAATechnique::SetJitter(float ndcX, float ndcY, uint64_t frameNumber)
    {
        // 同一フレーム内の再呼び出し（View が複数ある場合）では前回値を進めない。
        // 進めてしまうと差分が 0 になり、ジッタ補正が効かなくなる。
        if (jitterInitialized_ && frameNumber == lastJitterFrame_) {
            return;
        }

        // フレームが飛んでいる場合は前フレームのジッタが当てにならないので補正しない
        const bool continuous = jitterInitialized_ && (frameNumber == lastJitterFrame_ + 1ull);
        params_.jitterDelta[0] = continuous ? (ndcX - prevJitterX_) : 0.0f;
        params_.jitterDelta[1] = continuous ? (ndcY - prevJitterY_) : 0.0f;

        prevJitterX_ = ndcX;
        prevJitterY_ = ndcY;
        lastJitterFrame_ = frameNumber;
        jitterInitialized_ = true;
    }

    void TAATechnique::DrawImGui()
    {
#ifdef CORE_EDITOR
        ImGui::PushID("TAAParams");

        // パラメータ UI は CVar から自動生成される（値は毎フレーム Execute で取り込まれる）
        CVarUI::DrawTree(kCVarPrefix);

        ImGui::Text("履歴: %s", historyValid_ ? "有効" : "無効（次フレームで再構築）");
        if (ImGui::Button("履歴をリセット")) {
            InvalidateHistory();
        }

        if (ImGui::Button("デフォルトに戻す")) {
            CVarUI::ResetTree(kCVarPrefix);
        }

        ImGui::PopID();
#endif
    }

    const std::wstring& TAATechnique::GetPixelShaderPath() const
    {
        static const std::wstring path = L"TAA.PS.hlsl";
        return path;
    }

    CVar<bool>* TAATechnique::GetEnabledCVar() const
    {
        return &cvEnabled;
    }
}
