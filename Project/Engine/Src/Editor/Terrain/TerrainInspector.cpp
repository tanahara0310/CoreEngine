#include "pch.h"
#ifdef CORE_EDITOR
#include "TerrainInspector.h"

#include "Camera/Camera.h"
#include "Editor/Command/EditorCommandStack.h"
#include "Editor/ImGui/Gizmo.h"
#include "Editor/ImGui/ImGuiAll.h"
#include "Editor/ImGui/Widgets/DragDropPayload.h"
#include "Editor/ImGui/Widgets/EditorBars.h"
#include "Editor/Inspector/ComponentJsonUndo.h"
#include "Editor/Inspector/InspectorLayout.h"
#include "Editor/Inspector/InspectorRenderer.h"
#include "Editor/Scene/EditorSceneAccess.h"
#include "Editor/Scene/ScenePicking.h"
#include "Editor/Scene/SceneDebugEditor.h"
#include "Editor/Scene/SceneViewTools.h"
#include "EngineSystem/EngineSystem.h"
#include "GameObject/GameObject.h"
#include "GameObject/GameObjectManager.h"
#include "Graphics/Asset/AssetDatabase.h"
#include "Graphics/Asset/AssetRef.h"
#include "Graphics/Terrain/TerrainComponent.h"
#include "Reflection/PropertySerializer.h"
#include "Scene/Feature/GroundFeature.h"
#include "Scene/Scene.h"
#include "Scene/SceneManager.h"
#include "Utility/JsonManager/JsonManager.h"
#include "Utility/Path/ProjectPaths.h"

#include <cmath>
#include <format>
#include <string>

namespace CoreEngine::Editor::TerrainInspector
{
    namespace
    {
        constexpr const char* kAssetFolder = "Application/Assets/Terrain";
        constexpr const char* kCreateLabel = "資産を作る";
        constexpr const char* kRebuildLabel = "作り直す";
        constexpr const char* kGroundLabel = "既定の床を切る";
        constexpr const char* kAddLayerLabel = "層を足す";
        constexpr const char* kClearBrushLabel = "盛った分を消す";
        constexpr const char* kMaterialFolder = "Application/Assets/Terrain/Materials";
        constexpr const char* kAddSlotLabel = "枠を足す";
        constexpr const char* kCreateMaterialLabel = "材質を作る";
        constexpr const char* kAddRuleLabel = "規則を足す";
        constexpr const char* kPaintLabel = "材質を塗る";
        constexpr const char* kClearPaintLabel = "塗った分を消す";
        constexpr const char* kGrassCutLabel = "草を刈る";
        constexpr const char* kClearGrassCutLabel = "刈った草を戻す";

        /// @brief ブラシの名前（TerrainBrushTool の None を除いた並び）
        constexpr const char* kBrushNames[] = { "盛る", "削る", "ならす", "平らに" };
        constexpr const char* kBrushTips[] = {
            "円の中を、中心ほど強く持ち上げる（Shift で削る）",
            "円の中を、中心ほど強く下げる（Shift で盛る）",
            "円の中を、周りの平均へ寄せる",
            "円の中を、押し始めた点の高さへ寄せる",
        };

        std::string ToFileName(std::string name)
        {
            for (char& c : name) {
                if (c == '\\' || c == '/' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') {
                    c = '_';
                }
            }
            return name.empty() ? std::string("Terrain") : name;
        }

        /// @brief 地形の持ち主のシーン（無ければ nullptr）
        Scene* FindScene(const TerrainComponent& terrain)
        {
            const GameObject* const owner = terrain.GetOwner();
            EngineSystem* const engine = owner ? owner->GetEngineSystem() : nullptr;
            SceneManager* const scenes = engine ? engine->GetService<SceneManager>() : nullptr;
            return scenes ? dynamic_cast<Scene*>(scenes->GetCurrentScene()) : nullptr;
        }

        /// @brief 今の設定で資産を作り、それを指す
        bool CreateAsset(TerrainComponent& terrain, const InspectorRenderer::DrawContext& context)
        {
            const GameObject* const owner = terrain.GetOwner();
            const std::string baseName = ToFileName(owner ? owner->GetName() : std::string());
            std::string path = std::format("{}/{}.terrain", kAssetFolder, baseName);
            for (int n = 2; JsonManager::GetInstance().FileExists(path); ++n) {
                path = std::format("{}/{}_{}.terrain", kAssetFolder, baseName, n);
            }
            if (!terrain.CreateAsset(path)) {
                return false;
            }
            const AssetInfo* const info = AssetDatabase::GetInstance().ImportAsset(ProjectPaths::Resolve(path));
            if (!info) {
                return false;
            }
            const json values = { { "asset",
                Reflection::PropertySerializer::AssetRefToJson(Reflection::AssetRefValue{ info->guid, ToAssetPath(*info) }) } };
            return InspectorRenderer::Assign(*terrain.GetTypeDescriptor(), terrain.GetReflectionInstance(), values, context,
                "地形の資産を作って指す");
        }

        // ===== 層の一覧 =====

        /// @brief 左にラベル、右に欄の行を始める（ラベルに乗せると説明を出す）
        void Row(const char* label, const char* tooltip = nullptr)
        {
            if (InspectorLayout::BeginRow(label, Theme::kTextDim) && tooltip) {
                ImGui::SetTooltip("%s", tooltip);
            }
        }

        bool DragFloatRow(const char* label, float& value, float speed, float min, float max, const char* format,
                          const char* tooltip = nullptr)
        {
            ImGui::PushID(label);
            Row(label, tooltip);
            const bool changed = ImGui::DragFloat("##value", &value, speed, min, max, format, ImGuiSliderFlags_AlwaysClamp);
            ImGui::PopID();
            return changed;
        }

        bool DragIntRow(const char* label, int32_t& value, float speed, int32_t min, int32_t max, const char* tooltip = nullptr)
        {
            ImGui::PushID(label);
            Row(label, tooltip);
            int number = value;
            const bool changed = ImGui::DragInt("##value", &number, speed, min, max, "%d", ImGuiSliderFlags_AlwaysClamp);
            value = number;
            ImGui::PopID();
            return changed;
        }

        template <class E, size_t N>
        bool EnumRow(const char* label, E& value, const char* const (&names)[N], const char* tooltip = nullptr)
        {
            ImGui::PushID(label);
            Row(label, tooltip);
            const bool changed = InspectorLayout::EnumCombo("##value", value, names);
            ImGui::PopID();
            return changed;
        }

