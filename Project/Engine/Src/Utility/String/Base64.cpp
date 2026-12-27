#include "pch.h"
#include "Base64.h"

#include <cstddef>

namespace CoreEngine
{
    namespace
    {
        constexpr std::string_view kDigits = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        constexpr char kPadding = '=';
        constexpr uint32_t kDigitBits = 6;
    }

    std::string EncodeBase64(std::span<const uint8_t> bytes)
    {
        std::string text;
        text.reserve((bytes.size() + 2) / 3 * 4);
        for (size_t i = 0; i < bytes.size(); i += 3) {
            uint32_t group = 0;
            for (size_t k = 0; k < 3; ++k) {
                group = (group << 8) | (i + k < bytes.size() ? bytes[i + k] : 0u);
            }
            // 3 バイトを 4 文字にする。足りないバイトの分は '=' で埋める
            for (size_t k = 0; k < 4; ++k) {
                const uint32_t digit = (group >> (kDigitBits * (3 - k))) & 0x3fu;
                text.push_back(i + k <= bytes.size() ? kDigits[digit] : kPadding);
            }
        }
        return text;
    }

    std::optional<std::vector<uint8_t>> DecodeBase64(std::string_view text)
    {
        if (text.size() % 4 != 0) {
            return std::nullopt;
        }
        size_t length = text.size();
        while (length > 0 && text.size() - length < 2 && text[length - 1] == kPadding) {
            --length;
        }

        std::vector<uint8_t> bytes;
        bytes.reserve(length * 3 / 4);
        uint32_t group = 0;
        uint32_t bits = 0;
        for (const char c : text.substr(0, length)) {
            const size_t digit = kDigits.find(c);
            if (digit == std::string_view::npos) {
                return std::nullopt;
            }
            group = (group << kDigitBits) | static_cast<uint32_t>(digit);
            bits += kDigitBits;
            if (bits >= 8) {
                bits -= 8;
                bytes.push_back(static_cast<uint8_t>(group >> bits));
            }
        }
        return bytes;
    }
}
