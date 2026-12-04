#include "View/HeavyFramesView.h"

#include "Capture/FrameSnapshot.h"
#include "Capture/ReportWriter.h"
#include "Editor/ImGui/EditorTheme.h"
#include "Text/TextFormat.h"
#include "View/DrawHelpers.h"
#include "View/FrameImageCache.h"

#include <imgui.h>

#include <algorithm>
#include <format>

namespace CoreEngine::Profiler
{
    namespace
    {
        namespace Theme = CoreEngine::Editor::Theme;

        enum Column : int
        {
            kColumnFrame,
            kColumnImage,
            kColumnTime,
            kColumnDuration,
            kColumnDiff,
            kColumnWork,
            kColumnWait,
            kColumnZone,
            kColumnGpu,
            kColumnEvents,
            kColumnNum,
        };

        /// @brief 目標と比べた色（目標の中はふつうの字）
        ImVec4 DurationColor(int64_t duration, int64_t target)
        {
            switch (FrameLevelOf(duration, target)) {
            case FrameLevel::Far: return Theme::kError;
            case FrameLevel::Over: return Theme::kWarm;
            default: return Theme::kText;
            }
        }

        std::string MsText(int64_t nanoseconds)
        {
            return Text::FormatMs(static_cast<double>(nanoseconds));
        }

        /// @brief 「名前 x ms」の欄（名前が無ければ「—」）
        void NameWithTime(const std::string& name, int64_t time)
        {
            if (name.empty()) {
                ImGui::TextDisabled("—");
                return;
            }
            ImGui::TextUnformatted(name.c_str());
            ImGui::SameLine();
            ImGui::TextDisabled("%s ms", MsText(time).c_str());
        }
    }

    void HeavyFramesView::SortRows(const RangeAnalysis& analysis)
    {
        order_.resize(analysis.heavy.size());
        for (size_t i = 0; i < order_.size(); ++i) {
            order_[i] = i;
        }
        const auto key = [this, &analysis](size_t index) -> double {
            const HeavyFrame& heavy = analysis.heavy[index];
            switch (sortColumn_) {
            case kColumnFrame:
            case kColumnTime: return static_cast<double>(heavy.frame);
            case kColumnWork: return static_cast<double>(heavy.Work());
            case kColumnWait: return static_cast<double>(heavy.wait);
            case kColumnZone: return static_cast<double>(heavy.zoneSelf);
            case kColumnGpu: return static_cast<double>(heavy.gpuTime);
            case kColumnEvents: return static_cast<double>(heavy.events.size());
            default: return static_cast<double>(heavy.duration);
            }
        };
        std::stable_sort(order_.begin(), order_.end(), [&](size_t a, size_t b) {
            const double ka = key(a);
            const double kb = key(b);
            return sortAscending_ ? ka < kb : ka > kb;
        });
    }

    void HeavyFramesView::Draw(const RangeAnalysis& analysis, const FrameSnapshot& frames, const std::string& rangeText, ViewState& view, FrameImageCache& images)
    {
        const FrameSummary& summary = analysis.summary;
        ImGui::PushStyleColor(ImGuiCol_Text, Theme::kTextDim);
        if (summary.counted == 0) {
            ImGui::TextUnformatted("数える範囲にフレームがありません。");
            ImGui::PopStyleColor();
            return;
        }
        ImGui::TextWrapped("%s", std::format("{} の長いフレームの上位 {}。中央値 {} ms・p99 {} ms・最大 {} ms。行を押すとそのフレームを選び、2 回押すとタイムラインで開きます。",
            rangeText, analysis.heavy.size(), Text::FormatMs(summary.median), Text::FormatMs(summary.p99),
            MsText(summary.max)).c_str());
        ImGui::PopStyleColor();
        ImGui::Spacing();

        const ImGuiTableFlags flags = ImGuiTableFlags_Sortable | ImGuiTableFlags_Resizable | ImGuiTableFlags_Hideable | ImGuiTableFlags_ScrollY
            | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit;
        if (!ImGui::BeginTable("##heavyFrames", kColumnNum, flags)) {
            return;
        }
        const float em = ImGui::GetTextLineHeight();
        ImGui::TableSetupScrollFreeze(0, 1);
        const bool withImages = images.HasImages();
        const float imageWidth = em * 6.4f;
        ImGui::TableSetupColumn("フレーム", ImGuiTableColumnFlags_PreferSortDescending, em * 5.0f, kColumnFrame);
        ImGui::TableSetupColumn("写真", ImGuiTableColumnFlags_NoSort | ImGuiTableColumnFlags_NoResize, imageWidth, kColumnImage);
        ImGui::TableSetupColumn("時刻", ImGuiTableColumnFlags_PreferSortDescending, em * 4.5f, kColumnTime);
        ImGui::TableSetupColumn("時間（ms）", ImGuiTableColumnFlags_DefaultSort | ImGuiTableColumnFlags_PreferSortDescending, em * 7.0f, kColumnDuration);
        ImGui::TableSetupColumn("いつもとの差", ImGuiTableColumnFlags_PreferSortDescending, em * 9.0f, kColumnDiff);
        ImGui::TableSetupColumn("仕事（ms）", ImGuiTableColumnFlags_PreferSortDescending, em * 6.5f, kColumnWork);
        ImGui::TableSetupColumn("待ち（ms）", ImGuiTableColumnFlags_PreferSortDescending, em * 6.5f, kColumnWait);
        ImGui::TableSetupColumn("いちばん長かった区間", ImGuiTableColumnFlags_PreferSortDescending, em * 19.0f, kColumnZone);
        ImGui::TableSetupColumn("いちばん長かった GPU のパス", ImGuiTableColumnFlags_PreferSortDescending, em * 18.0f, kColumnGpu);
        ImGui::TableSetupColumn("出来事", ImGuiTableColumnFlags_PreferSortDescending | ImGuiTableColumnFlags_WidthStretch, 0.0f, kColumnEvents);
        ImGui::TableSetColumnEnabled(kColumnImage, withImages);
        ImGui::TableHeadersRow();

        if (ImGuiTableSortSpecs* specs = ImGui::TableGetSortSpecs(); specs && specs->SpecsCount > 0) {
            sortColumn_ = static_cast<int>(specs->Specs[0].ColumnUserID);
            sortAscending_ = specs->Specs[0].SortDirection == ImGuiSortDirection_Ascending;
            specs->SpecsDirty = false;
        }
        SortRows(analysis);

        const int64_t target = view.TargetNs();
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(order_.size()));
        while (clipper.Step()) {
            for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
                const HeavyFrame& heavy = analysis.heavy[order_[static_cast<size_t>(row)]];
                ImGui::TableNextRow();
                ImGui::PushID(row);

                ImGui::TableSetColumnIndex(kColumnFrame);
                const bool selected = view.hasSelectedFrame && view.selectedFrame == heavy.frame;
                const std::string number = Text::FormatCount(heavy.number);
                if (ImGui::Selectable(number.c_str(), selected, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick)) {
                    SelectFrame(view, frames, heavy.frame);
                    view.followLatest = false;
                    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                        view.tab = ViewTab::Timeline;
                        view.tabRequested = true;
                    }
                }

