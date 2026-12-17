#pragma once
#include <algorithm>
#include <limits>
#include <string>
#include <string_view>

namespace transcribe::detail {
// Keep native file-clock ticks and their existing decimal wire format. Some
// libc++ file clocks use signed 128-bit ticks, without iostream overloads.
template<class Tick>
std::string checkpoint_ticks(Tick ticks) {
    static_assert(std::numeric_limits<Tick>::is_integer && std::numeric_limits<Tick>::is_signed);
    const bool negative = ticks < 0;
    // Work in the negative range so the minimum signed value never overflows.
    if (!negative) ticks = -ticks;
    std::string text;
    do {
        text.push_back(static_cast<char>('0' - ticks % 10));
        ticks /= 10;
    } while (ticks != 0);
    if (negative) text.push_back('-');
    std::reverse(text.begin(), text.end());
    return text;
}

inline bool same_checkpoint_ticks(std::string_view recorded, std::string_view actual) {
    if (recorded.empty()) return false;
    bool negative = false;
    if (recorded.front() == '-' || recorded.front() == '+') {
        negative = recorded.front() == '-';
        recorded.remove_prefix(1);
    }
    if (recorded.empty() || recorded.find_first_not_of("0123456789") != std::string_view::npos)
        return false;
    const auto first = recorded.find_first_not_of('0');
    if (first == std::string_view::npos) return actual == "0";
    recorded.remove_prefix(first);
    const bool actual_negative = actual.starts_with('-');
    if (negative != actual_negative) return false;
    if (actual_negative) actual.remove_prefix(1);
    return recorded == actual;
}
} // namespace transcribe::detail
