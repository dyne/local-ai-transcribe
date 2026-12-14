#pragma once
#include "path_casefold_data.hpp"
#include <algorithm>
#include <string>

namespace transcribe {
inline std::string path_casefold(std::string_view text) {
    std::string result;
    for (std::size_t at = 0; at < text.size();) {
        const auto first = static_cast<unsigned char>(text[at]);
        if (first < 0x80) {
            result += static_cast<char>(first >= 'A' && first <= 'Z' ? first + ('a' - 'A') : first);
            ++at; continue;
        }
        std::size_t size = first >= 0xc2 && first <= 0xdf ? 2 : first >= 0xe0 && first <= 0xef ? 3 : first >= 0xf0 && first <= 0xf4 ? 4 : 1;
        std::uint32_t value = first & (size == 2 ? 0x1f : size == 3 ? 0xf : size == 4 ? 7 : 0xff);
        bool valid = size > 1 && at + size <= text.size();
        for (std::size_t i = 1; valid && i < size; ++i) {
            const auto next = static_cast<unsigned char>(text[at + i]);
            valid = (next & 0xc0) == 0x80;
            value = (value << 6) | (next & 0x3f);
        }
        valid = valid && !(size == 3 && value < 0x800) && !(size == 4 && value < 0x10000) && value <= 0x10ffff && !(value >= 0xd800 && value <= 0xdfff);
        if (!valid) { result += text[at++]; continue; }
        const auto found = std::lower_bound(detail::path_casefold.begin(), detail::path_casefold.end(), value,
            [](const auto& entry, auto code) { return entry.first < code; });
        if (found != detail::path_casefold.end() && found->first == value) result += found->second;
        else result.append(text.substr(at, size));
        at += size;
    }
    return result;
}
} // namespace transcribe
