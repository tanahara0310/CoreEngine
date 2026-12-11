#include "pch.h"
#include "Editor/Panel/EditorPanelRegistry.h"
#include "TimeOfDayFeature.h"

#include "EngineSystem/EngineSystem.h"
#include "Graphics/Atmosphere/AtmosphereManager.h"
#include "Graphics/Light/LightManager.h"
#include "Graphics/Render/RenderDomainContext.h"
#include "GameObject/GameObject.h"
#include "GameObject/GameObjectManager.h"
#include "GameObject/Component/Light/LightComponent.h"
#include "Graphics/PostEffect/Effect/PostEffectManager.h"
#include "Graphics/PostEffect/Effect/PostEffectNames.h"
#include "Graphics/PostEffect/Effect/ToneMapping/ToneMapping.h"
#include "Scene/Feature/SceneFeatureRegistry.h"
#include "Utility/CVar/CVar.h"
#include "Utility/CVar/CVarRegistry.h"
#include "Utility/CVar/CVarTemporaryValues.h"
#include "Utility/FrameRate/Time.h"

#ifdef CORE_EDITOR
#include "Editor/Environment/SunMoonController.h"
#include "Editor/ImGui/CVarPanel.h"
#include "Editor/ImGui/EditorTheme.h"
#include "Editor/ImGui/ImGuiAll.h"
#include "Editor/ImGui/Widgets/EditorBars.h"
#include "Editor/Inspector/InspectorLayout.h"

#include <cstdio>
#include <functional>
#include <initializer_list>
#endif

#include <algorithm>
#include <cmath>
#include <memory>

namespace
{
    using namespace CoreEngine;

    constexpr float kDegToRad = MathCore::Constants::kDegToRad;
    constexpr float kRadToDeg = MathCore::Constants::kRadToDeg;

    /// パネルが扱う CVar の接頭辞
    constexpr const char* kCVarPrefix = "r.TimeOfDay";

    // ───────────────────────────────────────────────────────────────
    // 昼夜サイクルのパラメータ（CVar。Engine Settings と Saved JSON に自動で載る）
    // ───────────────────────────────────────────────────────────────

    CVar<bool> cvAdvance{
        "r.TimeOfDay.Advance", true,
        "時刻を自動で進める（切ると SetTimeOfDay() やスライダーの値で止まる）" };

    CVar<float> cvDayLengthSeconds{
        "r.TimeOfDay.DayLengthSeconds", 240.0f,
        "ゲーム内の 24 時間を何秒で 1 周するか [s]",
        CVarRange{ 5.0f, 3600.0f } };

    CVar<float> cvStartHour{
        "r.TimeOfDay.StartHour", 12.0f,
        "シーン開始時の時刻 [h]（0=深夜 6=日の出 12=正午 18=日没）",
        CVarRange{ 0.0f, 24.0f } };

    CVar<float> cvLatitudeDeg{
        "r.TimeOfDay.LatitudeDeg", 35.0f,
        "観測地の緯度 [deg]。太陽の弧の傾きと昼の長さが変わる（既定は東京相当）",
        CVarRange{ -89.0f, 89.0f } };

    CVar<float> cvSunAzimuthOffsetDeg{
        "r.TimeOfDay.SunAzimuthOffsetDeg", 90.0f,
        "太陽・月の軌道を方位方向へ回すオフセット [deg]。"
        "既定 0 だと日の出が +X・日没が -X なので、+X 方向へ伸びるステージでは"
        "日没の太陽が画面端に居座って地面をオレンジに焼く。90 で日没がカメラの背後へ回る",
        CVarRange{ -180.0f, 180.0f } };

    CVar<float> cvTwilightDeg{
        "r.TimeOfDay.TwilightDeg", 6.0f,
        "GetNightFactor() が 1 になる太陽高度の深さ [deg]（6 = 市民薄明）",
        CVarRange{ 0.5f, 18.0f } };

    CVar<bool> cvMoon{
        "r.TimeOfDay.Moon", true,
        "月（第2大気ライト）を出す。月齢の分だけ太陽から遅れて同じ軌道を通り、太陽との位置で満ち欠けする" };

