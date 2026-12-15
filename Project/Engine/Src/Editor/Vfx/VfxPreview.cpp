#include "pch.h"
#include "VfxPreview.h"

#ifdef CORE_EDITOR

#include "VfxEditorDocument.h"

#include "Camera/CameraManager.h"
#include "Editor/Scene/EditorSceneAccess.h"
#include "Editor/Scene/SceneDebugEditor.h"
#include "Editor/Scene/ScenePicking.h"
#include "GameObject/Component/Transform/TransformComponent.h"
#include "GameObject/GameObject.h"
#include "GameObject/GameObjectManager.h"
#include "Particle/Vfx/VisualEffectComponent.h"

namespace CoreEngine::Editor
{
    namespace
    {
        constexpr float kCameraDistance = 5.0f;
        constexpr float kRepeatDelay = 0.5f;
    }

    VisualEffectComponent* VfxPreview::Component() const
    {
        if (!objects_ || objects_ != SceneAccess::Objects() || !object_.IsValid()) {
            return nullptr;
        }
        GameObject* const object = objects_->FindObject(object_);
        return object ? object->GetComponent<VisualEffectComponent>() : nullptr;
    }

    EmitterBase* VfxPreview::FindEmitter(size_t descIndex) const
    {
        VisualEffectComponent* const effect = Component();
        return effect ? effect->FindEmitterOfDesc(descIndex) : nullptr;
    }

    Vector3 VfxPreview::ComputePlacePosition(const VfxEditorDocument& document)
    {
        SceneDebugEditor* const sceneEditor = SceneAccess::SceneEditor();
        switch (document.place) {
        case VfxPreviewPlace::Selected:
            if (GameObject* const selected = sceneEditor ? sceneEditor->GetSelectedObject() : nullptr) {
                if (const Matrix4x4* const world = selected->FindWorldMatrix()) {
                    return { world->m[3][0], world->m[3][1], world->m[3][2] };
                }
            }
            return { 0.0f, 0.0f, 0.0f };
        case VfxPreviewPlace::CameraFront:
            if (const CameraManager* const cameras = sceneEditor ? sceneEditor->GetCameraManager() : nullptr) {
                if (const Camera* const camera = cameras->GetViewCamera()) {
                    const ScenePicking::Ray ray = ScenePicking::ScreenToRay(Vector2{ 0.5f, 0.5f }, *camera);
                    return ray.origin + ray.direction * kCameraDistance;
                }
            }
            return { 0.0f, 0.0f, 0.0f };
        case VfxPreviewPlace::Origin:
        default:
            return { 0.0f, 0.0f, 0.0f };
        }
    }

    VisualEffectComponent* VfxPreview::Create(GameObjectManager& objects)
    {
        auto owned = std::make_unique<GameObject>();
        owned->SetName("VFX Preview");
        owned->SetSerializeEnabled(false);
        owned->SetHiddenInHierarchy(true);
        GameObject* const object = objects.AddObject(std::move(owned));
        if (!object) {
            return nullptr;
        }
        object->GetOrAddComponent<TransformComponent>();
        VisualEffectComponent* const effect = object->AddComponent<VisualEffectComponent>();
        if (!effect) {
            object->Destroy();
            return nullptr;
        }
        effect->SetPlayOnAwake(false);
        effect->SetExternalDrive(true);
        object->DispatchComponentStart();
        objects_ = &objects;
        object_ = object->GetObjectId();
        return effect;
    }

    void VfxPreview::Remove()
    {
        // シーンを替えた後は前のシーンの入れ物が消えているので、今のシーンの入れ物のときだけ消す
        if (objects_ && objects_ == SceneAccess::Objects() && object_.IsValid()) {
            if (GameObject* const object = objects_->FindObject(object_)) {
                object->Destroy();
            }
        }
        Forget();
    }

    void VfxPreview::Forget()
    {
        objects_ = nullptr;
        object_ = ObjectId{};
        document_ = nullptr;
        appliedText_.clear();
    }

    void VfxPreview::Update(VfxEditorDocument& document, float deltaTime)
    {
        GameObjectManager* const objects = SceneAccess::Objects();
        if (!objects) {
            Remove();
            return;
        }
        if (objects != objects_) {
            objects_ = nullptr;
            object_ = ObjectId{};
            document_ = nullptr;
        }

        VisualEffectComponent* effect = Component();
        bool rebuilt = false;
        if (!effect) {
            effect = Create(*objects);
            if (!effect) {
                return;
            }
            document_ = nullptr;
        }

        // 中身を合わせる（タブを替えたら作り直す）
        const std::string text = JsonManager::ToFileText(document.data.ToJson());
        if (document_ != &document) {
            effect->SetDocument(document.data);
            rebuilt = true;
        } else if (text != appliedText_) {
            rebuilt = !effect->UpdateDocument(document.data);
        }
        document_ = &document;
        appliedText_ = text;

        if (rebuilt || document.restartRequested) {
            position_ = ComputePlacePosition(document);
            if (GameObject* const owner = effect->GetOwner()) {
                if (TransformComponent* const transform = owner->GetComponent<TransformComponent>()) {
                    transform->SetTranslate(position_);
                    transform->SyncWorldMatrix();
                }
            }
            effect->Restart();
            document.restartRequested = false;
            finishedTime_ = 0.0f;
        }

        effect->Advance(deltaTime);

        // 終わったら少し置いて頭から流し直す
        if (effect->IsFinished() && document.previewRepeat && !document.previewPaused) {
            finishedTime_ += deltaTime;
            if (finishedTime_ >= kRepeatDelay) {
                document.restartRequested = true;
            }
        } else {
            finishedTime_ = 0.0f;
        }
    }
}

#endif // CORE_EDITOR
