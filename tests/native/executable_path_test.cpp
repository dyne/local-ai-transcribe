#include "executable_path.hpp"
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
int test(const std::filesystem::path& expected) {
    try {
        const auto executable = transcribe::executable_path();
        if (!executable.is_absolute() || !std::filesystem::is_regular_file(executable) ||
            !std::filesystem::equivalent(executable.parent_path(), expected))
            throw std::runtime_error("Executable location differs from its real bundle");
        std::ifstream marker(executable.parent_path() / "bundle-marker.txt");
        std::string text; std::getline(marker, text);
        if (text != "real-executable-bundle") throw std::runtime_error("Executable bundle marker not found");
        std::cout << "PASS OS executable location and adjacent bundle marker\n";
        return 0;
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
} // namespace
#ifdef _WIN32
int wmain(int argc, wchar_t** argv) { return argc == 2 ? test(argv[1]) : 2; }
#else
int main(int argc, char** argv) { return argc == 2 ? test(argv[1]) : 2; }
#endif
