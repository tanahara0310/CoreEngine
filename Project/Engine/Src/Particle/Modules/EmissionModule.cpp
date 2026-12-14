#include "pch.h"
#include "EmissionModule.h"

#ifdef CORE_EDITOR
#include "Editor/ImGui/ImguiManager.h"
#include "Editor/ImGui/Widgets/ParticleValueFields.h"
#endif


namespace CoreEngine
{
EmissionModule::EmissionModule() {
    data_.rateOverTime = ParticleValue::MakeConstant(10.0f);
    data_.bursts.clear();
}

#ifdef CORE_EDITOR
bool EmissionModule::ShowImGui() {
    bool changed = false;

    // 継続的な放出
    {
        UI::Widgets::ParticleValueFieldSpec spec;
        spec.lifetimeAxis = false;
        spec.minValue = 0.0f;
        spec.dragSpeed = 1.0f;
        spec.format = "%.1f";
        spec.help = "毎秒生成されるパーティクル数。\n曲線の横は放出元の周期（左 = 周期の始め、右 = 終わり）。\n実際の生成タイミングはフレームレートにより多少ばらつきます。";
        changed |= UI::Widgets::ParticleValueField("放出レート（個/秒）", data_.rateOverTime, spec);
    }

    // バースト（一度に大量放出）
    UI::SectionHeader("バースト");
    UI::SameLine();
    UI::HelpMarker("周期の中の時刻にまとめて出します。ループ時は周期ごとに出します。\n"
                   "継続時間より後の時刻は、周期の終わりに出します。");

    int removeIndex = -1;
    for (size_t i = 0; i < data_.bursts.size(); ++i) {
        Burst& burst = data_.bursts[i];
        ImGui::PushID(static_cast<int>(i));
        ImGui::TextDisabled("%zu", i + 1);
        UI::SameLine();
        if (ImGui::SmallButton("消す")) {
            removeIndex = static_cast<int>(i);
        }

        changed |= UI::DragFloat("時刻（秒）", burst.time, 0.01f, 0.0f, 60.0f, "%.2f");
        int count = static_cast<int>(burst.count);
        if (UI::DragInt("数", count, 1, 0, 10000)) {
            burst.count = static_cast<uint32_t>((std::max)(count, 0));
            changed = true;
        }
        int cycles = static_cast<int>(burst.cycles);
        if (UI::DragInt("回数", cycles, 1, 1, 100)) {
            burst.cycles = static_cast<uint32_t>((std::max)(cycles, 1));
            changed = true;
        }
        UI::Tooltip("同じバーストを何回出すか");
        if (burst.cycles > 1) {
            changed |= UI::DragFloat("間隔（秒）", burst.interval, 0.01f, 0.0f, 10.0f, "%.2f");
        }
        ImGui::PopID();
    }
    if (removeIndex >= 0) {
        data_.bursts.erase(data_.bursts.begin() + removeIndex);
        changed = true;
    }
    if (ImGui::Button("バーストを足す")) {
        Burst burst;
        if (!data_.bursts.empty()) {
            burst.time = data_.bursts.back().time + 0.5f;
        }
        data_.bursts.push_back(burst);
        changed = true;
    }

    return changed;
}
#endif
}
