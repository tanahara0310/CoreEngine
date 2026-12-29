#pragma once

#include "GameObject/Component/Core/IComponent.h"
#include "Math/MathCore.h"
#include "Reflection/Reflect.h"

#include <algorithm>
#include <vector>

namespace CoreEngine
{
    class TransformComponent;

    /// @brief 箱の中の地面だけ、水たまりの量を変える部品
    /// @details 量は「雨」の水たまりの量に掛ける倍率。0 なら水たまりができず、2 なら倍の広さになる。
    ///          箱の中心と向きはオブジェクトのトランスフォームで決まる。
    class RainPuddleVolumeComponent final : public IComponent
    {
    public:
        const char* GetTypeName() const override { return "RainPuddleVolume"; }

        REFLECT_DECLARE(RainPuddleVolumeComponent)

        /// @brief 有効な範囲の一覧（全部のシーンの分。アクティブでないオブジェクトの物は入らない）
        static const std::vector<RainPuddleVolumeComponent*>& GetActive() { return active_; }

        void Awake() override;
        void OnEnable() override;
        void OnDisable() override;
        bool RequiresComponent(const IComponent& other) const override;

        /// @brief 箱の中心と、中心から横・上・奥の面までのベクトル
        struct Box {
            Vector3 center{};
            Vector3 halfX{};
            Vector3 halfY{};
            Vector3 halfZ{};
        };
        Box GetBox() const;

        /// @brief 箱の幅・高さ・奥行き [m]（トランスフォームの拡大も掛かる）
        const Vector3& GetSize() const { return size_; }
        void SetSize(const Vector3& size);

        /// @brief 水たまりの量に掛ける倍率
        float GetAmount() const { return amount_; }
        void SetAmount(float amount) { amount_ = std::clamp(amount, 0.0f, 2.0f); }

    private:
        static inline std::vector<RainPuddleVolumeComponent*> active_;

        Vector3 size_{ 4.0f, 2.0f, 4.0f };
        float amount_ = 0.0f;
        TransformComponent* transform_ = nullptr;
    };
}
