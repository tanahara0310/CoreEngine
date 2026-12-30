#include "pch.h"
#include "LightProfile.h"

#include "Math/MathCore.h"
#include "Utility/File/ReadFileText.h"

#include <DirectXPackedVector.h>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <numbers>
#include <vector>

namespace CoreEngine
{
    namespace
    {
        constexpr float kPi = std::numbers::pi_v<float>;
        constexpr size_t kMaxAngles = 4096; ///< 1 方向の角度の数の上限

        /// @brief 空白とカンマで区切った数を順に読む
        class NumberReader
        {
        public:
            explicit NumberReader(std::string_view text) : text_(text) {}

            bool Next(float& value)
            {
                const size_t begin = text_.find_first_not_of(" \t\r\n,");
                if (begin == std::string_view::npos) {
                    return false;
                }
                text_.remove_prefix(text_[begin] == '+' ? begin + 1 : begin);
                const auto [end, code] = std::from_chars(text_.data(), text_.data() + text_.size(), value);
                if (code != std::errc{} || !std::isfinite(value)) {
                    return false;
                }
                text_.remove_prefix(static_cast<size_t>(end - text_.data()));
                return true;
            }

            bool Next(std::vector<float>& values)
            {
                return std::ranges::all_of(values, [this](float& value) { return Next(value); });
            }

            bool Skip(size_t count)
            {
                float ignored = 0.0f;
                for (size_t i = 0; i < count; ++i) {
                    if (!Next(ignored)) {
                        return false;
                    }
                }
                return true;
            }

        private:
            std::string_view text_;
        };

        /// @brief 小さい順に並んだ角度の中で、angle をはさむ 2 つの番号と、その間の割合
        struct AngleSpan {
            size_t low = 0;
            size_t high = 0;
            float blend = 0.0f;
        };

        AngleSpan FindSpan(const std::vector<float>& angles, float angle)
        {
            const size_t high = static_cast<size_t>(std::ranges::upper_bound(angles, angle) - angles.begin());
            if (high == 0) {
                return {};
            }
            if (high == angles.size()) {
                return { high - 1, high - 1, 0.0f };
            }
            const float width = angles[high] - angles[high - 1];
            return { high - 1, high, width > 0.0f ? (angle - angles[high - 1]) / width : 0.0f };
        }

        /// @brief 測ってある水平角の範囲へ、対称の決まりに沿って折り返す
        float FoldHorizontal(float degrees, const std::vector<float>& angles)
        {
            const float first = angles.front();
            const float last = angles.back();
            if (last - first >= 359.0f || angles.size() == 1) {
                return degrees;
            }
            if (first >= 89.0f) {
                // 90～270 度だけ測った物：90-270 度の面を境に、向かい側を折り返す
                return degrees < 90.0f ? 180.0f - degrees : degrees > 270.0f ? 540.0f - degrees : degrees;
            }
            const float half = degrees > 180.0f ? 360.0f - degrees : degrees;
            return last <= 91.0f && half > 90.0f ? 180.0f - half : half;
        }
    }

    bool LightProfile::Parse(std::string_view text, LightProfile& out, std::string& error)
    {
        // 見出しは TILT= の行で終わる
        const size_t tilt = text.find("TILT=");
        const size_t lineEnd = tilt == std::string_view::npos ? tilt : text.find('\n', tilt);
        if (lineEnd == std::string_view::npos) {
            error = "TILT= の行がありません";
            return false;
        }
        NumberReader reader(text.substr(lineEnd));
        if (text.substr(tilt + 5, 7) == "INCLUDE") {
            float count = 0.0f;
            if (!reader.Skip(1) || !reader.Next(count) || count < 0.0f || count > static_cast<float>(kMaxAngles)
                || !reader.Skip(static_cast<size_t>(count) * 2)) {
                error = "TILT の表が途中で切れています";
                return false;
            }
        }

        // ランプの数・光束・倍率・垂直角の数・水平角の数・測り方の型・長さの単位・幅・長さ・高さ・安定器の倍率・予備・電力
        std::vector<float> header(13);
        if (!reader.Next(header)) {
            error = "数の並びが途中で切れています";
            return false;
        }
        const float verticalCount = header[3];
        const float horizontalCount = header[4];
        if (header[5] != 1.0f) {
            error = "測り方が型 C ではありません";
            return false;
        }
        if (verticalCount < 1.0f || horizontalCount < 1.0f || verticalCount > static_cast<float>(kMaxAngles)
            || horizontalCount > static_cast<float>(kMaxAngles)) {
            error = "角度の数が正しくありません";
            return false;
        }
        std::vector<float> verticals(static_cast<size_t>(verticalCount));
        std::vector<float> horizontals(static_cast<size_t>(horizontalCount));
        std::vector<float> candelas(verticals.size() * horizontals.size());
        if (!reader.Next(verticals) || !reader.Next(horizontals) || !reader.Next(candelas)) {
            error = "光度の表が途中で切れています";
            return false;
        }
        if (!std::ranges::is_sorted(verticals) || !std::ranges::is_sorted(horizontals)) {
            error = "角度が小さい順に並んでいません";
            return false;
        }

        const float peak = *std::ranges::max_element(candelas);
        if (!(peak > 0.0f)) {
            error = "光度が全部 0 です";
            return false;
        }

        out = LightProfile{};
        out.peakCandela = peak * header[2] * header[10];
        float total = 0.0f;
        for (uint32_t column = 0; column < kHorizontalSteps; ++column) {
            const float horizontal = 360.0f * static_cast<float>(column) / static_cast<float>(kHorizontalSteps);
            const AngleSpan h = FindSpan(horizontals, FoldHorizontal(horizontal, horizontals));
            for (uint32_t row = 0; row < kVerticalSteps; ++row) {
                const float vertical = 180.0f * static_cast<float>(row) / static_cast<float>(kVerticalSteps - 1);
                float value = 0.0f;
                if (vertical >= verticals.front() - 0.01f && vertical <= verticals.back() + 0.01f) {
                    const AngleSpan v = FindSpan(verticals, vertical);
                    const auto at = [&](size_t horizontalIndex) {
                        const float* const line = candelas.data() + horizontalIndex * verticals.size();
                        return std::lerp(line[v.low], line[v.high], v.blend);
                    };
                    value = (std::max)(std::lerp(at(h.low), at(h.high), h.blend) / peak, 0.0f);
                }
                const uint32_t index = column * kVerticalSteps + row;
                out.samples[index / 2] |=
                    static_cast<uint32_t>(DirectX::PackedVector::XMConvertFloatToHalf(value)) << ((index & 1) * 16);

                // 1 マスが受け持つ立体角を掛けて足す
                const float step = kPi / static_cast<float>(kVerticalSteps - 1);
                const float center = static_cast<float>(row) * step;
                const float band = std::cos((std::max)(center - 0.5f * step, 0.0f)) - std::cos((std::min)(center + 0.5f * step, kPi));
                total += value * band * (2.0f * kPi / static_cast<float>(kHorizontalSteps));
            }
        }
        out.solidAngle = total;
        return true;
    }

    bool LightProfile::LoadFile(const std::filesystem::path& path, LightProfile& out, std::string& error)
    {
        const std::string text = ReadFileText(path);
        if (text.empty()) {
            error = "ファイルを開けません";
            return false;
        }
        return Parse(text, out, error);
    }
}
