#include "pch.h"
#include "GBufferDrawers.h"

#include <algorithm>
#include <vector>

namespace CoreEngine::GBufferDrawers
{
    namespace
    {
        std::vector<IGBufferDrawer*>& Drawers()
        {
            static std::vector<IGBufferDrawer*> drawers;
            return drawers;
        }
    }

    void Add(IGBufferDrawer* drawer)
    {
        std::vector<IGBufferDrawer*>& drawers = Drawers();
        if (drawer && std::find(drawers.begin(), drawers.end(), drawer) == drawers.end()) {
            drawers.push_back(drawer);
        }
    }

    void Remove(IGBufferDrawer* drawer)
    {
        std::vector<IGBufferDrawer*>& drawers = Drawers();
        drawers.erase(std::remove(drawers.begin(), drawers.end(), drawer), drawers.end());
    }

    bool HasAny()
    {
        return !Drawers().empty();
    }

    void DrawAll(const RenderContext& context)
    {
        // 描き手が自分を外しても回り続けられるよう、写しを回す
        const std::vector<IGBufferDrawer*> drawers = Drawers();
        for (IGBufferDrawer* drawer : drawers) {
            drawer->DrawGBuffer(context);
        }
    }
}
