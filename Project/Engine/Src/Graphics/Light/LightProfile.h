#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace CoreEngine
{
    /// @brief 配光（灯具が、向きごとにどれだけ強く光るか）
    /// @details 照明の会社が配る IES ファイル（LM-63・型 C）を読む。いちばん強い向きを 1 とした値を、
    ///          水平角 kHorizontalSteps 列 × 垂直角 kVerticalSteps 段に並べる（HLSL 側 LightProfile.hlsli と同じ並び）。
    struct LightProfile {
        static constexpr uint32_t kVerticalSteps = 128;  ///< 0～180 度（0 度 = 真下。両端を含む）
        static constexpr uint32_t kHorizontalSteps = 32; ///< 0～360 度（360 度は 0 度と同じ列）
        static constexpr uint32_t kWords = kVerticalSteps * kHorizontalSteps / 2;

        std::array<uint32_t, kWords> samples{}; ///< 16 ビットの小数を 2 つずつ詰めた並び
        float peakCandela = 0.0f;               ///< いちばん強い向きの光度 [cd]
        float solidAngle = 0.0f;                ///< 強さの割合を全部の向きで足した値 [sr]（光度に掛けると光束）

        /// @brief IES ファイルの中身を読む
        /// @param error 読めなかった訳
        static bool Parse(std::string_view text, LightProfile& out, std::string& error);

        /// @brief IES ファイルを読む
        static bool LoadFile(const std::filesystem::path& path, LightProfile& out, std::string& error);
    };
}
