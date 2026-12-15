#pragma once

#include "Math/Vector/Vector3.h"

#include <cstddef>
#include <string>

namespace CoreEngine
{
    class GameObject;
    class GameObjectManager;
    class VisualEffectComponent;

    /// @brief 一発のエフェクトを出す口
    /// @details 保存しない・ヒエラルキーに出さないオブジェクトに VisualEffect を付けて出す。
    ///          終わったものは、同じエフェクトの次の一発に使い回す。
    ///          同じエフェクトを同時に出せる数を超えたら、いちばん古いものを止めて使う。
    namespace VisualEffects
    {
        /// @brief 同じエフェクトを同時に出せる数
        inline constexpr size_t kMaxInstancesPerEffect = 32;

        /// @brief 位置と向きを決めて出す
        /// @param rotation 向き（ラジアン）
        /// @return 出したエフェクト（ファイルを読めない・オブジェクトを作れなければ nullptr）
        VisualEffectComponent* Play(GameObjectManager& objects, const std::string& path,
                                    const Vector3& position, const Vector3& rotation = { 0.0f, 0.0f, 0.0f });

        /// @brief オブジェクトに付いて動くように出す（オブジェクトのトランスフォームを親にする）
        /// @return 出したエフェクト（ファイルを読めない・オブジェクトを作れなければ nullptr）
        VisualEffectComponent* PlayAttached(GameObjectManager& objects, const std::string& path, GameObject& target);

        /// @brief 一発のエフェクトを出す用意をしておく（使い回すオブジェクトを作り、時間軸の音を読み込む）
        /// @param count 用意しておく数（今ある分を含む。上限は kMaxInstancesPerEffect）
        void Prewarm(GameObjectManager& objects, const std::string& path, size_t count = 1);

        /// @brief このオブジェクト管理の一発のエフェクトを全部止めて粒を消す
        void ClearAll(GameObjectManager& objects);

        /// @brief このオブジェクト管理で出している一発のエフェクトの数（終わったものを含む）
        size_t GetPooledCount(const GameObjectManager& objects);
    }
}
