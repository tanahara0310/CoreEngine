#pragma once

#include "Math/Vector/Vector3.h"

#include <cstddef>
#include <string>
#include <vector>

namespace CoreEngine
{
    class GameObject;
    class GameObjectManager;
    struct DecalDraw;

    /// @brief ゲームの途中でデカールを貼る口（弾の跡・足跡・焦げ跡など）
    /// @details 1 枚ずつのオブジェクトは作らず、軽い記録だけを持つ。シーンに保存せず、シーンと一緒に消える。
    ///          回転と、並べた絵のうちどれを使うかは、貼るたびに変わる。
    ///          貼れる数（r.Decal.MaxSpawned）を超えたら、いちばん古い物から薄くして消す。
    namespace Decals
    {
        /// @brief 面に貼る
        /// @param path .decal のアセットのパスかファイル名
        /// @param position 面の上の点
        /// @param normal 面の向き
        /// @param size 絵の幅 [m]（縦は「貼るときの大きさ」の比に合わせる。0 以下なら「貼るときの大きさ」のまま）
        /// @param seconds 消えるまでの秒数（0 以下なら消えない）
        /// @return 貼った物の番号（貼れなければ 0）
        int Spawn(GameObjectManager& objects, const std::string& path, const Vector3& position,
            const Vector3& normal, float size = 0.0f, float seconds = 0.0f);

        /// @brief オブジェクトに付いて動くように貼る（オブジェクトが消えると一緒に消える）
        /// @return 貼った物の番号（貼れなければ 0）
        int SpawnAttached(GameObjectManager& objects, const std::string& path, const Vector3& position,
            const Vector3& normal, const GameObject& target, float size = 0.0f, float seconds = 0.0f);

        /// @brief 貼った物を薄くして消す
        /// @return その番号の物があれば true
        bool Remove(const GameObjectManager& objects, int id);

        /// @brief 貼った物を全部すぐに消す
        void Clear(const GameObjectManager& objects);

        /// @brief 貼ってある数（薄くなって消える途中の物は数えない）
        size_t GetCount(const GameObjectManager& objects);

        /// @brief どこかのシーンに、貼った物が 1 枚でもあるか
        bool HasAny();

        /// @brief 貼った物を、描く一覧へ足す
        void AppendDraws(const GameObjectManager& objects, std::vector<DecalDraw>& draws);
    }
}
