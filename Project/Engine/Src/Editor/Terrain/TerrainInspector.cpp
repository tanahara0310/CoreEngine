#include "pch.h"
#ifdef CORE_EDITOR
#include "TerrainInspector.h"

#include "Editor/ImGui/ImGuiAll.h"
#include "Editor/ImGui/Widgets/EditorBars.h"
#include "Editor/Inspector/InspectorLayout.h"
#include "Editor/Inspector/InspectorRenderer.h"
#include "Editor/Scene/EditorSceneAccess.h"
#include "Editor/Scene/SceneDebugEditor.h"
#include "EngineSystem/EngineSystem.h"
#include "GameObject/GameObject.h"
#include "Graphics/Asset/AssetDatabase.h"
#include "Graphics/Asset/AssetRef.h"
#include "Graphics/Terrain/TerrainComponent.h"
#include "Reflection/PropertySerializer.h"
#include "Scene/Feature/GroundFeature.h"
#include "Scene/Scene.h"
#include "Scene/SceneManager.h"
#include "Utility/JsonManager/JsonManager.h"
#include "Utility/Path/ProjectPaths.h"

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
        if (InspectorLayout::Foldout("ノイズ", true)) {
            changed = InspectorRenderer::DrawProperties(*type, instance, context,
                { "noiseType", "fractalType", "noiseScale", "amplitude", "baseHeight", "octaves", "lacunarity", "gain", "seed" }) || changed;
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
