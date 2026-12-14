#include "pch.h"
#include "ParticleSystemDebugUI.h"

#ifdef CORE_EDITOR

#include "Particle/Core/EmitterPlayback.h"
#include "Particle/ParticleSystemComponent.h"
#include "Particle/Gpu/GpuParticleSystemComponent.h"
#include "Particle/ParticlePresetManager.h"
#include "Editor/ImGui/ImGuiAll.h"

#include <algorithm>
#include <cstdio>

namespace CoreEngine
{

// ──────────────────────────────────────────────────────────
// モジュールの欄
// ──────────────────────────────────────────────────────────

namespace {

/// @brief 有効トグル付き折りたたみヘッダーでモジュールの欄を描く
/// @return 値を変えたら true
template <class TModule>
bool DrawModuleSection(const char* label, TModule& module, bool defaultOpen = false) {
    bool changed = false;
    ImGui::PushID(label);

    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_AllowOverlap;
    if (defaultOpen) flags |= ImGuiTreeNodeFlags_DefaultOpen;
    const bool open = ImGui::CollapsingHeader(label, flags);

    // ヘッダー右端に有効トグルを重ねる（Unityのモジュールチェックボックス相当）
    const float toggleWidth = ImGui::GetFrameHeight() * 1.8f;
    const float rightEdge = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    UI::SameLine(rightEdge - toggleWidth - ImGui::GetStyle().FramePadding.x);
    bool enabled = module.IsEnabled();
    if (UI::Widgets::ToggleSwitch("##enabled", &enabled)) {
        module.SetEnabled(enabled);
        changed = true;
    }
    UI::Tooltip(enabled ? "モジュール有効（クリックで無効化）" : "モジュール無効（クリックで有効化）");

    if (open) {
        UI::Scope::IndentScope indent;
        {
            UI::Scope::DisabledScope ds(!module.IsEnabled());
            changed |= module.ShowImGui();
        }
        UI::Spacing();
    }

    ImGui::PopID();
    return changed;
}

} // namespace

// ──────────────────────────────────────────────────────────
// 公開エントリーポイント（CPU / GPU）
// ──────────────────────────────────────────────────────────

bool ParticleSystemDebugUI::ShowImGui(ParticleSystemComponent& particleSystem) {
    return ShowEmitter(particleSystem.GetEmitter(), &particleSystem.GetPresetManager());
}

bool ParticleSystemDebugUI::ShowImGui(GpuParticleSystemComponent& particleSystem) {
    return ShowEmitter(particleSystem.GetEmitter(), &particleSystem.GetPresetManager());
}

bool ParticleSystemDebugUI::ShowEmitter(EmitterBase& emitter, ParticlePresetManager* presets) {
    bool changed = false;

    CpuEmitter* const cpu = (emitter.GetBackend() == ParticleBackend::CPU) ? static_cast<CpuEmitter*>(&emitter) : nullptr;
    if (cpu) {
        ShowStatusHeader(emitter, false, cpu->GetAliveCount(), cpu->GetMaxParticleCount());
    } else {
        const GpuEmitter& gpu = static_cast<const GpuEmitter&>(emitter);
        ShowStatusHeader(emitter, true, gpu.GetAliveCount(), gpu.GetEffectiveCapacity());
        UI::HintF("GPU のバッファの容量 %u ・ 空き %u（表示は数フレーム遅れ）", gpu.GetCapacity(), gpu.GetFreeCount());
    }

    ShowTransport(emitter);

    if (presets) {
        UI::Separator();
        presets->ShowImGui(&emitter);
    }
    UI::Separator();

    changed |= ShowEmitterModules(emitter);
    if (cpu) {
        ShowStatistics(*cpu);
    }

    return changed;
}

bool ParticleSystemDebugUI::ShowEmitterModules(EmitterBase& emitter) {
    bool changed = ShowModules(emitter);
    // 床との衝突（CPU 版だけが持つ）
    if (CollisionModule* const collision = emitter.GetCollisionModule()) {
        changed |= DrawModuleSection("床との衝突", *collision);
    }
    return changed;
}

// ──────────────────────────────────────────────────────────
// ステータスヘッダー
// ──────────────────────────────────────────────────────────

void ParticleSystemDebugUI::ShowStatusHeader(IParticleSystem& system, bool isGpu,
                                             uint32_t aliveCount, uint32_t capacity) {
    // バックエンドバッジ + 再生状態
    const ImVec4 badgeColor = isGpu
        ? ImVec4(1.0f, 0.6f, 0.25f, 1.0f)   // GPU: オレンジ
        : ImVec4(0.4f, 0.7f, 0.9f, 1.0f);   // CPU: 水色
    ImGui::TextColored(badgeColor, "[%s]", isGpu ? "GPU" : "CPU");
    UI::Tooltip(isGpu ? "ComputeShaderで更新されるGPUパーティクルです（大量粒子向け）"
                      : "CPUで更新されるパーティクルです（少数・細かい制御向け）");
    UI::SameLine();
    const EmitterPlayback& playback = system.GetPlayback();
    switch (playback.GetState()) {
    case EmitterPlayback::State::Playing:
        ImGui::TextColored(ImVec4(0.3f, 0.9f, 0.4f, 1.0f), "再生中");
        break;
    case EmitterPlayback::State::Finished:
        ImGui::TextDisabled("終了");
        break;
    case EmitterPlayback::State::Stopped:
        ImGui::TextDisabled("停止中");
        break;
    }
    const auto& mainData = system.GetMainModule().GetData();
    UI::SameLine();
    ImGui::TextDisabled("経過 %.2f / %.1f 秒", playback.GetElapsedTime(), mainData.duration);

    // 今の周期のバースト（継続時間より後の時刻は周期の終わりに出る）
    const EmissionModule& emission = system.GetEmissionModule();
    const auto& emissionData = emission.GetData();
    if (playback.IsPlaying() && emission.IsEnabled() && !emissionData.bursts.empty()) {
        const float nextBurst = playback.GetNextBurstTime(mainData, emissionData);
        if (nextBurst < 0.0f) {
            UI::Hint("この周期のバーストは済み");
        } else {
            UI::HintF("次のバーストまであと %.2f 秒", (std::max)(nextBurst - playback.GetElapsedTime(), 0.0f));
        }
    }

    // 粒子数バー（使用率で色を変える）
    const float ratio = (capacity > 0)
        ? static_cast<float>(aliveCount) / static_cast<float>(capacity) : 0.0f;
    char overlay[64];
    std::snprintf(overlay, sizeof(overlay), "%u / %u", aliveCount, capacity);

    int pushedColors = 0;
    if (ratio > 0.95f) {
        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(0.9f, 0.25f, 0.2f, 1.0f));
        pushedColors = 1;
    } else if (ratio > 0.8f) {
        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(0.95f, 0.6f, 0.15f, 1.0f));
        pushedColors = 1;
    }
    UI::ProgressBar(ratio, ImVec2(-FLT_MIN, 0), overlay);
    ImGui::PopStyleColor(pushedColors);
    UI::Tooltip("生存パーティクル数 / 最大パーティクル数\n上限に達すると新しいパーティクルは生成されません");
}

