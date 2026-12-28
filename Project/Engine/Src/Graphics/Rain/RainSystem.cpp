#include "pch.h"
#include "RainSystem.h"

#include "Graphics/Rain/RainCVars.h"

namespace CoreEngine
{
    bool RainSystem::Initialize(GraphicsCore* graphics, ShaderProgramCache* shaderPrograms)
    {
        isInitialized_ = graphics && shaderPrograms && surfaceRenderer_.Initialize(graphics, shaderPrograms);
        return isInitialized_;
    }

    void RainSystem::Update()
    {
        state_.wetness = RainCVars::InitialWetness.Get();
        isActive_ = true;
    }
}
