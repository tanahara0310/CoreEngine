#include "pch.h"
#include "Editor/Inspector/ComponentInspectors.h"
#include "Editor/Inspector/EmissiveLightBuilder.h"

#ifdef CORE_EDITOR

#include "Collision/ColliderComponent.h"
#include "Editor/Inspector/ClothBodyInspector.h"
#include "Editor/Inspector/ClothInspector.h"
#include "Editor/Inspector/ColliderInspector.h"
#include "Editor/Inspector/ComponentJsonUndo.h"
#include "Editor/Inspector/RectTransformInspector.h"
#include "Editor/Inspector/ShaderMaterialInspector.h"
#include "Editor/Inspector/SpriteAnimatorInspector.h"
#include "Editor/Command/EditorCommandStack.h"
#include "Editor/ImGui/ImGuiAll.h"
#include "Editor/Scene/EditorSceneAccess.h"
#include "Editor/Scatter/ScatterInspector.h"
#include "Editor/Terrain/TerrainInspector.h"
#include "GameObject/Component/Core/ComponentFactory.h"
#include "GameObject/Component/Core/IRawSavedParameters.h"
#include "GameObject/Component/Core/MissingComponent.h"
#include "GameObject/Component/Render/MaterialComponent.h"
#include "GameObject/Component/Render/MeshRendererComponent.h"
#include "GameObject/Component/Render/SpriteAnimatorComponent.h"
#include "GameObject/Component/Render/SpriteRendererComponent.h"
#include "GameObject/Component/Render/Text3DRendererComponent.h"
#include "GameObject/GameObject.h"
#include "Editor/ImGui/ParticleSystemDebugUI.h"
#include "Particle/Gpu/GpuParticleSystemComponent.h"
#include "Particle/ParticleSystemComponent.h"
#include "Particle/Vfx/VisualEffectComponent.h"
#include "Editor/Vfx/VfxEditor.h"
#include "Graphics/Cloth/ClothBodyComponent.h"
#include "Graphics/Cloth/ClothComponent.h"
#include "Graphics/Light/LightManager.h"
#include "Graphics/Scatter/ScatterComponent.h"
#include "Graphics/Terrain/TerrainComponent.h"
#include "Reflection/TypeDescriptor.h"
#include "UI/UIImageComponent.h"

#include <cstdint>
#include <memory>
#include <unordered_map>
#include <utility>

namespace CoreEngine::Editor::ComponentInspectors
{
    namespace
    {
        /// @brief 登録した出し方と、その登録の番号（0 は外さない登録）
        struct Slot
        {
            Entry entry;
            uint64_t registration = 0;
        };

        /// @brief 型名 → 出し方
        std::unordered_map<std::string, Slot>& Entries()
        {
            static std::unordered_map<std::string, Slot> entries;
            return entries;
        }

        /// @brief 最後に振った登録の番号
        uint64_t& LastRegistration()
        {
            static uint64_t last = 0;
            return last;
        }

        /// @brief 登録した中身を描く関数と、その登録の番号
        struct CustomSlot
        {
            CustomDraw draw;
            uint64_t registration = 0;
        };

        /// @brief 型名 → 中身を描く関数
        std::unordered_map<std::string, CustomSlot>& CustomDraws()
        {
            static std::unordered_map<std::string, CustomSlot> draws;
            return draws;
        }

        /// @brief 型の出し方を外さない登録にする（エンジンの型用）
        void AddPermanent(const std::string& typeName, Entry entry)
        {
            Entries()[typeName] = Slot{ std::move(entry), 0 };
        }

        /// @brief 読み込めない型のコンポーネントの出し方（保存データをそのまま見せる）
        const Entry& MissingEntry()
        {
            static const Entry entry{
                .drawBody = [](IComponent& component) {
                    ImGui::TextWrapped("型「%s」が見つからないので、保存データをそのまま持っています。",
                        component.GetTypeName());
                    UI::Hint("スクリプトのコンパイルに失敗しているか、型の名前が変わったときに出ます。保存しても中身は消えません。");
                    const auto* const raw = dynamic_cast<const IRawSavedParameters*>(&component);
                    if (raw && !raw->GetRawParameters().empty()) {
                        UI::Separator();
                        ImGui::TextUnformatted(raw->GetRawParameters().dump(2).c_str());
                    }
                    return false;
                },
            };
            return entry;
        }