        bool DrawNoise(TerrainNoiseParams& p)
        {
            bool changed = false;
            changed |= EnumRow("ノイズの種類", p.noiseType, TerrainComponent::kNoiseTypeNames);
            changed |= EnumRow("ノイズの重ね方", p.fractalType, TerrainComponent::kFractalTypeNames,
                "fBm は細かい起伏を足していく。尾根は尖った稜線、ピンポンは段々の模様になる");
            changed |= DragFloatRow("模様の大きさ", p.scale, 1.0f, 1.0f, 20000.0f, "%.0f m",
                "いちばん大きい起伏の 1 周期のおよその長さ");
            changed |= DragFloatRow("起伏の高さ", p.amplitude, 0.1f, -2000.0f, 2000.0f, "%.1f m", "ノイズの -1〜1 に掛ける高さ");
            changed |= DragFloatRow("基準の高さ", p.baseHeight, 0.1f, -4000.0f, 4000.0f, "%.1f m", "ノイズが 0 の所の高さ");
            changed |= DragIntRow("重ねる数", p.octaves, 0.05f, 1, 12);
            changed |= DragFloatRow("細かくする倍率", p.lacunarity, 0.01f, 1.0f, 4.0f, "%.2f", "重ねるたびに模様を細かくする倍率");
            changed |= DragFloatRow("弱める倍率", p.gain, 0.005f, 0.0f, 1.0f, "%.3f", "重ねるたびに起伏を弱める倍率");
            changed |= DragIntRow("乱数の種", p.seed, 1.0f, INT32_MIN, INT32_MAX);
            changed |= DragFloatRow("ずらしの量", p.warpAmplitude, 0.5f, 0.0f, 2000.0f, "%.1f m",
                "読む位置を別のノイズでずらす量。0 でずらさない。増やすと地形がうねる");
            changed |= DragFloatRow("ずらしの模様", p.warpScale, 1.0f, 1.0f, 20000.0f, "%.0f m", "ずらしのノイズの 1 周期のおよその長さ");
            return changed;
        }

        bool DrawErosion(TerrainErosionParams& p)
        {
            bool changed = false;
            changed |= DragFloatRow("雨粒の数", p.droplets, 0.01f, 0.0f, 20.0f, "%.2f 粒/マス",
                "1 マスあたりに落とす雨粒の数。増やすほど深く削れ、谷がはっきりする");
            changed |= DragIntRow("削る半径", p.radius, 0.05f, 1, 8, "雨粒が周りを削る半径 [マス]。大きいほど谷の幅が広い");
            changed |= DragIntRow("雨粒の寿命", p.lifetime, 0.2f, 1, 100, "雨粒が乾くまでに進むマスの数。長いほど谷が長く伸びる");
            changed |= DragFloatRow("運べる量", p.capacity, 0.05f, 0.0f, 64.0f, "%.2f", "雨粒が運べる土の量の倍率");
            changed |= DragFloatRow("削る速さ", p.erodeSpeed, 0.005f, 0.0f, 1.0f, "%.3f");
            changed |= DragFloatRow("積もる速さ", p.depositSpeed, 0.005f, 0.0f, 1.0f, "%.3f");
            changed |= DragFloatRow("乾く速さ", p.evaporateSpeed, 0.0005f, 0.0f, 1.0f, "%.4f", "1 マス進むごとに乾く割合");
            changed |= DragFloatRow("向きの保ちやすさ", p.inertia, 0.005f, 0.0f, 0.99f, "%.3f",
                "大きいほど前の向きのまま流れ、谷がまっすぐになる");
            changed |= DragIntRow("乱数の種", p.seed, 1.0f, INT32_MIN, INT32_MAX, "雨粒を落とす場所を決める乱数の種");
            return changed;
        }

        bool DrawImage(TerrainImageParams& p)
        {
            bool changed = false;
            ImGui::PushID("image");
            Row("画像", "16bit の灰色の PNG（Project の画像を落としてもよい）。画像の上が +Z");
            std::string path = p.path;
            if (UI::InputStringWithHint("##path", "Application/Assets/…png", path, ImGuiInputTextFlags_EnterReturnsTrue)) {
                p.path = path;
                changed = true;
            }
            if (ImGui::BeginDragDropTarget()) {
                if (const auto fileName = UI::AcceptPayload<std::string>("TEXTURE_FILE")) {
                    if (const AssetInfo* const dropped = FindAssetInfo(*fileName, AssetType::Texture)) {
                        p.path = ToAssetPath(*dropped);
                        changed = true;
                    }
                }
                ImGui::EndDragDropTarget();
            }
            ImGui::PopID();
            changed |= DragFloatRow("白の高さ", p.heightScale, 0.1f, -4000.0f, 4000.0f, "%.1f m", "画像の白に当たる高さ（黒からの差）");
            changed |= DragFloatRow("黒の高さ", p.heightOffset, 0.1f, -4000.0f, 4000.0f, "%.1f m", "画像の黒に当たる高さ");
            return changed;
        }

        bool DrawLayerBody(TerrainLayer& layer)
        {
            bool changed = false;
            ImGui::PushID("name");
            Row("名前");
            changed |= UI::InputStringWithHint("##value", TerrainLayer::DefaultName(layer.type), layer.name);
            ImGui::PopID();
            if (layer.type != TerrainLayerType::Erosion) {
                changed |= EnumRow("混ぜ方", layer.blend, TerrainComponent::kBlendModeNames,
                    "下の層までの高さへの混ぜ方。足す・置き換える・高い方を取る・低い方を取る");
            }
            changed |= DragFloatRow("強さ", layer.strength, 0.005f, 0.0f, 1.0f, "%.3f", "混ぜる強さ");
            changed |= EnumRow("範囲", layer.shape, TerrainComponent::kShapeNames, "層を効かせる範囲");
            if (layer.shape != TerrainLayerShape::Whole) {
                ImGui::PushID("center");
                Row("中心", "範囲の中心（地形の真ん中から XZ）[m]");
                changed |= InspectorLayout::VectorField("##value", &layer.center.x, 2, 0.5f, 0.0f, 0.0f);
                ImGui::PopID();
                if (layer.shape == TerrainLayerShape::Circle) {
                    changed |= DragFloatRow("直径", layer.size.x, 0.5f, 0.1f, 100000.0f, "%.1f m");
                } else {
                    ImGui::PushID("size");
                    Row("大きさ", "範囲の XZ の大きさ [m]");
                    changed |= InspectorLayout::VectorField("##value", &layer.size.x, 2, 0.5f, 0.1f, 100000.0f);
                    ImGui::PopID();
                }
                changed |= DragFloatRow("縁のぼかし", layer.feather, 0.5f, 0.0f, 100000.0f, "%.1f m", "範囲の縁の内側を、この幅でぼかす");
            }
            switch (layer.type) {
            case TerrainLayerType::Noise: changed |= DrawNoise(layer.noise); break;
            case TerrainLayerType::Erosion: changed |= DrawErosion(layer.erosion); break;
            case TerrainLayerType::Image: changed |= DrawImage(layer.image); break;
            }
            return changed;
        }