                if (withImages && ImGui::TableSetColumnIndex(kColumnImage)) {
                    if (!images.Image(heavy.frame, imageWidth)) {
                        ImGui::Dummy(ImVec2(imageWidth, imageWidth * FrameImageCache::kHeight / FrameImageCache::kWidth));
                    }
                }

                ImGui::TableSetColumnIndex(kColumnTime);
                Draw::TextRight(SecondsText(heavy.time).c_str(), Theme::kTextDim);

                ImGui::TableSetColumnIndex(kColumnDuration);
                Draw::TextRight(MsText(heavy.duration).c_str(), DurationColor(heavy.duration, target));

                ImGui::TableSetColumnIndex(kColumnDiff);
                const double diff = static_cast<double>(heavy.duration) - summary.median;
                const std::string diffText = summary.median > 0.0
                    ? std::format("{} ms（×{:.1f}）", SignedMs(diff), static_cast<double>(heavy.duration) / summary.median)
                    : SignedMs(diff) + " ms";
                Draw::TextRight(diffText.c_str(), Theme::kTextDim);

                ImGui::TableSetColumnIndex(kColumnWork);
                Draw::TextRight(MsText(heavy.Work()).c_str(), Theme::kText);

                ImGui::TableSetColumnIndex(kColumnWait);
                Draw::TextRight(heavy.wait < 0 ? "—" : MsText(heavy.wait).c_str(), Theme::kTextDim);

                ImGui::TableSetColumnIndex(kColumnZone);
                NameWithTime(heavy.zone, heavy.zoneSelf);

                ImGui::TableSetColumnIndex(kColumnGpu);
                NameWithTime(heavy.gpuPass, heavy.gpuTime);

                ImGui::TableSetColumnIndex(kColumnEvents);
                if (heavy.events.empty()) {
                    ImGui::TextDisabled("—");
                } else {
                    std::string text;
                    for (const std::string& event : heavy.events) {
                        text += (text.empty() ? "" : "・") + event;
                    }
                    ImGui::TextUnformatted(text.c_str());
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
                        ImGui::BeginTooltip();
                        for (const std::string& event : heavy.events) {
                            ImGui::TextUnformatted(event.c_str());
                        }
                        ImGui::EndTooltip();
                    }
                }
                ImGui::PopID();
            }
        }
        ImGui::EndTable();
    }

    void DrawDiagnosisBand(const std::vector<Diagnosis>& items)
    {
        if (items.empty()) {
            return;
        }
        const ImGuiStyle& style = ImGui::GetStyle();
        const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
        bool first = true;
        for (const Diagnosis& item : items) {
            const bool warning = item.level == DiagnosisLevel::Warning;
            const std::string text = (warning ? "▲ " : "") + item.text;
            const float width = ImGui::CalcTextSize(text.c_str()).x;
            if (!first) {
                ImGui::SameLine(0.0f, style.ItemSpacing.x * 3.0f);
                if (ImGui::GetCursorPosX() + width > right) {
                    ImGui::NewLine();
                }
            }
            first = false;
            ImGui::PushStyleColor(ImGuiCol_Text, warning ? Theme::kWarn : Theme::kTextDim);
            ImGui::TextUnformatted(text.c_str());
            ImGui::PopStyleColor();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
                ImGui::BeginTooltip();
                ImGui::PushTextWrapPos(ImGui::GetTextLineHeight() * 28.0f);
                ImGui::TextUnformatted(item.detail.c_str());
                ImGui::PopTextWrapPos();
                ImGui::EndTooltip();
            }
        }
    }
}
