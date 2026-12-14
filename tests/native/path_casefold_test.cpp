#include "path_casefold.hpp"
#include <iostream>
#include <stdexcept>
int main() {
    try {
        for (const auto& [code, expected] : transcribe::detail::path_casefold) {
            std::string text;
            if (code < 0x800) { text += static_cast<char>(0xc0 | (code >> 6)); text += static_cast<char>(0x80 | (code & 63)); }
            else if (code < 0x10000) { text += static_cast<char>(0xe0 | (code >> 12)); text += static_cast<char>(0x80 | ((code >> 6) & 63)); text += static_cast<char>(0x80 | (code & 63)); }
            else { text += static_cast<char>(0xf0 | (code >> 18)); text += static_cast<char>(0x80 | ((code >> 12) & 63)); text += static_cast<char>(0x80 | ((code >> 6) & 63)); text += static_cast<char>(0x80 | (code & 63)); }
            if (transcribe::path_casefold(text) != expected) throw std::runtime_error("Unicode casefold entry differs");
        }
        if (transcribe::path_casefold("STRASSE") != "strasse" || transcribe::path_casefold("\xc4\xb0") != "i\xcc\x87" || transcribe::path_casefold("Stra\xc3\x9f" "e") != "strasse") throw std::runtime_error("Casefold expansion differs");
        std::cout << "PASS Unicode14 casefold mappings and ASCII/expansion keys\n"; return 0;
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
