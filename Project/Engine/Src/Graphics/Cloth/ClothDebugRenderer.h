#pragma once

#include "Graphics/Render/Line/ILineSource.h"

namespace CoreEngine
{
    class EngineSystem;

    /// @brief 布の粒子と制約を線で描く（r.Cloth.DebugDraw で切り替え）
    /// @details PhysicsFeature が所有して Line パスへ登録する。GPU から読み戻した形を描くので、数フレーム遅れる。
    class ClothDebugRenderer final : public ILineSource {
    public:
        explicit ClothDebugRenderer(EngineSystem* engine) : engine_(engine) {}

        void SubmitLines(LineRendererPipeline& pipeline, const Camera* camera) override;

    private:
        EngineSystem* engine_ = nullptr;
    };
}
