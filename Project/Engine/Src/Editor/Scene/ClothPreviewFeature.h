#pragma once
#ifdef CORE_EDITOR

#include "Scene/Feature/ISceneFeature.h"

namespace CoreEngine
{
    /// @brief 停止中に「試しに揺らす」を入れた布だけを、毎フレーム進める Feature
    class ClothPreviewFeature : public ISceneFeature {
    public:
        const char* GetName() const override { return "ClothPreview"; }
        void Update(SceneContext& ctx, SceneUpdatePhase phase) override;
        bool RunsWhileStopped() const override { return true; }
    };
}

#endif
