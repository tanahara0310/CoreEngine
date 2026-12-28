#pragma once

#ifdef CORE_EDITOR

#include "Utility/Lifetime/ScopedRegistration.h"

namespace CoreEngine::Editor
{
    struct SceneViewContext;

    /// @brief シーンビューに、選んでいる「水たまりの範囲」の箱を描く（物に隠れた所は薄くする）
    class SceneRainGizmos
    {
    public:
        /// @brief シーンビューの道具へ登録する
        void Initialize();

    private:
        static void Draw(const SceneViewContext& context);

        // シーンビューの道具の登録（破棄すると外れる）
        ScopedRegistration registration_;
    };
}

#endif // CORE_EDITOR
