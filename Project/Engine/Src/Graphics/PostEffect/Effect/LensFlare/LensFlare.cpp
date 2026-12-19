#include "pch.h"
#include "LensFlare.h"
#include "Editor/ImGui/ImguiManager.h"
#include "Utility/Logger/Logger.h"
#include "Graphics/RHI/Resource/UavTexture.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RHI/Descriptor/DescriptorAllocator.h"
#include "Graphics/RHI/Barrier/BarrierBatch.h"
#include "Camera/View/ViewInfo.h"
#include "Utility/CVar/CVar.h"
#include "Utility/FrameRate/Time.h"
#ifdef CORE_EDITOR
#include "Editor/ImGui/CVarPanel.h"
#endif
#include <algorithm>
#include <cmath>
#include <string>


namespace CoreEngine
{
    namespace
    {
        /// にじみの強さ 1 のときに、拾った光の何倍をにじみとして広げるか
        constexpr float kGlareScatterBase = 5.0f;
        /// ゴーストの強さ 1 のときの、太陽の明るさに対するゴーストの明るさ
        constexpr float kGhostBase = 0.0005f;
        /// 光芒の強さ 1 のときの、太陽の明るさに対する光芒の付け根の明るさ
        constexpr float kStarburstBase = 0.014f;
        /// 輪の強さ 1 のときの、太陽の明るさに対する輪の明るさ
        constexpr float kHaloBase = 0.00008f;
        /// 光を拾う範囲の最小の半径（画面の高さを 1 とした長さ）
        constexpr float kMinSourceReach = 0.01f;
        /// 光芒の太さの基準にする画面の高さ [px]
        constexpr float kStarburstWidthReferenceHeight = 1080.0f;

        CVar<bool> cvEnabled{
            "r.LensFlare.Enabled", true,
            "レンズフレアを有効にする（大気の太陽で出る）",
            CVarRange{}, CVarFlags::NoUI };

        CVar<float> cvIntensity{
            "r.LensFlare.Intensity", 1.0f,
            "にじみ・ゴースト・光芒・輪の全体の強さ",
            CVarRange{ 0.0f, 3.0f } };

        CVar<Vector4> cvTint{
            "r.LensFlare.Tint", Vector4{ 1.0f, 1.0f, 1.0f, 1.0f },
            "全体の色（RGBA）" };

        CVar<float> cvThreshold{
            "r.LensFlare.Threshold", 20.0f,
            "光を拾う明るさの閾値（HDR）。太陽の円とそのすぐ外だけが超える値にする",
            CVarRange{ 0.0f, 100.0f } };

        CVar<float> cvSoftKnee{
            "r.LensFlare.SoftKnee", 0.5f,
            "閾値付近のなめらかさ",
            CVarRange{ 0.0f, 1.0f } };

        CVar<float> cvGlareIntensity{
            "r.LensFlare.Glare.Intensity", 1.0f,
            "光のにじみの強さ。上げると太陽の近くの物の縁が光に食われる",
            CVarRange{ 0.0f, 4.0f } };

        CVar<float> cvGlareTail{
            "r.LensFlare.Glare.Tail", 0.55f,
            "にじみの裾の長さ。小さいほど太陽の近くに集まり、大きいほど遠くまで広がる",
            CVarRange{ 0.4f, 1.2f } };

        CVar<float> cvGlareSourceRadius{
            "r.LensFlare.Glare.SourceRadius", 6.0f,
            "にじみの源にする範囲（太陽の半径の倍数）",
            CVarRange{ 1.5f, 20.0f } };

        CVar<float> cvGhostIntensity{
            "r.LensFlare.Ghost.Intensity", 1.0f,
            "ゴースト（太陽と画面の中心を結ぶ線に並ぶ光の玉）の強さ",
            CVarRange{ 0.0f, 4.0f } };

        CVar<float> cvGhostSize{
            "r.LensFlare.Ghost.Size", 1.0f,
            "ゴーストの大きさの倍率",
            CVarRange{ 0.3f, 3.0f } };