        /// @brief 層の一覧（下から順）を描く
        bool DrawLayers(TerrainComponent& terrain)
        {
            std::vector<TerrainLayer>& layers = terrain.EditLayers();
            bool changed = false;
            int removeAt = -1;
            int moveUp = -1;
            int moveDown = -1;
            const float buttonsWidth = ImGui::CalcTextSize("上下消す").x + ImGui::GetStyle().FramePadding.x * 6.0f
                + ImGui::GetStyle().ItemSpacing.x * 2.0f;
            for (int i = 0; i < static_cast<int>(layers.size()); ++i) {
                TerrainLayer& layer = layers[static_cast<size_t>(i)];
                ImGui::PushID(i);
                changed |= ImGui::Checkbox("##enabled", &layer.enabled);
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("外すと、この層を重ねない");
                }
                ImGui::SameLine();
                const char* const typeName = TerrainComponent::kLayerTypeNames[static_cast<int>(layer.type)];
                const bool open = ImGui::TreeNodeEx("##layer", ImGuiTreeNodeFlags_AllowOverlap, "%d. %s（%s）", i + 1,
                    layer.name.empty() ? TerrainLayer::DefaultName(layer.type) : layer.name.c_str(), typeName);
                ImGui::SameLine();
                InspectorLayout::AlignToRight(buttonsWidth);
                ImGui::BeginDisabled(i == static_cast<int>(layers.size()) - 1);
                if (ImGui::SmallButton("上")) {
                    moveUp = i;
                }
                ImGui::EndDisabled();
                ImGui::SameLine();
                ImGui::BeginDisabled(i == 0);
                if (ImGui::SmallButton("下")) {
                    moveDown = i;
                }
                ImGui::EndDisabled();
                ImGui::SameLine();
                if (ImGui::SmallButton("消す")) {
                    removeAt = i;
                }
                if (open) {
                    changed |= DrawLayerBody(layer);
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }

            if (moveUp >= 0) {
                std::swap(layers[static_cast<size_t>(moveUp)], layers[static_cast<size_t>(moveUp) + 1]);
                changed = true;
            } else if (moveDown > 0) {
                std::swap(layers[static_cast<size_t>(moveDown)], layers[static_cast<size_t>(moveDown) - 1]);
                changed = true;
            } else if (removeAt >= 0) {
                layers.erase(layers.begin() + removeAt);
                changed = true;
            }

            InspectorLayout::AlignToRight(UI::Bar::ButtonWidth(kAddLayerLabel));
            if (UI::Bar::Button(kAddLayerLabel, false, "いちばん上に層を足す")) {
                ImGui::OpenPopup("##addLayer");
            }
            if (ImGui::BeginPopup("##addLayer")) {
                for (int type = 0; type < static_cast<int>(std::size(TerrainComponent::kLayerTypeNames)); ++type) {
                    if (ImGui::MenuItem(TerrainComponent::kLayerTypeNames[type])) {
                        layers.push_back(TerrainLayer::Make(static_cast<TerrainLayerType>(type)));
                        changed = true;
                    }
                }
                ImGui::EndPopup();
            }

            if (changed) {
                terrain.OnLayersEdited(ImGui::IsAnyItemActive());
            }
            return changed;
        }

        // ===== ブラシ =====

        /// @brief シーンビューで地形を塗る道具
        class BrushTool
        {
        public:
            TerrainBrush brush;

            /// @brief 材質を塗るブラシを選んでいるか（高さのブラシとはどちらか片方）
            bool paintSelected = false;
            int32_t paintMaterial = 0;
            bool paintErase = false;
            float paintRadius = 8.0f;
            float paintStrength = 0.5f;

            /// @brief 草を刈るブラシを選んでいるか（ほかのブラシとはどれか 1 つ）
            bool grassSelected = false;
            bool grassRestore = false;
            float grassRadius = 4.0f;
            float grassStrength = 0.5f;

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

        private:
            void Draw(const SceneViewContext& context)
            {
                TerrainComponent* terrain = nullptr;
                if (stroking_) {
                    GameObject* const object = context.objects ? context.objects->FindObject(strokingObject_) : nullptr;
                    terrain = object ? object->GetComponent<TerrainComponent>() : nullptr;
                } else if (context.selected && !context.selected->IsMarkedForDestroy()) {
                    terrain = context.selected->GetComponent<TerrainComponent>();
                }
                const bool selected = paintSelected || grassSelected || brush.tool != TerrainBrushTool::None;
                if (!terrain || !selected || !context.camera || context.size.x <= 0.0f
                    || context.size.y <= 0.0f) {
                    if (terrain && stroking_) {
                        EndStroke(*terrain);
                    }
                    stroking_ = false;
                    return;
                }

                const ImGuiIO& io = ImGui::GetIO();
                const ImVec2 mouse = ImGui::GetMousePos();
                const Vector2 normalized{ (mouse.x - context.position.x) / context.size.x,
                    (mouse.y - context.position.y) / context.size.y };
                const ScenePicking::Ray ray = ScenePicking::ScreenToRay(normalized, *context.camera);
                Vector3 hit{};
                const bool onTerrain = (context.hovered || stroking_) && terrain->Raycast(ray.origin, ray.direction, 100000.0f, hit);

                if (onTerrain) {
                    DrawCircle(*terrain, hit, paintSelected ? paintRadius : (grassSelected ? grassRadius : brush.radius));
                    SceneViewTools::Get().RequestMouse();
                }

                TerrainBrush applied = brush;
                if (io.KeyShift) {
                    if (applied.tool == TerrainBrushTool::Raise) {
                        applied.tool = TerrainBrushTool::Lower;
                    } else if (applied.tool == TerrainBrushTool::Lower) {
                        applied.tool = TerrainBrushTool::Raise;
                    }
                }

                if (!stroking_ && onTerrain && context.hovered && !io.KeyAlt && !Gizmo::IsOver() && !Gizmo::IsUsing()
                    && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    strokeIsPaint_ = paintSelected || grassSelected;
                    strokeIsGrass_ = grassSelected;
                    if (strokeIsPaint_) {
                        terrain->BeginPaintStroke();
                        stroking_ = terrain->IsPaintStroking();
                    } else {
                        terrain->BeginBrushStroke();
                        stroking_ = terrain->IsBrushStroking();
                    }
                    strokingObject_ = terrain->GetOwner()->GetObjectId();
                    flattenHeight_ = hit.y;
                }
                if (!stroking_) {
                    return;
                }
                if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                    if (onTerrain && strokeIsGrass_) {
                        terrain->ApplyGrassCut(hit, grassRadius, grassStrength, grassRestore || io.KeyShift, io.DeltaTime);
                    } else if (onTerrain && strokeIsPaint_) {
                        const bool erase = paintErase || io.KeyShift;
                        terrain->ApplyPaint(erase ? TerrainSurfaceMaps::kMaxMaterials : static_cast<uint32_t>((std::max)(paintMaterial, 0)),
                            hit, paintRadius, paintStrength, io.DeltaTime);
                    } else if (onTerrain) {
                        applied.targetHeight = flattenHeight_;
                        terrain->ApplyBrush(applied, hit, io.DeltaTime);
                    }
                } else {
                    EndStroke(*terrain);
                }
            }

