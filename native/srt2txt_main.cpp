#include "srt2txt.hpp"
#include <filesystem>
#include <iostream>

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    std::vector<std::string> arguments;
    for (int i = 1; i < argc; ++i) { const auto text = std::filesystem::path(argv[i]).u8string(); arguments.emplace_back(text.begin(), text.end()); }
    return transcribe::run_srt2txt(arguments, std::cout, std::cerr);
}
#else
int main(int argc, char** argv) { return transcribe::run_srt2txt({argv + 1, argv + argc}, std::cout, std::cerr); }
#endif