        CVar<float> cvGhostPolygon{
            "r.LensFlare.Ghost.Polygon", 1.0f,
            "ゴーストの形。0 で縁のぼけた丸、1 で絞りの多角形",
            CVarRange{ 0.0f, 1.0f } };

        CVar<float> cvGhostFringe{
            "r.LensFlare.Ghost.Fringe", 0.03f,
            "ゴーストの縁の色ずれ",
            CVarRange{ 0.0f, 0.15f } };

        CVar<int> cvApertureBlades{
            "r.LensFlare.Aperture.Blades", 5,
            "絞り羽根の枚数（ゴーストの角の数・光芒の本数）",
            CVarRange{ 3.0f, 10.0f } };

        CVar<float> cvApertureRotation{
            "r.LensFlare.Aperture.Rotation", 0.3f,
            "絞りの回転 [rad]",
            CVarRange{ 0.0f, 1.047f } };

        CVar<float> cvStarburstIntensity{
            "r.LensFlare.Starburst.Intensity", 0.0f,
            "光芒（太陽から伸びる筋）の強さ",
            CVarRange{ 0.0f, 4.0f } };

        CVar<float> cvStarburstLength{
            "r.LensFlare.Starburst.Length", 0.25f,
            "光芒の長さ（画面の高さに対する割合）",
            CVarRange{ 0.05f, 1.0f } };

        CVar<float> cvStarburstWidth{
            "r.LensFlare.Starburst.Width", 1.2f,
            "光芒の太さ（1080 の高さの画面での画素）",
            CVarRange{ 0.3f, 4.0f } };

        CVar<float> cvHaloIntensity{
            "r.LensFlare.Halo.Intensity", 0.0f,
            "太陽を囲む淡い虹の輪の強さ",
            CVarRange{ 0.0f, 4.0f } };

        CVar<float> cvHaloRadius{
            "r.LensFlare.Halo.Radius", 0.32f,
            "輪の半径（画面の高さに対する割合）",
            CVarRange{ 0.05f, 0.8f } };

        CVar<float> cvHaloWidth{
            "r.LensFlare.Halo.Width", 0.025f,
            "輪の幅（画面の高さに対する割合）",
            CVarRange{ 0.005f, 0.1f } };

        constexpr const char* kCVarPrefix = "r.LensFlare";
    }

    void LensFlare::PrepareFrame(const PostEffectFrameContext& ctx)
    {
        historyReset_ = (lastBuiltFrame_ == 0 || lastBuiltFrame_ + 1 != Time::FrameCount());
        sunValid_ = 0.0f;
        sunRadius_ = 0.0f;
        sunNearScreen_ = false;
        sunUv_[0] = 0.5f;
        sunUv_[1] = 0.5f;

        if (!ctx.view || !ctx.view->isValid || !ctx.sunDirectionValid) {
            return;
        }

        // 太陽の見える向き（光の進む向きの逆）を無限遠の方向として投影する
        const Vector3& sunDir = ctx.sunDirection;
        const Vector3 toSun = { -sunDir.x, -sunDir.y, -sunDir.z };
        const Matrix4x4& vp = ctx.view->viewProjection;
        const float clipX = toSun.x * vp.m[0][0] + toSun.y * vp.m[1][0] + toSun.z * vp.m[2][0];
        const float clipY = toSun.x * vp.m[0][1] + toSun.y * vp.m[1][1] + toSun.z * vp.m[2][1];
        const float clipW = toSun.x * vp.m[0][3] + toSun.y * vp.m[1][3] + toSun.z * vp.m[2][3];
        if (clipW <= 1e-5f) {
            return;
        }

        // TAA の揺れを外した位置
        const float ndcX = clipX / clipW - ctx.view->jitterNdc.x;
        const float ndcY = clipY / clipW - ctx.view->jitterNdc.y;
        sunUv_[0] = ndcX * 0.5f + 0.5f;
        sunUv_[1] = -ndcY * 0.5f + 0.5f;
        sunValid_ = 1.0f;

        // 視半径を画面の高さを 1 とした長さへ（projection の [1][1] は 1 / tan(縦の画角 / 2)）
        sunRadius_ = 0.5f * std::tan(std::max(ctx.sunAngularRadiusRad, 0.0f))
                   * std::fabs(ctx.view->projection.m[1][1]);

        // 光を拾う範囲（画面の高さを 1 とした半径）が画面にかかっているか
        const float projX = std::fabs(ctx.view->projection.m[0][0]);
        const float aspect = (projX > 1e-6f) ? std::fabs(ctx.view->projection.m[1][1]) / projX : 1.0f;
        const float reach = std::max(sunRadius_ * cvGlareSourceRadius.Get(), kMinSourceReach);
        const float reachU = reach / std::max(aspect, 1e-3f);
        sunNearScreen_ = internalPipelinesReady_
            && sunUv_[0] > -reachU && sunUv_[0] < 1.0f + reachU
            && sunUv_[1] > -reach  && sunUv_[1] < 1.0f + reach;
    }

