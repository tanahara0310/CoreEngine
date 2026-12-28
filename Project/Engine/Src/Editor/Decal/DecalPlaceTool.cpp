#include "pch.h"
#include "DecalPlaceTool.h"

#ifdef CORE_EDITOR

#include "Camera/Camera.h"
#include "Editor/ImGui/Gizmo.h"
#include "Editor/ImGui/ImGuiAll.h"
#include "Editor/ImGui/Widgets/EditorBars.h"
#include "Editor/Inspector/InspectorLayout.h"
#include "Editor/Scene/EditorSceneAccess.h"
#include "Editor/Scene/ObjectEditing.h"
#include "Editor/Scene/SceneDebugEditor.h"
#include "Editor/Scene/ScenePicking.h"
#include "Editor/Scene/SceneViewTools.h"
#include "EngineSystem/EngineSystem.h"
#include "EngineSystem/PlaybackState.h"
#include "GameObject/GameObject.h"
#include "GameObject/GameObjectManager.h"
#include "Graphics/Decal/DecalLibrary.h"
#include "Graphics/Decal/DecalPlacement.h"
#include "Graphics/Decal/DecalRenderer.h"
#include "Graphics/Render/RenderDomainContext.h"
#include "Utility/Logger/Logger.h"
#include "Utility/Random/RandomGenerator.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <numbers>
#include <optional>

namespace CoreEngine::Editor::DecalPlaceTool
{
    namespace
    {
        constexpr const char* kPlaceLabel = "シーンに貼る";
        constexpr const char* kDefaultName = "Decal";   ///< 見た目を指さないデカールの名前
        constexpr float kPreviewOpacity = 0.5f;
        constexpr float kWheelDegrees = 15.0f;          ///< ホイール 1 目盛りで回す角度
        constexpr float kWheelScale = 1.1f;             ///< ホイール 1 目盛りで変える大きさの倍率
        constexpr float kMinScale = 0.05f;
        constexpr float kMaxScale = 20.0f;
        constexpr float kVariedScaleMin = 0.8f;         ///< ばらつかせる大きさの倍率の下限
        constexpr float kVariedScaleMax = 1.25f;
        constexpr float kArrowLength = 0.18f;           ///< 絵の上を示す線の長さ（高さに対する割合）
        constexpr float kLineThickness = 2.0f;          ///< 見本の枠の線の太さ [px]
        constexpr float kOutlineWidth = 2.0f;           ///< 線の下に敷く暗い縁の、線より太い分 [px]
        constexpr ImU32 kLine = IM_COL32(255, 196, 92, 240);
        constexpr ImU32 kOutline = IM_COL32(8, 10, 14, 150);

        /// @brief 1 枚の回転・大きさ・絵の番号
        struct Pose {
            float degrees = 0.0f;
            float scale = 1.0f;
            int32_t cell = 0;
        };

        /// @brief 今のシーンを変えられるか（停止中で、プレハブだけを開いていない）
        bool CanPlace()
        {
            const SceneDebugEditor* const editor = SceneAccess::SceneEditor();
            return PlaybackStateManager::GetInstance().IsEditing() && editor && !editor->IsInPrefabMode();
        }

        /// @brief カメラの右の向き
        Vector3 CameraRight(const Camera& camera)
        {
            const Matrix4x4 view = camera.GetViewMatrix();
            return { view.m[0][0], view.m[1][0], view.m[2][0] };
        }

        /// @brief シーンビューの 1 点の下にある面へ合わせた、箱の行列
        std::optional<Matrix4x4> FindSurface(const GameObjectManager& objects, const Camera& camera,
            const Vector2& screen, float degrees)
        {
            const std::optional<ScenePicking::Hit> hit = ScenePicking::Raycast(
                objects, ScenePicking::ScreenToRay(screen, camera), ScenePicking::Fallback::None);
            if (!hit) {
                return std::nullopt;
            }
            return MakeDecalMatrix(hit->point, hit->normal, CameraRight(camera),
                degrees * std::numbers::pi_v<float> / 180.0f);
        }

        std::string NameOf(const std::string& decalPath)
        {
            Logger& logger = Logger::GetInstance();
            return decalPath.empty() ? kDefaultName : logger.PathToUtf8(logger.Utf8ToPath(decalPath).stem());
        }

