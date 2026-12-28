#include "pch.h"
#include "Editor/Scene/SceneDecalGizmos.h"

#ifdef CORE_EDITOR

#include "Editor/Scene/SceneViewTools.h"
#include "GameObject/Component/Transform/TransformComponent.h"
#include "GameObject/GameObject.h"
#include "Graphics/Decal/DecalComponent.h"

namespace CoreEngine::Editor
{
    namespace
    {
        constexpr float kLineThickness = 1.5f;  ///< 箱の線の太さ [px]
        constexpr float kFaceThickness = 3.5f;  ///< 映していく先の面の線の太さ [px]
        constexpr float kOutlineWidth = 2.0f;   ///< 線の下に敷く暗い縁の、線より太い分 [px]
        constexpr float kHiddenAlpha = 0.3f;    ///< 物に隠れた所の線の濃さ

        constexpr ImU32 kLine = IM_COL32(255, 196, 92, 240);
        constexpr ImU32 kOutline = IM_COL32(8, 10, 14, 150);
    }

    void SceneDecalGizmos::Initialize()
    {
        registration_ = SceneViewTools::Get().Register(&SceneDecalGizmos::Draw);
    }

    void SceneDecalGizmos::Draw(const SceneViewContext& context)
    {
        const GameObject* const object = context.selected;
        if (!object || object->IsMarkedForDestroy()) {
            return;
        }
        const DecalComponent* const decal = object->GetComponent<DecalComponent>();
        const TransformComponent* const transform = object->GetComponent<TransformComponent>();
        if (!decal || !transform) {
            return;
        }
        const Matrix4x4 world = transform->Get().GetWorldMatrix();
        const Vector3 center = world.GetTranslation();
        const Vector3 halfX = world.GetAxisX() * (0.5f * decal->GetSize().x);
        const Vector3 halfY = world.GetAxisY() * (0.5f * decal->GetSize().y);
        const Vector3 halfZ = world.GetAxisZ() * (0.5f * decal->GetSize().z);
        const Vector3 face = center + halfZ;
        const Vector3 corners[] = {
            face - halfX - halfY, face + halfX - halfY, face + halfX + halfY, face - halfX + halfY };

        SceneOverlay::BeginOccluded(kHiddenAlpha);
        const auto draw = [&](ImU32 color, float extra) {
            SceneOverlay::OrientedBox(center, halfX, halfY, halfZ, color, kLineThickness + extra);
            SceneOverlay::Polyline(corners, std::size(corners), true, color, kFaceThickness + extra);
        };
        draw(kOutline, kOutlineWidth);
        draw(kLine, 0.0f);
        SceneOverlay::EndOccluded();
    }
}

#endif // CORE_EDITOR
