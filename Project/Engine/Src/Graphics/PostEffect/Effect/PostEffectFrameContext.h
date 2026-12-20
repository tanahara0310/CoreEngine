#pragma once
#include "Math/Vector/Vector3.h"

namespace CoreEngine {

    struct ViewInfo;

    /// @brief 毎フレーム全ポストエフェクトへ配られる文脈
    /// @details エフェクト固有の値注入をこの 1 経路に集約し、フレームワーク側の分岐をなくす。
    /// @note 載せるのはサービス（Manager のポインタ）ではなくデータ。
    ///       太陽の向きが要るなら太陽の向きだけを渡す。
    struct PostEffectFrameContext {
        /// @brief 実際に描画へ使われたビュー（フレーム先頭で確定したスナップショット）
        /// @details 別のカメラの行列を使うと投影位置がずれるため、必ずこれを使うこと
        const ViewInfo* view = nullptr;

        /// @brief 太陽光の進行方向（正規化済み）。太陽の見える向きはこの逆ベクトル
        Vector3 sunDirection{};

        /// @brief sunDirection が有効か（大気システムが無いシーンでは false）
        bool sunDirectionValid = false;

        /// @brief 大気が描く太陽の視半径 [rad]
        float sunAngularRadiusRad = 0.0f;

        /// @brief 大気が描く太陽の円の明るさの倍率（太陽の照度に掛ける値）
        float sunDiskLuminanceScale = 0.0f;

        /// @brief 前フレームからの経過時間 [秒]
        float deltaTime = 0.0f;

        /// @brief 前フレームからの実経過時間 [秒]（停止中・タイムスケール 0 でも進む）
        float unscaledDeltaTime = 0.0f;

        /// @brief 今フレームのトーンマップの露出 [EV]（手動と自動の合計）
        /// @details 露出前の色にしきい値や基準の明るさを当てるエフェクトは、これを掛けた明るさで比べる
        float exposureEV = 0.0f;
    };
}
