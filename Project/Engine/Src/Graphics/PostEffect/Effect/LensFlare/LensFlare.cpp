#include "pch.h"
#include "LensFlare.h"
#include "Editor/ImGui/ImguiManager.h"
#include "Utility/Logger/Logger.h"
#include "Graphics/RHI/Resource/UavTexture.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/Light/Light.h"
#include "Graphics/RHI/Descriptor/DescriptorAllocator.h"
#include "Graphics/RHI/Barrier/BarrierBatch.h"
#include "Camera/View/ViewInfo.h"
#include "Utility/CVar/CVar.h"
#include "Utility/FrameRate/Time.h"
#include "Utility/Profiler/ProfileZone.h"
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
        /// フレアは、快晴の太陽の照度をこの値とした明るさで光を拾い、重ねる
        constexpr float kFlareSunValue = 20.0f;
        /// シーンの色をフレアの明るさへ直す倍率
        constexpr float kFlareScale = kFlareSunValue / LightUnits::kSunShaderUnits;
        /// にじみの強さ 1 のときに、拾った光の何倍をにじみとして広げるか
        constexpr float kGlareScatterBase = 5.0f;
        /// 太陽の照度から求めた太陽の円の明るさに対する、ゴーストの元にする明るさの比
        constexpr float kGhostRadianceScale = 0.125f;
        /// 太陽の照度から求めた太陽の円の明るさに対する、光芒の元にする明るさの比
        constexpr float kStarburstRadianceScale = 0.25f;
        /// 太陽の明るさに対する明るさがこれより暗いゴーストは描かない
        constexpr float kMinGhostLevel = 2e-8f;
        /// 太陽の明るさに対する明るさがこれ以上のゴーストだけ、色ごとに形を求める（ほかは緑の形を 3 色に使う）
        constexpr float kChromaticGhostLevel = 3e-7f;
        /// 太陽の円の明るさの倍率が分からないときに使う値
        constexpr float kDefaultSunDiskLuminanceScale = 50.0f;
        /// 光芒を太陽の近くで弱める半径（太陽の像の半径の倍数）
        constexpr float kStarburstCoreScale = 1.13f;
        /// 光芒の付け根の太さ（太陽の像の半径の倍数）
        constexpr float kStarburstWidthScale = 0.5f;
        /// 光を拾う範囲の最小の半径（画面の高さを 1 とした長さ）
        constexpr float kMinSourceReach = 0.01f;
        /// 太陽の視半径が分からないときに使う値 [rad]
        constexpr float kDefaultSunAngularRadius = 0.004625f;
        constexpr float kPi = 3.14159265358979f;

        CVar<bool> cvEnabled{
            "r.LensFlare.Enabled", true,
            "レンズフレアを有効にする（大気の太陽で出る）",
            CVarRange{}, CVarFlags::NoUI };

        CVar<float> cvIntensity{
            "r.LensFlare.Intensity", 1.0f,
            "にじみ・ゴースト・光芒の全体の強さ",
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
            "ゴースト（レンズの面で 2 回反射した光の像）の強さ",
            CVarRange{ 0.0f, 4.0f } };

        CVar<float> cvApertureFNumber{
            "r.LensFlare.Aperture.FNumber", 8.0f,
            "絞りの F 値。大きいほどゴーストが小さくくっきりし、光芒が長く明るい",
            CVarRange{ 2.0f, 22.0f } };

        CVar<int> cvApertureBlades{
            "r.LensFlare.Aperture.Blades", 5,
            "絞り羽根の枚数（ゴーストの角の数・光芒の本数）",
            CVarRange{ 3.0f, 10.0f } };

        CVar<float> cvApertureRotation{
            "r.LensFlare.Aperture.Rotation", 0.314f,
            "絞りの回転 [rad]",
            CVarRange{ 0.0f, 1.257f } };

        CVar<float> cvApertureRoundness{
            "r.LensFlare.Aperture.Roundness", 0.3f,
            "羽根の丸み（0 = 直線の多角形、1 = 円）。丸いほど光芒が扇に広がってぼんやりする",
            CVarRange{ 0.0f, 1.0f } };

        CVar<float> cvStarburstIntensity{
            "r.LensFlare.Starburst.Intensity", 1.0f,
            "光芒（絞り羽根の縁の回折で太陽から伸びる筋）の強さ",
            CVarRange{ 0.0f, 4.0f } };

        /// 実レンズの光線追跡（反射率の表を作るので 1 つだけ持つ）
        const LensFlareOptics& GetOptics()
        {
            static const LensFlareOptics optics;
            return optics;
        }

        LensFlareOptics::Aperture CurrentAperture()
        {
            LensFlareOptics::Aperture aperture{};
            aperture.fNumber = cvApertureFNumber.Get();
            aperture.blades = std::clamp(cvApertureBlades.Get(), 3, 10);
            aperture.rotation = cvApertureRotation.Get();
            aperture.roundness = std::clamp(cvApertureRoundness.Get(), 0.0f, 1.0f);
            return aperture;
        }

        bool SameInput(const LensFlareOptics::Input& l, const LensFlareOptics::Input& r)
        {
            return l.aperture.fNumber == r.aperture.fNumber && l.aperture.blades == r.aperture.blades
                && l.aperture.rotation == r.aperture.rotation && l.aperture.roundness == r.aperture.roundness
                && l.sunSensor[0] == r.sunSensor[0] && l.sunSensor[1] == r.sunSensor[1]
                && l.sunAngularRadius == r.sunAngularRadius && l.sensorHeight == r.sensorHeight;
        }

        constexpr const char* kCVarPrefix = "r.LensFlare";
    }

    void LensFlare::PrepareFrame(const PostEffectFrameContext& ctx)
    {
        historyReset_ = (lastBuiltFrame_ == 0 || lastBuiltFrame_ + 1 != Time::FrameCount());
        sunValid_ = 0.0f;
        sunRadius_ = 0.0f;
        sunAngularRadius_ = (ctx.sunAngularRadiusRad > 0.0f) ? ctx.sunAngularRadiusRad : kDefaultSunAngularRadius;
        sunDiskLuminanceScale_ = (ctx.sunDiskLuminanceScale > 0.0f) ? ctx.sunDiskLuminanceScale : kDefaultSunDiskLuminanceScale;
        exposureScale_ = std::exp2(ctx.exposureEV);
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
            { ghostsPipeline_,    L"LensFlareGhosts.CS.hlsl",    "Ghosts" },
        }) && CreateSunMeasureTarget();
        GetOptics();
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

        // しきい値は露出後のフレアの明るさに対する値。露出前の色と比べるため露出とフレアの倍率で割る
        c.threshold = cvThreshold.Get() / (exposureScale_ * kFlareScale);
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
        c.glareIntensity = cvGlareIntensity.Get() * kGlareScatterBase * kFlareScale;
        c.glareNorm = 1.0f / std::max(weightSum, 1e-4f);
        c.historyReset = historyReset_ ? 1.0f : 0.0f;
        c.intensity = cvIntensity.Get();

        // 測った太陽の円の明るさ（円の明るさの倍率 × 照度）を、照度 / 太陽の立体角 の明るさへ直す
        const float sunSolidAngle = kPi * sunAngularRadius_ * sunAngularRadius_;
        const float sunRadianceScale = 1.0f / std::max(sunDiskLuminanceScale_ * sunSolidAngle, 1e-12f);

        // ゴーストと光芒は、太陽の像（焦点距離 × 視半径）の面積に比例する
        const LensFlareOptics::Aperture aperture = CurrentAperture();
        const float sunImageRadius = GetOptics().FocalLength() * std::tan(sunAngularRadius_);
        const float sunImageArea = kPi * sunImageRadius * sunImageRadius;
        c.ghostScale = cvGhostIntensity.Get() * kGhostRadianceScale * sunRadianceScale * kFlareScale;
        c.apertureBlades = static_cast<float>(aperture.blades);
        c.apertureRotation = aperture.rotation;
        c.apertureRoundness = aperture.roundness;

        // 羽根の縁の回折の筋：長さ 1 あたりの明るさは F 値 × 波長 / (枚数 × cos(π/枚数) × π^2 × 距離^2)
        const float blades = static_cast<float>(aperture.blades);
        const float cosHalf = std::cos(kPi / blades);
        c.starburstScale = cvStarburstIntensity.Get() * kStarburstRadianceScale * sunRadianceScale * kFlareScale
                         * sunImageArea * aperture.fNumber
                         / (blades * cosHalf * kPi * kPi);
        c.starburstCore = kStarburstCoreScale * sunImageRadius;
        c.starburstWidth = kStarburstWidthScale * sunImageRadius;

        // 羽根の縁の弧で筋の向きが散る角度（弧の両端の接線の角度の差）
        const float halfEdge = std::sin(kPi / blades);
        const float sag = aperture.roundness * (1.0f - cosHalf);
        float fan = 0.0f;
        if (sag > 1e-6f) {
            const float arcRadius = (halfEdge * halfEdge + sag * sag) / (2.0f * sag);
            fan = 2.0f * std::asin(std::min(halfEdge / arcRadius, 1.0f));
        }
        c.starburstFan = fan / 2.355f;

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
        frameConstants_.sensorSize[0] = LensFlareOptics::kSensorWidthMm;
        frameConstants_.sensorSize[1] = LensFlareOptics::kSensorWidthMm / frameConstants_.aspect;

        UpdateGhosts();
        frameConstants_.ghostCount = ghostCount_;

        const PostEffectResourceRef ghosts = builder.CreateTransient(0.5f);
        if (!ghosts.IsValid()) {
            return;
        }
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

        // ---- ゴースト: 1/2 解像度（太陽の明るさを測った後に描く）----
        builder.AddComputePass("LensFlare.Ghosts", { down[0] }, ghosts,
            [this](const PostEffectPassContext& passContext) { RecordGhosts(passContext); });

        // ---- 合成: シーン + にじみ + ゴースト + 光芒 ----
        builder.AddComputePass("LensFlare.Composite", { builder.Input(), up[0], ghosts }, builder.ChainOutput(),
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

    void LensFlare::UpdateGhosts()
    {
        LensFlareOptics::Input input{};
        input.aperture = CurrentAperture();
        input.sunSensor[0] = (sunUv_[0] - 0.5f) * frameConstants_.sensorSize[0];
        input.sunSensor[1] = (0.5f - sunUv_[1]) * frameConstants_.sensorSize[1];
        input.sunAngularRadius = sunAngularRadius_;
        input.sensorHeight = frameConstants_.sensorSize[1];
        const float ghostIntensity = cvGhostIntensity.Get();
        if (ghostsBuilt_ && SameInput(input, ghostInput_) && ghostIntensity == ghostIntensity_) {
            return;
        }
        CORE_PROFILE_ZONE("LensFlare.TraceGhosts");
        ghostInput_ = input;
        ghostIntensity_ = ghostIntensity;
        ghostsBuilt_ = true;

        std::array<LensFlareOptics::Ghost, LensFlareOptics::kMaxGhosts> ghosts{};
        const int built = GetOptics().Build(input, ghosts);
        ghostCount_ = 0;
        for (int index = 0; index < built; ++index) {
            const LensFlareOptics::Ghost& ghost = ghosts[index];
            const float peak = std::max({ ghost.intensity[0], ghost.intensity[1], ghost.intensity[2] }) * ghostIntensity;
            if (peak < kMinGhostLevel) {
                continue;
            }
            const uint32_t g = ghostCount_++;
            ghostConstants_.bound[g] = { ghost.center[0], ghost.center[1], ghost.radius,
                                         static_cast<float>(ghost.constraintCount) };
            ghostConstants_.color[g] = { ghost.intensity[0], ghost.intensity[1], ghost.intensity[2],
                                         peak >= kChromaticGhostLevel ? 1.0f : 0.0f };
            ghostConstants_.blur[g] = { ghost.blur[0], ghost.blur[1], ghost.blur[2], 0.0f };
            for (int ch = 0; ch < LensFlareOptics::kChannelCount; ++ch) {
                for (int c = 0; c < LensFlareOptics::kMaxConstraints; ++c) {
                    const uint32_t slot = (g * LensFlareOptics::kChannelCount + static_cast<uint32_t>(ch))
                                        * LensFlareOptics::kMaxConstraints + static_cast<uint32_t>(c);
                    const LensFlareOptics::Constraint& constraint = ghost.constraints[ch][c];
                    ghostConstants_.matrix[slot] = { constraint.m[0], constraint.m[1], constraint.m[2], constraint.m[3] };
                    ghostConstants_.offset[slot] = { constraint.offset[0], constraint.offset[1],
                                                     constraint.polygon ? 1.0f : 0.0f, 0.0f };
                }
            }
        }
    }

    void LensFlare::RecordGhosts(const PostEffectPassContext& context)
    {
        DispatchPass(context.cmdList, ghostsPipeline_,
            { { "gSunMeasure", sunMeasureSrvHandle_.gpuHandle }, { "gOutput", context.output } },
            { { "LensFlareParams", UploadConstants(frameConstants_) },
              { "LensFlareGhostParams", UploadConstants(ghostConstants_) } },
            context.width, context.height);
    }

    void LensFlare::RecordComposite(const PostEffectPassContext& context)
    {
        if (context.reads.size() < 3) {
            return;
        }
        DispatchPass(context.cmdList,
            { { "gTexture", context.reads[0] }, { "gGlare", context.reads[1] }, { "gGhosts", context.reads[2] },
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
        ImGui::Text("ゴースト: %u 個", ghostCount_);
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