            void EndStroke(TerrainComponent& terrain)
            {
                stroking_ = false;
                if (strokeIsPaint_) {
                    TerrainComponent::PaintPatch before = terrain.EndPaintStroke();
                    if (before.rect.valid) {
                        PushPaintUndo(terrain, std::move(before), strokeIsGrass_ ? "地形の草を刈る" : "地形に材質を塗る");
                    }
                    return;
                }
                TerrainComponent::BrushPatch before = terrain.EndBrushStroke();
                if (!before.rect.valid) {
                    return;
                }
                PushBrushUndo(terrain, std::move(before), std::string("地形を") + kBrushNames[static_cast<int>(brush.tool) - 1]);
            }

            void DrawCircle(const TerrainComponent& terrain, const Vector3& center, float radius) const
            {
                constexpr int kSegments = 64;
                Vector3 points[kSegments];
                for (int i = 0; i < kSegments; ++i) {
                    const float angle = static_cast<float>(i) * (6.2831853f / kSegments);
                    const float x = center.x + std::cos(angle) * radius;
                    const float z = center.z + std::sin(angle) * radius;
                    points[i] = Vector3{ x, terrain.GetHeight(x, z) + 0.05f, z };
                }
                SceneOverlay::Polyline(points, kSegments, true, IM_COL32(255, 236, 160, 230), 2.0f);
                SceneOverlay::Dot(center, 5.0f, IM_COL32(255, 236, 160, 230));
            }

            ScopedRegistration registration_;
            ObjectId strokingObject_{};
            float flattenHeight_ = 0.0f;
            bool stroking_ = false;
            bool strokeIsPaint_ = false;
            bool strokeIsGrass_ = false;

        public:
            /// @brief 盛った分の矩形を戻す Undo を積む（変えた後の分は最初に戻すときに控える）
            static void PushBrushUndo(const TerrainComponent& terrain, TerrainComponent::BrushPatch before, std::string label)
            {
                const TerrainComponent::SampleRect rect = before.rect;
                EditorCommandStack::Get().Push(std::make_unique<ComponentStateCommand<TerrainComponent, TerrainComponent::BrushPatch>>(
                    std::move(label), terrain, std::move(before),
                    [rect](TerrainComponent& target) { return target.CaptureBrushPatch(rect); },
                    [](TerrainComponent& target, const TerrainComponent::BrushPatch& patch) { target.RestoreBrushPatch(patch); }));
            }

            /// @brief 塗った材質の矩形を戻す Undo を積む
            static void PushPaintUndo(const TerrainComponent& terrain, TerrainComponent::PaintPatch before, std::string label)
            {
                const TerrainComponent::SampleRect rect = before.rect;
                EditorCommandStack::Get().Push(std::make_unique<ComponentStateCommand<TerrainComponent, TerrainComponent::PaintPatch>>(
                    std::move(label), terrain, std::move(before),
                    [rect](TerrainComponent& target) { return target.CapturePaintPatch(rect); },
                    [](TerrainComponent& target, const TerrainComponent::PaintPatch& patch) { target.RestorePaintPatch(patch); }));
            }
        };

        bool DrawBrush(TerrainComponent& terrain)
        {
            BrushTool& tool = BrushTool::Get();
            tool.EnsureRegistered();
            TerrainBrush& brush = tool.brush;

            Row("ブラシ", "選んでシーンビューを左ドラッグすると塗る。もう一度押すと外す");
            for (int i = 0; i < static_cast<int>(std::size(kBrushNames)); ++i) {
                if (i > 0) {
                    ImGui::SameLine();
                }
                const auto kind = static_cast<TerrainBrushTool>(i + 1);
                if (UI::Bar::Button(kBrushNames[i], brush.tool == kind, kBrushTips[i])) {
                    brush.tool = brush.tool == kind ? TerrainBrushTool::None : kind;
                    tool.paintSelected = false;
                    tool.grassSelected = false;
                }
            }
            DragFloatRow("半径", brush.radius, 0.1f, 0.5f, 1000.0f, "%.1f m");
            DragFloatRow("ブラシの強さ", brush.strength, 0.005f, 0.0f, 1.0f, "%.3f",
                "盛る・削るは 1 で毎秒 10m。ならす・平らには 1 で強く寄せる");
            if (brush.tool != TerrainBrushTool::None) {
                InspectorLayout::Hint("シーンビューで左ドラッグで塗る（Alt を押している間は塗らない）。1 回のドラッグを Ctrl+Z で戻せる。");
            }

            bool changed = false;
            if (terrain.HasBrushDelta()) {
                InspectorLayout::AlignToRight(UI::Bar::ButtonWidth(kClearBrushLabel));
                if (UI::Bar::Button(kClearBrushLabel, false, "ブラシで盛った・削った分を全部消し、層だけの形へ戻す")) {
                    const TerrainComponent::SampleRect rect = terrain.GetWholeRect();
                    TerrainComponent::BrushPatch before = terrain.CaptureBrushPatch(rect);
                    TerrainComponent::BrushPatch cleared{ before.resolution, rect, std::vector<float>(before.values.size(), 0.0f) };
                    terrain.RestoreBrushPatch(cleared);
                    BrushTool::PushBrushUndo(terrain, std::move(before), "地形の盛った分を消す");
                    changed = true;
                }
            }
            return changed;
        }

        // ===== 地表 =====

        /// @brief `…/名前.拡張子` の名前
        std::string FileStem(const std::string& path)
        {
            const size_t slash = path.find_last_of("/\\");
            std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
            if (const size_t dot = name.find_last_of('.'); dot != std::string::npos && dot > 0) {
                name.resize(dot);
            }
            return name;
        }

        /// @brief 材質の枠の表示名
        std::string SlotName(const std::vector<std::string>& slots, int32_t index)
        {
            if (index < 0 || index >= static_cast<int32_t>(slots.size())) {
                return "（なし）";
            }
            const std::string& path = slots[static_cast<size_t>(index)];
            return std::format("{}. {}", index + 1, path.empty() ? std::string("（空き）") : FileStem(path));
        }