        /// @brief パーティクルのモジュールの欄を描き、編集が終わったら 1 回の Undo として積む
        template <class TSystem>
        bool DrawParticleModules(IComponent& component)
        {
            return DrawWithJsonUndo<TSystem>(component,
                [](const TSystem& system, json& state) { system.SaveModulesToJson(state); },
                [](TSystem& system, const json& state) { system.LoadModulesFromJson(state); },
                [](TSystem& system) { return ParticleSystemDebugUI::ShowImGui(system); });
        }
    }

    namespace
    {
        /// @brief 部品が指すマテリアルの中身を、部品の欄の後に出す
        void DrawShaderMaterialSection(ShaderMaterialSlot& slot)
        {
            if (!slot.IsSet()) {
                return;
            }
            ShaderMaterial* const material = slot.GetMaterial();
            if (!material) {
                UI::Hint("マテリアルを読めません（パスと JSON を確かめてください）。");
                return;
            }
            if (ImGui::TreeNodeEx("##shaderMaterial", ImGuiTreeNodeFlags_DefaultOpen, "マテリアルの中身（%s）",
                    material->GetAssetPath().c_str())) {
                ImGui::PushTextWrapPos(0.0f);
                UI::Hint("ここで変えた値はマテリアルのファイルへ保存し、同じマテリアルを指す全員に効きます。");
                ImGui::PopTextWrapPos();
                ShaderMaterialInspector::Draw(*material);
                ImGui::TreePop();
            }
        }
    }

    void RegisterEngineTypes()
    {
        AddPermanent("Transform", { .shownFirst = true });
        AddPermanent("RectTransform", {
            .shownFirst = true,
            .drawProperties = [](IComponent& component, const InspectorRenderer::DrawContext& context) {
                return RectTransformInspector::Draw(component, context);
            },
        });
        AddPermanent("Animator", { .displayName = "アニメーション" });
        AddPermanent("SkeletonSocket", { .displayName = "ソケット追従" });

        AddPermanent("Collider", {
            .displayName = "コライダー",
            .drawBody = [](IComponent& component) {
                return DrawWithJsonUndo<ColliderComponent>(component,
                    [](const ColliderComponent& colliders, json& state) { colliders.SaveShapesToJson(state); },
                    [](ColliderComponent& colliders, const json& state) { colliders.LoadShapesFromJson(state); },
                    [](ColliderComponent& colliders) {
                        GameObject* const owner = colliders.GetOwner();
                        return owner ? ColliderInspector::Draw(*owner) : false;
                    });
            },
            });

        AddPermanent("SpriteAnimator", {
            .displayName = "スプライトアニメ",
            .drawBody = [](IComponent& component) {
                return DrawWithJsonUndo<SpriteAnimatorComponent>(component,
                    [](const SpriteAnimatorComponent& animator, json& state) { animator.SaveClipsToJson(state); },
                    [](SpriteAnimatorComponent& animator, const json& state) { animator.LoadClipsFromJson(state); },
                    [](SpriteAnimatorComponent& animator) { return SpriteAnimatorInspector::Draw(animator); });
            },
            });

        AddPermanent("Cloth", {
            .drawProperties = [](IComponent& component, const InspectorRenderer::DrawContext& context) {
                return ClothInspector::Draw(static_cast<ClothComponent&>(component), context);
            },
            });
        AddPermanent("ClothBody", {
            .drawBody = [](IComponent& component) {
                return DrawWithJsonUndo<ClothBodyComponent>(component,
                    [](const ClothBodyComponent& body, json& state) { body.SaveCapsulesToJson(state); },
                    [](ClothBodyComponent& body, const json& state) { body.LoadCapsulesFromJson(state); },
                    [](ClothBodyComponent& body) { return ClothBodyInspector::Draw(body); });
            },
            });

        AddPermanent("SpriteRenderer", {
            .drawExtra = [](IComponent& component) {
                DrawShaderMaterialSection(static_cast<SpriteRendererComponent&>(component).GetMaterialSlot());
            },
            });
        AddPermanent("UIImage", {
            .drawExtra = [](IComponent& component) {
                DrawShaderMaterialSection(static_cast<UIImageComponent&>(component).GetMaterialSlot());
            },
            });
        AddPermanent("MeshRenderer", {
            .drawExtra = [](IComponent& component) {
                DrawShaderMaterialSection(static_cast<MeshRendererComponent&>(component).GetMaterialSlot());
            },
            });

        AddPermanent("Text3DRenderer", {
            .displayName = "3D テキスト",
            .drawBody = [](IComponent& component) {
                return static_cast<Text3DRendererComponent&>(component).DrawEditorUI();
            },
            });

        AddPermanent("Material", {
            .drawExtra = [](IComponent& component) {
                if (!static_cast<MaterialComponent&>(component).GetMaterial()) {
                    UI::Hint("マテリアル未生成（メッシュの読み込み待ち）。編集した値は生成時に反映される");
                }
                EmissiveLightBuilder::DrawSection(static_cast<MaterialComponent&>(component));
            },
            });

        AddPermanent("ParticleSystem", {
            .drawBody = [](IComponent& component) {
                VfxEditor::Get().DrawParticleExtra(component);
                return DrawParticleModules<ParticleSystemComponent>(component);
            },
            });
        AddPermanent("GpuParticleSystem", {
            .drawBody = [](IComponent& component) {
                VfxEditor::Get().DrawParticleExtra(component);
                return DrawParticleModules<GpuParticleSystemComponent>(component);
            },
            });
        AddPermanent("VisualEffect", {
            .drawExtra = [](IComponent& component) {
                VfxEditor::Get().DrawComponentExtra(static_cast<VisualEffectComponent&>(component));
            },
            });

        AddPermanent("Terrain", {
            .drawProperties = [](IComponent& component, const InspectorRenderer::DrawContext& context) {
                return TerrainInspector::Draw(static_cast<TerrainComponent&>(component), context);
            },
            });
        AddPermanent("Scatter", {
            .drawProperties = [](IComponent& component, const InspectorRenderer::DrawContext& context) {
                return ScatterInspector::Draw(static_cast<ScatterComponent&>(component), context);
            },
            });
    }