    void LensFlare::OnConfigureRootSignature(RootSignatureConfig& config)
    {
        config.ConfigureSampler("gLinearClamp", SamplerConfig::LinearClamp());
    }

    void LensFlare::OnCreateResources()
    {
        internalPipelinesReady_ = BuildInternalPipelines({
            { sourcePipeline_,    L"LensFlareSource.CS.hlsl",    "Source" },
            { measurePipeline_,   L"LensFlareMeasure.CS.hlsl",   "Measure" },
            { glareDownPipeline_, L"LensFlareGlareDown.CS.hlsl", "GlareDown" },
            { glareUpPipeline_,   L"LensFlareGlareUp.CS.hlsl",   "GlareUp" },
        }) && CreateSunMeasureTarget();
        if (!internalPipelinesReady_) {
            Logger::GetInstance().Warnf(LogCategory::Graphics,
                "LensFlare: 内部パイプラインの構築に失敗（フレアは出さない）");
        }
    }

    bool LensFlare::CreateSunMeasureTarget()
    {
        DescriptorAllocator* descriptorAllocator = graphicsCore_->GetDescriptorAllocator();
        if (!descriptorAllocator) {
            return false;
        }
        if (!UavTexture::Create(graphicsCore_->GetDevice(), *descriptorAllocator, sunMeasure_,
                UavTexture::MakeDesc(1, 1, 1, DXGI_FORMAT_R32G32B32A32_FLOAT),
                sunMeasureSrvHandle_, "LensFlareSunMeasureSRV", sunMeasureUavHandle_, "LensFlareSunMeasureUAV")) {
            Logger::GetInstance().Warnf(LogCategory::Graphics,
                "LensFlare: 太陽の明るさを書くテクスチャの生成に失敗");
            return false;
        }
        return true;
    }

    LensFlare::LensFlareConstants LensFlare::BuildConstants() const
    {
        LensFlareConstants c{};
        c.sunUv[0] = sunUv_[0];
        c.sunUv[1] = sunUv_[1];
        c.sunRadius = sunRadius_;
        c.sunValid = sunValid_;

        c.threshold = cvThreshold.Get();
        c.softKnee = cvSoftKnee.Get();
        c.sourceRadius = cvGlareSourceRadius.Get();

        // 段 i の重みは tail^i。合計で割って、散らす光の量を tail によらず揃える
        const float tail = cvGlareTail.Get();
        float weightSum = 0.0f;
        float weight = 1.0f;
        for (int i = 0; i < kGlareLevelCount; ++i) {
            weightSum += weight;
            weight *= tail;
        }
        c.glareIntensity = cvGlareIntensity.Get() * kGlareScatterBase;
        c.glareNorm = 1.0f / std::max(weightSum, 1e-4f);
        c.historyReset = historyReset_ ? 1.0f : 0.0f;
        c.intensity = cvIntensity.Get();

        c.ghostIntensity = cvGhostIntensity.Get() * kGhostBase;
        c.ghostSize = cvGhostSize.Get();
        c.ghostFringe = cvGhostFringe.Get();
        c.ghostPolygon = cvGhostPolygon.Get();
        c.apertureBlades = static_cast<float>(cvApertureBlades.Get());
        c.apertureRotation = cvApertureRotation.Get();

        c.starburstIntensity = cvStarburstIntensity.Get() * kStarburstBase;
        c.starburstLength = cvStarburstLength.Get();
        c.starburstWidth = cvStarburstWidth.Get() / kStarburstWidthReferenceHeight;

        c.haloIntensity = cvHaloIntensity.Get() * kHaloBase;
        c.haloRadius = cvHaloRadius.Get();
        c.haloWidth = cvHaloWidth.Get();

        const Vector4& tint = cvTint.Get();
        c.tint[0] = tint.x;
        c.tint[1] = tint.y;
        c.tint[2] = tint.z;
        c.tint[3] = tint.w;
        return c;
    }

