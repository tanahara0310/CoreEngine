#pragma once

#include <d3d12.h>
#include <cmath>
#include <cstdint>

#include "Math/MathCore.h"
#include "Math/Frustum.h"
#include "Graphics/Render/RenderViewType.h"

/// @file
/// @brief 1 ビュー分の描画パラメータ（フレーム内不変のスナップショット）

namespace CoreEngine
{
    class Camera;

    /// @brief 描画・カリング・RT が参照するビュー情報
    /// @details フレーム先頭で 1 回だけ構築し、以降は書き換えない「値」。
    ///          カメラを描画側が直接読むと読み取り時刻で答えが変わるため、行列を確定させて配る。
    /// @note ジッタは projection に注入済み。派生する行列とフラスタムはすべてこれから導出する。
    struct ViewInfo {
        /// @brief このビューを作ったカメラ
        /// @details スプライト・空・パーティクルなど、行列ではなくカメラそのものを
        ///          受け取る描画が使う。行列で足りるものは下の行列群を参照すること。
        const Camera* camera = nullptr;

        RenderViewType type = RenderViewType::GameView;

        Matrix4x4 viewMatrix{};
        Matrix4x4 projection{};        ///< TAA ジッタ適用後
        Matrix4x4 viewProjection{};
        Matrix4x4 invViewProjection{}; ///< 深度からのワールド座標復元用

        Vector3 position{ 0.0f, 0.0f, 0.0f };
        Frustum frustum{};

        float nearZ = 0.1f;
        float farZ = 1000.0f;
        Vector2 jitterNdc{ 0.0f, 0.0f };

        /// @brief gCamera（CameraForGPU = 視点ワールド座標）の CBV アドレス（0 = 未確保）
        D3D12_GPU_VIRTUAL_ADDRESS cameraCBV = 0;

        bool isValid = false;

        /// @brief ジッタを外したプロジェクション行列
        Matrix4x4 UnjitteredProjection() const
        {
            Matrix4x4 result = projection;
            // 透視投影は奥行きの行、平行投影は平行移動の行に、ジッタが入っている
            const int row = (std::fabs(projection.m[2][3]) > 0.5f) ? 2 : 3;
            result.m[row][0] -= jitterNdc.x;
            result.m[row][1] -= jitterNdc.y;
            return result;
        }
    };

    /// @brief 1 フレーム分の全ビュー（ビュー種別で引く）
    class FrameViews {
    public:
        static constexpr size_t kViewCount = 1; ///< RenderViewType の要素数

        /// @brief ビューを登録する
        void Set(RenderViewType type, const ViewInfo& view)
        {
            const size_t index = ToIndex(type);
            if (index < kViewCount) {
                views_[index] = view;
                views_[index].type = type;
            }
        }

        /// @brief ビューを取得する（未登録なら isValid == false の無効ビュー）
        const ViewInfo& Get(RenderViewType type) const
        {
            const size_t index = ToIndex(type);
            return (index < kViewCount) ? views_[index] : kInvalidView;
        }

        /// @brief ビューが登録されているか
        bool Has(RenderViewType type) const { return Get(type).isValid; }

        /// @brief GameView のビュー（描画の主経路）
        const ViewInfo& GameView() const { return Get(RenderViewType::GameView); }

    private:
        static size_t ToIndex(RenderViewType type) { return static_cast<size_t>(type); }

        static inline const ViewInfo kInvalidView{};

        ViewInfo views_[kViewCount]{};
    };
}