        class Tool
        {
        public:
            Pose pose;            ///< 欄で決めた値
            bool varies = false;  ///< 貼るたびにばらつかせるか

            static Tool& Get()
            {
                static Tool tool;
                return tool;
            }

            bool IsActive() const { return isActive_; }
            const DecalLook* GetLook() const { return look_.get(); }

            /// @brief 貼る見た目を決める（前と違えば、回転・大きさ・絵の番号を初めに戻す）
            void SetDecal(const std::string& path)
            {
                look_ = DecalLibrary::GetInstance().Get(path);
                if (path_ != path) {
                    path_ = path;
                    pose = {};
                    Vary();
                }
            }

            void Toggle()
            {
                if (isActive_) {
                    Stop();
                    return;
                }
                if (!registration_) {
                    registration_ =
                        SceneViewTools::Get().Register([this](const SceneViewContext& context) { Draw(context); });
                }
                isActive_ = true;
                hasSelection_ = false;
                SceneViewTools::Get().UpdateBrushSelection(this, true);
                Vary();
            }

            /// @brief 次に貼る 1 枚のばらつきを決め直す
            void Vary()
            {
                RandomGenerator& random = RandomGenerator::GetInstance();
                variation_.degrees = random.GetFloat(0.0f, 360.0f);
                variation_.scale = random.GetFloat(kVariedScaleMin, kVariedScaleMax);
                variation_.cell = look_ ? random.GetInt(0, look_->document.GetCellCount() - 1) : 0;
            }

        private:
            void Stop()
            {
                isActive_ = false;
                SceneViewTools::Get().UpdateBrushSelection(this, false);
            }

            /// @brief 続けて使えるか（ほかの道具・ほかの物を選んだ・再生した・Esc を押したら終わる）
            bool ShouldContinue(const SceneViewContext& context)
            {
                if (!SceneViewTools::Get().UpdateBrushSelection(this, true)) {
                    return false;
                }
                if (!hasSelection_) {
                    hasSelection_ = true;
                    selected_ = context.selected;
                }
                const bool escaped = !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Escape, false);
                return !escaped && selected_ == context.selected && context.objects && context.camera && look_ && CanPlace();
            }

            /// @brief ホイールで回転と大きさを変える
            void UpdateWheel()
            {
                const ImGuiIO& io = ImGui::GetIO();
                if (!io.KeyShift && !io.KeyCtrl) {
                    return;
                }
                SceneViewTools::Get().RequestWheel();
                if (io.KeyShift) {
                    pose.degrees = std::remainder(pose.degrees + io.MouseWheel * kWheelDegrees, 360.0f);
                } else {
                    pose.scale = std::clamp(pose.scale * std::pow(kWheelScale, io.MouseWheel), kMinScale, kMaxScale);
                }
            }

            void Draw(const SceneViewContext& context)
            {
                if (!isActive_) {
                    return;
                }
                if (!ShouldContinue(context)) {
                    Stop();
                    return;
                }
                SceneViewTools::Get().RequestMouse();
                SceneViewTools::Get().HideTransformGizmo();
                if (!context.hovered) {
                    return;
                }
                UpdateWheel();

                Pose current = pose;
                if (varies) {
                    current.degrees += variation_.degrees;
                    current.scale *= variation_.scale;
                    current.cell = variation_.cell;
                }
                const ImVec2 mouse = ImGui::GetMousePos();
                const std::optional<Matrix4x4> world = FindSurface(*context.objects, *context.camera,
                    { (mouse.x - context.position.x) / context.size.x, (mouse.y - context.position.y) / context.size.y },
                    current.degrees);
                if (!world) {
                    return;
                }
                const Vector3 size = ScaleDecalSize(look_->document.placeSize, current.scale);
                ShowPreview(*world, size, current.cell);

                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::GetIO().KeyAlt) {
                    ObjectEditing::Context editing;
                    editing.manager = context.objects;
                    ObjectEditing::CreateDecal(editing, NameOf(path_), path_, *world, size, current.cell);
                    Vary();
                }
            }

