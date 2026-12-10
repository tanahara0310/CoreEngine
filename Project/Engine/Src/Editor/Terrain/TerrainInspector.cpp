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
                if (!terrain || brush.tool == TerrainBrushTool::None || !context.camera || context.size.x <= 0.0f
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
                    DrawCircle(*terrain, hit);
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
                    terrain->BeginBrushStroke();
                    stroking_ = terrain->IsBrushStroking();
                    strokingObject_ = terrain->GetOwner()->GetObjectId();
                    flattenHeight_ = hit.y;
                }
                if (!stroking_) {
                    return;
                }
                if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                    if (onTerrain) {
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
                TerrainComponent::BrushPatch before = terrain.EndBrushStroke();
                if (!before.rect.valid) {
                    return;
                }
                PushBrushUndo(terrain, std::move(before), std::string("地形を") + kBrushNames[static_cast<int>(brush.tool) - 1]);
            }

            void DrawCircle(const TerrainComponent& terrain, const Vector3& center) const
            {
                constexpr int kSegments = 64;
                Vector3 points[kSegments];
                for (int i = 0; i < kSegments; ++i) {
                    const float angle = static_cast<float>(i) * (6.2831853f / kSegments);
                    const float x = center.x + std::cos(angle) * brush.radius;
                    const float z = center.z + std::sin(angle) * brush.radius;
                    points[i] = Vector3{ x, terrain.GetHeight(x, z) + 0.05f, z };
                }
                SceneOverlay::Polyline(points, kSegments, true, IM_COL32(255, 236, 160, 230), 2.0f);
                SceneOverlay::Dot(center, 5.0f, IM_COL32(255, 236, 160, 230));
            }

            ScopedRegistration registration_;
            ObjectId strokingObject_{};
            float flattenHeight_ = 0.0f;
            bool stroking_ = false;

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
