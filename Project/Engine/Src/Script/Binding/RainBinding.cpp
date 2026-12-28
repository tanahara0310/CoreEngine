#include "pch.h"
#include "Script/Binding/RainBinding.h"

#include "EngineSystem/EngineSystem.h"
#include "GameObject/Component/Environment/RainWeatherComponent.h"
#include "GameObject/GameObjectManager.h"
#include "Graphics/Rain/RainCVars.h"
#include "Scene/SceneManager.h"
#include "Script/Binding/BindingRegistrar.h"

#include <angelscript.h>

namespace CoreEngine::Script
{
    namespace
    {
        EngineSystem* sEngineSystem = nullptr;

        /// @brief 今のシーンの雨（「雨」のチェックが入っていなければ nullptr）
        RainSimulation* FindRain()
        {
            SceneManager* const manager = sEngineSystem ? sEngineSystem->GetSceneManager() : nullptr;
            GameObjectManager* const objects = manager ? manager->GetCurrentGameObjectManager() : nullptr;
            RainWeatherComponent* const rain =
                objects && RainCVars::Enabled.Get() ? objects->FindFirstComponent<RainWeatherComponent>() : nullptr;
            return rain ? &rain->GetSimulation() : nullptr;
        }

        void SetAmount(float amount, float seconds)
        {
            if (RainSimulation* const rain = FindRain()) {
                rain->SetAmount(amount, seconds);
            }
        }

        void SetWetness(float wetness, float puddles)
        {
            if (RainSimulation* const rain = FindRain()) {
                rain->SetWetness(wetness, puddles);
            }
        }

        float GetAmount()
        {
            const RainSimulation* const rain = FindRain();
            return rain ? rain->GetWeather().amount : 0.0f;
        }

        float GetWetness()
        {
            const RainSimulation* const rain = FindRain();
            return rain ? rain->GetWeather().wetness : 0.0f;
        }
    }

    bool RegisterRainBinding(asIScriptEngine* engine, EngineSystem* engineSystem)
    {
        if (!engine) {
            return false;
        }
        sEngineSystem = engineSystem;

        BindingRegistrar r(engine);
        r.Namespace("Rain");
        r.Function("void SetAmount(float amount, float seconds = 0.0f)", asFUNCTION(SetAmount));
        r.Function("void SetWetness(float wetness, float puddles)", asFUNCTION(SetWetness));
        r.Function("float GetAmount()", asFUNCTION(GetAmount));
        r.Function("float GetWetness()", asFUNCTION(GetWetness));
        r.Namespace("");
        return r.Succeeded();
    }
}
