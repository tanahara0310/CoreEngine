#include "pch.h"
#ifdef CORE_EDITOR
#include "Editor/ImGui/Widgets/CurveEditor.h"
#include "Editor/ImGui/EditorTheme.h"
#include "Math/Curve/KeyCurve.h"
#include <algorithm>
#include <cmath>

namespace CoreEngine::UI::Widgets
{
    namespace Theme = ::CoreEngine::Editor::Theme;

    namespace
    {
        /// 点の半径（ピクセル）
        constexpr float kKeyRadius = 5.0f;

        /// 点に当たったと見なす距離（ピクセル）
        constexpr float kHitRadius = 7.0f;

        /// 曲線の線を分ける数
        constexpr int kCurveSamples = 96;

        /// 高さを決めないときの高さ
        constexpr float kDefaultHeight = 80.0f;

        /// 2 本目の点の番号に足す数（掴んだ点を 1 つの数で覚える）
        constexpr int kSecondCurve = 1 << 16;

        ImU32 ToU32(const ImVec4& color)
        {
            return ImGui::GetColorU32(color);
        }

        /// @brief 曲線の範囲と画面の四角の対応
        struct Frame {
            ImVec2 min;
            ImVec2 max;
            Vector2 rangeMin;
            Vector2 rangeMax;

            ImVec2 ToScreen(const Vector2& point) const
            {
                const float spanX = rangeMax.x - rangeMin.x;
                const float spanY = rangeMax.y - rangeMin.y;
                return ImVec2(min.x + (point.x - rangeMin.x) / spanX * (max.x - min.x),
                              max.y - (point.y - rangeMin.y) / spanY * (max.y - min.y));
            }

            Vector2 ToCurve(const ImVec2& screen) const
            {
                const float spanX = rangeMax.x - rangeMin.x;
                const float spanY = rangeMax.y - rangeMin.y;
                return Vector2{
                    std::clamp(rangeMin.x + (screen.x - min.x) / (max.x - min.x) * spanX, rangeMin.x, rangeMax.x),
                    std::clamp(rangeMin.y + (max.y - screen.y) / (max.y - min.y) * spanY, rangeMin.y, rangeMax.y) };
            }
        };

        float Evaluate(const std::vector<Vector2>& keys, float x)
        {
            return KeyCurve::Evaluate(keys.data(), keys.size(), x);
        }

        /// @brief 並べ直した後に、指していた点の新しい番号を返す
        int SortKeeping(std::vector<Vector2>& keys, int index)
        {
            std::vector<int> order(keys.size());
            for (size_t i = 0; i < order.size(); ++i) {
                order[i] = static_cast<int>(i);
            }
            std::stable_sort(order.begin(), order.end(), [&keys](int a, int b) { return keys[a].x < keys[b].x; });
            std::vector<Vector2> sorted;
            sorted.reserve(keys.size());
            int moved = -1;
            for (size_t i = 0; i < order.size(); ++i) {
                sorted.push_back(keys[order[i]]);
                if (order[i] == index) {
                    moved = static_cast<int>(i);
                }
            }
            keys = std::move(sorted);
            return moved;
        }

        void DrawFrame(ImDrawList* drawList, const Frame& frame)
        {
            drawList->AddRectFilled(frame.min, frame.max, ToU32(Theme::kField), 3.0f);
            const ImU32 grid = ToU32(Theme::WithAlpha(Theme::kOutline, 0.6f));
            for (int i = 1; i < 4; ++i) {
                const float x = frame.min.x + (frame.max.x - frame.min.x) * static_cast<float>(i) / 4.0f;
                const float y = frame.min.y + (frame.max.y - frame.min.y) * static_cast<float>(i) / 4.0f;
                drawList->AddLine(ImVec2(x, frame.min.y), ImVec2(x, frame.max.y), grid);
                drawList->AddLine(ImVec2(frame.min.x, y), ImVec2(frame.max.x, y), grid);
            }
            if (frame.rangeMin.y < 0.0f && frame.rangeMax.y > 0.0f) {
                const float zero = frame.ToScreen({ frame.rangeMin.x, 0.0f }).y;
                drawList->AddLine(ImVec2(frame.min.x, zero), ImVec2(frame.max.x, zero), ToU32(Theme::kTextDim));
            }
        }

