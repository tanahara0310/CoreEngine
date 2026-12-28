#pragma once

#ifdef CORE_EDITOR

#include "Utility/Lifetime/ScopedRegistration.h"

namespace CoreEngine::Editor
{
    struct SceneViewContext;

    /// @brief シーンビューに、選んでいるデカールの箱と映す向きを描く
    /// @details 映していく先の面を太い線で描く。物に隠れた所は薄くする。
    class SceneDecalGizmos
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
