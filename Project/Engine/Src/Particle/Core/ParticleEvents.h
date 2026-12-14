#pragma once

#include "Math/Vector/Vector3.h"

#include <cstdint>
#include <string>
#include <vector>

namespace CoreEngine
{
    /// @brief 粒の出来事の種類
    enum class ParticleEventTrigger : uint32_t {
        Death,    ///< 寿命が尽きて消えたとき
        FloorHit, ///< 床に当たったとき（床との衝突のモジュールが有効なときだけ起きる）
    };

    /// @brief 起きた出来事 1 つ（粒の位置と速さ）
    struct ParticleEventRecord {
        Vector3 position;
        Vector3 velocity;
    };

    /// @brief 更新の間に出来事を書き込む先（記録しない種類は nullptr）
    struct ParticleEventSink {
        /// @brief 1 フレームに記録する数の上限（種類ごと）
        static constexpr size_t kMaxPerFrame = 256;

        std::vector<ParticleEventRecord>* deaths = nullptr;
        std::vector<ParticleEventRecord>* floorHits = nullptr;

        bool IsEmpty() const { return !deaths && !floorHits; }
    };

    /// @brief 放出元の出来事の設定：起きたら、別の放出元から粒を出す
    struct ParticleEventDesc {
        ParticleEventTrigger on = ParticleEventTrigger::Death;
        std::string emitter;          ///< 粒を出す放出元の名前
        uint32_t count = 1;           ///< 出来事 1 つで出す数
        float inheritVelocity = 0.0f; ///< 出す粒に足す、出来事の粒の速さの割合

        bool operator==(const ParticleEventDesc& other) const = default;
    };
}