        void DrawLines(ImDrawList* drawList, const Frame& frame,
            const std::vector<Vector2>& keys, const std::vector<Vector2>* second, float thickness)
        {
            const float spanX = frame.rangeMax.x - frame.rangeMin.x;
            if (second && !second->empty() && !keys.empty()) {
                const ImU32 fill = ToU32(Theme::WithAlpha(Theme::kAccent, 0.3f));
                // 塗る間は縁のぼかしを外す（三角形の継ぎ目を透かさない）
                const ImDrawListFlags flags = drawList->Flags;
                drawList->Flags &= ~ImDrawListFlags_AntiAliasedFill;
                for (int i = 0; i < kCurveSamples; ++i) {
                    const float x0 = frame.rangeMin.x + spanX * static_cast<float>(i) / kCurveSamples;
                    const float x1 = frame.rangeMin.x + spanX * static_cast<float>(i + 1) / kCurveSamples;
                    const ImVec2 a0 = frame.ToScreen({ x0, Evaluate(keys, x0) });
                    const ImVec2 a1 = frame.ToScreen({ x1, Evaluate(keys, x1) });
                    const ImVec2 b0 = frame.ToScreen({ x0, Evaluate(*second, x0) });
                    const ImVec2 b1 = frame.ToScreen({ x1, Evaluate(*second, x1) });
                    drawList->AddTriangleFilled(a0, a1, b1, fill);
                    drawList->AddTriangleFilled(a0, b1, b0, fill);
                }
                drawList->Flags = flags;
            }
            const auto line = [&](const std::vector<Vector2>& points, ImU32 color) {
                if (points.empty()) {
                    return;
                }
                ImVec2 samples[kCurveSamples + 1];
                for (int i = 0; i <= kCurveSamples; ++i) {
                    const float x = frame.rangeMin.x + spanX * static_cast<float>(i) / kCurveSamples;
                    samples[i] = frame.ToScreen({ x, Evaluate(points, x) });
                }
                drawList->AddPolyline(samples, kCurveSamples + 1, color, ImDrawFlags_None, thickness);
            };
            line(keys, ToU32(Theme::kAccentHover));
            if (second) {
                line(*second, ToU32(Theme::kWarm));
            }
        }
    }

    void DrawCurve(ImDrawList* drawList, const ImVec2& min, const ImVec2& max,
        const std::vector<Vector2>& keys, const std::vector<Vector2>* second,
        const Vector2& rangeMin, const Vector2& rangeMax)
    {
        if (!(rangeMax.x > rangeMin.x) || !(rangeMax.y > rangeMin.y)) {
            return;
        }
        const Frame frame{ min, max, rangeMin, rangeMax };
        drawList->AddRectFilled(min, max, ToU32(Theme::kField), 3.0f);
        drawList->PushClipRect(min, max, true);
        DrawLines(drawList, frame, keys, second, 1.5f);
        drawList->PopClipRect();
        drawList->AddRect(min, max, ToU32(Theme::kOutline), 3.0f);
    }

