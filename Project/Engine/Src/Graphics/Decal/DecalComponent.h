#pragma once

#include "GameObject/Component/Core/IComponent.h"
#include "Graphics/Asset/AssetRef.h"
#include "Math/MathCore.h"
#include "Reflection/Reflect.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace CoreEngine
{
    class TransformComponent;
    struct DecalDraw;
    struct DecalLook;

    /// @brief 箱の中に入っている面へ、絵を貼る部品（汚れ・ひび・ポスターなど）
    /// @details 箱の中心と向きはオブジェクトのトランスフォームで、オブジェクトの前（+Z）へ向けて映す。
    class DecalComponent final : public IComponent
    {
    public:
        const char* GetTypeName() const override { return "Decal"; }

        REFLECT_DECLARE(DecalComponent)

        /// @brief 有効なデカールの一覧（全部のシーンの分。アクティブでないオブジェクトの物は入らない）
        static const std::vector<DecalComponent*>& GetActive() { return active_; }

        /// @brief 重ねる順が同じときに上下を決める番号を 1 つ取る（後から取った番号ほど上）
        static uint64_t IssueSequence() { return nextSequence_++; }

        void Awake() override;
        void OnEnable() override;
        void OnDisable() override;
        void OnPropertyChanged(const Reflection::PropertyDescriptor& property) override;
        bool RequiresComponent(const IComponent& other) const override;

        /// @brief 貼る 1 枚分の値（貼れないときは空）
        std::optional<DecalDraw> BuildDraw() const;

        /// @brief 貼る見た目（.decal）をパスかファイル名で指す（空なら外す）
        void SetDecal(const std::string& path);
        std::string GetDecalPath() const { return decal_.GetPath(); }

        /// @brief 箱の幅・高さ・奥行き [m]（トランスフォームの拡大も掛かる）
        const Vector3& GetSize() const { return size_; }
        void SetSize(const Vector3& size);

        const Vector4& GetColor() const { return color_; }
        void SetColor(const Vector4& color) { color_ = color; }

        float GetOpacity() const { return opacity_; }
        void SetOpacity(float opacity) { opacity_ = std::clamp(opacity, 0.0f, 1.0f); }

        /// @brief 重ねる順（大きいほど上。同じなら後に作った方が上）
        int GetOrder() const { return order_; }
        void SetOrder(int order) { order_ = order; }

        /// @brief 並べた絵のうち、使う絵の番号（左上から右へ数える。数を超えたら頭へ戻る）
        int GetCell() const { return cell_; }
        void SetCell(int cell) { cell_ = (std::max)(cell, 0); }

        /// @brief この距離で消える [m]（手前の 2 割で薄くする）
        float GetVisibleDistance() const { return visibleDistance_; }
        void SetVisibleDistance(float distance) { visibleDistance_ = (std::max)(distance, 0.0f); }

    private:
        /// @brief 指している見た目を読む
        void LoadDecal();

        static inline std::vector<DecalComponent*> active_;
        static inline uint64_t nextSequence_ = 0;

        AssetRef<DecalAsset> decal_;
        Vector3 size_{ 1.0f, 1.0f, 0.2f };
        Vector4 color_{ 1.0f, 1.0f, 1.0f, 1.0f };
        float opacity_ = 1.0f;
        int order_ = 0;
        int cell_ = 0;
        float visibleDistance_ = 100.0f;

        TransformComponent* transform_ = nullptr;
        std::shared_ptr<const DecalLook> look_;
        uint64_t sequence_ = IssueSequence(); ///< 作った順
    };
}