    CVar<float> cvStartMoonAge{
        "r.TimeOfDay.StartMoonAge", 14.765f,
        "シーン開始時の月齢 [日]（0=新月 7.4=上弦 14.8=満月 22.1=下弦）",
        CVarRange{ 0.0f, 29.53f } };

    CVar<bool> cvAdvanceMoonAge{
        "r.TimeOfDay.AdvanceMoonAge", true,
        "時刻が 24 時間進むごとに月齢を 1 日進める（切ると開始時の月齢のまま、毎晩同じ形の月になる）" };

    CVar<Vector3> cvMoonColor{
        "r.TimeOfDay.MoonColor", { 0.55f, 0.65f, 0.85f },
        "月光色（知覚的な青白さの美術値）" };

    CVar<float> cvMoonSurfaceIntensity{
        "r.TimeOfDay.MoonSurfaceIntensity", 80.0f,
        "月光のサーフェス直接光 [lx]（物理の満月 0.25 lx では見えないため美術値）。"
        "下げると月に照らされた面だけが暗くなる＝ポイントライトの灯りが相対的に立つ",
        CVarRange{ 0.0f, 1000.0f } };

    CVar<float> cvNightMaxAutoEV{
        "r.TimeOfDay.NightMaxAutoEV", 7.5f,
        "サイクル中の自動露出の上限 EV（r.AutoExposure.MaxEV を借りて上書きする）。"
        "下げるとその分だけ夜の持ち上げが止まって暗くなる（昼は +2 EV 程度なので影響しない）",
        CVarRange{ 0.0f, 12.0f } };

    CVar<float> cvNightSkyAmbientMul{
        "r.TimeOfDay.NightSkyAmbientMul", 0.8f,
        "夜に空アンビエント（r.Atmosphere.SkyAmbientScale）へ掛ける倍率。"
        "1 で昼と同じ。下げると影の中の回り込みが減って夜のコントラストが上がる",
        CVarRange{ 0.0f, 1.0f } };

    CVar<float> cvMoonSkyRatio{
        "r.TimeOfDay.MoonSkyRatio", 0.0013f,
        "月の空（大気散乱）輝度スケールを、太陽の空スケールの何倍にするか。"
        "絶対値で置くとシーンごとの太陽スケールと釣り合わず夜空だけ浮く（既定 1/1000）",
        CVarRange{ 0.0f, 0.1f } };

    CVar<bool> cvAutoExposure{
        "r.TimeOfDay.AutoExposure", true,
        "サイクル中は自動露出を強制的に有効にする（夜が黒く潰れるのを防ぐ）" };

    /// @brief 時刻を [0, 24) へ巻き取る
    float NormalizeHours(float hours)
    {
        hours = std::fmod(hours, 24.0f);
        return (hours < 0.0f) ? hours + 24.0f : hours;
    }

    /// @brief 月齢を [0, 朔望月) へ巻き取る
    float NormalizeMoonAge(float days)
    {
        constexpr float kMonth = TimeOfDayFeature::kSynodicMonthDays;
        days = std::fmod(days, kMonth);
        return (days < 0.0f) ? days + kMonth : days;
    }
}

SCENE_FEATURE_REGISTER("TimeOfDay", [] { return std::make_unique<CoreEngine::TimeOfDayFeature>(); })

namespace CoreEngine
{
    // ==================== ライフサイクル ====================

    void TimeOfDayFeature::Initialize(SceneContext&)
    {
        appliedStartHour_ = cvStartHour.Get();
        appliedStartMoonAge_ = cvStartMoonAge.Get();
        timeOfDay_ = NormalizeHours(appliedStartHour_);
        moonAgeDays_ = NormalizeMoonAge(appliedStartMoonAge_);

#ifdef CORE_EDITOR
        // Engine Settings に「Time of Day」パネルを登録する（パラメータ UI は CVar から自動生成する）
        settingsPanel_ = Editor::EditorPanelRegistry::Get().Register({
            .id = "Time of Day",
            .placement = Editor::PanelPlacement::SettingsSection,
            .draw = [this] { DrawSettingsImGui(); },
            });
#endif
    }

