#include "pch.h"
#ifdef CORE_EDITOR
#include "Editor/ImGui/Widgets/ParticleValueFields.h"
#include "Editor/ImGui/EditorTheme.h"
#include "Editor/ImGui/ImguiManager.h"
#include "Editor/ImGui/Widgets/CurveEditor.h"
#include "Math/Curve/KeyCurve.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace CoreEngine::UI::Widgets
{
    namespace Theme = ::CoreEngine::Editor::Theme;

    namespace
    {
        /// 大きな曲線の欄の高さ
        constexpr float kCurveEditorHeight = 110.0f;

        /// グラデーションのキーの列と帯の高さ
        constexpr float kKeyRowHeight = 12.0f;
        constexpr float kBarHeight = 20.0f;

        /// キーに当たったと見なす横の距離（ピクセル）
        constexpr float kKeyHitWidth = 6.0f;

        /// キーを列から引き抜いて消す縦の距離（ピクセル）
        constexpr float kRemoveDistance = 28.0f;

        /// グラデーションの帯を分ける数
        constexpr int kBarSamples = 64;

        /// アルファのキーの番号に足す数（選んだキーを 1 つの数で覚える）
        constexpr int kAlphaKey = 1 << 16;

        /// 強さの欄の幅
        constexpr float kIntensityWidth = 56.0f;

        const char* const kValueModeNames[kParticleValueModeCount] = {
            "定数", "2 つの値の間で乱数", "曲線", "2 本の曲線の間で乱数" };
        const char* const kColorModeNames[kParticleColorModeCount] = {
            "1 色", "2 色の間で乱数", "グラデーション", "2 本のグラデーションの間で乱数" };

        ImU32 ToU32(const ImVec4& color)
        {
            return ImGui::GetColorU32(color);
        }

        /// @brief 画面に出す色（1 を超えた分は切る）
        ImU32 DisplayColor(const Vector4& color)
        {
            return ImGui::GetColorU32(ImVec4(std::clamp(color.x, 0.0f, 1.0f), std::clamp(color.y, 0.0f, 1.0f),
                                             std::clamp(color.z, 0.0f, 1.0f), std::clamp(color.w, 0.0f, 1.0f)));
        }

        /// @brief ラベルと説明の印を、欄の右に出す
        void LabelAfterField(const char* label, const char* help)
        {
            ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
            ImGui::TextUnformatted(label);
            if (help) {
                UI::SameLine();
                UI::HelpMarker(help);
            }
        }

        /// @brief 右の ▾ から形を選ぶ
        template <class Mode>
        bool ModeButton(const char* const* names, int count, Mode& mode)
        {
            bool changed = false;
            if (ImGui::ArrowButton("##mode", ImGuiDir_Down)) {
                ImGui::OpenPopup("##modes");
            }
            UI::Tooltip("値の形を選ぶ");
            if (ImGui::BeginPopup("##modes")) {
                for (int i = 0; i < count; ++i) {
                    if (ImGui::Selectable(names[i], static_cast<int>(mode) == i) && static_cast<int>(mode) != i) {
                        mode = static_cast<Mode>(i);
                        changed = true;
                    }
                }
                ImGui::EndPopup();
            }
            return changed;
        }

        /// @brief 曲線の点が全部同じ高さか
        bool IsFlat(const std::vector<Vector2>& keys)
        {
            return std::all_of(keys.begin(), keys.end(), [&keys](const Vector2& key) { return key.y == keys.front().y; });
        }

        /// @brief 定数の形から曲線の形へ変えたとき、平らな曲線なら同じ値から始まるように倍率をそろえる
        void CarryValueIntoCurve(ParticleValue& value)
        {
            if (!IsFlat(value.curve) || (value.mode == ParticleValueMode::RandomBetweenCurves && !IsFlat(value.curveMax))) {
                return;
            }
            const float a = value.constant;
            const float b = value.constantMax;
            const float scale = (std::max)(std::fabs(a), std::fabs(b));
            if (scale <= 0.0f) {
                return;
            }
            value.multiplier = scale;
            for (Vector2& key : value.curve) {
                key.y = a / scale;
            }
            for (Vector2& key : value.curveMax) {
                key.y = b / scale;
            }
        }

        /// @brief 決まった形（0〜1 で上がる形）
        std::vector<Vector2> PresetShape(int index)
        {
            switch (index) {
            case 0:  // 直線
                return { { 0.0f, 0.0f }, { 1.0f, 1.0f } };
            case 1:  // 上がって下がる
                return { { 0.0f, 0.0f }, { 0.5f, 1.0f }, { 1.0f, 0.0f } };
            case 2:  // すぐ上がる
                return { { 0.0f, 0.0f }, { 0.15f, 0.7f }, { 0.4f, 0.95f }, { 1.0f, 1.0f } };
            default:  // ゆっくり上がる
                return { { 0.0f, 0.0f }, { 0.6f, 0.15f }, { 0.85f, 0.5f }, { 1.0f, 1.0f } };
            }
        }

        /// @brief 色（1 を超えてよい）の欄：見本を押すとピッカー、右に強さ
        /// @param alpha nullptr ならアルファを出さない
        bool HdrColorEdit(const char* id, Vector3& rgb, float* alpha, float width)
        {
            ImGui::PushID(id);
            bool changed = false;
            const float spacing = ImGui::GetStyle().ItemInnerSpacing.x;
            float intensity = (std::max)({ rgb.x, rgb.y, rgb.z, 1.0f });
            float ldr[4] = { rgb.x / intensity, rgb.y / intensity, rgb.z / intensity, alpha ? *alpha : 1.0f };
            const float swatchWidth = (std::max)(width - kIntensityWidth - spacing, 16.0f);
            const ImGuiColorEditFlags swatchFlags = alpha ? ImGuiColorEditFlags_AlphaPreviewHalf : ImGuiColorEditFlags_NoAlpha;
            if (ImGui::ColorButton("##swatch", ImVec4(ldr[0], ldr[1], ldr[2], ldr[3]), swatchFlags,
                                   ImVec2(swatchWidth, ImGui::GetFrameHeight()))) {
                ImGui::OpenPopup("##picker");
            }
            if (ImGui::BeginPopup("##picker")) {
                const ImGuiColorEditFlags pickerFlags = alpha
                    ? (ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_AlphaPreviewHalf)
                    : ImGuiColorEditFlags_NoAlpha;
                if (ImGui::ColorPicker4("##pick", ldr, pickerFlags)) {
                    rgb = { ldr[0] * intensity, ldr[1] * intensity, ldr[2] * intensity };
                    if (alpha) {
                        *alpha = ldr[3];
                    }
                    changed = true;
                }
                ImGui::EndPopup();
            }
            ImGui::SameLine(0.0f, spacing);
            ImGui::SetNextItemWidth(kIntensityWidth);
            if (ImGui::DragFloat("##intensity", &intensity, 0.05f, 1.0f, 100.0f, "×%.2f")) {
                intensity = (std::max)(intensity, 1.0f);
                rgb = { ldr[0] * intensity, ldr[1] * intensity, ldr[2] * intensity };
                changed = true;
            }
            UI::Tooltip("色の強さ（1 を超えると光って見える）");
            ImGui::PopID();
            return changed;
        }

        bool HdrColorEdit4(const char* id, Vector4& color, float width)
        {
            Vector3 rgb = { color.x, color.y, color.z };
            float alpha = color.w;
            if (!HdrColorEdit(id, rgb, &alpha, width)) {
                return false;
            }
            color = { rgb.x, rgb.y, rgb.z, alpha };
            return true;
        }

        /// @brief グラデーションの帯を描く（市松の上に色を重ねる）
        void DrawGradientBar(ImDrawList* drawList, const ImVec2& min, const ImVec2& max, const ParticleGradient& gradient)
        {
            const ImU32 light = IM_COL32(204, 204, 204, 255);
            const ImU32 dark = IM_COL32(128, 128, 128, 255);
            const float cell = (std::max)((max.y - min.y) * 0.5f, 4.0f);
            drawList->AddRectFilled(min, max, light);
            for (float y = min.y; y < max.y; y += cell) {
                for (float x = min.x; x < max.x; x += cell) {
                    const int ix = static_cast<int>((x - min.x) / cell);
                    const int iy = static_cast<int>((y - min.y) / cell);
                    if ((ix + iy) % 2 == 1) {
                        drawList->AddRectFilled(ImVec2(x, y), ImVec2((std::min)(x + cell, max.x), (std::min)(y + cell, max.y)), dark);
                    }
                }
            }
            const float width = max.x - min.x;
            for (int i = 0; i < kBarSamples; ++i) {
                const float t0 = static_cast<float>(i) / kBarSamples;
                const float t1 = static_cast<float>(i + 1) / kBarSamples;
                const ImU32 c0 = DisplayColor(gradient.Evaluate(t0));
                const ImU32 c1 = DisplayColor(gradient.Evaluate(t1));
                drawList->AddRectFilledMultiColor(ImVec2(min.x + width * t0, min.y), ImVec2(min.x + width * t1, max.y),
                                                  c0, c1, c1, c0);
            }
            drawList->AddRect(min, max, ToU32(Theme::kOutline));
        }

        /// @brief 並べ直した後に、指していたキーの新しい番号を返す
        template <class Key>
        int SortKeysKeeping(std::vector<Key>& keys, int index)
        {
            std::vector<int> order(keys.size());
            for (size_t i = 0; i < order.size(); ++i) {
                order[i] = static_cast<int>(i);
            }
            std::stable_sort(order.begin(), order.end(), [&keys](int a, int b) { return keys[a].time < keys[b].time; });
            std::vector<Key> sorted;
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

        /// @brief 欄の幅で折り返す薄い色の説明
        void WrappedHint(const char* text)
        {
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextUnformatted(text);
            ImGui::PopTextWrapPos();
            ImGui::PopStyleColor();
        }

        /// @brief 小さなボタンを横に並べ、行の幅に収まらなければ次の行へ送る
        /// @param first 行の最初のボタンなら true
        bool FlowSmallButton(const char* label, bool first)
        {
            if (!first) {
                const ImGuiStyle& style = ImGui::GetStyle();
                const float width = ImGui::CalcTextSize(label).x + style.FramePadding.x * 2.0f;
                const float right = ImGui::GetItemRectMax().x + style.ItemSpacing.x + width;
                const float limit = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
                if (right <= limit) {
                    ImGui::SameLine();
                }
            }
            return ImGui::SmallButton(label);
        }

        /// @brief 寿命か周期かの、横の軸の説明
        const char* AxisHint(bool lifetimeAxis)
        {
            return lifetimeAxis ? "横は寿命（左 = 生まれた時、右 = 消える時）。" : "横は放出元の周期（左 = 始め、右 = 終わり）。";
        }

        /// @brief 曲線の形を開いているか（押すたびに切り替わる）
        bool ToggleOpen(ImGuiID id, bool toggle)
        {
            ImGuiStorage* const storage = ImGui::GetStateStorage();
            bool open = storage->GetBool(id, false);
            if (toggle) {
                open = !open;
                storage->SetBool(id, open);
            }
            return open;
        }
    }

    bool ParticleValueField(const char* label, ParticleValue& value, const ParticleValueFieldSpec& spec)
    {
        ImGui::PushID(label);
        bool changed = false;
        const ImGuiStyle& style = ImGui::GetStyle();
        const float spacing = style.ItemInnerSpacing.x;
        const float fullWidth = (std::max)(ImGui::CalcItemWidth(), 80.0f);
        const float fieldWidth = fullWidth - ImGui::GetFrameHeight() - spacing;
        const float rangeLow = spec.minValue >= 0.0f ? 0.0f : -1.0f;
        const ImGuiID openId = ImGui::GetID("##open");
        bool toggle = false;

        switch (value.mode) {
        case ParticleValueMode::Constant:
            ImGui::SetNextItemWidth(fieldWidth);
            changed |= ImGui::DragFloat("##value", &value.constant, spec.dragSpeed, spec.minValue, spec.maxValue, spec.format);
            break;
        case ParticleValueMode::RandomBetweenConstants: {
            const float half = (fieldWidth - spacing) * 0.5f;
            ImGui::SetNextItemWidth(half);
            changed |= ImGui::DragFloat("##min", &value.constant, spec.dragSpeed, spec.minValue, spec.maxValue, spec.format);
            ImGui::SameLine(0.0f, spacing);
            ImGui::SetNextItemWidth(half);
            changed |= ImGui::DragFloat("##max", &value.constantMax, spec.dragSpeed, spec.minValue, spec.maxValue, spec.format);
            break;
        }
        case ParticleValueMode::Curve:
        case ParticleValueMode::RandomBetweenCurves: {
            const float multiplierWidth = (std::min)(72.0f, fieldWidth * 0.4f);
            const ImVec2 previewSize(fieldWidth - multiplierWidth - spacing, ImGui::GetFrameHeight());
            const ImVec2 at = ImGui::GetCursorScreenPos();
            toggle = ImGui::InvisibleButton("##preview", previewSize);
            UI::Tooltip("押すと曲線を開く・閉じる");
            DrawCurve(ImGui::GetWindowDrawList(), at, ImVec2(at.x + previewSize.x, at.y + previewSize.y),
                value.curve, value.mode == ParticleValueMode::RandomBetweenCurves ? &value.curveMax : nullptr,
                { 0.0f, rangeLow }, { 1.0f, 1.0f });
            ImGui::SameLine(0.0f, spacing);
            ImGui::SetNextItemWidth(multiplierWidth);
            changed |= ImGui::DragFloat("##multiplier", &value.multiplier, spec.dragSpeed, spec.minValue, spec.maxValue, "×%.2f");
            UI::Tooltip("曲線に掛ける倍率");
            break;
        }
        }

        ImGui::SameLine(0.0f, spacing);
        const ParticleValueMode before = value.mode;
        if (ModeButton(kValueModeNames, kParticleValueModeCount, value.mode)) {
            if (!(before == ParticleValueMode::Curve || before == ParticleValueMode::RandomBetweenCurves) && value.UsesCurve()) {
                if (before == ParticleValueMode::Constant) {
                    value.constantMax = value.constant;
                }
                CarryValueIntoCurve(value);
                ToggleOpen(openId, !ToggleOpen(openId, false));
            }
            changed = true;
        }
        LabelAfterField(label, spec.help);

        if (value.UsesCurve() && ToggleOpen(openId, toggle)) {
            CurveEditorSpec editor;
            editor.rangeMin = { 0.0f, rangeLow };
            editor.rangeMax = { 1.0f, 1.0f };
            editor.size = ImVec2((std::max)(ImGui::GetContentRegionAvail().x, 80.0f), kCurveEditorHeight);
            const bool two = value.mode == ParticleValueMode::RandomBetweenCurves;
            changed |= CurveEditor("##curve", value.curve, two ? &value.curveMax : nullptr, editor);

            // 決まった形のボタンは、2 本のときは選んだ線へ当てる
            int target = 0;
            if (two) {
                const ImGuiID targetId = ImGui::GetID("##target");
                target = ImGui::GetStateStorage()->GetInt(targetId, 0);
                ImGui::RadioButton("1 本目（青）", &target, 0);
                ImGui::SameLine();
                ImGui::RadioButton("2 本目（橙）", &target, 1);
                ImGui::GetStateStorage()->SetInt(targetId, target);
            }
            std::vector<Vector2>& keys = (target == 1) ? value.curveMax : value.curve;
            const char* const presetNames[] = { "直線", "上がって下がる", "すぐ上がる", "ゆっくり上がる" };
            for (int i = 0; i < 4; ++i) {
                if (FlowSmallButton(presetNames[i], i == 0)) {
                    keys = PresetShape(i);
                    changed = true;
                }
            }
            if (FlowSmallButton("上下を反転", false)) {
                for (Vector2& key : keys) {
                    key.y = (rangeLow < 0.0f) ? -key.y : 1.0f - key.y;
                }
                changed = true;
            }
            WrappedHint(AxisHint(spec.lifetimeAxis));
            WrappedHint("点はドラッグで動かす・ダブルクリックで足す・右クリックで消す");
        }
        ImGui::PopID();
        return changed;
    }

    bool ParticleColorField(const char* label, ParticleColorValue& value, const ParticleColorFieldSpec& spec)
    {
        ImGui::PushID(label);
        bool changed = false;
        const float spacing = ImGui::GetStyle().ItemInnerSpacing.x;
        const float fullWidth = (std::max)(ImGui::CalcItemWidth(), 80.0f);
        const float fieldWidth = fullWidth - ImGui::GetFrameHeight() - spacing;
        const ImGuiID openId = ImGui::GetID("##open");
        bool toggle = false;

        switch (value.mode) {
        case ParticleColorMode::Color:
            changed |= HdrColorEdit4("##color", value.color, fieldWidth);
            break;
        case ParticleColorMode::RandomBetweenColors: {
            const float half = (fieldWidth - spacing) * 0.5f;
            changed |= HdrColorEdit4("##min", value.color, half);
            ImGui::SameLine(0.0f, spacing);
            changed |= HdrColorEdit4("##max", value.colorMax, half);
            break;
        }
        case ParticleColorMode::Gradient:
        case ParticleColorMode::RandomBetweenGradients: {
            const ImVec2 size(fieldWidth, ImGui::GetFrameHeight());
            const ImVec2 at = ImGui::GetCursorScreenPos();
            toggle = ImGui::InvisibleButton("##preview", size);
            UI::Tooltip("押すとグラデーションを開く・閉じる");
            ImDrawList* const drawList = ImGui::GetWindowDrawList();
            if (value.mode == ParticleColorMode::Gradient) {
                DrawGradientBar(drawList, at, ImVec2(at.x + size.x, at.y + size.y), value.gradient);
            } else {
                const float middle = at.y + size.y * 0.5f;
                DrawGradientBar(drawList, at, ImVec2(at.x + size.x, middle), value.gradient);
                DrawGradientBar(drawList, ImVec2(at.x, middle), ImVec2(at.x + size.x, at.y + size.y), value.gradientMax);
            }
            break;
        }
        }

        ImGui::SameLine(0.0f, spacing);
        const ParticleColorMode before = value.mode;
        if (ModeButton(kColorModeNames, kParticleColorModeCount, value.mode)) {
            const bool wasGradient = before == ParticleColorMode::Gradient || before == ParticleColorMode::RandomBetweenGradients;
            const bool isGradient = value.mode == ParticleColorMode::Gradient || value.mode == ParticleColorMode::RandomBetweenGradients;
            if (!wasGradient && isGradient) {
                // 白いままのグラデーションは、今の色から始める
                const ParticleGradient white;
                if (value.gradient == white) {
                    value.gradient = ParticleGradient::MakeSolid(value.color);
                }
                if (value.gradientMax == white) {
                    value.gradientMax = ParticleGradient::MakeSolid(before == ParticleColorMode::Color ? value.color : value.colorMax);
                }
                ToggleOpen(openId, !ToggleOpen(openId, false));
            }
            if (before == ParticleColorMode::Color && value.mode == ParticleColorMode::RandomBetweenColors) {
                value.colorMax = value.color;
            }
            changed = true;
        }
        LabelAfterField(label, spec.help);

        const bool gradientMode = value.mode == ParticleColorMode::Gradient || value.mode == ParticleColorMode::RandomBetweenGradients;
        if (gradientMode && ToggleOpen(openId, toggle)) {
            const float editorWidth = (std::max)(ImGui::GetContentRegionAvail().x, 80.0f);
            ImGui::SetNextItemWidth(editorWidth);
            changed |= GradientEditor("##gradient", value.gradient);
            if (value.mode == ParticleColorMode::RandomBetweenGradients) {
                ImGui::TextDisabled("2 本目");
                ImGui::SetNextItemWidth(editorWidth);
                changed |= GradientEditor("##gradientMax", value.gradientMax);
            }
            WrappedHint(AxisHint(spec.lifetimeAxis));
            WrappedHint("キーはドラッグで動かす・キーの列か帯をダブルクリックで足す・上下へ引き抜いて消す");
        }
        ImGui::PopID();
        return changed;
    }

    bool GradientEditor(const char* id, ParticleGradient& gradient)
    {
        ImGui::PushID(id);
        bool changed = false;
        const float width = (std::max)(ImGui::CalcItemWidth(), 80.0f);
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const float alphaRowY = origin.y;
        const float barY = origin.y + kKeyRowHeight;
        const float colorRowY = barY + kBarHeight;
        const float bottom = colorRowY + kKeyRowHeight;
        ImGui::InvisibleButton("##gradient", ImVec2(width, bottom - origin.y));
        const ImGuiID itemId = ImGui::GetItemID();
        const bool hovered = ImGui::IsItemHovered();
        const bool active = ImGui::IsItemActive();
        const ImVec2 mouse = ImGui::GetMousePos();
        const auto toX = [&](float time) { return origin.x + std::clamp(time, 0.0f, 1.0f) * width; };
        const auto toTime = [&](float x) { return std::clamp((x - origin.x) / width, 0.0f, 1.0f); };

        ImGuiStorage* const storage = ImGui::GetStateStorage();
        const ImGuiID selectedId = ImGui::GetID("##selected");
        int selected = storage->GetInt(selectedId, -1);
        int dragging = storage->GetInt(itemId, -1);

        // マウスの下のキー（アルファは上の列、色は下の列）
        int hoveredCode = -1;
        if (hovered) {
            if (mouse.y < barY) {
                float best = kKeyHitWidth;
                for (size_t i = 0; i < gradient.alphaKeys.size(); ++i) {
                    const float distance = std::fabs(toX(gradient.alphaKeys[i].time) - mouse.x);
                    if (distance <= best) {
                        best = distance;
                        hoveredCode = kAlphaKey + static_cast<int>(i);
                    }
                }
            } else if (mouse.y >= colorRowY) {
                float best = kKeyHitWidth;
                for (size_t i = 0; i < gradient.colorKeys.size(); ++i) {
                    const float distance = std::fabs(toX(gradient.colorKeys[i].time) - mouse.x);
                    if (distance <= best) {
                        best = distance;
                        hoveredCode = static_cast<int>(i);
                    }
                }
            }
        }

        if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && hoveredCode >= 0) {
            selected = hoveredCode;
            dragging = hoveredCode;
        }
        if (hovered && hoveredCode < 0 && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            const float time = toTime(mouse.x);
            const Vector4 here = gradient.Evaluate(time);
            if (mouse.y < barY) {
                gradient.alphaKeys.push_back({ time, here.w });
                selected = kAlphaKey + static_cast<int>(gradient.alphaKeys.size()) - 1;
            } else {
                gradient.colorKeys.push_back({ time, { here.x, here.y, here.z } });
                selected = static_cast<int>(gradient.colorKeys.size()) - 1;
            }
            dragging = selected;
            changed = true;
        }
        if (active && dragging >= 0 && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f)) {
            const bool alpha = dragging >= kAlphaKey;
            const int index = dragging - (alpha ? kAlphaKey : 0);
            const float rowCenter = alpha ? alphaRowY + kKeyRowHeight * 0.5f : colorRowY + kKeyRowHeight * 0.5f;
            const size_t count = alpha ? gradient.alphaKeys.size() : gradient.colorKeys.size();
            const bool pulledOut = alpha ? (mouse.y < rowCenter - kRemoveDistance) : (mouse.y > rowCenter + kRemoveDistance);
            if (index < static_cast<int>(count)) {
                if (pulledOut && count > 1) {
                    if (alpha) {
                        gradient.alphaKeys.erase(gradient.alphaKeys.begin() + index);
                    } else {
                        gradient.colorKeys.erase(gradient.colorKeys.begin() + index);
                    }
                    dragging = -1;
                    selected = -1;
                } else if (alpha) {
                    gradient.alphaKeys[index].time = toTime(mouse.x);
                } else {
                    gradient.colorKeys[index].time = toTime(mouse.x);
                }
                changed = true;
            }
        }
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            dragging = -1;
        }

        // 選んだキーの値
        if (selected >= kAlphaKey && selected - kAlphaKey >= static_cast<int>(gradient.alphaKeys.size())) {
            selected = -1;
        }
        if (selected >= 0 && selected < kAlphaKey && selected >= static_cast<int>(gradient.colorKeys.size())) {
            selected = -1;
        }

        // 帯とキー
        ImDrawList* const drawList = ImGui::GetWindowDrawList();
        DrawGradientBar(drawList, ImVec2(origin.x, barY), ImVec2(origin.x + width, colorRowY), gradient);
        for (size_t i = 0; i < gradient.alphaKeys.size(); ++i) {
            const int code = kAlphaKey + static_cast<int>(i);
            const float x = toX(gradient.alphaKeys[i].time);
            const float a = std::clamp(gradient.alphaKeys[i].alpha, 0.0f, 1.0f);
            const ImU32 fill = ImGui::GetColorU32(ImVec4(a, a, a, 1.0f));
            const ImVec2 p0(x - 5.0f, alphaRowY + 1.0f);
            const ImVec2 p1(x + 5.0f, alphaRowY + 1.0f);
            const ImVec2 p2(x, barY);
            drawList->AddTriangleFilled(p0, p1, p2, fill);
            drawList->AddTriangle(p0, p1, p2, ToU32(code == selected ? Theme::kWarm : Theme::kOutline), code == selected ? 2.0f : 1.0f);
        }
        for (size_t i = 0; i < gradient.colorKeys.size(); ++i) {
            const int code = static_cast<int>(i);
            const float x = toX(gradient.colorKeys[i].time);
            const Vector3& c = gradient.colorKeys[i].color;
            const ImVec2 p0(x, colorRowY);
            const ImVec2 p1(x + 5.0f, bottom - 1.0f);
            const ImVec2 p2(x - 5.0f, bottom - 1.0f);
            drawList->AddTriangleFilled(p0, p1, p2, DisplayColor({ c.x, c.y, c.z, 1.0f }));
            drawList->AddTriangle(p0, p1, p2, ToU32(code == selected ? Theme::kWarm : Theme::kOutline), code == selected ? 2.0f : 1.0f);
        }
        if (hovered && hoveredCode < 0) {
            UI::Tooltip("キーの列か帯をダブルクリックで足す・キーは上下へ引き抜いて消す");
        }

        // 選んだキーの時間と値
        if (selected >= 0) {
            const bool alpha = selected >= kAlphaKey;
            const int index = selected - (alpha ? kAlphaKey : 0);
            const float spacing = ImGui::GetStyle().ItemInnerSpacing.x;
            const float timeWidth = (std::min)(90.0f, width * 0.3f);
            float& time = alpha ? gradient.alphaKeys[index].time : gradient.colorKeys[index].time;
            ImGui::SetNextItemWidth(timeWidth);
            if (ImGui::DragFloat("##time", &time, 0.005f, 0.0f, 1.0f, "時間 %.2f")) {
                time = std::clamp(time, 0.0f, 1.0f);
                changed = true;
            }
            ImGui::SameLine(0.0f, spacing);
            const float valueWidth = width - timeWidth - spacing * 2.0f - ImGui::CalcTextSize("消す").x - ImGui::GetStyle().FramePadding.x * 2.0f;
            if (alpha) {
                ImGui::SetNextItemWidth(valueWidth);
                changed |= ImGui::SliderFloat("##alpha", &gradient.alphaKeys[index].alpha, 0.0f, 1.0f, "アルファ %.2f");
            } else {
                changed |= HdrColorEdit("##keyColor", gradient.colorKeys[index].color, nullptr, valueWidth);
            }
            const size_t count = alpha ? gradient.alphaKeys.size() : gradient.colorKeys.size();
            ImGui::SameLine(0.0f, spacing);
            ImGui::BeginDisabled(count <= 1);
            if (ImGui::Button("消す")) {
                if (alpha) {
                    gradient.alphaKeys.erase(gradient.alphaKeys.begin() + index);
                } else {
                    gradient.colorKeys.erase(gradient.colorKeys.begin() + index);
                }
                selected = -1;
                changed = true;
            }
            ImGui::EndDisabled();
        }

        if (changed) {
            const bool alphaSelected = selected >= kAlphaKey;
            const bool alphaDragging = dragging >= kAlphaKey;
            const int colorSelected = (selected >= 0 && !alphaSelected) ? selected : -1;
            const int alphaIndex = alphaSelected ? selected - kAlphaKey : -1;
            const int newColor = SortKeysKeeping(gradient.colorKeys, colorSelected);
            const int newAlpha = SortKeysKeeping(gradient.alphaKeys, alphaIndex);
            if (selected >= 0) {
                const int moved = alphaSelected ? newAlpha : newColor;
                const int code = moved >= 0 ? (alphaSelected ? kAlphaKey : 0) + moved : -1;
                if (dragging == selected) {
                    dragging = code;
                } else if (dragging >= 0 && alphaDragging != alphaSelected) {
                    dragging = -1;
                }
                selected = code;
            }
        }
        storage->SetInt(selectedId, selected);
        storage->SetInt(itemId, dragging);
        ImGui::PopID();
        return changed;
    }
}
#endif
