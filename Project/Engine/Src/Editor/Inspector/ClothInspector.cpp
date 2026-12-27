#include "pch.h"
#include "ClothInspector.h"

#ifdef CORE_EDITOR

#include "Camera/Camera.h"
#include "Editor/Command/EditorCommandStack.h"
#include "Editor/ImGui/Gizmo.h"
#include "Editor/ImGui/ImGuiAll.h"
#include "Editor/ImGui/Widgets/EditorBars.h"
#include "Editor/Inspector/InspectorLayout.h"
#include "Editor/Inspector/InspectorRenderer.h"
#include "Editor/Scene/EditorSceneAccess.h"
#include "Editor/Scene/ScenePicking.h"
#include "Editor/Scene/SceneViewTools.h"
#include "EngineSystem/PlaybackState.h"
#include "GameObject/GameObject.h"
#include "GameObject/GameObjectManager.h"
#include "Graphics/Cloth/ClothComponent.h"
#include "Math/Geometry/Distance.h"
#include "Math/Geometry/RayCast.h"
#include "Math/MathCore.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace CoreEngine::Editor::ClothInspector
{
    namespace
    {
        constexpr const char* kPreviewLabel = "試しに揺らす";
        constexpr const char* kStartLabel = "塗り始める";
        constexpr const char* kPaintLabel = "値を塗る";
        constexpr const char* kPinLabel = "固定する";
        constexpr const char* kSmoothLabel = "ならす";
        constexpr const char* kFillLabel = "全部をこの値にする";
        constexpr const char* kShowLabel = "色で見る";
        constexpr const char* kCoarsenLabel = "粗い布を自動で作る";

        /// 自動で作る粗い布の、粒子の数の目安と、間隔の下限 [m]
        constexpr uint32_t kCoarseParticles = 1200;
        constexpr float kMinSpacing = 0.02f;

        /// 強さ 1 の筆が、円の中心で 1 秒に寄せる速さ
        constexpr float kStrokeRate = 20.0f;

        /// 動ける割合の色（0・0.5・1）
        const std::array<ImVec4, 3> kRatioColors{
            Theme::FromSrgb(222, 48, 38), Theme::FromSrgb(246, 200, 60), Theme::FromSrgb(36, 146, 214) };

        ImU32 RatioColor(float ratio, float alpha)
        {
            const float place = std::clamp(ratio, 0.0f, 1.0f) * float(kRatioColors.size() - 1);
            const size_t index = (std::min)(static_cast<size_t>(place), kRatioColors.size() - 2);
            const float t = place - float(index);
            const ImVec4& a = kRatioColors[index];
            const ImVec4& b = kRatioColors[index + 1];
            return ImGui::ColorConvertFloat4ToU32(
                { a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, alpha });
        }

        bool IsEditing()
        {
            return PlaybackStateManager::GetInstance().IsEditing();
        }

        /// @brief 布の形の設定を変え、元へ戻す Undo を積む
        /// @param change ClothComponent& を受け取って変える
        template <class F>
        void Commit(ClothComponent& cloth, std::string label, F&& change)
        {
            ClothShape before = cloth.GetShape();
            change(cloth);
            EditorCommandStack::Get().Push(std::make_unique<ComponentStateCommand<ClothComponent, ClothShape>>(
                std::move(label), cloth, std::move(before),
                [](ClothComponent& target) { return target.GetShape(); },
                [](ClothComponent& target, const ClothShape& shape) { target.SetShape(shape); }));
        }

        /// @brief 動ける割合を書き換え、元へ戻す Undo を積む
        void CommitRatios(ClothComponent& cloth, const std::vector<float>& ratios, std::string label)
        {
            Commit(cloth, std::move(label), [&ratios](ClothComponent& target) { target.SetPaintedRatios(ratios); });
        }

        /// @brief 布の動ける割合を、シーンビューで塗る筆
        class BrushTool
        {
        public:
            enum class Mode { None, Paint, Pin, Smooth };

            Mode mode = Mode::None;
            float ratio = 1.0f;     ///< 塗る値
            float radius = 0.1f;    ///< [m]
            float strength = 0.5f;
            bool showsColors = false; ///< 筆を選んでいなくても色で見せるか

            static BrushTool& Get()
            {
                static BrushTool tool;
                return tool;
            }

            /// @brief シーンビューへ登録する（初めて呼んだときだけ）
            void EnsureRegistered()
            {
                if (!registration_) {
                    registration_ = SceneViewTools::Get().Register([this](const SceneViewContext& context) { Draw(context); });
                }
            }

            /// @brief 筆を選ぶ（選んでいる筆なら外す）
            void Toggle(Mode next) { mode = (mode == next) ? Mode::None : next; }

        private:
            void Draw(const SceneViewContext& context)
            {
                if (!SceneViewTools::Get().UpdateBrushSelection(this, mode != Mode::None)) {
                    mode = Mode::None;
                }
                ClothComponent* const cloth = FindTarget(context);
                if (!cloth || !IsEditing() || (mode == Mode::None && !showsColors) || !context.camera
                    || context.size.x <= 0.0f || context.size.y <= 0.0f) {
                    CancelStroke();
                    return;
                }
                const bool canPaint = mode != Mode::None && cloth->GetPinMode() == ClothPinMode::Painted;
                if (canPaint) {
                    cloth->SetPreviewing(false);
                } else {
                    CancelStroke();
                }
                if (cloth->IsPreviewing() || !UpdateSurface(*cloth)) {
                    CancelStroke();
                    return;
                }
                if (canPaint) {
                    UpdateStroke(context, *cloth);
                }
                DrawColors();
            }

            /// @brief ドラッグの途中でやめ、塗りかけの値を捨てる
            void CancelStroke()
            {
                if (isStroking_) {
                    isStroking_ = false;
                    mesh_.reset();
                }
            }

            ClothComponent* FindTarget(const SceneViewContext& context) const
            {
                GameObject* const object = isStroking_
                    ? (context.objects ? context.objects->FindObject(strokingObject_) : nullptr) : context.selected;
                return (object && !object->IsMarkedForDestroy()) ? object->GetComponent<ClothComponent>() : nullptr;
            }

            /// @brief 塗る面を、布の今の設定と姿勢に合わせる
            bool UpdateSurface(ClothComponent& cloth)
            {
                std::shared_ptr<const ClothMesh> mesh = cloth.FindMesh();
                if (!mesh) {
                    return false;
                }
                if (mesh != mesh_) {
                    mesh_ = std::move(mesh);
                    ratios_.clear();
                    triangles_.clear();
                    for (uint32_t i = 0; i < static_cast<uint32_t>(mesh_->particles.size()); ++i) {
                        const ClothGpu::Particle& particle = mesh_->particles[i];
                        ratios_.push_back(particle.distanceRatio);
                        for (uint32_t t = 0; t < particle.triangleCount; ++t) {
                            // 三角形は 3 つの粒子に 1 回ずつ並ぶので、番号がいちばん小さい粒子の分だけ取る
                            const ClothGpu::ParticleTriangle& triangle = mesh_->particleTriangles[particle.triangleBegin + t];
                            if (i < triangle.next && i < triangle.previous) {
                                triangles_.push_back({ i, triangle.next, triangle.previous });
                            }
                        }
                    }
                }
                positions_ = cloth.MakePosedParticles();
                return positions_.size() == ratios_.size();
            }

            void UpdateStroke(const SceneViewContext& context, ClothComponent& cloth)
            {
                const ImGuiIO& io = ImGui::GetIO();
                const ImVec2 mouse = ImGui::GetMousePos();
                const ScenePicking::Ray ray = ScenePicking::ScreenToRay(
                    { (mouse.x - context.position.x) / context.size.x, (mouse.y - context.position.y) / context.size.y },
                    *context.camera);
                const std::optional<Geometry::RayHit> hit =
                    (context.hovered || isStroking_) ? Raycast({ ray.origin, ray.direction }) : std::nullopt;
                SceneViewTools::Get().RequestMouse();
                SceneViewTools::Get().HideTransformGizmo();

                if (!isStroking_ && context.hovered && !io.KeyAlt && !Gizmo::IsUsing()
                    && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    isStroking_ = true;
                    isPainted_ = false;
                    strokingObject_ = cloth.GetOwner()->GetObjectId();
                    lastHit_ = std::nullopt;
                }
                if (isStroking_ && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                    if (hit) {
                        Apply({ lastHit_.value_or(hit->point), hit->point }, io.KeyShift ? Mode::Pin : mode, io.DeltaTime);
                    }
                    lastHit_ = hit ? std::optional(hit->point) : std::nullopt;
                } else if (isStroking_) {
                    isStroking_ = false;
                    if (isPainted_) {
                        CommitRatios(cloth, ratios_, "布の動ける割合を塗る");
                    }
                }
                if (hit) {
                    constexpr ImU32 kColor = IM_COL32(255, 255, 255, 230);
                    SceneOverlay::WireDisc(hit->point, hit->normal, radius, kColor, 2.0f);
                    SceneOverlay::Dot(hit->point, 5.0f, kColor);
                }
            }

            /// @brief 筆を当てる点（レイが布に当たるいちばん手前の点。縁から外れていれば、半径の中でいちばん近い粒子）
            std::optional<Geometry::RayHit> Raycast(const Geometry::Ray& ray) const
            {
                std::optional<Geometry::RayHit> nearest;
                for (const auto& [a, b, c] : triangles_) {
                    Geometry::RayHit hit;
                    if (Geometry::RaycastTriangle(ray, positions_[a], positions_[b], positions_[c], &hit, 0.0f,
                            nearest ? nearest->distance : Geometry::kRayMaxDistance)) {
                        nearest = hit;
                    }
                }
                if (nearest) {
                    return nearest;
                }
                float nearestDistance = radius;
                for (const Vector3& position : positions_) {
                    const float along = Dot(position - ray.origin, ray.direction);
                    const float distance = Distance(position, ray.origin + ray.direction * along);
                    if (along > 0.0f && distance < nearestDistance) {
                        nearestDistance = distance;
                        nearest = Geometry::RayHit{ .distance = along, .point = position, .normal = ray.direction * -1.0f };
                    }
                }
                return nearest;
            }

            /// @brief 筆が path に沿って動いたときに通った粒子の割合を変える
            void Apply(const Geometry::LineSegment& path, Mode action, float deltaSeconds)
            {
                const std::vector<float> averages = (action == Mode::Smooth) ? MakeNeighborAverages() : std::vector<float>();
                const float speed = strength * kStrokeRate * deltaSeconds;
                for (size_t i = 0; i < ratios_.size(); ++i) {
                    const float place = Geometry::DistancePointToSegment(positions_[i], path) / radius;
                    if (place >= 1.0f || mesh_->isSeam[i]) {
                        continue;
                    }
                    isPainted_ = true;
                    if (action == Mode::Pin) {
                        ratios_[i] = 0.0f;
                        continue;
                    }
                    const float falloff = 1.0f - MathCore::SmoothStep(place);
                    const float target = (action == Mode::Smooth) ? averages[i] : ratio;
                    ratios_[i] += (target - ratios_[i]) * (std::min)(falloff * speed, 1.0f);
                }
            }

            /// @brief 粒子ごとの、三角形でつながる粒子の割合の平均
            std::vector<float> MakeNeighborAverages() const
            {
                std::vector<float> sums(ratios_.size(), 0.0f);
                std::vector<float> counts(ratios_.size(), 0.0f);
                for (const std::array<uint32_t, 3>& corners : triangles_) {
                    for (size_t i = 0; i < 3; ++i) {
                        sums[corners[i]] += ratios_[corners[(i + 1) % 3]] + ratios_[corners[(i + 2) % 3]];
                        counts[corners[i]] += 2.0f;
                    }
                }
                for (size_t i = 0; i < sums.size(); ++i) {
                    sums[i] = (counts[i] > 0.0f) ? sums[i] / counts[i] : ratios_[i];
                }
                return sums;
            }

            /// @brief 布の面に、動ける割合の色を重ねる
            void DrawColors() const
            {
                SceneOverlay::BeginOccluded(0.0f);
                for (const auto& [a, b, c] : triangles_) {
                    SceneOverlay::SolidTriangle({ positions_[a], positions_[b], positions_[c] },
                        { RatioColor(ratios_[a], 0.85f), RatioColor(ratios_[b], 0.85f), RatioColor(ratios_[c], 0.85f) });
                }
                SceneOverlay::EndOccluded();
            }

            ScopedRegistration registration_;

            std::shared_ptr<const ClothMesh> mesh_; ///< 塗っている面の布のデータ
            std::vector<std::array<uint32_t, 3>> triangles_; ///< 粒子の番号
            std::vector<Vector3> positions_; ///< 粒子の今の位置（ワールド）
            std::vector<float> ratios_;      ///< 粒子の動ける割合（ドラッグしている間は、塗りかけの値）

            bool isStroking_ = false;
            bool isPainted_ = false; ///< このドラッグで、割合を変えた粒子があるか
            ObjectId strokingObject_{};
            std::optional<Vector3> lastHit_; ///< 前のフレームに筆を当てた点
        };

        /// @brief 色と動ける割合の対応を示す帯
        void DrawColorScale()
        {
            InspectorLayout::LabelRow("色", "赤い所は固定する。青いほど、遠くまで動ける");
            const ImVec2 min = ImGui::GetCursorScreenPos();
            const ImVec2 size(ImGui::GetContentRegionAvail().x, ImGui::GetFrameHeight());
            ImDrawList& drawList = *ImGui::GetWindowDrawList();
            const float step = size.x / float(kRatioColors.size() - 1);
            for (size_t i = 0; i + 1 < kRatioColors.size(); ++i) {
                const ImU32 left = ImGui::ColorConvertFloat4ToU32(kRatioColors[i]);
                const ImU32 right = ImGui::ColorConvertFloat4ToU32(kRatioColors[i + 1]);
                drawList.AddRectFilledMultiColor({ min.x + step * float(i), min.y },
                    { min.x + step * float(i + 1), min.y + size.y }, left, right, right, left);
            }
            const float textY = min.y + ImGui::GetStyle().FramePadding.y;
            constexpr const char* kLast = "1 よく動く";
            constexpr ImU32 kText = IM_COL32(0, 0, 0, 255);
            drawList.AddText({ min.x + 6.0f, textY }, kText, "0 固定");
            drawList.AddText({ min.x + size.x - ImGui::CalcTextSize(kLast).x - 6.0f, textY }, kText, kLast);
            ImGui::Dummy(size);
        }

        /// @brief 布の粒子ごとの、今の動ける割合
        std::vector<float> CollectRatios(const ClothMesh& mesh)
        {
            std::vector<float> ratios;
            ratios.reserve(mesh.particles.size());
            for (const ClothGpu::Particle& particle : mesh.particles) {
                ratios.push_back(particle.distanceRatio);
            }
            return ratios;
        }

        /// @brief 粒子の数が目安になる間隔で、粗い布を作るボタン
        bool DrawCoarsen(ClothComponent& cloth)
        {
            InspectorLayout::AlignToRight(UI::Bar::ButtonWidth(kCoarsenLabel));
            if (!UI::Bar::Button(kCoarsenLabel, false,
                    "粒子が 1,200 個くらいになる間隔を、布の広さから決める。頂点の多い服に使う（元に戻すときは、間隔を 0 にする）")) {
                return false;
            }
            const float spacing = cloth.EstimateSpacing(kCoarseParticles);
            if (spacing <= 0.0f) {
                return false;
            }
            Commit(cloth, "粗い布を作る", [spacing](ClothComponent& target) {
                ClothShape shape = target.GetShape();
                shape.particleSpacing = (std::max)(spacing, kMinSpacing);
                target.SetShape(shape);
            });
            return true;
        }

        bool DrawBrush(ClothComponent& cloth)
        {
            BrushTool& tool = BrushTool::Get();
            tool.EnsureRegistered();
            if (!IsEditing()) {
                InspectorLayout::Hint("再生を止めると塗れます。");
                return false;
            }
            const std::shared_ptr<const ClothMesh> mesh = cloth.FindMesh();
            if (!mesh) {
                InspectorLayout::Hint("布にする所が無いので塗れません。");
                return false;
            }

            bool changed = false;
            InspectorLayout::LabelRow("表示");
            if (UI::Bar::Button(kShowLabel, tool.showsColors, "固定する所と動ける割合を、シーンビューの布に色で重ねる")) {
                tool.showsColors = !tool.showsColors;
            }
            if (cloth.GetPinMode() != ClothPinMode::Painted) {
                ImGui::SameLine();
                if (UI::Bar::Button(kStartLabel, false,
                        "今の固定する所を写して、筆で直せるようにする（「固定する所」が「塗った値」に変わる）")) {
                    CommitRatios(cloth, CollectRatios(*mesh), "布を塗り始める");
                    tool.mode = BrushTool::Mode::Paint;
                    changed = true;
                }
                DrawColorScale();
                return changed;
            }
            DrawColorScale();

            InspectorLayout::LabelRow("筆", "選んでシーンビューの布を左ドラッグすると塗る。もう一度押すと外す");
            const auto brushButton = [&tool](const char* label, BrushTool::Mode mode, const char* tooltip) {
                if (UI::Bar::Button(label, tool.mode == mode, tooltip)) {
                    tool.Toggle(mode);
                }
            };
            brushButton(kPaintLabel, BrushTool::Mode::Paint, "円の中を、中心ほど強く「塗る値」へ寄せる（Shift で固定する）");
            ImGui::SameLine();
            brushButton(kPinLabel, BrushTool::Mode::Pin, "円の中を全部固定する");
            ImGui::SameLine();
            brushButton(kSmoothLabel, BrushTool::Mode::Smooth, "円の中を、となりの平均へ寄せる（Shift で固定する）");

            ImGui::PushID("brush");
            InspectorLayout::DragFloatRow("塗る値", tool.ratio, 0.005f, 0.0f, 1.0f, "%.2f",
                "0 で固定。1 で「いちばん大きい動ける距離」まで動ける");
            InspectorLayout::DragFloatRow("半径", tool.radius, 0.002f, 0.005f, 20.0f, "%.3f m");
            InspectorLayout::DragFloatRow("筆の強さ", tool.strength, 0.005f, 0.01f, 1.0f, "%.2f");
            ImGui::PopID();
            if (cloth.GetSettings().maxDistance <= 0.0f) {
                InspectorLayout::Hint("「いちばん大きい動ける距離」が 0（制限なし）なので、固定する所だけが効きます。");
            }
            if (tool.mode != BrushTool::Mode::None) {
                InspectorLayout::Hint("シーンビューの布を左ドラッグで塗ります（Alt を押している間は塗らない）。1 回のドラッグを Ctrl+Z で戻せます。筆のボタンをもう一度押すと、塗るのをやめます。");
            }
            InspectorLayout::AlignToRight(UI::Bar::ButtonWidth(kFillLabel));
            if (UI::Bar::Button(kFillLabel, false, "布の全部を「塗る値」にする（布でない部分との継ぎ目は、固定したまま）")) {
                CommitRatios(cloth, std::vector<float>(mesh->particles.size(), tool.ratio), "布の全部を塗る");
                changed = true;
            }
            return changed;
        }
    }

    bool Draw(ClothComponent& cloth, const InspectorRenderer::DrawContext& context)
    {
        if (IsEditing()) {
            InspectorLayout::AlignToRight(UI::Bar::ButtonWidth(kPreviewLabel));
            if (UI::Bar::Button(kPreviewLabel, cloth.IsPreviewing(),
                    "再生しなくても、この布だけを動かす。もう一度押すか、再生すると、最初の形へ戻る")) {
                cloth.SetPreviewing(!cloth.IsPreviewing());
                BrushTool::Get().mode = BrushTool::Mode::None;
            }
        }
        bool changed = false;
        const auto drawRows = [&](std::initializer_list<const char*> names) {
            changed = InspectorRenderer::DrawProperties(
                *cloth.GetTypeDescriptor(), cloth.GetReflectionInstance(), context, names) || changed;
        };
        drawRows({ "materials", "particleSpacing" });
        changed = DrawCoarsen(cloth) || changed;
        drawRows({ "pinMode", "pinJoint", "pinRadius", "maxDistance", "insideDistance" });
        if (InspectorLayout::Foldout("動ける割合を塗る", true)) {
            changed = DrawBrush(cloth) || changed;
        }
        if (InspectorLayout::Foldout("生地と動き", true)) {
            drawRows({ "density", "stretchiness", "stiffness", "damping", "windScale", "inertia", "gravityScale" });
        }
        if (InspectorLayout::Foldout("当たり", true)) {
            drawRows({ "thickness", "friction", "clothGap", "layer" });
        }
        if (InspectorLayout::Foldout("計測", false)) {
            drawRows({ "particleCount", "followerCount", "averageStretch", "maxStretch" });
        }
        return changed;
    }
}

#endif