    void TimeOfDayFeature::Update(SceneContext& ctx, SceneUpdatePhase phase)
    {
        if (phase != SceneUpdatePhase::FrameStart) {
            return;
        }

        // 始まりの時刻と月齢が書き換えられたら、今の時刻と月齢もそこへ合わせる
        if (const float startHour = cvStartHour.Get(); startHour != appliedStartHour_) {
            appliedStartHour_ = startHour;
            timeOfDay_ = NormalizeHours(startHour);
        }
        if (const float startMoonAge = cvStartMoonAge.Get(); startMoonAge != appliedStartMoonAge_) {
            appliedStartMoonAge_ = startMoonAge;
            moonAgeDays_ = NormalizeMoonAge(startMoonAge);
        }

        // 前進はゲーム時間で行う。停止ボタン中は Time::DeltaTime() が 0 を返すため、
        // Feature 自体は回りながら時刻だけが止まり、スライダー編集の反映は残る
        if (cvAdvance.Get()) {
            const float dayLength = std::max(cvDayLengthSeconds.Get(), 1.0f);
            const float advancedHours = Time::DeltaTime() * (24.0f / dayLength);
            timeOfDay_ = NormalizeHours(timeOfDay_ + advancedHours);
            if (cvAdvanceMoonAge.Get()) {
                moonAgeDays_ = NormalizeMoonAge(moonAgeDays_ + advancedHours / 24.0f);
            }
        }

        ApplyToLights(ctx);
        ApplyAutoExposure(ctx);
        ApplyNightDarkness();
    }

    void TimeOfDayFeature::Finalize(SceneContext& ctx)
    {
        if (AtmosphereManager* const atmosphere = GetAtmosphereManager(ctx)) {
            atmosphere->SetMoonPhaseFromSunOverride(false);
        }

        // 自動露出を元へ戻す（サイクルが触っていた場合のみ）
        if (autoExposureOverridden_) {
            if (ToneMapping* toneMapping = GetToneMapping(ctx)) {
                toneMapping->SetAutoExposureEnabled(autoExposureBefore_);
            }
            autoExposureOverridden_ = false;
        }

        // 借り物の CVar（露出上限・空アンビエント）を返す。
        // 返さないと、このサイクルの夜向けの値が次のシーンと保存 JSON へ焼き付く
        ReleaseBorrowedCVars();

        auto* lightManager = GetLightManager(ctx);
        if (!lightManager) {
            return;
        }

        if (savedSunValid_) {
            if (LightComponent* const sun = LightComponent::Find(lightManager->GetAtmosphereSunHandle())) {
                sun->Get().direction = savedSunDirection_;
                sun->SyncWithManager();
            }
            savedSunValid_ = false;
        }

        if (createdMoonObject_) {
            // 自分で足した月は片付ける（借り物のシーンに月を増やして返さない）
            createdMoonObject_->Destroy();
            createdMoonObject_ = nullptr;
        } else if (savedMoonValid_) {
            if (LightComponent* const moon = LightComponent::Find(lightManager->GetAtmosphereMoonHandle())) {
                Light& values = moon->Get();
                values.direction = savedMoonDirection_;
                values.color = savedMoonColor_;
                values.intensity = savedMoonIntensity_;
                values.atmosphereIntensity = savedMoonSkyIntensity_;
                moon->SetEnabled(savedMoonEnabled_);
                moon->SyncWithManager();
            }
            savedMoonValid_ = false;
        }
    }

    // ==================== 時刻 ====================

    void TimeOfDayFeature::SetTimeOfDay(float hours)
    {
        timeOfDay_ = NormalizeHours(hours);
    }

    void TimeOfDayFeature::SetAdvancing(bool advancing)
    {
        cvAdvance.Set(advancing);
    }

    bool TimeOfDayFeature::IsAdvancing() const
    {
        return cvAdvance.Get();
    }

