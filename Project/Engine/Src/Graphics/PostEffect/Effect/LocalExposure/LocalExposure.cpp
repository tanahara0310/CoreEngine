#include "pch.h"
#include "LocalExposure.h"
#include "Editor/ImGui/ImguiManager.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/PostEffect/Graph/PostEffectGraphBuilder.h"
#include "Utility/CVar/CVar.h"
#include "Utility/Logger/Logger.h"
#include <algorithm>


namespace CoreEngine
{
    namespace
    {
        CVar<bool> cvEnabled{
            "r.LocalExposure.Enabled", true,
            "ローカル露出（局所トーンマッピング）を有効にする",
            CVarRange{}, CVarFlags::NoUI };

        CVar<float> cvHighlightContrast{
            "r.LocalExposure.HighlightContrast", 0.8f,
            "中間グレーより明るい低周波成分の圧縮率。1で無効、小さいほど空や明部が抑えられる。"
            "効かせすぎると HDR 写真のような眠い絵になる",
            CVarRange{ 0.3f, 1.0f } };

        CVar<float> cvShadowContrast{
            "r.LocalExposure.ShadowContrast", 0.9f,
            "中間グレーより暗い低周波成分の圧縮率。1で無効、小さいほど影が持ち上がる",
            CVarRange{ 0.3f, 1.0f } };

        CVar<float> cvDetailStrength{
            "r.LocalExposure.DetailStrength", 1.0f,
            "ディテール層（模様・質感のコントラスト）の倍率。通常は 1 のまま",
            CVarRange{ 0.5f, 2.0f } };

        CVar<float> cvMiddleGreyBias{
            "r.LocalExposure.MiddleGreyBias", 0.0f,
            "明部/暗部を分けるアンカーの EV オフセット。夜間など全体が暗いシーンで"
            "全画素が暗部扱いになるときに下げる",
            CVarRange{ -6.0f, 6.0f } };

        CVar<float> cvRangeSigma{
            "r.LocalExposure.RangeSigma", 1.0f,
            "エッジ復元（バイラテラル）の輝度許容幅 [EV]。小さいほどハロが消えるが、"
            "小さすぎるとベース層が効かなくなる",
            CVarRange{ 0.25f, 4.0f } };

        constexpr const char* kCVarPrefix = "r.LocalExposure";
    }

    void LocalExposure::OnCreateResources()
    {
        internalPipelinesReady_ = BuildInternalPipelines({
            { downsamplePipeline_, L"LocalExposureDownsample.CS.hlsl", "Downsample" },
            { blurPipeline_,       L"LocalExposureBlur.CS.hlsl",       "Blur" },
        });
        if (!internalPipelinesReady_) {
            Logger::GetInstance().Warnf(LogCategory::Graphics,
                "LocalExposure: Downsample/Blur パイプラインの構築に失敗（ローカル露出は無効）");
        }
    }

    // Downsample → BlurH → BlurV → Apply の 4 パスを宣言する。
    // 中間 2 枚は一時リソースなので、フレームをまたいで持ち越さない
    void LocalExposure::BuildPasses(PostEffectGraphBuilder& builder)
    {
        // パイプラインが無いフレームは何もせず素通し（積まなければ前段の出力がそのまま次段へ行く）
        if (!internalPipelinesReady_) {
            return;
        }

        baseWidth_  = builder.BaseWidth();
        baseHeight_ = builder.BaseHeight();
        if (baseWidth_ == 0 || baseHeight_ == 0) {
            return;
        }

        const float lowResScale = 1.0f / static_cast<float>(kBaseDivisor);
        const PostEffectResourceRef logLum  = builder.CreateTransient(lowResScale, DXGI_FORMAT_R16_FLOAT);
        const PostEffectResourceRef blurredH = builder.CreateTransient(lowResScale, DXGI_FORMAT_R16_FLOAT);
        const PostEffectResourceRef blurredV = builder.CreateTransient(lowResScale, DXGI_FORMAT_R16_FLOAT);
        if (!logLum.IsValid() || !blurredH.IsValid() || !blurredV.IsValid()) {
            return;
        }

        builder.AddComputePass(
            "LocalExposure.Downsample", { builder.Input() }, logLum,
            [this](const PostEffectPassContext& passContext) { RecordDownsample(passContext); });

        builder.AddComputePass(
            "LocalExposure.BlurH", { logLum }, blurredH,
            [this](const PostEffectPassContext& passContext) { RecordBlur(passContext, /*horizontal*/ true); });

        builder.AddComputePass(
            "LocalExposure.BlurV", { blurredH }, blurredV,
            [this](const PostEffectPassContext& passContext) { RecordBlur(passContext, /*horizontal*/ false); });

        builder.AddComputePass(
            "LocalExposure.Apply", { builder.Input(), blurredV }, builder.ChainOutput(),
            [this](const PostEffectPassContext& passContext) { RecordApply(passContext); });
    }

