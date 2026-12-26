#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace CoreEngine
{
    /// @brief バイト列を、JSON などの文字だけの形式に入れられる文字列（Base64）にする
    std::string EncodeBase64(std::span<const uint8_t> bytes);

    /// @brief Base64 の文字列をバイト列へ戻す
    /// @return 形が正しくなければ無し
    std::optional<std::vector<uint8_t>> DecodeBase64(std::string_view text);
}
