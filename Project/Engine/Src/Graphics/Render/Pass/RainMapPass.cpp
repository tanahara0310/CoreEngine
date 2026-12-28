#include "pch.h"
#include "RainMapPass.h"

#include "Camera/View/ViewInfo.h"
#include "Graphics/Rain/RainSystem.h"
#include "Graphics/RayTracing/AccelerationStructureManager.h"
#include "Graphics/RayTracing/RTScene.h"

namespace CoreEngine
{
    void RainMapPass::Execute(const RenderContext& context)
    {
        if (!context.rainSystem || !context.rainSystem->HasWetSurface() || !context.frameViews) {
            return;
        }
        if (context.rainSystem->IsRaining()) {
            const RainWeather& weather = context.rainSystem->GetState().weather;
            context.rainSystem->GetRippleMap().Update(context.cmdList, weather.time, weather.amount);
        }
        RainMap& map = context.rainSystem->GetMap();
        const AccelerationStructureManager* const structures = context.accelerationStructureManager;
        const ViewInfo& view = context.frameViews->Get(context.viewSettings.viewType);
        if (!structures || !structures->IsTLASReady() || !context.rtScene || !view.isValid) {
            map.Invalidate();
            return;
        }
        RainMap::Input input;
        input.cameraPosition = view.position;
        input.rainDirection = context.rainSystem->GetState().mapDirection;
        input.scene = structures->GetTLASSRVHandle();
        input.staticSceneSignature = context.rtScene->GetStaticSolidSignature();
        map.Update(context.cmdList, input);
    }
}