    void LensFlare::BuildPasses(PostEffectGraphBuilder& builder)
    {
        const uint32_t baseWidth = builder.BaseWidth();
        const uint32_t baseHeight = builder.BaseHeight();
        if (!internalPipelinesReady_ || baseWidth == 0 || baseHeight == 0) {
            return;
        }

        frameConstants_ = BuildConstants();
        frameConstants_.aspect = static_cast<float>(baseWidth) / static_cast<float>(baseHeight);
        frameConstants_.screenSize[0] = baseWidth;
        frameConstants_.screenSize[1] = baseHeight;

        for (int i = 0; i < kGlareLevelCount; ++i) {
            const uint32_t divisor = 1u << (i + 1);
            levelWidth_[i] = std::max(1u, baseWidth / divisor);
            levelHeight_[i] = std::max(1u, baseHeight / divisor);
        }
        frameConstants_.sourceSize[0] = levelWidth_[0];
        frameConstants_.sourceSize[1] = levelHeight_[0];

        std::array<PostEffectResourceRef, kGlareLevelCount> down;
        std::array<PostEffectResourceRef, kGlareLevelCount - 1> up;
        for (int i = 0; i < kGlareLevelCount; ++i) {
            down[i] = builder.CreateTransient(1.0f / static_cast<float>(1u << (i + 1)));
            if (!down[i].IsValid()) {
                return;
            }
        }
        for (int i = 0; i < kGlareLevelCount - 1; ++i) {
            up[i] = builder.CreateTransient(1.0f / static_cast<float>(1u << (i + 1)));
            if (!up[i].IsValid()) {
                return;
            }
        }

        lastBuiltFrame_ = Time::FrameCount();

        // ---- 源と測定: Input → 1/2 ----
        builder.AddComputePass("LensFlare.Source", { builder.Input() }, down[0],
            [this](const PostEffectPassContext& passContext) { RecordSource(passContext); });

        // ---- 下り: 1/2 → 1/4 → … → 1/128 ----
        for (int i = 1; i < kGlareLevelCount; ++i) {
            builder.AddComputePass("LensFlare.GlareDown" + std::to_string(i), { down[i - 1] }, down[i],
                [this, i](const PostEffectPassContext& passContext) { RecordGlareDown(passContext, i); });
        }

        // ---- 上り: 1/128 を 1/64 へ足し込み…最後は 1/2 ----
        for (int i = kGlareLevelCount - 2; i >= 0; --i) {
            const PostEffectResourceRef lower = (i == kGlareLevelCount - 2) ? down[kGlareLevelCount - 1] : up[i + 1];
            builder.AddComputePass("LensFlare.GlareUp" + std::to_string(i), { lower, down[i] }, up[i],
                [this, i](const PostEffectPassContext& passContext) { RecordGlareUp(passContext, i); });
        }

        // ---- 合成: シーン + にじみ + ゴースト・光芒・輪 ----
        builder.AddComputePass("LensFlare.Composite", { builder.Input(), up[0] }, builder.ChainOutput(),
            [this](const PostEffectPassContext& passContext) { RecordComposite(passContext); });
    }

