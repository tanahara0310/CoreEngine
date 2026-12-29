#include "pch.h"
#include "Utility/CVar/CVar.h"
#include "Editor/ImGui/CVarPanel.h"
#include "CASTechnique.h"
#include "Graphics/RHI/Resource/ResourceFactory.h"
#include "Graphics/Render/RenderTarget/RenderTargetManager.h"
#include "Graphics/Render/RenderTarget/RenderTarget.h"
#include "Graphics/Render/RenderTarget/RenderTargetNames.h"
#include "Graphics/Render/Pass/RenderPass.h"
#include "Graphics/RootSignature/ShaderBinder.h"
#include "Graphics/Upscaling/Upscaling.h"
#include <cassert>
#include <iterator>

#ifdef CORE_EDITOR
#include "Editor/ImGui/ImguiManager.h"
#endif

namespace CoreEngine
{
    namespace
    {
        CVar<bool> cvEnabled{
            "r.CAS.Enabled", true,
            "CAS（コントラスト適応シャープ）を有効にする",
            CVarRange{}, CVarFlags::NoUI };

        CVar<float> cvSharpness{
            "r.CAS.Sharpness", 0.5f,
            "シャープの強さ。0 = 最弱 / 1 = 最強",
            CVarRange{ 0.0f, 1.0f } };

        constexpr const char* kCVarPrefix = "r.CAS";

        /// @brief CAS.PS.hlsl の契約
        namespace CASBind {
            enum Slot : size_t { gSceneColor, CASParams, Count };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "gSceneColor", ShaderBindingType::SRV, BindingUsage::Required }, // t0
                { "CASParams",   ShaderBindingType::CBV, BindingUsage::Required }, // b0
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }
    }

    void CASTechnique::Initialize(GraphicsCore* dxCommon)
    {
        RenderingTechniqueBase::Initialize(dxCommon);
        bindings_ = ResolveBindingTable(CASBind::kDecls);
    }

    std::optional<float> CASTechnique::GetFrameSharpness() const
    {
        if (!Upscaling::IsTemporal()) {
            return IsEnabled() ? std::optional<float>(cvSharpness.Get()) : std::nullopt;
        }
        // FSR は、重ねる計算の中でくっきりさせる
        const float sharpness = UpscaleCVars::Sharpness.Get();
        const bool isWanted = Upscaling::GetActiveMethod() == UpscaleMethod::DLSS && sharpness > 0.0f
            && static_cast<UpscaleDebugView>(UpscaleCVars::DebugView.Get()) == UpscaleDebugView::None;
        return isWanted ? std::optional<float>(sharpness) : std::nullopt;
    }

    void CASTechnique::Execute(const RenderContext& context, D3D12_GPU_DESCRIPTOR_HANDLE& outputSrvHandle)
    {
        outputSrvHandle = {};

        // 調整値は CVar が保持する。UI・設定復元のどの経路で変わってもここで取り込む
        const std::optional<float> sharpness = GetFrameSharpness();
        params_.sharpness = sharpness.value_or(0.0f);

        if (!sharpness || !context.renderTargetManager || !context.frameBlackboard
            || !context.dxCommon) {
            return;
        }

        auto* cmdList = context.cmdList;

        RenderTarget* casTarget = context.renderTargetManager->GetRenderTarget(RenderTargetNames::CASOutput);
        if (!casTarget) {
            return;
        }

        // 入力が解決できない場合は何も描かない。
        // ここで空の CASOutput を後段へ渡すと画面が消えるため、必ず先に確認する。
        D3D12_GPU_DESCRIPTOR_HANDLE inputHandle{};
        if (!context.frameBlackboard->TryGetSrvHandle(inputResourceName_, inputHandle)) {
            return;
        }

        params_.screenSize[0] = static_cast<float>(casTarget->GetWidth());
        params_.screenSize[1] = static_cast<float>(casTarget->GetHeight());

        // 今フレームぶんの定数を確保する。フレームを跨いで使い回さないので、
        // GPU が前フレームを描いている最中に CPU が値を書き潰すことがない
        const D3D12_GPU_VIRTUAL_ADDRESS cbAddress =
            context.dxCommon->GetUploadRing().AllocateConstants(params_);

        casTarget->Begin(cmdList);

        cmdList->SetGraphicsRootSignature(rootSignatureManager_->GetRootSignature());
        cmdList->SetPipelineState(pipelineStateManager_.GetPipelineState(BlendMode::kBlendModeNone));

        ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Graphics);
        binder.Set(bindings_[CASBind::gSceneColor], inputHandle);
        if (cbAddress != 0) {
            binder.Set(bindings_[CASBind::CASParams], cbAddress);
        }

        binder.ValidateBeforeDraw(bindings_);
        DrawFullscreenQuad(cmdList);

        casTarget->End(cmdList);

        outputSrvHandle = casTarget->GetSRVHandle();
    }

    void CASTechnique::OnResize(uint32_t width, uint32_t height)
    {
        params_.screenSize[0] = static_cast<float>(width);
        params_.screenSize[1] = static_cast<float>(height);
    }

    void CASTechnique::DrawImGui()
    {
#ifdef CORE_EDITOR
        ImGui::PushID("CASParams");

        // パラメータ UI は CVar から自動生成される（値は毎フレーム Execute で取り込まれる）
        CVarUI::DrawTree(kCVarPrefix);
        ImGui::TextWrapped("TAA でぼけた分を戻す。上げすぎると輪郭が硬くなる（0.5 前後が標準）");

        if (ImGui::Button("デフォルトに戻す")) {
            CVarUI::ResetTree(kCVarPrefix);
        }

        ImGui::PopID();
#endif
    }

    const std::wstring& CASTechnique::GetPixelShaderPath() const
    {
        static const std::wstring path = L"CAS.PS.hlsl";
        return path;
    }

    void CASTechnique::SetParams(const CASParams& params)
    {
        params_ = params;
    }

    CVar<bool>* CASTechnique::GetEnabledCVar() const
    {
        return &cvEnabled;
    }
}