// ──────────────────────────────────────────────────────────
// 再生コントロール
// ──────────────────────────────────────────────────────────

void ParticleSystemDebugUI::ShowTransport(EmitterBase& emitter) {
    if (ImGui::Button("再生")) { emitter.Play(); }
    UI::Tooltip("再生を始めます（粒が動くのはゲームを再生している間です）");

    UI::SameLine();
    if (ImGui::Button("停止")) { emitter.Stop(); }
    UI::Tooltip("放出を停止します。生存中のパーティクルは寿命まで残ります");

    UI::SameLine();
    if (ImGui::Button("クリア")) { emitter.Clear(); }
    UI::Tooltip("生存中のパーティクルを即座に全て消去します");
}

// ──────────────────────────────────────────────────────────
// モジュール一覧
// ──────────────────────────────────────────────────────────

bool ParticleSystemDebugUI::ShowModules(IParticleSystem& system) {
    bool changed = false;

    // Unityのモジュール順に近い並び。メインのみ最初から開いておく。
    changed |= DrawModuleSection("メイン", system.GetMainModule(), true);
    changed |= DrawModuleSection("放出（レート・バースト）", system.GetEmissionModule());
    changed |= DrawModuleSection("形状（放出範囲）", system.GetShapeModule());
    changed |= DrawModuleSection("初速方向", system.GetVelocityModule());
    changed |= DrawModuleSection("色の変化", system.GetColorModule());
    changed |= DrawModuleSection("サイズの変化", system.GetSizeModule());
    changed |= DrawModuleSection("回転", system.GetRotationModule());
    changed |= DrawModuleSection("ノイズ（揺らぎ）", system.GetNoiseModule());
    changed |= DrawModuleSection("外力（重力・風）", system.GetForceModule());

    return changed;
}

// ──────────────────────────────────────────────────────────
// 統計情報（CPU版のみ）
// ──────────────────────────────────────────────────────────

void ParticleSystemDebugUI::ShowStatistics(CpuEmitter& particleSystem) {
    ImGui::PushID("Stats");
    if (ImGui::CollapsingHeader("統計情報")) {
        UI::Scope::IndentScope indent;
        const auto& stats = particleSystem.GetStatistics();

        ImGui::Text("生成数（累計）: %u", stats.totalParticlesCreated);
        ImGui::Text("消滅数（累計）: %u", stats.totalParticlesDestroyed);
        ImGui::Text("最大同時数: %u", stats.peakParticleCount);
        ImGui::Text("稼働時間: %.2f 秒", stats.systemRuntime);

        if (ImGui::Button("統計をリセット")) {
            particleSystem.ResetStatistics();
        }
        UI::Spacing();
    }
    ImGui::PopID();
}

} // namespace CoreEngine

#endif // CORE_EDITOR