    void TimeOfDayFeature::SetDayLengthSeconds(float seconds)
    {
        cvDayLengthSeconds.Set(std::max(seconds, 1.0f));
    }

    float TimeOfDayFeature::GetDayLengthSeconds() const
    {
        return cvDayLengthSeconds.Get();
    }

    // ==================== 月齢 ====================

    void TimeOfDayFeature::SetMoonAge(float days)
    {
        moonAgeDays_ = NormalizeMoonAge(days);
    }

    float TimeOfDayFeature::GetMoonIlluminatedFraction() const
    {
        // 離角 e = 360°×月齢/朔望月。照らされた面の割合は (1 − cos e) / 2
        const float elongation = MathCore::Constants::kTwoPi * moonAgeDays_ / kSynodicMonthDays;
        return 0.5f * (1.0f - std::cos(elongation));
    }

    // ==================== 太陽軌道 ====================

    void TimeOfDayFeature::ComputeSunAngles(float hours, float latitudeDeg,
        float& outElevationDeg, float& outAzimuthDeg)
    {
        // 春分（赤緯 0）の太陽軌道: 時角 H = (時刻-12)×15°、緯度 φ。
        // sin(高度) = cosφ·cosH。方位は南基準 A = atan2(sinH, cosH·sinφ) を北（+Z）基準へ直す。
        // 正午に南（北半球）、6 時に東（+X）から昇り、18 時に西へ沈む弧になる
        // （AtmosphereEditor::ApplyTimeOfDay と同式。エディタと同じ空を再現するため）。
        const float H = (NormalizeHours(hours) - 12.0f) * 15.0f * kDegToRad;
        const float phi = std::clamp(latitudeDeg, -89.0f, 89.0f) * kDegToRad;

        const float sinElevation = std::cos(phi) * std::cos(H);
        outElevationDeg = std::asin(std::clamp(sinElevation, -1.0f, 1.0f)) * kRadToDeg;

        float azimuthDeg = 180.0f + std::atan2(std::sin(H), std::cos(H) * std::sin(phi)) * kRadToDeg;
        if (azimuthDeg > 180.0f) {
            azimuthDeg -= 360.0f;
        }
        outAzimuthDeg = azimuthDeg;
    }

    Vector3 TimeOfDayFeature::ComputeLightDirection(float elevationDeg, float azimuthDeg)
    {
        const float elevation = elevationDeg * kDegToRad;
        const float azimuth = azimuthDeg * kDegToRad;

        // 地表から光源を見る方向
        const Vector3 toLight = {
            std::cos(elevation) * std::sin(azimuth),
            std::sin(elevation),
            std::cos(elevation) * std::cos(azimuth),
        };

        // ライト方向は光の進行方向（光源 → 地表）なので逆ベクトル
        return Normalize(-toLight);
    }

    // ==================== 反映 ====================

    LightComponent* TimeOfDayFeature::CreateMoonObject(SceneContext& ctx)
    {
        if (!ctx.gameObjectManager) {
            return nullptr;
        }

        // ディレクショナルライトが上限（4 本）なら作らない
        LightManager* const lightManager = GetLightManager(ctx);
        if (!lightManager ||
            lightManager->GetLightCount(LightType::Directional) >=
                LightManager::GetMaxLightCount(LightType::Directional)) {
            return nullptr;
        }

        auto owned = std::make_unique<GameObject>();
        owned->SetName("Moon");
        GameObject* const object = ctx.gameObjectManager->AddObject(std::move(owned));
        if (!object) {
            return nullptr;
        }
        // サイクルが向きを毎フレーム書くので、シーンへ保存しても復元した値は残らない
        object->SetSerializeEnabled(false);

        LightComponent* const component = object->AddComponent<LightComponent>(LightType::Directional);
        if (!component) {
            object->Destroy();
            return nullptr;
        }

        component->Get().isAtmosphereMoon = true;
        component->SyncWithManager();

        if (!component->GetLight()) {
            object->Destroy();
            return nullptr;
        }
        createdMoonObject_ = object;
        return component;
    }

