#include "pch.h"
#include "Editor/Scene/SceneViewAxisGizmo.h"

#ifdef CORE_EDITOR

#include "Camera/Camera.h"
#include "Camera/Control/OrbitFlyController.h"
#include "Editor/ImGui/EditorTheme.h"
#include "Editor/ImGui/Widgets/EditorBars.h"
#include "Math/MathCore.h"
#include "Utility/Logger/Logger.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace CoreEngine::Editor
{
    namespace
    {
        constexpr float kPi = std::numbers::pi_v<float>;

        /// @brief 真上・真下から見るときの上下の角度（真上・真下のわずかに手前）
        constexpr float kVerticalPitch = kPi * 0.5f - 0.001f;

        /// @brief 角度が合っているとみなす差
        constexpr float kAlignTolerance = 0.001f;

        /// @brief 印の右上の余白
        constexpr float kMargin = 12.0f;

        /// @brief 軸の側から見る向き 1 つ
        struct ViewDirection
        {
            int axis;           ///< 0=X・1=Y・2=Z
            float sign;         ///< +1 か −1
            float pitch;        ///< カメラの上下の角度
            float yaw;          ///< カメラの左右の角度
            const char* name;   ///< 軸の先の名前（命令の口から探すときの名前も兼ねる）
            const char* label;  ///< 見る側の呼び名
        };

        /// @brief 押した軸の先の側にカメラを置く向き（反対の向きと隣り合わせに並べる）
        constexpr ViewDirection kDirections[6] = {
            { 0, +1.0f, 0.0f, kPi * 0.5f, "+X", "右" },
            { 0, -1.0f, 0.0f, -kPi * 0.5f, "-X", "左" },
            { 1, +1.0f, kVerticalPitch, kPi, "+Y", "上" },
            { 1, -1.0f, -kVerticalPitch, kPi, "-Y", "下" },
            { 2, +1.0f, 0.0f, 0.0f, "+Z", "背面" },
            { 2, -1.0f, 0.0f, kPi, "-Z", "正面" },
        };

        /// @brief 反対の向きの番号
        int Opposite(int direction)
        {
            return direction ^ 1;
        }

        /// @brief 軸の色（X・Y・Z）
        ImVec4 AxisColor(int axis)
        {
            static const ImVec4 colors[3] = {
                Theme::FromSrgb(232, 72, 85),
                Theme::FromSrgb(126, 196, 44),
                Theme::FromSrgb(60, 134, 232),
            };
            return colors[axis];
        }

        /// @brief カメラの向き（注視点へ回す先の角度）が、その軸の側から見る向きと合っているか
        bool IsAligned(const OrbitFlyController& orbit, const ViewDirection& direction)
        {
            return std::abs(orbit.GetPitch() - direction.pitch) < kAlignTolerance
                && std::abs(MathCore::NormalizeAngle(orbit.GetYaw() - direction.yaw)) < kAlignTolerance;
        }

        /// @brief 軸の向きのベクトル
        Vector3 AxisVector(const ViewDirection& direction)
        {
            Vector3 v{ 0.0f, 0.0f, 0.0f };
            switch (direction.axis) {
            case 0: v.x = direction.sign; break;
            case 1: v.y = direction.sign; break;
            default: v.z = direction.sign; break;
            }
            return v;
        }

        /// @brief 字を中心に合わせて描く
        void DrawCenteredText(ImDrawList* drawList, const ImVec2& center, float fontSize, ImU32 color, const char* text)
        {
            const ImVec2 size = ImGui::GetFont()->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, text);
            drawList->AddText(ImGui::GetFont(), fontSize,
                ImVec2(std::round(center.x - size.x * 0.5f), std::round(center.y - size.y * 0.5f)), color, text);
        }
    }

    bool SceneViewAxisGizmo::Update(const ImVec2& viewportPos, const ImVec2& viewportSize, const Camera& camera,
                                    OrbitFlyController* orbit)
    {
        visible_ = false;
        hovered_ = -1;
        aligned_ = -1;
        backgroundHovered_ = false;
        if (!orbit || orbit->IsView2D()) {
            return false;
        }

        const float fontSize = ImGui::GetFontSize();
        length_ = std::round(fontSize * 2.2f);
        endRadius_ = std::round(fontSize * 0.62f);
        const float outer = length_ + endRadius_;
        if (viewportSize.x < outer * 4.0f || viewportSize.y < outer * 4.0f) {
            return false;
        }
        visible_ = true;
        center_ = ImVec2(viewportPos.x + viewportSize.x - kMargin - outer, viewportPos.y + kMargin + outer);

        // 軸の向きをビューの向きへ回して画面へ映す（奥から順に並べる）
        const Matrix4x4& view = camera.GetViewMatrix();
        for (int i = 0; i < 6; ++i) {
            const Vector3 v = MathCore::CoordinateTransform::TransformNormal(AxisVector(kDirections[i]), view);
            ends_[i] = { i, ImVec2(center_.x + v.x * length_, center_.y - v.y * length_), v.z };
        }
        std::stable_sort(ends_.begin(), ends_.end(),
            [](const AxisEnd& a, const AxisEnd& b) { return a.depth > b.depth; });

        for (int i = 0; i < 6; ++i) {
            if (IsAligned(*orbit, kDirections[i])) {
                aligned_ = i;
                break;
            }
        }

        // 中ボタン・右ボタンでカメラを動かしている間は、軸の印の上を通っても受けない
        const bool cameraDragging = ImGui::IsMouseDown(ImGuiMouseButton_Middle) || ImGui::IsMouseDown(ImGuiMouseButton_Right);
        const ImVec2 mouse = ImGui::GetMousePos();
        const float dx = mouse.x - center_.x;
        const float dy = mouse.y - center_.y;
        backgroundHovered_ = !cameraDragging && ImGui::IsWindowHovered()
            && dx * dx + dy * dy <= (outer + 4.0f) * (outer + 4.0f);

        // 押せる場所は手前から置く（重なったら手前の軸の先が受ける）
        int clicked = -1;
        for (int i = 5; i >= 0; --i) {
            const AxisEnd& end = ends_[i];
            ImGui::PushID(end.direction);
            ImGui::SetCursorScreenPos(ImVec2(end.position.x - endRadius_, end.position.y - endRadius_));
            if (ImGui::InvisibleButton("##viewAxis", ImVec2(endRadius_ * 2.0f, endRadius_ * 2.0f)) && !cameraDragging) {
                clicked = i;
            }
            UI::Bar::NameLastItem(kDirections[end.direction].name);
            if (!cameraDragging && hovered_ < 0 && ImGui::IsItemHovered()) {
                hovered_ = i;
            }
            ImGui::PopID();
        }

        if (hovered_ >= 0) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            const int direction = ends_[hovered_].direction;
            const ViewDirection& next = kDirections[direction == aligned_ ? Opposite(direction) : direction];
            ImGui::SetTooltip("%sから見る（%s）", next.label, next.name);
        }

        if (clicked >= 0) {
            int direction = ends_[clicked].direction;
            if (direction == aligned_) {
                direction = Opposite(direction);
            }
            const ViewDirection& next = kDirections[direction];
            orbit->SetPitch(next.pitch);
            orbit->SetYaw(next.yaw);
            aligned_ = direction;
            Logger::GetInstance().Logf(LogLevel::Info, LogCategory::System,
                "SceneViewAxisGizmo: {}（{}）から見る向きにしました", next.label, next.name);
        }

        return hovered_ >= 0;
    }

    void SceneViewAxisGizmo::Draw() const
    {
        if (!visible_) {
            return;
        }

        ImDrawList* const drawList = ImGui::GetWindowDrawList();
        const float outer = length_ + endRadius_;
        drawList->AddCircleFilled(center_, outer + 4.0f,
            ImGui::GetColorU32(Theme::WithAlpha(Theme::kDeepest, backgroundHovered_ ? 0.6f : 0.35f)));

        const float fontSize = ImGui::GetFontSize() * 0.82f;
        const ImU32 letterColor = ImGui::GetColorU32(Theme::kDeepest);
        const ImU32 highlightColor = ImGui::GetColorU32(ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
        for (int i = 0; i < 6; ++i) {
            const AxisEnd& end = ends_[i];
            const ViewDirection& direction = kDirections[end.direction];
            const ImVec4 color = AxisColor(direction.axis);
            const bool hovered = (i == hovered_);

            // + の向きは中心から線を引き、字の入った丸を置く。− の向きは縁取りの丸だけを置く
            if (direction.sign > 0.0f) {
                drawList->AddLine(center_, end.position, ImGui::GetColorU32(color), 2.0f);
                drawList->AddCircleFilled(end.position, endRadius_, ImGui::GetColorU32(color));
                DrawCenteredText(drawList, end.position, fontSize, letterColor, direction.name + 1);
            } else {
                drawList->AddCircleFilled(end.position, endRadius_,
                    ImGui::GetColorU32(ImVec4(color.x * 0.35f, color.y * 0.35f, color.z * 0.35f, 1.0f)));
                drawList->AddCircle(end.position, endRadius_ - 0.5f, ImGui::GetColorU32(color), 0, 1.5f);
                if (hovered) {
                    DrawCenteredText(drawList, end.position, fontSize, ImGui::GetColorU32(color), direction.name);
                }
            }
            if (hovered) {
                drawList->AddCircle(end.position, endRadius_ + 1.5f, highlightColor, 0, 2.0f);
            }
        }

        // 軸に合わせた向きのときは、どちらから見ているかを印の下の札に出す
        if (aligned_ >= 0) {
            const char* const label = kDirections[aligned_].label;
            const float labelFontSize = ImGui::GetFontSize();
            const ImVec2 textSize = ImGui::GetFont()->CalcTextSizeA(labelFontSize, FLT_MAX, 0.0f, label);
            const ImVec2 labelCenter(center_.x, center_.y + outer + 8.0f + textSize.y * 0.5f);
            const ImVec2 padding(8.0f, 2.0f);
            drawList->AddRectFilled(
                ImVec2(labelCenter.x - textSize.x * 0.5f - padding.x, labelCenter.y - textSize.y * 0.5f - padding.y),
                ImVec2(labelCenter.x + textSize.x * 0.5f + padding.x, labelCenter.y + textSize.y * 0.5f + padding.y),
                ImGui::GetColorU32(Theme::WithAlpha(Theme::kDeepest, 0.75f)), 4.0f);
            DrawCenteredText(drawList, labelCenter, labelFontSize, ImGui::GetColorU32(ImVec4(0.92f, 0.92f, 0.94f, 1.0f)), label);
        }
    }
}

#endif // CORE_EDITOR
