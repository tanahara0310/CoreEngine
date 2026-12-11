#include "pch.h"
#ifdef CORE_EDITOR
#include "ScatterInspector.h"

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
#include "Editor/Scene/SceneViewTools.h"
#include "GameObject/GameObject.h"
#include "GameObject/GameObjectManager.h"
#include "Graphics/Asset/AssetDatabase.h"
#include "Graphics/Asset/AssetRef.h"
#include "Graphics/Scatter/ScatterComponent.h"
#include "Graphics/Terrain/TerrainComponent.h"
#include "Reflection/PropertySerializer.h"
#include "Utility/JsonManager/JsonManager.h"
#include "Utility/Logger/Logger.h"
#include "Utility/Path/ProjectPaths.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <memory>
#include <string>
#include <utility>

namespace CoreEngine::Editor::ScatterInspector
{
    namespace
    {
        constexpr const char* kAddTypeLabel = "種類を足す";
        constexpr const char* kAddModelLabel = "モデルを足す";
        constexpr const char* kRegenerateLabel = "置き直す";
        constexpr const char* kCreateLabel = "資産を作る";
        constexpr const char* kAssetFolder = "Application/Assets/Scatter";

        using InspectorLayout::DragFloatRow;
        using InspectorLayout::DragIntRow;
        using InspectorLayout::LabelRow;
        using InspectorLayout::RangeRows;

        std::string ToFileName(std::string name)
        {
            for (char& c : name) {
                if (c == '\\' || c == '/' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') {
                    c = '_';
                }
            }
            return name.empty() ? std::string("Scatter") : name;
        }

        /// @brief パスのファイル名から拡張子を除いた部分
        std::string FileStem(const std::string& path)
        {
            const size_t slash = path.find_last_of("/\\");
            std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
            const size_t dot = name.find_last_of('.');
            return dot == std::string::npos ? name : name.substr(0, dot);
        }

        std::string SlotName(const std::vector<std::string>& slots, int32_t index)
        {
            if (index < 0 || index >= static_cast<int32_t>(slots.size())) {
                return std::format("{}. （地形に無い枠）", index + 1);
            }
            const std::string& path = slots[static_cast<size_t>(index)];
            return std::format("{}. {}", index + 1, path.empty() ? std::string("（空き）") : FileStem(path));
        }

        /// @brief 今の設定で資産を作り、それを指す
        bool CreateAsset(ScatterComponent& scatter, const InspectorRenderer::DrawContext& context)
        {
            const GameObject* const owner = scatter.GetOwner();
            const std::string baseName = ToFileName(owner ? owner->GetName() : std::string());
            std::string path = std::format("{}/{}.scatter", kAssetFolder, baseName);
            for (int n = 2; JsonManager::GetInstance().FileExists(path); ++n) {
                path = std::format("{}/{}_{}.scatter", kAssetFolder, baseName, n);
            }
            if (!scatter.CreateAsset(path)) {
                return false;
            }
            const AssetInfo* const info = AssetDatabase::GetInstance().ImportAsset(ProjectPaths::Resolve(path));
            if (!info) {
                return false;
            }
            const json values = { { "asset",
                Reflection::PropertySerializer::AssetRefToJson(Reflection::AssetRefValue{ info->guid, ToAssetPath(*info) }) } };
            return InspectorRenderer::Assign(*scatter.GetTypeDescriptor(), scatter.GetReflectionInstance(), values, context,
                "大量配置の資産を作って指す");
        }