            /// @brief 半分の濃さの絵と、絵の上が分かる枠を映す
            void ShowPreview(const Matrix4x4& world, const Vector3& size, int32_t cell)
            {
                EngineSystem* const engine = SceneAccess::Engine();
                RenderDomainContext* const domain = engine ? engine->GetRenderDomainContext() : nullptr;
                if (domain && domain->EnsureDecalInitialized()) {
                    DecalDraw draw;
                    draw.world = world;
                    draw.size = size;
                    draw.look = look_.get();
                    draw.opacity = kPreviewOpacity;
                    draw.cell = cell;
                    draw.visibleDistance = GetDecalVisibleDistance(size);
                    draw.order = (std::numeric_limits<int32_t>::max)();
                    domain->GetDecalRenderer()->SetPreview(draw);
                }

                const Vector3 center = world.GetTranslation();
                const Vector3 halfX = world.GetAxisX() * (0.5f * size.x);
                const Vector3 halfY = world.GetAxisY() * (0.5f * size.y);
                const Vector3 corners[] = {
                    center - halfX - halfY, center + halfX - halfY, center + halfX + halfY, center - halfX + halfY };
                const Vector3 top = center + halfY;
                const auto draw = [&](ImU32 color, float thickness) {
                    SceneOverlay::Polyline(corners, std::size(corners), true, color, thickness);
                    SceneOverlay::Line(top, top + halfY * (2.0f * kArrowLength), color, thickness);
                };
                draw(kOutline, kLineThickness + kOutlineWidth);
                draw(kLine, kLineThickness);
            }

            bool isActive_ = false;
            std::string path_;
            std::shared_ptr<const DecalLook> look_;
            Pose variation_;                       ///< 次に貼る 1 枚のばらつき
            const GameObject* selected_ = nullptr; ///< 使い始めたときに選んでいた物（指すだけで、中は見ない）
            bool hasSelection_ = false;
            ScopedRegistration registration_;
        };
    }

    void DrawSettings(const std::string& decalPath)
    {
        Tool& tool = Tool::Get();
        tool.SetDecal(decalPath);
        const DecalLook* const look = tool.GetLook();
        ImGui::BeginDisabled(!look || !CanPlace());
        if (UI::Bar::Button(kPlaceLabel, tool.IsActive(), "押してからシーンの面をクリックすると、そこに貼る。もう一度押すと終わる")) {
            tool.Toggle();
        }
        ImGui::EndDisabled();
        ImGui::PushID("place");
        InspectorLayout::DragFloatRow("回転", tool.pose.degrees, 1.0f, -180.0f, 180.0f, "%.0f°");
        InspectorLayout::DragFloatRow("大きさの倍率", tool.pose.scale, 0.01f, kMinScale, kMaxScale, "%.2f",
            "「貼るときの大きさ」に掛ける");
        const int32_t cellCount = look ? look->document.GetCellCount() : 1;
        if (cellCount > 1) {
            InspectorLayout::DragIntRow("絵の番号", tool.pose.cell, 0.1f, 0, cellCount - 1,
                "並べた絵のうち、貼る絵。左上が 0 で、右へ数える");
        }
        InspectorLayout::LabelRow("ばらつき", "貼るたびに、回転・大きさ・絵の番号を変える");
        ImGui::Checkbox("##varies", &tool.varies);
        ImGui::PopID();
        if (tool.IsActive()) {
            InspectorLayout::Hint("左クリックで貼る。Shift＋ホイールで回す。Ctrl＋ホイールで大きさを変える。Esc で終わる。"
                "1 枚ごとに Ctrl+Z で戻せる。");
        }
    }

    GameObject* PlaceAt(GameObjectManager& objects, const Camera& camera, const Vector2& screen,
        const std::string& decalPath, const Vector3& fallback)
    {
        const std::shared_ptr<const DecalLook> look =
            decalPath.empty() ? nullptr : DecalLibrary::GetInstance().Get(decalPath);
        const Vector3 size = look ? look->document.placeSize : DecalDocument{}.placeSize;
        const Matrix4x4 world = FindSurface(objects, camera, screen, 0.0f)
            .value_or(MakeDecalMatrix(fallback, { 0.0f, 1.0f, 0.0f }, CameraRight(camera), 0.0f));
        ObjectEditing::Context editing;
        editing.manager = &objects;
        return ObjectEditing::CreateDecal(editing, NameOf(decalPath), decalPath, world, size, 0);
    }
}

#endif // CORE_EDITOR