    void TimeOfDayFeature::ApplyToLights(SceneContext& ctx)
    {
        auto* lightManager = GetLightManager(ctx);
        if (!lightManager) {
            return;
        }

        const float latitudeDeg = cvLatitudeDeg.Get();
        const float azimuthOffset = cvSunAzimuthOffsetDeg.Get();
        ComputeSunAngles(timeOfDay_, latitudeDeg, sunElevationDeg_, sunAzimuthDeg_);
        // 軌道ごと方位方向へ回す。ステージの向きに対して日の出・日没が
        // どの方角に来るかを決める（高度＝時刻との対応は変わらない）
        sunAzimuthDeg_ += azimuthOffset;

        // 夜の度合い。地平線（0°）から薄明の深さまで smoothstep で 1 へ向かう
        const float depth = std::clamp(
            -sunElevationDeg_ / std::max(cvTwilightDeg.Get(), 0.5f), 0.0f, 1.0f);
        nightFactor_ = depth * depth * (3.0f - 2.0f * depth);

        // ---- 太陽（明るさは触らない。空・薄明・地表の減光は大気散乱が向きから導く）----
        // 月の空スケールを合わせる基準として、太陽の空スケールを控えておく。
        // AtmosphereManager::Update() と同じフォールバック規則で求めること
        //（atmosphereIntensity=0 のシーンは照度からの換算値が使われるため、
        // ここで 20 を仮定すると夜空だけ 20 倍明るくなる）。
        float sunSkyScale = 1.0f;
        if (LightComponent* const sun = LightComponent::Find(lightManager->GetAtmosphereSunHandle())) {
            Light& values = sun->Get();
            if (!savedSunValid_) {
                savedSunDirection_ = values.direction;
                savedSunValid_ = true;
            }
            values.direction = ComputeLightDirection(sunElevationDeg_, sunAzimuthDeg_);
            sun->SyncWithManager();
            sunSkyScale = (values.atmosphereIntensity > 0.0f)
                ? values.atmosphereIntensity : LightUnits::LuxToShader(values.intensity);
        }

        // ---- 月（太陽と同じ軌道を月齢の分だけ遅れて通る。満ち欠けは大気が太陽との位置から描く）----
        if (AtmosphereManager* const atmosphere = GetAtmosphereManager(ctx)) {
            atmosphere->SetMoonPhaseFromSunOverride(true);
        }
        const bool wantMoon = cvMoon.Get();
        LightComponent* moon = LightComponent::Find(lightManager->GetAtmosphereMoonHandle());
        if (!moon) {
            if (!wantMoon) {
                return;
            }
            // 月はオプトイン。初回に第2ディレクショナルライトとして生成する。
            // ライトはオブジェクトが持つので、Hierarchy から選んで Inspector で編集できる
            moon = CreateMoonObject(ctx);
            if (!moon) {
                return;  // シーンが無いか、ディレクショナルライトが上限（4 本）で作れなかった
            }
        }

        Light& moonValues = moon->Get();
        if (!savedMoonValid_ && !createdMoonObject_) {
            // シーンが元から持っていた月は、借りている間の変更を Finalize で返す
            savedMoonEnabled_ = moon->IsEnabled();
            savedMoonDirection_ = moonValues.direction;
            savedMoonColor_ = moonValues.color;
            savedMoonIntensity_ = moonValues.intensity;
            savedMoonSkyIntensity_ = moonValues.atmosphereIntensity;
            savedMoonValid_ = true;
        }

        // 月齢 a の月は太陽より 24·a/朔望月 時間遅れて南中する（a = 朔望月の半分で 12 時間＝満月）
        const float moonLagHours = 24.0f * moonAgeDays_ / kSynodicMonthDays;
        ComputeSunAngles(timeOfDay_ - moonLagHours, latitudeDeg, moonElevationDeg_, moonAzimuthDeg_);
        moonAzimuthDeg_ += azimuthOffset;  // 太陽と同じだけ回す

        moonValues.direction = ComputeLightDirection(moonElevationDeg_, moonAzimuthDeg_);
        moonValues.color = cvMoonColor.Get();
        moonValues.intensity = cvMoonSurfaceIntensity.Get();
        // 空は太陽スケールとの比で置く。地表の月光/日光比（114 lx / 57,143 lx ≒ 1/500）と
        // 桁を揃えないと、地面は暗いのに空だけ明るい夜になる
        moonValues.atmosphereIntensity = sunSkyScale * cvMoonSkyRatio.Get();
        // 地平線の下の月は光らせない（大気の透過率でもほぼ消えるが、明示的に落とす）
        moon->SetEnabled(wantMoon && moonElevationDeg_ > 0.0f);
        moon->SyncWithManager();
    }