    void LensFlare::RecordSource(const PostEffectPassContext& context)
    {
        if (context.reads.empty()) {
            return;
        }
        auto* cmdList = context.cmdList;
        const D3D12_GPU_VIRTUAL_ADDRESS params = UploadConstants(frameConstants_);

        DispatchPass(cmdList, sourcePipeline_,
            { { "gSceneColor", context.reads[0] }, { "gSource", context.output } },
            { { "LensFlareParams", params } },
            context.width, context.height);

        // 見えている太陽の明るさを 1 グループで測る（このエフェクトが持つテクスチャなので手でバリアを張る）
        Barrier::Transition(cmdList, sunMeasure_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        BindPass(cmdList, measurePipeline_,
            { { "gSceneColor", context.reads[0] }, { "gSunMeasure", sunMeasureUavHandle_.gpuHandle } },
            { { "LensFlareParams", params } });
        cmdList->Dispatch(1, 1, 1);
        Barrier::UAV(cmdList, sunMeasure_);
        Barrier::Transition(cmdList, sunMeasure_, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    }

    void LensFlare::RecordGlareDown(const PostEffectPassContext& context, int level)
    {
        if (context.reads.empty()) {
            return;
        }
        GlareStepConstants step{};
        step.outputSize[0] = context.width;
        step.outputSize[1] = context.height;
        step.inputSize[0] = levelWidth_[level - 1];
        step.inputSize[1] = levelHeight_[level - 1];

        DispatchPass(context.cmdList, glareDownPipeline_,
            { { "gInput", context.reads[0] }, { "gOutput", context.output } },
            { { "LensFlareGlareStep", UploadConstants(step) } },
            context.width, context.height);
    }

    void LensFlare::RecordGlareUp(const PostEffectPassContext& context, int level)
    {
        if (context.reads.size() < 2) {
            return;
        }
        GlareStepConstants step{};
        step.outputSize[0] = context.width;
        step.outputSize[1] = context.height;
        step.inputSize[0] = levelWidth_[level + 1];
        step.inputSize[1] = levelHeight_[level + 1];
        step.tail = cvGlareTail.Get();

        DispatchPass(context.cmdList, glareUpPipeline_,
            { { "gLower", context.reads[0] }, { "gSame", context.reads[1] }, { "gOutput", context.output } },
            { { "LensFlareGlareStep", UploadConstants(step) } },
            context.width, context.height);
    }

    void LensFlare::RecordComposite(const PostEffectPassContext& context)
    {
        if (context.reads.size() < 2) {
            return;
        }
        DispatchPass(context.cmdList,
            { { "gTexture", context.reads[0] }, { "gGlare", context.reads[1] },
              { "gSunMeasure", sunMeasureSrvHandle_.gpuHandle }, { "gOutput", context.output } },
            { { "LensFlareParams", UploadConstants(frameConstants_) } },
            context.width, context.height);
    }

    void LensFlare::DrawImGui()
    {
#ifdef CORE_EDITOR
        BeginEffectImGui("LensFlareParams");
        if (!internalPipelinesReady_) {
            ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.3f, 1.0f), "内部パイプライン構築失敗（無効）");
        }
        UI::Separator();

        ImGui::TextWrapped("大気の太陽だけから出る。手前の物や雲で太陽が隠れた分だけ弱まる。");
        ImGui::Text("太陽UV: (%.3f, %.3f) %s", sunUv_[0], sunUv_[1],
            sunValid_ > 0.5f ? "前" : "後ろ・情報なし");
        UI::Separator();

        CVarUI::DrawTree(kCVarPrefix);

        DrawResetDefaultsImGui(kCVarPrefix);
        EndEffectImGui();
#endif // CORE_EDITOR
    }

    CVar<bool>* LensFlare::GetEnabledCVar() const
    {
        return &cvEnabled;
    }
}