        /// @brief 材質の枠を選ぶ欄
        bool SlotCombo(const char* id, const std::vector<std::string>& slots, int32_t& index)
        {
            bool changed = false;
            if (ImGui::BeginCombo(id, SlotName(slots, index).c_str())) {
                for (int32_t i = 0; i < static_cast<int32_t>(slots.size()); ++i) {
                    if (ImGui::Selectable(SlotName(slots, i).c_str(), i == index)) {
                        index = i;
                        changed = true;
                    }
                }
                ImGui::EndCombo();
            }
            return changed;
        }

        bool TextureRow(const char* label, std::string& path, const char* tooltip)
        {
            ImGui::PushID(label);
            Row(label, tooltip);
            const bool changed = InspectorRenderer::DrawAssetPathPicker(AssetType::Texture, path);
            ImGui::PopID();
            return changed;
        }

        bool DrawGrassBody(TerrainGrassSettings& g)
        {
            bool changed = false;
            ImGui::PushID("grass");
            ImGui::SeparatorText("草");
            changed |= DragFloatRow("密度", g.density, 0.01f, 0.0f, 1.0f, "%.2f",
                "0 で生えない。1 で 12.5cm 四方に 1 枚。2 つの材質の境目では割合で混ぜる");
            if (g.density > 0.0f) {
                changed |= DragFloatRow("高さの下限", g.heightMin, 0.005f, 0.01f, 4.0f, "%.2f m");
                changed |= DragFloatRow("高さの上限", g.heightMax, 0.005f, 0.01f, 4.0f, "%.2f m");
                changed |= DragFloatRow("幅", g.width, 0.001f, 0.002f, 0.5f, "%.3f m", "葉の根元の幅");
                changed |= DragFloatRow("曲がり", g.bend, 0.01f, 0.0f, 1.0f, "%.2f", "0 でまっすぐ。大きいほど葉先が垂れる");
                changed |= DragFloatRow("傾き", g.tilt, 0.01f, 0.0f, 1.4f, "%.2f rad", "葉全体を倒す角度。0 でまっすぐ立つ");
                changed |= DragFloatRow("傾きの揺らぎ", g.tiltVariation, 0.01f, 0.0f, 1.0f, "%.2f rad", "葉ごとに傾きを揺らす幅");
                changed |= DragFloatRow("塊の大きさ", g.clumpSize, 0.05f, 0.1f, 50.0f, "%.2f m",
                    "この大きさの塊ごとに、葉の高さと向きと色を揃える");
                changed |= DragFloatRow("塊の高さの差", g.clumpHeight, 0.01f, 0.0f, 1.0f, "%.2f",
                    "塊ごとに高さを変える割合。大きいほど背の高い株と低い株が混ざる");
                changed |= DragFloatRow("塊へ寄せる", g.clumpPull, 0.01f, 0.0f, 1.0f, "%.2f",
                    "葉の根元を塊の中心へ寄せる割合。大きいほど株ごとにまとまる");
                changed |= DragFloatRow("向きを揃える", g.clumpAlign, 0.01f, 0.0f, 1.0f, "%.2f", "葉の向きを塊ごとに揃える割合");
                changed |= DragFloatRow("外へ広げる", g.clumpSpread, 0.01f, 0.0f, 1.0f, "%.2f",
                    "葉を塊の中心から外へ向ける強さ（株が開いて見える）");
                changed |= DragFloatRow("風の効き", g.windStrength, 0.01f, 0.0f, 4.0f, "%.2f", "シーンの風で揺れる大きさの倍率");
                changed |= DragFloatRow("地面の色を混ぜる", g.groundBlend, 0.01f, 0.0f, 1.0f, "%.2f",
                    "根元の色に、その場所の地面の色を混ぜる割合");
                Row("根元の色");
                changed |= ImGui::ColorEdit3("##baseColor", &g.baseColor.x);
                Row("先端の色");
                changed |= ImGui::ColorEdit3("##tipColor", &g.tipColor.x);
                changed |= DragFloatRow("色の揺らぎ", g.colorVariation, 0.01f, 0.0f, 1.0f, "%.2f", "塊ごとに明るさを揺らす幅");
                changed |= DragFloatRow("粗さ", g.roughness, 0.01f, 0.0f, 1.0f, "%.2f");
                changed |= DragFloatRow("透け", g.translucency, 0.01f, 0.0f, 1.0f, "%.2f",
                    "裏から当たる光が葉を抜けて見える強さ（逆光で葉が明るくなる）");
                changed |= DragFloatRow("穂の割合", g.plumeRatio, 0.005f, 0.0f, 1.0f, "%.3f",
                    "穂を付ける葉の割合。穂の葉は周りより高く伸び、先が太って穂の色になる（ススキ・花）");
                if (g.plumeRatio > 0.0f) {
                    Row("穂の色");
                    changed |= ImGui::ColorEdit3("##plumeColor", &g.plumeColor.x);
                }
            }
            ImGui::PopID();
            return changed;
        }

        bool DrawMaterialBody(TerrainMaterial& m)
        {
            bool changed = false;
            ImGui::PushID("material");
            Row("色", "画像に掛ける色（画像が無ければこの色で塗る）");
            changed |= ImGui::ColorEdit3("##color", &m.color.x);
            changed |= TextureRow("色の画像", m.albedo, "地表の色の写真（繰り返して貼る）");
            changed |= TextureRow("法線の画像", m.normal, "DirectX の向き（緑が画像の下向き）の法線の画像");
            changed |= TextureRow("粗さの画像", m.roughnessMap, "白ほど粗い（無ければ下の「粗さ」）");
            changed |= TextureRow("AO の画像", m.occlusion, "白ほど明るい。黒い所を暗くする");
            changed |= TextureRow("高さの画像", m.height, "白ほど高い。2 つの材質の境目で、高い方を勝たせる");
            changed |= DragFloatRow("画像の大きさ", m.tileSize, 0.05f, 0.05f, 1000.0f, "%.2f m", "画像 1 枚が覆う長さ");
            changed |= DragFloatRow("法線の強さ", m.normalStrength, 0.01f, 0.0f, 4.0f, "%.2f");
            changed |= DragFloatRow("粗さ", m.roughness, 0.01f, 0.0f, 1.0f, "%.2f", "粗さの画像が無いときの粗さ");
            changed |= DragFloatRow("高さで混ぜる幅", m.heightBlend, 0.01f, 0.0f, 1.0f, "%.2f",
                "0 で混ぜ具合のまま。大きいほど高い方が広く勝つ");
            changed |= DrawGrassBody(m.grass);
            ImGui::PopID();
            return changed;
        }

