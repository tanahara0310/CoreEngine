#include "pch.h"
#include "Editor/Scene/SceneRainGizmos.h"

#ifdef CORE_EDITOR

#include "Editor/Scene/SceneViewTools.h"
#include "GameObject/Component/Environment/RainPuddleVolumeComponent.h"
#include "GameObject/GameObject.h"

namespace CoreEngine::Editor
{
    namespace
    {
        constexpr float kLineThickness = 1.5f; ///< 箱の線の太さ [px]
        constexpr float kOutlineWidth = 2.0f;  ///< 線の下に敷く暗い縁の、線より太い分 [px]
        constexpr float kHiddenAlpha = 0.3f;   ///< 物に隠れた所の線の濃さ

        constexpr ImU32 kLine = IM_COL32(110, 200, 255, 240);
        constexpr ImU32 kOutline = IM_COL32(8, 10, 14, 150);
    }

    void SceneRainGizmos::Initialize()
    {
        registration_ = SceneViewTools::Get().Register(&SceneRainGizmos::Draw);
    }

    void SceneRainGizmos::Draw(const SceneViewContext& context)
    {
        const GameObject* const object = context.selected;
        if (!object || object->IsMarkedForDestroy()) {
            return;
        }
        const RainPuddleVolumeComponent* const volume = object->GetComponent<RainPuddleVolumeComponent>();
        if (!volume) {
            return;
        }
        const RainPuddleVolumeComponent::Box box = volume->GetBox();
        SceneOverlay::BeginOccluded(kHiddenAlpha);
        SceneOverlay::OrientedBox(box.center, box.halfX, box.halfY, box.halfZ, kOutline, kLineThickness + kOutlineWidth);
        SceneOverlay::OrientedBox(box.center, box.halfX, box.halfY, box.halfZ, kLine, kLineThickness);
        SceneOverlay::EndOccluded();
    }
}

#endif // CORE_EDITOR