    ScopedRegistration Register(const std::string& typeName, Entry entry)
    {
        const uint64_t registration = ++LastRegistration();
        Entries()[typeName] = Slot{ std::move(entry), registration };

        return ScopedRegistration([typeName, registration] {
            auto& entries = Entries();
            const auto found = entries.find(typeName);
            if (found != entries.end() && found->second.registration == registration) {
                entries.erase(found);
            }
            });
    }

    const Entry* Find(const IComponent& component)
    {
        if (dynamic_cast<const MissingComponent*>(&component)) {
            return &MissingEntry();
        }
        const auto found = Entries().find(component.GetTypeName());
        return found != Entries().end() ? &found->second.entry : nullptr;
    }

    std::string DisplayNameOf(const IComponent& component)
    {
        if (dynamic_cast<const MissingComponent*>(&component)) {
            return std::string("読み込めない型: ") + component.GetTypeName();
        }
        const Entry* const entry = Find(component);
        if (entry && !entry->displayName.empty()) {
            return entry->displayName;
        }
        const Reflection::TypeDescriptor* const descriptor = component.GetTypeDescriptor();
        if (descriptor && descriptor->displayName && descriptor->displayName[0] != '\0') {
            return descriptor->displayName;
        }
        return component.GetTypeName();
    }

    std::string DisplayNameOf(const std::string& typeName)
    {
        const auto found = Entries().find(typeName);
        if (found != Entries().end() && !found->second.entry.displayName.empty()) {
            return found->second.entry.displayName;
        }
        const Reflection::TypeDescriptor* const descriptor = ComponentFactory::Get().FindDescriptor(typeName);
        if (descriptor && descriptor->displayName && descriptor->displayName[0] != '\0') {
            return descriptor->displayName;
        }
        return typeName;
    }

    bool IsShown(const IComponent& component)
    {
        const Entry* const entry = Find(component);
        return !entry || !entry->hidden;
    }

    bool IsShownFirst(const IComponent& component)
    {
        const Entry* const entry = Find(component);
        return entry && entry->shownFirst;
    }

    ScopedRegistration RegisterCustomDraw(const std::string& typeName, CustomDraw draw)
    {
        const uint64_t registration = ++LastRegistration();
        CustomDraws()[typeName] = CustomSlot{ std::move(draw), registration };

        return ScopedRegistration([typeName, registration] {
            auto& draws = CustomDraws();
            const auto found = draws.find(typeName);
            if (found != draws.end() && found->second.registration == registration) {
                draws.erase(found);
            }
            });
    }

    const CustomDraw* FindCustomDraw(const IComponent& component)
    {
        if (dynamic_cast<const MissingComponent*>(&component)) {
            return nullptr;
        }
        const auto found = CustomDraws().find(component.GetTypeName());
        return found != CustomDraws().end() && found->second.draw ? &found->second.draw : nullptr;
    }
}

#endif // CORE_EDITOR