        /// @brief 新しい材質のファイルを作り、枠に足す
        bool CreateMaterial(TerrainComponent& terrain)
        {
            std::string path;
            for (int n = 1;; ++n) {
                path = std::format("{}/TerrainMaterial_{}.terrainmat", kMaterialFolder, n);
                if (!JsonManager::GetInstance().FileExists(path)) {
                    break;
                }
            }
            if (!TerrainMaterial{}.Save(path)) {
                return false;
            }
            AssetDatabase::GetInstance().ImportAsset(ProjectPaths::Resolve(path));
            terrain.EditSurfaceMaterials().push_back(path);
            terrain.OnSurfaceEdited(false, true);
            return true;
        }

        bool DrawMaterialSlots(TerrainComponent& terrain)
        {
            std::vector<std::string>& slots = terrain.EditSurfaceMaterials();
            const std::vector<TerrainMaterial>& materials = terrain.GetSurfaceMaterials();
            bool changed = false;
            bool slotsChanged = false;
            bool removeLast = false;
            const float removeWidth = ImGui::CalcTextSize("消す").x + ImGui::GetStyle().FramePadding.x * 2.0f;
            for (int32_t i = 0; i < static_cast<int32_t>(slots.size()); ++i) {
                ImGui::PushID(i);
                const bool open = ImGui::TreeNodeEx("##slot", ImGuiTreeNodeFlags_AllowOverlap, "%s%s",
                    SlotName(slots, i).c_str(), i == 0 ? "（規則が無い所）" : "");
                // 枠の番号は規則と塗った分が指すので、消せるのは最後の枠だけ
                if (i == static_cast<int32_t>(slots.size()) - 1) {
                    ImGui::SameLine();
                    InspectorLayout::AlignToRight(removeWidth);
                    if (ImGui::SmallButton("消す")) {
                        removeLast = true;
                    }
                }
                if (open) {
                    ImGui::PushID("pick");
                    Row("材質", "この枠で使う .terrainmat（Project から選ぶ）");
                    slotsChanged |= InspectorRenderer::DrawAssetPathPicker(AssetType::TerrainMaterial, slots[static_cast<size_t>(i)]);
                    ImGui::PopID();
                    if (!slotsChanged && !slots[static_cast<size_t>(i)].empty() && static_cast<size_t>(i) < materials.size()) {
                        TerrainMaterial edited = materials[static_cast<size_t>(i)];
                        if (DrawMaterialBody(edited)) {
                            terrain.SetSurfaceMaterial(static_cast<size_t>(i), edited, ImGui::IsAnyItemActive());
                            changed = true;
                        }
                    }
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }
            if (removeLast && !slots.empty()) {
                slots.pop_back();
                slotsChanged = true;
            }

            const float buttonsWidth = UI::Bar::ButtonWidth(kAddSlotLabel) + UI::Bar::ButtonWidth(kCreateMaterialLabel)
                + ImGui::GetStyle().ItemSpacing.x;
            InspectorLayout::AlignToRight(buttonsWidth);
            ImGui::BeginDisabled(slots.size() >= TerrainSurfaceMaps::kMaxMaterials);
            if (UI::Bar::Button(kAddSlotLabel, false, "空きの枠を足す（材質は欄で選ぶ）")) {
                slots.emplace_back();
                slotsChanged = true;
            }
            ImGui::SameLine();
            if (UI::Bar::Button(kCreateMaterialLabel, false, "Assets/Terrain/Materials に新しい .terrainmat を作り、枠に足す")) {
                changed = CreateMaterial(terrain) || changed;
            }
            ImGui::EndDisabled();

            if (slotsChanged) {
                terrain.OnSurfaceEdited(false, true);
            }
            return changed || slotsChanged;
        }

        /// @brief 規則の条件 1 つの欄（使うか・範囲・ぼかし）
        bool RangeRows(const char* label, TerrainSurfaceRange& range, float speed, float min, float max, const char* format,
                       const char* tooltip)
        {
            bool changed = false;
            ImGui::PushID(label);
            Row(label, tooltip);
            changed |= ImGui::Checkbox("##enabled", &range.enabled);
            ImGui::SameLine();
            ImGui::BeginDisabled(!range.enabled);
            float values[2] = { range.min, range.max };
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::DragFloat2("##range", values, speed, min, max, format, ImGuiSliderFlags_AlwaysClamp)) {
                range.min = values[0];
                range.max = (std::max)(values[0], values[1]);
                changed = true;
            }
            ImGui::EndDisabled();
            if (range.enabled) {
                changed |= DragFloatRow("ぼかし", range.feather, speed, 0.0f, max - min, format, "範囲の外へ、この幅で 0 へ落とす");
            }
            ImGui::PopID();
            return changed;
        }

        bool DrawRuleBody(const std::vector<std::string>& slots, TerrainSurfaceRule& rule)
        {
            bool changed = false;
            ImGui::PushID("name");
            Row("名前");
            changed |= UI::InputStringWithHint("##value", "（名前なし）", rule.name);
            ImGui::PopID();
            ImGui::PushID("material");
            Row("材質", "条件に合う所に重ねる材質の枠");
            changed |= SlotCombo("##value", slots, rule.material);
            ImGui::PopID();
            changed |= DragFloatRow("強さ", rule.strength, 0.01f, 0.0f, 1.0f, "%.2f", "条件に合う所へ重ねる割合");
            changed |= RangeRows("傾き", rule.slope, 0.2f, 0.0f, 90.0f, "%.1f°", "斜面の傾き [度] がこの範囲の所");
            changed |= RangeRows("高さ", rule.height, 0.2f, -4000.0f, 4000.0f, "%.1f m", "オブジェクトの位置の Y からの高さがこの範囲の所");
            changed |= RangeRows("凹み", rule.concavity, 0.05f, -100.0f, 100.0f, "%.2f m",
                "周りの平均より低い分 [m] がこの範囲の所（谷・くぼみは正、尾根は負）");
            ImGui::PushID("noise");
            Row("まだら", "ノイズの模様で、ところどころだけに重ねる");
            changed |= ImGui::Checkbox("##value", &rule.noise);
            ImGui::PopID();
            if (rule.noise) {
                changed |= DragFloatRow("模様の大きさ", rule.noiseScale, 0.1f, 0.5f, 10000.0f, "%.1f m");
                changed |= DragFloatRow("残す割合", rule.noiseCoverage, 0.005f, 0.0f, 1.0f, "%.3f", "模様のうち重ねる所の割合");
                changed |= DragFloatRow("縁のぼかし", rule.noiseFeather, 0.005f, 0.0f, 1.0f, "%.3f");
                changed |= DragIntRow("乱数の種", rule.noiseSeed, 1.0f, INT32_MIN, INT32_MAX);
            }
            return changed;
        }