    void TimeOfDayFeature::ApplyAutoExposure(SceneContext& ctx)
    {
        ToneMapping* toneMapping = GetToneMapping(ctx);
        if (!toneMapping) {
            return;
        }

        // 露出は「今どれだけ持ち上げているか」が分からないと調整できないので毎フレーム拾う
        currentAutoEV_ = toneMapping->GetAutoExposureEV();

        const bool want = cvAutoExposure.Get();
        if (want == autoExposureOverridden_) {
            return;  // 既に望みの状態（強制中 or 手を出していない）
        }

        if (want) {
            // 月光は太陽の 1/1000 のため、露出補正なしでは夜がほぼ黒になる
            autoExposureBefore_ = toneMapping->IsAutoExposureEnabled();
            autoExposureOverridden_ = true;
            toneMapping->SetAutoExposureEnabled(true);
        } else {
            toneMapping->SetAutoExposureEnabled(autoExposureBefore_);
            autoExposureOverridden_ = false;
        }
    }

    // ==================== 夜の暗さ（借り物 CVar） ====================

    void TimeOfDayFeature::BorrowFloatCVar(BorrowedCVar& slot, const char* name)
    {
        if (!slot.held) {
            slot.cvar = CVarRegistry::Get().Find(name);
            if (!slot.cvar || !slot.cvar->AsFloat()) {
                slot.cvar = nullptr;  // 名前違い・型違い。黙って手を出さない
                return;
            }
            slot.held = true;
        }

        // 元の値は一時の値として預けた値（預けていなければ今の値）
        const CVarValue* const saved = CVarTemporaryValues::FindSaved(*slot.cvar);
        const float* const savedValue = saved ? std::get_if<float>(saved) : nullptr;
        slot.original = savedValue ? *savedValue : *slot.cvar->AsFloat();
    }

    void TimeOfDayFeature::WriteFloatCVar(BorrowedCVar& slot, float value)
    {
        if (slot.held && slot.cvar) {
            // 一時の値として書く（保存には元の値が書かれる）。同じ値の書き込みは CVar 側が弾き、
            // 通知は走らない
            CVarTemporaryValues::Assign(*slot.cvar, value);
        }
    }

    void TimeOfDayFeature::ReleaseFloatCVar(BorrowedCVar& slot)
    {
        if (slot.held && slot.cvar) {
            CVarTemporaryValues::Restore(*slot.cvar);
        }
        slot = {};
    }

    void TimeOfDayFeature::ApplyNightDarkness()
    {
        // 自動露出の上限を夜用の値で上書きする。
        BorrowFloatCVar(maxAutoEV_, "r.AutoExposure.MaxEV");
        WriteFloatCVar(maxAutoEV_, cvNightMaxAutoEV.Get());

        // 空アンビエントは夜だけ絞る。借りた時点の値（作者が調整したもの）を基準に
        // 夜の度合いで倍率を掛けるので、昼の見た目は変わらない
        BorrowFloatCVar(skyAmbientScale_, "r.Atmosphere.SkyAmbientScale");
        const float ambientMul =
            1.0f + (cvNightSkyAmbientMul.Get() - 1.0f) * nightFactor_;
        WriteFloatCVar(skyAmbientScale_, skyAmbientScale_.original * ambientMul);
    }

    void TimeOfDayFeature::ReleaseBorrowedCVars()
    {
        ReleaseFloatCVar(maxAutoEV_);
        ReleaseFloatCVar(skyAmbientScale_);
    }