        /// @brief 置く場所の規則（地形の地表の規則と同じ作り）
        bool DrawRules(ScatterType& type, const TerrainComponent* terrain)
        {
            bool changed = false;
            changed |= RangeRows("傾き", type.slope.enabled, type.slope.min, type.slope.max, type.slope.feather, 0.2f, 0.0f, 90.0f,
                "%.1f°", "斜面の傾き [度] がこの範囲の所に置く");
            changed |= RangeRows("高さ", type.height.enabled, type.height.min, type.height.max, type.height.feather, 0.2f, -4000.0f,
                4000.0f, "%.1f m", "オブジェクトの位置の Y からの高さがこの範囲の所に置く");
            changed |= RangeRows("凹み", type.concavity.enabled, type.concavity.min, type.concavity.max, type.concavity.feather,
                0.05f, -100.0f, 100.0f, "%.2f m", "周りの平均より低い分 [m] がこの範囲の所に置く（谷・くぼみは正、尾根は負）");

            ImGui::PushID("material");
            LabelRow("材質", "重みを見る地形の材質の枠");
            static const std::vector<std::string> kNoSlots;
            const std::vector<std::string>& slots = terrain ? terrain->GetSettings().materials : kNoSlots;
            if (ImGui::BeginCombo("##value", SlotName(slots, type.material).c_str())) {
                const int32_t count = (std::max)(static_cast<int32_t>(slots.size()), type.material + 1);
                for (int32_t i = 0; i < count; ++i) {
                    if (ImGui::Selectable(SlotName(slots, i).c_str(), i == type.material)) {
                        type.material = i;
                        changed = true;
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::PopID();
            changed |= RangeRows("材質の重み", type.materialWeight.enabled, type.materialWeight.min, type.materialWeight.max,
                type.materialWeight.feather, 0.01f, 0.0f, 1.0f, "%.2f", "その材質の重み（0〜1）がこの範囲の所に置く");

            ImGui::PushID("noise");
            LabelRow("まだら", "ノイズの模様で、ところどころだけに置く");
            changed |= ImGui::Checkbox("##value", &type.noise);
            ImGui::PopID();
            if (type.noise) {
                changed |= DragFloatRow("模様の大きさ", type.noiseScale, 0.1f, 0.5f, 10000.0f, "%.1f m");
                changed |= DragFloatRow("残す割合", type.noiseCoverage, 0.005f, 0.0f, 1.0f, "%.3f", "模様のうち置く所の割合");
                changed |= DragFloatRow("縁のぼかし", type.noiseFeather, 0.005f, 0.0f, 1.0f, "%.3f");
                changed |= DragIntRow("模様の種", type.noiseSeed, 1.0f, INT32_MIN, INT32_MAX);
            }
            return changed;
        }

        /// @brief 置き方（大きさ・向き・沈め方）
        bool DrawPose(ScatterType& type)
        {
            bool changed = false;
            changed |= DragFloatRow("端の大きさ", type.edgeScale, 0.01f, 0.0f, 1.0f, "%.2f",
                "規則の端（置く確からしさが低い所）での大きさの倍率。1 なら端でも小さくしない");
            changed |= DragFloatRow("斜面に沿わせる", type.alignToSlope, 0.01f, 0.0f, 1.0f, "%.2f",
                "0 で真上を向け、1 で地面の傾きに沿わせる");
            changed |= DragFloatRow("ばらつく傾き", type.tilt, 0.1f, 0.0f, 90.0f, "%.1f°", "乱数で傾ける最大の角度");
            changed |= DragFloatRow("沈める深さ", type.sink, 0.01f, -100.0f, 100.0f, "%.2f m", "根元を地面へ沈める深さ");
            return changed;
        }

        /// @brief 種類のモデルの一覧（パスの欄に Project のモデルを落とせる）
        bool DrawModels(ScatterType& type)
        {
            bool changed = false;
            int removeAt = -1;
            for (int i = 0; i < static_cast<int>(type.models.size()); ++i) {
                ImGui::PushID(i);
                LabelRow(i == 0 ? "モデル" : "", "置くモデル（Project のモデルを落としてもよい）。複数なら同じ割合で選ぶ");
                const float removeWidth = ImGui::CalcTextSize("消す").x + ImGui::GetStyle().FramePadding.x * 2.0f;
                ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - removeWidth - ImGui::GetStyle().ItemSpacing.x);
                std::string path = type.models[static_cast<size_t>(i)];
                if (UI::InputStringWithHint("##path", "Application/Assets/…gltf", path, ImGuiInputTextFlags_EnterReturnsTrue)) {
                    type.models[static_cast<size_t>(i)] = path;
                    changed = true;
                }
                if (ImGui::BeginDragDropTarget()) {
                    if (const auto fileName = UI::AcceptPayload<std::string>("MODEL_FILE")) {
                        if (const AssetInfo* const dropped = FindAssetInfo(*fileName, AssetType::Model)) {
                            type.models[static_cast<size_t>(i)] = ToAssetPath(*dropped);
                            changed = true;
                        }
                    }
                    ImGui::EndDragDropTarget();
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("消す")) {
                    removeAt = i;
                }
                ImGui::PopID();
            }
            if (removeAt >= 0) {
                type.models.erase(type.models.begin() + removeAt);
                changed = true;
            }
            if (type.models.size() < ScatterType::kMaxModels) {
                InspectorLayout::AlignToRight(UI::Bar::ButtonWidth(kAddModelLabel));
                if (UI::Bar::Button(kAddModelLabel, false, "モデルの欄を 1 つ足す")) {
                    type.models.emplace_back();
                    changed = true;
                }
            }
            return changed;
        }

        bool DrawTypeBody(ScatterType& type, const TerrainComponent* terrain)
        {
            bool changed = false;
            ImGui::PushID("name");
            LabelRow("名前");
            changed |= UI::InputStringWithHint("##value", "岩・木など", type.name);
            ImGui::PopID();
            changed |= DrawModels(type);
            changed |= DragFloatRow("密度", type.density, 0.05f, 0.0f, 100.0f / (type.spacing * type.spacing), "%.2f 個 / 100m²",
                "100m² あたりの数。間隔の格子に 1 つずつより多くは置けない");
            changed |= DragFloatRow("間隔", type.spacing, 0.05f, 0.1f, 1000.0f, "%.2f m",
                "置く格子の間隔。個体どうしはおおむねこれより離れる");
            changed |= DragFloatRow("大きさの下限", type.scaleMin, 0.01f, 0.01f, 100.0f, "%.2f");
            changed |= DragFloatRow("大きさの上限", type.scaleMax, 0.01f, 0.01f, 100.0f, "%.2f");
            int32_t seed = static_cast<int32_t>(type.seed);
            if (DragIntRow("乱数の種", seed, 1.0f, 0, 1'000'000, "変えると置く場所・向き・大きさが変わる")) {
                type.seed = static_cast<uint32_t>(seed);
                changed = true;
            }
            if (ImGui::TreeNodeEx("置く場所", ImGuiTreeNodeFlags_DefaultOpen)) {
                changed |= DrawRules(type, terrain);
                ImGui::TreePop();
            }
            if (ImGui::TreeNodeEx("置き方", ImGuiTreeNodeFlags_DefaultOpen)) {
                changed |= DrawPose(type);
                ImGui::TreePop();
            }
            if (ImGui::TreeNodeEx("遠く", ImGuiTreeNodeFlags_DefaultOpen)) {
                changed |= DragFloatRow("描く距離", type.drawDistance, 1.0f, 0.0f, 100000.0f, type.drawDistance > 0.0f ? "%.0f m" : "限り無し",
                    "これより遠い個体は描かない（個体ごとに 0.6〜1.4 倍ずらす）。0 なら限り無く描く");
                changed |= DragFloatRow("LOD1 にする大きさ", type.lod1ScreenSize, 0.05f, 0.0f, 100.0f, "%.1f %%",
                    "画面の大きさ（外接球の直径が画面の高さに占める割合）がこれより小さいと LOD1 で描く。モデルに LOD があるときだけ効く");
                changed |= DragFloatRow("LOD2 にする大きさ", type.lod2ScreenSize, 0.05f, 0.0f, 100.0f, "%.1f %%",
                    "画面の大きさがこれより小さいと LOD2 で描く");
                changed |= DragFloatRow("画面の大きさの下限", type.minScreenSize, 0.01f, 0.0f, 100.0f, "%.2f %%",
                    "外接球の直径が画面の高さのこの割合より小さく見える個体は描かない（個体ごとにずらす）。0 なら消さない");
                ImGui::TreePop();
            }
            if (ImGui::TreeNodeEx("影と当たり", ImGuiTreeNodeFlags_DefaultOpen)) {
                ImGui::PushID("castShadow");
                LabelRow("影を落とす", "カメラから r.Scatter.RT.Distance（既定 150m）の内の個体を、レイトレーシングの影と映り込みに載せる");
                changed |= ImGui::Checkbox("##value", &type.castShadow);
                ImGui::PopID();
                ImGui::PushID("collision");
                LabelRow("当たり", "128m の区画ごとに 1 つの三角形の集まりへ束ねて当てる。カプセルは幹（下の方の太さ）に、箱はモデルの外接箱に合わせる。"
                    "形のままはいちばん簡単な LOD を 1 個 512 枚まで減らして使う");
                ImGui::SetNextItemWidth(-FLT_MIN);
                changed |= InspectorLayout::EnumCombo("##value", type.collision, kScatterCollisionNames);
                ImGui::PopID();
                changed |= DragFloatRow("下の草を刈る半径", type.clearGrassRadius, 0.05f, 0.0f, 100.0f,
                    type.clearGrassRadius > 0.0f ? "%.2f m" : "刈らない", "大きさ 1 のときの半径。同じオブジェクトの地形の草を、この円の中だけ生やさない");
                ImGui::TreePop();
            }
            return changed;
        }

        bool DrawTypes(ScatterComponent& scatter)
        {
            std::vector<ScatterType>& types = scatter.EditTypes();
            const TerrainComponent* const terrain = scatter.FindTerrain();
            bool changed = false;
            int removeAt = -1;
            int moveUp = -1;
            int moveDown = -1;
            const float buttonsWidth = ImGui::CalcTextSize("上下消す").x + ImGui::GetStyle().FramePadding.x * 6.0f
                + ImGui::GetStyle().ItemSpacing.x * 2.0f;
            for (int i = 0; i < static_cast<int>(types.size()); ++i) {
                ScatterType& type = types[static_cast<size_t>(i)];
                ImGui::PushID(i);
                changed |= ImGui::Checkbox("##enabled", &type.enabled);
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("外すと、この種類を置かない");
                }
                ImGui::SameLine();
                const bool open = ImGui::TreeNodeEx("##type", ImGuiTreeNodeFlags_AllowOverlap | ImGuiTreeNodeFlags_DefaultOpen,
                    "%d. %s", i + 1, type.name.empty() ? "（名前なし）" : type.name.c_str());
                ImGui::SameLine();
                InspectorLayout::AlignToRight(buttonsWidth);
                ImGui::BeginDisabled(i == 0);
                if (ImGui::SmallButton("上")) {
                    moveUp = i;
                }
                ImGui::EndDisabled();
                ImGui::SameLine();
                ImGui::BeginDisabled(i == static_cast<int>(types.size()) - 1);
                if (ImGui::SmallButton("下")) {
                    moveDown = i;
                }
                ImGui::EndDisabled();
                ImGui::SameLine();
                if (ImGui::SmallButton("消す")) {
                    removeAt = i;
                }
                if (open) {
                    changed |= DrawTypeBody(type, terrain);
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }

            if (moveUp > 0) {
                std::swap(types[static_cast<size_t>(moveUp)], types[static_cast<size_t>(moveUp) - 1]);
                changed = true;
            } else if (moveDown >= 0) {
                std::swap(types[static_cast<size_t>(moveDown)], types[static_cast<size_t>(moveDown) + 1]);
                changed = true;
            } else if (removeAt >= 0) {
                types.erase(types.begin() + removeAt);
                changed = true;
            }

            if (types.size() < ScatterComponent::kMaxTypes) {
                InspectorLayout::AlignToRight(UI::Bar::ButtonWidth(kAddTypeLabel));
                if (UI::Bar::Button(kAddTypeLabel, false, "種類を 1 つ足す")) {
                    ScatterType type;
                    type.name = std::format("種類 {}", types.size() + 1);
                    type.seed = static_cast<uint32_t>(types.size() + 1);
                    types.push_back(std::move(type));
                    changed = true;
                }
            }

            // 欄を動かしている間は置き直さず、手を離してから置き直す
            static bool pendingEdit = false;
            if (changed || (pendingEdit && !ImGui::IsAnyItemActive())) {
                if (ImGui::IsAnyItemActive()) {
                    pendingEdit = true;
                } else {
                    pendingEdit = false;
                    scatter.OnTypesEdited();
                }
            }
            return changed;
        }
    }

    namespace
    {
        constexpr const char* kPaintBrushLabel = "個体を置く";
        constexpr const char* kEraseBrushLabel = "個体を消す";

        /// @brief シーンビューで大量配置の個体を置く・消す道具
        class BrushTool
        {
        public:
            enum class Mode { None, Paint, Erase };

            Mode mode = Mode::None;
            int32_t paintType = 0;    ///< 置く種類
            int32_t eraseType = -1;   ///< 消す種類（負なら全部の種類）
            float radius = 6.0f;
            float density = 1.0f;     ///< 置くときに種類の密度にかける倍率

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

            /// @brief 筆を選ぶ（同じ筆をもう一度選ぶと外す）
            void Select(Mode selected)
            {
                mode = mode == selected ? Mode::None : selected;
                SceneViewTools::Get().UpdateBrushSelection(this, mode != Mode::None);
            }

        private:
            void Draw(const SceneViewContext& context)
            {
                ScatterComponent* scatter = nullptr;
                if (stroking_) {
                    GameObject* const object = context.objects ? context.objects->FindObject(strokingObject_) : nullptr;
                    scatter = object ? object->GetComponent<ScatterComponent>() : nullptr;
                } else if (context.selected && !context.selected->IsMarkedForDestroy()) {
                    scatter = context.selected->GetComponent<ScatterComponent>();
                }
                bool selected = mode != Mode::None;
                if (!SceneViewTools::Get().UpdateBrushSelection(this, selected) && selected) {
                    mode = Mode::None;
                    selected = false;
                }
                if (!scatter || !selected || !context.camera || context.size.x <= 0.0f || context.size.y <= 0.0f) {
                    if (scatter && stroking_) {
                        EndStroke(*scatter);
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
                const bool onGround = (context.hovered || stroking_) && Raycast(*scatter, ray, hit);
                const bool erase = mode == Mode::Erase || io.KeyShift;

                if (onGround) {
                    const ImU32 color = erase ? IM_COL32(255, 140, 120, 230) : IM_COL32(160, 236, 170, 230);
                    const TerrainComponent* const terrain = scatter->FindTerrain();
                    SceneOverlay::GroundCircle(hit, radius,
                        terrain ? std::function<float(float, float)>([terrain](float x, float z) { return terrain->GetHeight(x, z); })
                                : std::function<float(float, float)>(),
                        color, 2.0f);
                    SceneOverlay::Dot(hit, 5.0f, color);
                    SceneViewTools::Get().RequestMouse();
                }

                if (!stroking_ && onGround && context.hovered && !io.KeyAlt && !Gizmo::IsOver() && !Gizmo::IsUsing()
                    && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    stroking_ = true;
                    strokeCount_ = 0;
                    strokeErase_ = erase;
                    strokeBefore_ = scatter->CaptureEdits();
                    strokingObject_ = scatter->GetOwner()->GetObjectId();
                }
                if (!stroking_) {
                    return;
                }
                if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                    EndStroke(*scatter);
                    return;
                }
                if (!onGround) {
                    return;
                }
                if (erase) {
                    const int32_t type = mode == Mode::Erase ? eraseType : paintType;
                    strokeCount_ += scatter->EraseInstances(hit, radius, type);
                } else if (paintType >= 0) {
                    strokeCount_ += scatter->PaintInstances(static_cast<uint32_t>(paintType), hit, radius, density);
                }
            }

            /// @brief 地形（無ければオブジェクトの高さの水平な面）にレイを当てる
            static bool Raycast(const ScatterComponent& scatter, const ScenePicking::Ray& ray, Vector3& hit)
            {
                if (const TerrainComponent* const terrain = scatter.FindTerrain()) {
                    return terrain->Raycast(ray.origin, ray.direction, 100000.0f, hit);
                }
                const GameObject* const owner = scatter.GetOwner();
                if (!owner || std::abs(ray.direction.y) < 1e-6f) {
                    return false;
                }
                const float t = (owner->GetWorldPosition().y - ray.origin.y) / ray.direction.y;
                if (t <= 0.0f) {
                    return false;
                }
                hit = ray.origin + ray.direction * t;
                return true;
            }

            /// @brief 塗り終えたら当たりと草と記録を作り直し、1 回の塗りを 1 つの Undo にする
            void EndStroke(ScatterComponent& scatter)
            {
                stroking_ = false;
                if (strokeCount_ == 0) {
                    return;
                }
                scatter.FlushEdits();
                Logger::GetInstance().Infof(LogCategory::Graphics, "大量配置: 筆で {} 個を{}（手で置いた {}・手で消した {}）",
                    strokeCount_, strokeErase_ ? "消しました" : "置きました", scatter.GetManualCount(), scatter.GetExcludedCount());
                EditorCommandStack::Get().Push(std::make_unique<ComponentStateCommand<ScatterComponent, ScatterComponent::EditState>>(
                    strokeErase_ ? "大量配置を消す" : "大量配置を置く", scatter, std::move(strokeBefore_),
                    [](ScatterComponent& target) { return target.CaptureEdits(); },
                    [](ScatterComponent& target, const ScatterComponent::EditState& state) { target.RestoreEdits(state); }));
                strokeBefore_ = {};
            }

            ScopedRegistration registration_;
            ObjectId strokingObject_{};
            ScatterComponent::EditState strokeBefore_;
            size_t strokeCount_ = 0;
            bool stroking_ = false;
            bool strokeErase_ = false;
        };

        /// @brief 種類を選ぶ欄（allLabel を渡すと、負の値で全部の種類を選べる）
        void TypeCombo(const char* id, const std::vector<ScatterType>& types, int32_t& value, const char* allLabel)
        {
            const auto label = [&](int32_t index) {
                if (index < 0 || index >= static_cast<int32_t>(types.size())) {
                    return std::string(allLabel ? allLabel : "（無い種類）");
                }
                const ScatterType& type = types[static_cast<size_t>(index)];
                return std::format("{}. {}", index + 1, type.name.empty() ? std::string("（名前なし）") : type.name);
            };
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (!ImGui::BeginCombo(id, label(value).c_str())) {
                return;
            }
            if (allLabel && ImGui::Selectable(allLabel, value < 0)) {
                value = -1;
            }
            for (int32_t i = 0; i < static_cast<int32_t>(types.size()); ++i) {
                if (ImGui::Selectable(label(i).c_str(), value == i)) {
                    value = i;
                }
            }
            ImGui::EndCombo();
        }

        /// @brief 置く筆・消す筆
        void DrawBrush(ScatterComponent& scatter)
        {
            BrushTool& tool = BrushTool::Get();
            tool.EnsureRegistered();
            const std::vector<ScatterType>& types = scatter.GetTypes();
            LabelRow("筆", "選んでシーンビューを左ドラッグすると、個体を置く・消す。もう一度押すと外す");
            if (UI::Bar::Button(kPaintBrushLabel, tool.mode == BrushTool::Mode::Paint,
                    "選んだ種類を、密度に合わせて円の中に置く（Shift で同じ種類を消す）")) {
                tool.Select(BrushTool::Mode::Paint);
            }
            ImGui::SameLine();
            if (UI::Bar::Button(kEraseBrushLabel, tool.mode == BrushTool::Mode::Erase, "円の中の個体を消す")) {
                tool.Select(BrushTool::Mode::Erase);
            }
            tool.paintType = std::clamp(tool.paintType, 0, (std::max)(static_cast<int32_t>(types.size()) - 1, 0));
            tool.eraseType = (std::min)(tool.eraseType, static_cast<int32_t>(types.size()) - 1);
            LabelRow("置く種類");
            TypeCombo("##paintType", types, tool.paintType, nullptr);
            LabelRow("消す種類");
            TypeCombo("##eraseType", types, tool.eraseType, "すべての種類");
            ImGui::PushID("brush");
            DragFloatRow("半径", tool.radius, 0.1f, 0.5f, 500.0f, "%.1f m");
            DragFloatRow("密度の倍率", tool.density, 0.01f, 0.05f, 8.0f, "%.2f",
                "置くときに種類の密度にかける倍率（種類の間隔より近くには置かない）");
            ImGui::PopID();
            if (tool.mode != BrushTool::Mode::None) {
                InspectorLayout::Hint("シーンビューで左ドラッグで塗る（Alt を押している間は塗らない）。1 回のドラッグを Ctrl+Z で戻せる。");
            }
            if (scatter.GetAssetPath().empty()) {
                InspectorLayout::HelpBox("資産を作るまでは、筆で置いた・消した分を保存しない", InspectorLayout::Message::Warning);
            }
            if (scatter.GetManualCount() > 0 || scatter.GetExcludedCount() > 0) {
                InspectorLayout::InfoRow("筆で変えた数", "置いた %zu・消した %zu", scatter.GetManualCount(), scatter.GetExcludedCount());
            }
        }

        /// @brief 種類ごとの置いた数と、ゲームの画面で見えている数（LOD の段ごと）の表
        void DrawCounts(const ScatterComponent& scatter)
        {
            const std::vector<ScatterType>& types = scatter.GetTypes();
            const std::vector<uint32_t>& placed = scatter.GetPlacedCounts();
            const auto& visible = scatter.GetVisibleCounts();
            constexpr ImGuiTableFlags kFlags = ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV;
            if (!ImGui::BeginTable("##counts", 3 + ScatterComponent::kMaxLods, kFlags)) {
                return;
            }
            ImGui::TableSetupColumn("種類", ImGuiTableColumnFlags_WidthStretch, 2.0f);
            ImGui::TableSetupColumn("置いた", ImGuiTableColumnFlags_WidthStretch, 1.0f);
            ImGui::TableSetupColumn("見える", ImGuiTableColumnFlags_WidthStretch, 1.0f);
            for (uint32_t lod = 0; lod < ScatterComponent::kMaxLods; ++lod) {
                static const char* const kLodLabels[] = { "LOD0", "LOD1", "LOD2" };
                ImGui::TableSetupColumn(kLodLabels[lod], ImGuiTableColumnFlags_WidthStretch, 1.0f);
            }
            ImGui::TableHeadersRow();
            std::array<uint64_t, 2 + ScatterComponent::kMaxLods> totals{};
            const auto cell = [](uint64_t value) {
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(std::to_string(value).c_str());
            };
            for (size_t t = 0; t < types.size(); ++t) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(types[t].name.empty() ? "（名前なし）" : types[t].name.c_str());
                const uint64_t placedCount = t < placed.size() ? placed[t] : 0;
                cell(placedCount);
                totals[0] += placedCount;
                if (t < visible.size()) {
                    uint64_t sum = 0;
                    for (uint32_t count : visible[t]) {
                        sum += count;
                    }
                    cell(sum);
                    totals[1] += sum;
                    for (uint32_t lod = 0; lod < ScatterComponent::kMaxLods; ++lod) {
                        cell(visible[t][lod]);
                        totals[2 + lod] += visible[t][lod];
                    }
                } else {
                    for (uint32_t column = 0; column < 1 + ScatterComponent::kMaxLods; ++column) {
                        ImGui::TableNextColumn();
                        ImGui::TextDisabled("—");
                    }
                }
            }
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted("計");
            for (size_t column = 0; column < totals.size(); ++column) {
                if (column >= 1 && visible.empty()) {
                    ImGui::TableNextColumn();
                    ImGui::TextDisabled("—");
                } else {
                    cell(totals[column]);
                }
            }
            ImGui::EndTable();
            InspectorLayout::Hint("見える数はゲームの画面で描いた数（GPU が数えた数を数フレーム遅れで読む）。");
        }
    }

    bool Draw(ScatterComponent& scatter, const InspectorRenderer::DrawContext& context)
    {
        const Reflection::TypeDescriptor* const type = scatter.GetTypeDescriptor();
        void* const instance = scatter.GetReflectionInstance();
        if (!type || !instance) {
            return false;
        }

        bool changed = InspectorRenderer::DrawProperties(*type, instance, context, { "asset", "areaSize", "instanceCount" });
        if (scatter.GetAssetPath().empty()) {
            InspectorLayout::AlignToRight(UI::Bar::ButtonWidth(kCreateLabel));
            if (UI::Bar::Button(kCreateLabel, false, "今の設定で Assets/Scatter に .scatter と .scatterdata を作り、それを指す")) {
                changed = CreateAsset(scatter, context) || changed;
            }
            InspectorLayout::Hint("資産を作るまでは、開くたびに規則で置き直す。");
        }
        if (scatter.IsOnTerrain()) {
            InspectorLayout::Hint("同じオブジェクトの地形の上に置く（範囲は地形の大きさ）。");
        }
        if (InspectorLayout::Foldout("数", true)) {
            DrawCounts(scatter);
            if (scatter.GetCollisionChunkCount() > 0) {
                InspectorLayout::InfoRow("当たり", "%zu 区画・%zu 三角形", scatter.GetCollisionChunkCount(),
                    scatter.GetCollisionTriangleCount());
            }
        }
        if (InspectorLayout::Foldout("筆", true)) {
            DrawBrush(scatter);
        }
        if (InspectorLayout::Foldout("種類", true)) {
            changed = ComponentInspectors::DrawWithJsonUndo<ScatterComponent>(scatter,
                [](const ScatterComponent& target, json& state) { target.SaveTypesToJson(state); },
                [](ScatterComponent& target, const json& state) { target.LoadTypesFromJson(state); },
                [](ScatterComponent& target) { return DrawTypes(target); }) || changed;
        }
        for (const std::string& warning : scatter.GetWarnings()) {
            InspectorLayout::HelpBox(warning.c_str(), InspectorLayout::Message::Warning);
        }
        if (scatter.GetMissingModelCount() > 0) {
            InspectorLayout::HelpBox(std::format("読めないモデルが {} 個ある（その分は置かない）", scatter.GetMissingModelCount()).c_str(),
                InspectorLayout::Message::Warning);
        }
        InspectorLayout::AlignToRight(UI::Bar::ButtonWidth(kRegenerateLabel));
        if (UI::Bar::Button(kRegenerateLabel, false, "保存した記録を使わずに、今の規則で置き直す")) {
            scatter.Regenerate();
        }
        return changed;
    }
}

#endif