    bool CurveEditor(const char* id, std::vector<Vector2>& keys, std::vector<Vector2>* second, const CurveEditorSpec& spec)
    {
        if (!(spec.rangeMax.x > spec.rangeMin.x) || !(spec.rangeMax.y > spec.rangeMin.y)) {
            return false;
        }
        ImGui::PushID(id);
        const ImVec2 size((spec.size.x > 0.0f) ? spec.size.x : (std::max)(40.0f, ImGui::CalcItemWidth()),
                          (spec.size.y > 0.0f) ? spec.size.y : kDefaultHeight);
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const Frame frame{ origin, ImVec2(origin.x + size.x, origin.y + size.y), spec.rangeMin, spec.rangeMax };
        ImGui::InvisibleButton("##curve", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
        const ImGuiID itemId = ImGui::GetItemID();
        const bool hovered = ImGui::IsItemHovered();
        const bool active = ImGui::IsItemActive();

        std::vector<Vector2>* const curves[2] = { &keys, second };
        const ImVec2 mouse = ImGui::GetMousePos();

        // マウスに近い点
        int hoveredCode = -1;
        float best = kHitRadius * kHitRadius;
        if (hovered) {
            for (int c = 0; c < 2; ++c) {
                if (!curves[c]) {
                    continue;
                }
                for (size_t i = 0; i < curves[c]->size(); ++i) {
                    const ImVec2 at = frame.ToScreen((*curves[c])[i]);
                    const float dx = at.x - mouse.x;
                    const float dy = at.y - mouse.y;
                    if (dx * dx + dy * dy <= best) {
                        best = dx * dx + dy * dy;
                        hoveredCode = c * kSecondCurve + static_cast<int>(i);
                    }
                }
            }
        }

        ImGuiStorage* const storage = ImGui::GetStateStorage();
        int dragging = storage->GetInt(itemId, -1);
        bool changed = false;
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
            dragging = hoveredCode;
        }
        if (hovered && hoveredCode < 0 && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            const Vector2 point = frame.ToCurve(mouse);
            int target = 0;
            if (second && !keys.empty() && !second->empty()) {
                const float toFirst = std::fabs(Evaluate(keys, point.x) - point.y);
                const float toSecond = std::fabs(Evaluate(*second, point.x) - point.y);
                target = (toSecond < toFirst) ? 1 : 0;
            }
            curves[target]->push_back(point);
            dragging = target * kSecondCurve + static_cast<int>(curves[target]->size()) - 1;
            changed = true;
        }
        const int dragCurve = dragging >= kSecondCurve ? 1 : 0;
        const int dragKey = dragging - dragCurve * kSecondCurve;
        if (active && dragging >= 0 && curves[dragCurve] && dragKey < static_cast<int>(curves[dragCurve]->size())
            && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f)) {
            (*curves[dragCurve])[dragKey] = frame.ToCurve(mouse);
            changed = true;
        }
        if (hoveredCode >= 0 && ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
            const int c = hoveredCode >= kSecondCurve ? 1 : 0;
            const int k = hoveredCode - c * kSecondCurve;
            if (curves[c]->size() > 1) {
                curves[c]->erase(curves[c]->begin() + k);
                hoveredCode = -1;
                dragging = -1;
                changed = true;
            }
        }
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            dragging = -1;
        }
        if (changed) {
            for (int c = 0; c < 2; ++c) {
                if (!curves[c]) {
                    continue;
                }
                const int index = (dragging >= 0 && (dragging >= kSecondCurve ? 1 : 0) == c)
                    ? dragging - c * kSecondCurve : -1;
                const int moved = SortKeeping(*curves[c], index);
                if (index >= 0) {
                    dragging = moved >= 0 ? c * kSecondCurve + moved : -1;
                }
            }
        }
        storage->SetInt(itemId, dragging);

        // 背景・格子・塗り・線・点
        ImDrawList* const drawList = ImGui::GetWindowDrawList();
        DrawFrame(drawList, frame);
        drawList->PushClipRect(frame.min, frame.max, true);
        DrawLines(drawList, frame, keys, second, 2.0f);
        for (int c = 0; c < 2; ++c) {
            if (!curves[c]) {
                continue;
            }
            for (size_t i = 0; i < curves[c]->size(); ++i) {
                const int code = c * kSecondCurve + static_cast<int>(i);
                const bool lit = code == hoveredCode || code == dragging;
                drawList->AddCircleFilled(frame.ToScreen((*curves[c])[i]), kKeyRadius,
                    ToU32(lit ? Theme::kWarm : Theme::kText), 12);
            }
        }
        drawList->PopClipRect();
        drawList->AddRect(frame.min, frame.max, ToU32(Theme::kOutline), 3.0f);

        const int shown = dragging >= 0 ? dragging : hoveredCode;
        if (shown >= 0) {
            const int c = shown >= kSecondCurve ? 1 : 0;
            const int k = shown - c * kSecondCurve;
            if (curves[c] && k < static_cast<int>(curves[c]->size())) {
                ImGui::SetTooltip("%.3f, %.3f", (*curves[c])[k].x, (*curves[c])[k].y);
            }
        }
        ImGui::PopID();
        return changed;
    }
}
#endif