        bool DrawRules(TerrainComponent& terrain)
        {
            const std::vector<std::string>& slots = terrain.EditSurfaceMaterials();
            std::vector<TerrainSurfaceRule>& rules = terrain.EditSurfaceRules();
            bool changed = false;
            int removeAt = -1;
            int moveUp = -1;
            int moveDown = -1;
            const float buttonsWidth = ImGui::CalcTextSize("上下消す").x + ImGui::GetStyle().FramePadding.x * 6.0f
                + ImGui::GetStyle().ItemSpacing.x * 2.0f;
            for (int i = 0; i < static_cast<int>(rules.size()); ++i) {
                TerrainSurfaceRule& rule = rules[static_cast<size_t>(i)];
                ImGui::PushID(i);
                changed |= ImGui::Checkbox("##enabled", &rule.enabled);
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("外すと、この規則を重ねない");
                }
                ImGui::SameLine();
                const std::string material = SlotName(slots, rule.material);
                const bool open = ImGui::TreeNodeEx("##rule", ImGuiTreeNodeFlags_AllowOverlap, "%d. %s（%s）", i + 1,
                    rule.name.empty() ? "規則" : rule.name.c_str(), material.c_str());
                ImGui::SameLine();
                InspectorLayout::AlignToRight(buttonsWidth);
                ImGui::BeginDisabled(i == 0);
                if (ImGui::SmallButton("上")) {
                    moveUp = i;
                }
                ImGui::EndDisabled();
                ImGui::SameLine();
                ImGui::BeginDisabled(i == static_cast<int>(rules.size()) - 1);
                if (ImGui::SmallButton("下")) {
                    moveDown = i;
                }
                ImGui::EndDisabled();
                ImGui::SameLine();
                if (ImGui::SmallButton("消す")) {
                    removeAt = i;
                }
                if (open) {
                    changed |= DrawRuleBody(slots, rule);
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }
            if (moveUp > 0) {
                std::swap(rules[static_cast<size_t>(moveUp)], rules[static_cast<size_t>(moveUp) - 1]);
                changed = true;
            } else if (moveDown >= 0) {
                std::swap(rules[static_cast<size_t>(moveDown)], rules[static_cast<size_t>(moveDown) + 1]);
                changed = true;
            } else if (removeAt >= 0) {
                rules.erase(rules.begin() + removeAt);
                changed = true;
            }

            InspectorLayout::AlignToRight(UI::Bar::ButtonWidth(kAddRuleLabel));
            if (UI::Bar::Button(kAddRuleLabel, false, "いちばん下に規則を足す（急な斜面に枠 2 の材質）")) {
                TerrainSurfaceRule rule;
                rule.material = (std::min)(1, (std::max)(static_cast<int32_t>(slots.size()) - 1, 0));
                rule.slope.enabled = true;
                rules.push_back(rule);
                changed = true;
            }
            return changed;
        }

        bool DrawPaint(TerrainComponent& terrain)
        {
            BrushTool& tool = BrushTool::Get();
            tool.EnsureRegistered();
            const std::vector<std::string>& slots = terrain.EditSurfaceMaterials();
            Row("ブラシ", "選んでシーンビューを左ドラッグすると、材質を塗る。もう一度押すと外す");
            if (UI::Bar::Button(kPaintLabel, tool.paintSelected, "規則で決まった材質の上から、選んだ材質を塗る（Shift で塗った分を消す）")) {
                tool.paintSelected = !tool.paintSelected;
                if (tool.paintSelected) {
                    tool.brush.tool = TerrainBrushTool::None;
                    tool.grassSelected = false;
                }
            }
            ImGui::SameLine();
            ImGui::Checkbox("消す", &tool.paintErase);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("塗った分を消すブラシにする（規則で決まった材質に戻る）");
            }
            ImGui::PushID("paintMaterial");
            Row("塗る材質");
            SlotCombo("##value", slots, tool.paintMaterial);
            ImGui::PopID();
            ImGui::PushID("paint");
            DragFloatRow("半径", tool.paintRadius, 0.1f, 0.5f, 1000.0f, "%.1f m");
            DragFloatRow("ブラシの強さ", tool.paintStrength, 0.005f, 0.0f, 1.0f, "%.3f", "1 で 0.2 秒ほどで塗りきる");
            ImGui::PopID();
            if (tool.paintSelected) {
                InspectorLayout::Hint("シーンビューで左ドラッグで塗る（Shift を押している間は消す）。1 回のドラッグを Ctrl+Z で戻せる。");
            }