    // ベース層の生成。1/8 解像度の対数輝度へ落とす
    void LocalExposure::RecordDownsample(const PostEffectPassContext& context)
    {
        if (context.reads.empty()) {
            return;
        }

        // 出力ターゲットの実寸法をベース層寸法の正とする（プールの丸めと食い違わないように）
        lowResWidth_  = context.width;
        lowResHeight_ = context.height;

        DownsampleParams params{};
        params.outputSize[0] = lowResWidth_;
        params.outputSize[1] = lowResHeight_;
        params.sourceSize[0] = baseWidth_;
        params.sourceSize[1] = baseHeight_;

        DispatchPass(context.cmdList, downsamplePipeline_,
            { { "gTexture", context.reads[0] }, { "gOutput", context.output } },
            { { "DownsampleParams", UploadConstants(params) } },
            lowResWidth_, lowResHeight_);
    }

    // 分離ガウス。横 → 縦の 2 回に分けることで、サンプル数が O(n^2) から O(n) になる
    void LocalExposure::RecordBlur(const PostEffectPassContext& context, bool horizontal)
    {
        if (context.reads.empty()) {
            return;
        }

        BlurParams params{};
        params.textureSize[0] = lowResWidth_;
        params.textureSize[1] = lowResHeight_;
        params.direction[0]   = horizontal ? 1u : 0u;
        params.direction[1]   = horizontal ? 0u : 1u;

        DispatchPass(context.cmdList, blurPipeline_,
            { { "gSource", context.reads[0] }, { "gOutput", context.output } },
            { { "BlurParams", UploadConstants(params) } },
            lowResWidth_, lowResHeight_);
    }

    // 適用パス。ぼかしたベース層をフル解像度輝度をガイドに再構成してからトーンを圧縮する
    // （素直に拡大するとエッジでハロー（縁の光り）が出る）
    void LocalExposure::RecordApply(const PostEffectPassContext& context)
    {
        if (context.reads.size() < 2) {
            return;
        }

        ApplyParams params{};
        params.screenSize[0]     = context.width;
        params.screenSize[1]     = context.height;
        params.baseSize[0]       = lowResWidth_;
        params.baseSize[1]       = lowResHeight_;
        params.highlightContrast = cvHighlightContrast.Get();
        params.shadowContrast    = cvShadowContrast.Get();
        params.detailStrength    = cvDetailStrength.Get();
        // 中間グレーは露出後の明るさに置く。露出前の対数輝度と比べるため露出の分だけ下げる
        params.middleGreyBias    = cvMiddleGreyBias.Get() - exposureEV_;
        params.rangeSigma        = cvRangeSigma.Get();

        // 適用は基底が構築した PSO（GetComputeShaderPath が返す LocalExposure.CS.hlsl）を使う
        DispatchPass(context.cmdList,
            { { "gTexture", context.reads[0] }, { "gBlurredLogLum", context.reads[1] }, { "gOutput", context.output } },
            { { "LocalExposureParams", UploadConstants(params) } },
            context.width, context.height);
    }

    void LocalExposure::DrawImGui()
    {
#ifdef CORE_EDITOR
        DrawCVarEffectImGui("LocalExposureParams", kCVarPrefix);
#endif // CORE_EDITOR
    }

    CVar<bool>* LocalExposure::GetEnabledCVar() const
    {
        return &cvEnabled;
    }
}