    // ==================== サービス取得 ====================

    LightManager* TimeOfDayFeature::GetLightManager(SceneContext& ctx)
    {
        return ctx.engine ? ctx.engine->GetService<LightManager>() : nullptr;
    }

    AtmosphereManager* TimeOfDayFeature::GetAtmosphereManager(SceneContext& ctx)
    {
        RenderDomainContext* const renderDomain = ctx.engine ? ctx.engine->GetRenderDomainContext() : nullptr;
        return renderDomain ? renderDomain->GetAtmosphereManager() : nullptr;
    }

    ToneMapping* TimeOfDayFeature::GetToneMapping(SceneContext& ctx)
    {
        auto* postEffect = ctx.engine ? ctx.engine->GetService<PostEffectManager>() : nullptr;
        return postEffect
            ? postEffect->GetEffect<ToneMapping>(PostEffectNames::ToneMapping)
            : nullptr;
    }

    // ==================== 設定パネル ====================

#ifdef CORE_EDITOR
    void TimeOfDayFeature::DrawSettingsImGui()
    {
        namespace Theme = Editor::Theme;
        ImGui::PushID("TimeOfDay");

        // ラベルの行にボタンを並べ、押したボタンの値で onPress を呼ぶ
        struct Preset { const char* label; float value; };
        const auto presetRow = [](const char* id, const char* label, std::initializer_list<Preset> presets,
            const std::function<void(float)>& onPress) {
            ImGui::PushID(id);
            InspectorLayout::BeginRow(label, Theme::kTextDim);
            bool first = true;
            for (const Preset& preset : presets) {
                if (!first) {
                    ImGui::SameLine();
                }
                first = false;
                if (UI::Bar::Button(preset.label, false)) {
                    onPress(preset.value);
                }
            }
            ImGui::PopID();
        };

        // ===== 時刻 =====
        if (InspectorLayout::Foldout("時刻", true)) {
            ImGui::PushID("Hour");
            InspectorLayout::BeginRow("今の時刻", Theme::kTextDim);
            float hours = timeOfDay_;
            const int minutes = static_cast<int>(std::floor(hours * 60.0f + 0.5f)) % (24 * 60);
            char format[48];
            std::snprintf(format, sizeof(format), "%02d:%02d（%%.2f h）", minutes / 60, minutes % 60);
            if (InspectorLayout::FilledField(hours / 24.0f, [&] {
                    return ImGui::DragFloat("##value", &hours, 0.02f, 0.0f, 24.0f, format, ImGuiSliderFlags_AlwaysClamp);
                })) {
                SetTimeOfDay(hours);
            }
            ImGui::PopID();

            presetRow("HourPresets", "プリセット",
                { { "夜明け", 5.0f }, { "正午", 12.0f }, { "夕暮れ", 18.0f }, { "深夜", 0.0f } },
                [this](float value) { SetTimeOfDay(value); });

            CVarUI::DrawRow(&cvAdvance, "時刻を進める");
            CVarUI::DrawRow(&cvDayLengthSeconds, "1 日の長さ", "%.0f s");
            CVarUI::DrawRow(&cvStartHour, "始まりの時刻", "%.2f h");
            InspectorLayout::Hint("今の時刻は保存しない。再生を始めると「始まりの時刻」から進む。");
        }

        // ===== 太陽の軌道 =====
        if (InspectorLayout::Foldout("太陽の軌道", true)) {
            InspectorLayout::InfoRow("太陽", "高度 %.1f°　方位 %.1f°（%s）", sunElevationDeg_,
                AzimuthForDisplay(sunAzimuthDeg_), CompassName(sunAzimuthDeg_));
            CVarUI::DrawRow(&cvLatitudeDeg, "緯度", "%.1f°");
            CVarUI::DrawRow(&cvSunAzimuthOffsetDeg, "軌道の向き", "%.1f°");
            CVarUI::DrawRow(&cvTwilightDeg, "夜になる深さ", "%.1f°");
            InspectorLayout::Hint("太陽と月は、空と大気散乱のインスペクタの空の図と、Game ビューの印でも動かせる"
                "（停止中に動かすと始まりの時刻と月齢も変わる）。");
        }

        // ===== 月 =====
        if (InspectorLayout::Foldout("月", true)) {
            CVarUI::DrawRow(&cvMoon, "月を出す");
            InspectorLayout::InfoRow("月", "高度 %.1f°　方位 %.1f°（%s）%s", moonElevationDeg_,
                AzimuthForDisplay(moonAzimuthDeg_), CompassName(moonAzimuthDeg_),
                moonElevationDeg_ > 0.0f ? "" : "（地平線の下なので光らない）");

            ImGui::PushID("MoonAge");
            InspectorLayout::BeginRow("今の月齢", Theme::kTextDim);
            float moonAge = moonAgeDays_;
            char format[64];
            std::snprintf(format, sizeof(format), "%%.1f 日（照らされた面 %.0f%%%%）", GetMoonIlluminatedFraction() * 100.0f);
            if (InspectorLayout::FilledField(moonAge / kSynodicMonthDays, [&] {
                    return ImGui::DragFloat("##value", &moonAge, 0.05f, 0.0f, kSynodicMonthDays, format,
                        ImGuiSliderFlags_AlwaysClamp);
                })) {
                SetMoonAge(moonAge);
            }
            ImGui::PopID();

            presetRow("MoonPresets", "満ち欠け",
                { { "新月", 0.0f }, { "上弦", kSynodicMonthDays * 0.25f },
                  { "満月", kSynodicMonthDays * 0.5f }, { "下弦", kSynodicMonthDays * 0.75f } },
                [this](float value) { SetMoonAge(value); });

            CVarUI::DrawRow(&cvStartMoonAge, "始まりの月齢", "%.1f 日");
            CVarUI::DrawRow(&cvAdvanceMoonAge, "月齢を日ごとに進める");
            static constexpr const char* kRgbLabels[] = { "R", "G", "B" };
            CVarUI::DrawRow(&cvMoonColor, "色", "%.2f", kRgbLabels);
            CVarUI::DrawRow(&cvMoonSurfaceIntensity, "照度", "%.1f lx");
            CVarUI::DrawRow(&cvMoonSkyRatio, "空の明るさ（太陽の何倍）", "%.4f");
        }

        // ===== 夜の明るさ =====
        if (InspectorLayout::Foldout("夜の明るさ", true)) {
            InspectorLayout::InfoRow("夜の度合い", "%.2f%s", nightFactor_, IsNight() ? "（太陽が地平線の下）" : "");
            CVarUI::DrawRow(&cvAutoExposure, "自動露出を入れる");
            CVarUI::DrawRow(&cvNightMaxAutoEV, "自動露出の上限", "%.1f EV");
            const bool evClamped = currentAutoEV_ >= cvNightMaxAutoEV.Get() - 0.01f;
            InspectorLayout::InfoRow("今の自動露出", "%+.2f EV%s", currentAutoEV_, evClamped ? "（上限に達している）" : "");
            CVarUI::DrawRow(&cvNightSkyAmbientMul, "夜の空の環境光", "%.2f");
            const float ambientMul = 1.0f + (cvNightSkyAmbientMul.Get() - 1.0f) * nightFactor_;
            InspectorLayout::InfoRow("今の空の環境光", "%.2f（元 %.2f）",
                skyAmbientScale_.original * ambientMul, skyAmbientScale_.original);
            InspectorLayout::Hint("夜の暗さは、自動露出の上限・夜の空の環境光・月の照度で決まる。");
        }

        ImGui::Spacing();
        const float resetWidth = UI::Bar::ButtonWidth("既定に戻す");
        InspectorLayout::AlignToRight(resetWidth);
        if (UI::Bar::Button("既定に戻す", false, "時刻の機能の値をすべて既定値へ戻す（Ctrl+Z で 1 回で戻せる）")) {
            CVarUI::ResetTree(kCVarPrefix);
        }
        ImGui::PopID();
    }
#endif
}
