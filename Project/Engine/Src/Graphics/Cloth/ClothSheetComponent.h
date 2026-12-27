#pragma once

#include "GameObject/Component/Core/IComponent.h"
#include "Reflection/Reflect.h"

namespace CoreEngine
{
    class MeshRendererComponent;

    /// @brief 布にするための、細かく分けた四角い板を作る
    /// @details 同じオブジェクトの MeshRenderer に、縦に立てた格子の形（ClothSheetMeshGenerator）を渡す。
    ///          揺らすのは ClothComponent。
    class ClothSheetComponent final : public IComponent {
    public:
        const char* GetTypeName() const override { return "ClothSheet"; }

        REFLECT_BEGIN(ClothSheetComponent, "四角い布の形")
            REFLECT_ACCESSOR("width", "横の長さ", GetWidth, SetWidth, p.range = Range(0.05f, 20.0f, 0.05f),
                p.tooltip = "[m]")
            REFLECT_ACCESSOR("height", "縦の長さ", GetHeight, SetHeight, p.range = Range(0.05f, 20.0f, 0.05f),
                p.tooltip = "[m]")
            REFLECT_ACCESSOR("spacing", "粒子の間隔", GetSpacing, SetSpacing, p.range = Range(0.01f, 1.0f, 0.005f),
                p.tooltip = "[m]。狭いほど細かいひだができ、重くなる（半分にすると粒子は 4 倍）")
        REFLECT_END()

        void Awake() override;
        void OnPropertyChanged(const Reflection::PropertyDescriptor& property) override;
        bool RequiresComponent(const IComponent& other) const override;

        float GetWidth() const { return width_; }
        void SetWidth(float width) { width_ = width; }
        float GetHeight() const { return height_; }
        void SetHeight(float height) { height_ = height; }
        float GetSpacing() const { return spacing_; }
        void SetSpacing(float spacing) { spacing_ = spacing; }

        /// @brief 今の大きさで形を作り直す（材質は引き継ぐ）
        void RebuildMesh();

    private:
        MeshRendererComponent* meshRenderer_ = nullptr;
        float width_ = 1.5f;
        float height_ = 1.0f;
        float spacing_ = 0.05f;
    };
}
