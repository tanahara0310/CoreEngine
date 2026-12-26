#include "pch.h"
#include "RemoteCommandSupport.h"

#include "EngineSystem/EngineSystem.h"
#include "GameObject/GameObject.h"
#include "GameObject/GameObjectManager.h"
#include "Graphics/Cloth/ClothComponent.h"
#include "Graphics/Cloth/ClothSimulation.h"
#include "Graphics/Render/RenderDomainContext.h"
#include "Utility/FrameRate/Time.h"

namespace CoreEngine::Editor
{
    namespace
    {
        using json = nlohmann::json;

        /// 頼んだ読み戻しが届くまでのフレーム数
        constexpr uint64_t kReadbackFrames = 6;
        constexpr double kTimeoutSec = 10.0;

        ClothSimulation* FindSimulation(EngineSystem* engine)
        {
            RenderDomainContext* const domain = engine ? engine->GetRenderDomainContext() : nullptr;
            return domain ? domain->GetClothSimulation() : nullptr;
        }

        json Describe(const std::string& name, const ClothMeasurement& cloth)
        {
            json result = {
                { "name", name },
                { "particles", cloth.positions.size() },
                { "averageStretchPercent", ShortestDouble(cloth.averageStretch * 100.0f) },
                { "maxStretchPercent", ShortestDouble(cloth.maxStretch * 100.0f) },
                { "maxPinError", ShortestDouble(cloth.maxPinError) },
                { "broken", cloth.brokenCount },
            };
            if (cloth.maxStretchParticle < cloth.positions.size()) {
                const Vector3& at = cloth.positions[cloth.maxStretchParticle];
                result["maxStretchAt"] = { ShortestDouble(at.x), ShortestDouble(at.y), ShortestDouble(at.z) };
                result["maxStretchParticle"] = cloth.maxStretchParticle;
            }
            return result;
        }
    }

    RemoteOutcome RunClothStats(RemoteCommandContext& context, const nlohmann::json&)
    {
        std::string error;
        if (!FindRemoteObjectManager(context, error)) {
            return RemoteReply::Fail(error);
        }
        ClothSimulation* const simulation = FindSimulation(context.engine);
        if (!simulation || !simulation->HasCloths()) {
            return RemoteReply::Fail("計算中の布がありません（再生してから呼んでください）");
        }
        simulation->RequestMeasurement();

        EngineSystem* const engine = context.engine;
        const uint64_t target = Time::FrameCount() + kReadbackFrames;
        return RemoteOutcome::Wait(
            [engine, target]() -> std::optional<RemoteReply> {
                if (Time::FrameCount() < target) {
                    return std::nullopt;
                }
                std::string reason = "布の計算がありません";
                GameObjectManager* const objects = FindRemoteObjectManager({ .engine = engine }, reason);
                const ClothSimulation* const current = FindSimulation(engine);
                if (!objects || !current) {
                    return RemoteReply::Fail(reason);
                }
                json list = json::array();
                objects->ForEachComponent<ClothComponent>([&](ClothComponent& cloth, GameObject& owner) {
                    if (const ClothMeasurement* const measured = current->FindMeasurement(cloth.GetClothId())) {
                        list.push_back(Describe(owner.GetName(), *measured));
                    }
                });
                return RemoteReply::Ok({ { "cloths", std::move(list) } });
            },
            kTimeoutSec, "布の読み戻しが時間内に届きませんでした");
    }
}
