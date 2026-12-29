#pragma once

#include "Utility/CVar/CVar.h"

namespace CoreEngine
{
    /// @brief 小さく描いた絵を、画面の大きさへ直す方式
    enum class UpscaleMethod : int {
        Off = 0,     ///< 使わない（画面の大きさで描く）
        Auto = 1,    ///< DLSS が使えれば DLSS、使えなければ FSR
        DLSS = 2,    ///< NVIDIA の GPU 用
        FSR = 3,     ///< どの GPU でも
        Stretch = 4, ///< 重ねずに引き伸ばすだけ（比べる用）
    };

    /// @brief どれだけ小さく描くか
    enum class UpscaleQuality : int {
        Native = 0,      ///< 等倍
        Quality = 1,     ///< 高画質（1.5 倍に広げる）
        Balanced = 2,    ///< バランス（1.7 倍に広げる）
        Performance = 3, ///< 速さ優先（2 倍に広げる）
    };

    /// @brief 超解像の設定（プロジェクトの設定に保存する）
    namespace UpscaleCVars
    {
        extern CVar<int> Method;
        extern CVar<int> Quality;
    }

    /// @brief 超解像の、今の設定から決まる値
    namespace Upscaling
    {
        /// @brief 実際に使う方式（自動と、使えない方式の代わりを決めた後の値）
        UpscaleMethod GetActiveMethod();

        /// @brief 画面の大きさに対する、描く大きさの割合
        float GetRenderScale();
    }
}
