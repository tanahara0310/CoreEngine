#include "pch.h"
#include "Script/Binding/VisualEffectBinding.h"

#include "EngineSystem/EngineSystem.h"
#include "GameObject/GameObject.h"
#include "GameObject/GameObjectManager.h"
#include "Particle/Vfx/VisualEffectComponent.h"
#include "Particle/Vfx/VisualEffects.h"
#include "Scene/SceneManager.h"
#include "Script/Binding/BindingRegistrar.h"
#include "Script/Binding/GameObjectBinding.h"

#include <string>

namespace CoreEngine::Script
{
    namespace
    {
        EngineSystem* sEngineSystem = nullptr;

        /// @brief 今のシーンのオブジェクト管理（無ければ nullptr）
        GameObjectManager* FindObjects()
        {
            SceneManager* const manager = sEngineSystem ? sEngineSystem->GetSceneManager() : nullptr;
            return manager ? manager->GetCurrentGameObjectManager() : nullptr;
        }

        /// @brief 出したエフェクトの持ち主をハンドルにする
        ScriptGameObject* ToHandle(const VisualEffectComponent* effect)
        {
            return effect ? ScriptGameObject::CreateForObject(effect->GetOwner()) : nullptr;
        }

        ScriptGameObject* PlayAt(const std::string& path, const Vector3& position)
        {
            GameObjectManager* const objects = FindObjects();
            return objects ? ToHandle(VisualEffects::Play(*objects, path, position)) : nullptr;
        }

        ScriptGameObject* PlayAtRotated(const std::string& path, const Vector3& position, const Vector3& rotation)
        {
            GameObjectManager* const objects = FindObjects();
            return objects ? ToHandle(VisualEffects::Play(*objects, path, position, rotation)) : nullptr;
        }

        ScriptGameObject* PlayAttached(const std::string& path, ScriptGameObject* target)
        {
            GameObjectManager* const objects = FindObjects();
            GameObject* const object = target ? target->Resolve() : nullptr;
            if (!objects || !object) {
                return nullptr;
            }
            return ToHandle(VisualEffects::PlayAttached(*objects, path, *object));
        }

        void Prewarm(const std::string& path, int count)
        {
            if (GameObjectManager* const objects = FindObjects(); objects && count > 0) {
                VisualEffects::Prewarm(*objects, path, static_cast<size_t>(count));
            }
        }

        void ClearAll()
        {
            if (GameObjectManager* const objects = FindObjects()) {
                VisualEffects::ClearAll(*objects);
            }
        }
    }

    bool RegisterVisualEffectBinding(asIScriptEngine* engine, EngineSystem* engineSystem)
    {
        if (!engine) {
            return false;
        }
        sEngineSystem = engineSystem;
        BindingRegistrar r(engine);
        r.Namespace("VisualEffects");
        r.Function("GameObject@ Play(const string &in path, const Vector3 &in position)", asFUNCTION(PlayAt));
        r.Function("GameObject@ Play(const string &in path, const Vector3 &in position, const Vector3 &in rotation)",
            asFUNCTION(PlayAtRotated));
        r.Function("GameObject@ PlayAttached(const string &in path, GameObject@+ target)", asFUNCTION(PlayAttached));
        r.Function("void Prewarm(const string &in path, int count = 1)", asFUNCTION(Prewarm));
        r.Function("void ClearAll()", asFUNCTION(ClearAll));
        r.Namespace("");
        return r.Succeeded();
    }
}
