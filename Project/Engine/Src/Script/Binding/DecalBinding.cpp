#include "pch.h"
#include "Script/Binding/DecalBinding.h"

#include "EngineSystem/EngineSystem.h"
#include "GameObject/GameObject.h"
#include "GameObject/GameObjectManager.h"
#include "Graphics/Decal/Decals.h"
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

        int Spawn(const std::string& path, const Vector3& position, const Vector3& normal, float size, float seconds)
        {
            GameObjectManager* const objects = FindObjects();
            return objects ? Decals::Spawn(*objects, path, position, normal, size, seconds) : 0;
        }

        int SpawnAttached(const std::string& path, const Vector3& position, const Vector3& normal,
            ScriptGameObject* target, float size, float seconds)
        {
            GameObjectManager* const objects = FindObjects();
            const GameObject* const object = target ? target->Resolve() : nullptr;
            return objects && object
                ? Decals::SpawnAttached(*objects, path, position, normal, *object, size, seconds) : 0;
        }

        bool Remove(int id)
        {
            const GameObjectManager* const objects = FindObjects();
            return objects && Decals::Remove(*objects, id);
        }

        void Clear()
        {
            if (const GameObjectManager* const objects = FindObjects()) {
                Decals::Clear(*objects);
            }
        }

        int GetCount()
        {
            const GameObjectManager* const objects = FindObjects();
            return objects ? static_cast<int>(Decals::GetCount(*objects)) : 0;
        }
    }

    bool RegisterDecalBinding(asIScriptEngine* engine, EngineSystem* engineSystem)
    {
        if (!engine) {
            return false;
        }
        sEngineSystem = engineSystem;
        BindingRegistrar r(engine);
        r.Namespace("Decals");
        r.Function("int Spawn(const string &in path, const Vector3 &in position, const Vector3 &in normal, "
            "float size = 0.0f, float seconds = 0.0f)", asFUNCTION(Spawn));
        r.Function("int SpawnAttached(const string &in path, const Vector3 &in position, const Vector3 &in normal, "
            "GameObject@+ target, float size = 0.0f, float seconds = 0.0f)", asFUNCTION(SpawnAttached));
        r.Function("bool Remove(int id)", asFUNCTION(Remove));
        r.Function("void Clear()", asFUNCTION(Clear));
        r.Function("int GetCount()", asFUNCTION(GetCount));
        r.Namespace("");
        return r.Succeeded();
    }
}