            bool changed = false;
            if (terrain.HasSurfacePaint()) {
                InspectorLayout::AlignToRight(UI::Bar::ButtonWidth(kClearPaintLabel));
                if (UI::Bar::Button(kClearPaintLabel, false, "塗った材質を全部消し、規則だけの地表へ戻す")) {
                    const TerrainComponent::SampleRect rect = terrain.GetWholeRect();
                    TerrainComponent::PaintPatch before = terrain.CapturePaintPatch(rect);
                    TerrainComponent::PaintPatch cleared{ before.resolution, rect, std::vector<uint16_t>(before.values.size(), 0), before.grass };
                    terrain.RestorePaintPatch(cleared);
                    BrushTool::PushPaintUndo(terrain, std::move(before), "地形の塗った材質を消す");
                    changed = true;
                }
            }
            return changed;
        }

        bool DrawGrassCut(TerrainComponent& terrain)
        {
            BrushTool& tool = BrushTool::Get();
            tool.EnsureRegistered();
            ImGui::PushID("grassCut");
            Row("草のブラシ", "選んでシーンビューを左ドラッグすると、草を刈る。もう一度押すと外す");
            if (UI::Bar::Button(kGrassCutLabel, tool.grassSelected, "材質で決まった草を、塗った所だけ減らす（Shift で刈った分を戻す）")) {
                tool.grassSelected = !tool.grassSelected;
                if (tool.grassSelected) {
                    tool.brush.tool = TerrainBrushTool::None;
                    tool.paintSelected = false;
                }
            }
            ImGui::SameLine();
            ImGui::Checkbox("戻す", &tool.grassRestore);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("刈った分を戻すブラシにする（材質で決まった草に戻る）");
            }
            DragFloatRow("半径", tool.grassRadius, 0.1f, 0.5f, 1000.0f, "%.1f m");
            DragFloatRow("ブラシの強さ", tool.grassStrength, 0.005f, 0.0f, 1.0f, "%.3f", "1 で 0.2 秒ほどで刈りきる");
            if (tool.grassSelected) {
                InspectorLayout::Hint("シーンビューで左ドラッグで刈る（Shift を押している間は戻す）。1 回のドラッグを Ctrl+Z で戻せる。");
            }

            bool changed = false;
            if (terrain.HasGrassCut()) {
                InspectorLayout::AlignToRight(UI::Bar::ButtonWidth(kClearGrassCutLabel));
                if (UI::Bar::Button(kClearGrassCutLabel, false, "刈った草を全部戻し、材質で決まった草にする")) {
                    const TerrainComponent::SampleRect rect = terrain.GetWholeRect();
                    TerrainComponent::PaintPatch before = terrain.CapturePaintPatch(rect);
                    TerrainComponent::PaintPatch cleared{ before.resolution, rect, before.values, std::vector<uint8_t>(before.grass.size(), 0) };
                    terrain.RestorePaintPatch(cleared);
                    BrushTool::PushPaintUndo(terrain, std::move(before), "地形の刈った草を戻す");
                    changed = true;
                }
            }
            ImGui::PopID();
            return changed;
        }

        /// @brief 地表の設定と材質の中身を、Undo の状態として書き出す
        void SaveSurfaceState(const TerrainComponent& terrain, json& state)
        {
            terrain.SaveSurfaceToJson(state);
            json data = json::array();
            for (const TerrainMaterial& material : terrain.GetSurfaceMaterials()) {
                data.push_back(material.ToJson());
            }
            state["materialData"] = std::move(data);
        }

        /// @brief Undo の状態へ戻す（材質のファイルを書き戻してから読み直す）
        void LoadSurfaceState(TerrainComponent& terrain, const json& state)
        {
            const auto paths = state.find("materials");
            const auto data = state.find("materialData");
            if (paths != state.end() && paths->is_array() && data != state.end() && data->is_array()) {
                for (size_t i = 0; i < paths->size() && i < data->size(); ++i) {
                    const json& path = (*paths)[i];
                    if (!path.is_string() || path.get<std::string>().empty()) {
                        continue;
                    }
                    const TerrainMaterial material = TerrainMaterial::FromJson((*data)[i]);
                    TerrainMaterial current;
                    if (!TerrainMaterial::Load(path.get<std::string>(), current) || current.ToJson() != material.ToJson()) {
                        material.Save(path.get<std::string>());
                    }
                }
            }
            terrain.LoadSurfaceFromJson(state);
        }

        bool DrawSurface(TerrainComponent& terrain)
        {
            bool changed = false;
            changed |= DragFloatRow("凹みを測る半径", terrain.EditConcavityRadius(), 0.1f, 0.5f, 256.0f, "%.1f m",
                "規則の「凹み」は、この半径の中の平均の高さとの差。凹みの暗さにも使う");
            if (changed) {
                terrain.OnSurfaceEdited(ImGui::IsAnyItemActive(), false);
            }
            ImGui::SeparatorText("材質の枠");
            changed = DrawMaterialSlots(terrain) || changed;
            ImGui::SeparatorText("規則");
            InspectorLayout::Hint("枠 1 の材質から始め、上から順に重ねる。塗った材質は最後に重ねる。");
            if (DrawRules(terrain)) {
                terrain.OnSurfaceEdited(ImGui::IsAnyItemActive(), false);
                changed = true;
            }
            return changed;
        }
    }

    bool Draw(TerrainComponent& terrain, const InspectorRenderer::DrawContext& context)
    {
        const Reflection::TypeDescriptor* const type = terrain.GetTypeDescriptor();
        void* const instance = terrain.GetReflectionInstance();
        if (!type || !instance) {
            return false;
        }

        bool changed = InspectorRenderer::DrawProperties(*type, instance, context, { "asset" });
        if (!terrain.GetAsset().IsSet()) {
            InspectorLayout::AlignToRight(UI::Bar::ButtonWidth(kCreateLabel));
            if (UI::Bar::Button(kCreateLabel, false, "今の設定で Assets/Terrain に .terrain と .terraindata を作り、それを指す")) {
                changed = CreateAsset(terrain, context) || changed;
            }
            InspectorLayout::Hint("資産を作るまでは、高さを開くたびに作り直し、書き出したゲームには地形が出ない。");
        }

        if (InspectorLayout::Foldout("大きさ", true)) {
            changed = InspectorRenderer::DrawProperties(*type, instance, context,
                { "resolutionIndex", "spacing", "sizeMeters", "minHeight", "heightRange" }) || changed;
        }
        if (InspectorLayout::Foldout("層", true)) {
            InspectorLayout::Hint("下から順に重ねる。浸食は欄から手を離してから回す。");
            changed = ComponentInspectors::DrawWithJsonUndo<TerrainComponent>(terrain,
                [](const TerrainComponent& target, json& state) { target.SaveLayersToJson(state); },
                [](TerrainComponent& target, const json& state) { target.LoadLayersFromJson(state); },
                [](TerrainComponent& target) { return DrawLayers(target); }) || changed;
        }
        if (InspectorLayout::Foldout("ブラシ", true)) {
            changed = DrawBrush(terrain) || changed;
        }
        if (InspectorLayout::Foldout("地表", true)) {
            changed = ComponentInspectors::DrawWithJsonUndo<TerrainComponent>(terrain,
                [](const TerrainComponent& target, json& state) { SaveSurfaceState(target, state); },
                [](TerrainComponent& target, const json& state) { LoadSurfaceState(target, state); },
                [](TerrainComponent& target) { return DrawSurface(target); }) || changed;
            ImGui::SeparatorText("材質を塗る");
            changed = DrawPaint(terrain) || changed;
            ImGui::SeparatorText("草を刈る");
            changed = DrawGrassCut(terrain) || changed;
        }

        // 欄から手を離したら、区画のモデルと資産へ移す
        if (terrain.HasPendingEdits() && !ImGui::IsAnyItemActive()) {
            terrain.CommitEdits();
        }

        InspectorLayout::Hint(std::format("区画のモデル {} 個・三角形 {}（影・水の映り込み・当たりに使う形。画面には描かない）",
            terrain.GetChunkCount(), terrain.GetChunkTriangleCount()).c_str());
        InspectorLayout::AlignToRight(UI::Bar::ButtonWidth(kRebuildLabel));
        if (UI::Bar::Button(kRebuildLabel, false, "今の設定から高さを作り直し、区画のモデルと資産を書き直す")) {
            terrain.Rebuild();
        }

        Scene* const scene = FindScene(terrain);
        GroundFeature* const ground = scene ? scene->GetFeature<GroundFeature>() : nullptr;
        if (ground && !ground->IsSuppressed()) {
            InspectorLayout::Hint("既定の床が地形と重なっている。切ると、このシーンでは床を作らない（シーンを保存すると残る）。");
            InspectorLayout::AlignToRight(UI::Bar::ButtonWidth(kGroundLabel));
            if (UI::Bar::Button(kGroundLabel, false, "このシーンの既定の床を消し、次に開いたときも作らない")) {
                ground->SetSuppressed(true);
                if (SceneDebugEditor* const editor = Editor::SceneAccess::SceneEditor()) {
                    editor->MarkSceneDirty();
                }
            }
        }
        return changed;
    }
}

#endif
