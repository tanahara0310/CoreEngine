#include "pch.h"
#include "RemoteCommandSupport.h"

#include "EngineSystem/EngineSystem.h"
#include "GameObject/GameObjectManager.h"
#include "Scene/IScene.h"
#include "Scene/SceneManager.h"

#include <format>

namespace CoreEngine::Editor
{
    namespace
    {
        using json = nlohmann::json;

        /// @brief 今のシーンのオブジェクトの管理（読み込み中なら理由を返す）
        GameObjectManager* FindObjectManager(const RemoteCommandContext& context, std::string& error)
        {
            SceneManager* const scenes = context.engine ? context.engine->GetSceneManager() : nullptr;
            if (!scenes) {
                error = "シーンの管理がまだありません";
                return nullptr;
            }
            if (scenes->IsSceneChangePending()) {
                error = "シーンを読み込み中です（wait.scene で待ってから）";
                return nullptr;
            }
            IScene* const scene = scenes->GetCurrentScene();
            GameObjectManager* const objects = scene ? scene->GetGameObjectManager() : nullptr;
            if (!objects) {
                error = "今のシーンにはオブジェクトがありません";
            }
            return objects;
        }

        json ToJson(const Vector3& value)
        {
            return json::array({ ShortestDouble(value.x), ShortestDouble(value.y), ShortestDouble(value.z) });
        }

        json Summary(const GameObject& object)
        {
            return {
                { "id", object.GetObjectId().ToString() },
                { "name", object.GetName() },
                { "tag", object.GetTag() },
                { "active", object.IsActive() },
                { "position", ToJson(object.GetWorldPosition()) },
            };
        }
    }

    RemoteOutcome RunObjectFind(RemoteCommandContext& context, const nlohmann::json& arguments)
    {
        RemoteArguments args(arguments);
        const std::string name = args.String("name");
        const std::string tag = args.String("tag");
        if (args.HasError()) {
            return RemoteReply::Fail(args.Error());
        }
        std::string error;
        const GameObjectManager* const objects = FindObjectManager(context, error);
        if (!objects) {
            return RemoteReply::Fail(error);
        }

        json list = json::array();
        for (const auto& object : objects->GetAllObjects()) {
            if (!object || object->IsMarkedForDestroy()) {
                continue;
            }
            if (!name.empty() && object->GetName() != name) {
                continue;
            }
            if (!tag.empty() && object->GetTag() != tag) {
                continue;
            }
            list.push_back(Summary(*object));
        }
        const size_t count = list.size();
        return RemoteReply::Ok({ { "objects", std::move(list) }, { "count", count } });
    }

    RemoteOutcome RunObjectGet(RemoteCommandContext& context, const nlohmann::json& arguments)
    {
        RemoteArguments args(arguments);
        const std::string id = args.String("id");
        const std::string name = args.String("name");
        if (args.HasError()) {
            return RemoteReply::Fail(args.Error());
        }
        if (id.empty() && name.empty()) {
            return RemoteReply::Fail("id か name を渡してください");
        }
        std::string error;
        const GameObjectManager* const objects = FindObjectManager(context, error);
        if (!objects) {
            return RemoteReply::Fail(error);
        }

        const GameObject* object = nullptr;
        if (!id.empty()) {
            const ObjectId objectId = ObjectId::FromString(id);
            if (!objectId.IsValid()) {
                return RemoteReply::Fail("id は object.find が返す 16 桁の 16 進で渡してください");
            }
            object = objects->FindObject(objectId);
        } else {
            object = objects->FindObjectByName(name);
        }
        if (!object || object->IsMarkedForDestroy()) {
            return RemoteReply::Fail(std::format("そのオブジェクトはありません: {}（object.find で一覧）", id.empty() ? name : id));
        }

        json body = Summary(*object);
        body["scale"] = ToJson(object->GetWorldScale());
        json components = object->SerializeComponents();
        ShortenFloats(components);
        body["components"] = std::move(components);
        return RemoteReply::Ok(std::move(body));
    }
}
