#include "cli.hpp"
#include "executable_path.hpp"
#include "native_job.hpp"
#ifdef TRANSCRIBE_BUILD_GUI
#include "desktop/app.hpp"
#endif
#include <exception>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

namespace {
int entry(const std::vector<std::string>& arguments) {
#ifdef TRANSCRIBE_BUILD_GUI
    if (arguments.empty()) return transcribe::desktop::run_desktop();
#endif
    std::filesystem::path base_dir;
    // Help needs no executable-location service, media, model or runtime.
    const bool help_only = arguments.size() == 1 && (arguments.front() == "--help" || arguments.front() == "-h");
    try { if (!help_only) base_dir = transcribe::executable_path().parent_path(); }
    catch (const std::exception& error) {
        std::cerr << "Error: " << error.what() << '\n';
        return 2;
    }
    transcribe::BatchObserver observer;
    if constexpr (!transcribe::native_media_preview) observer.resume_duration = [](const auto& path) { return transcribe::AudioReader(path).duration_seconds(); };
    if constexpr (transcribe::native_media_preview) observer.probe_input = transcribe::probe_native_media;
    return transcribe::run_cli(arguments, base_dir, transcribe::native_runtime_factory(), std::cin,
        std::cout, std::cerr, transcribe::stderr_is_terminal(), TRANSCRIBE_NATIVE_PROFILING != 0,
        transcribe::native_media_preview, observer);
}
} // namespace
#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    std::vector<std::string> arguments;
    for (int i = 1; i < argc; ++i) arguments.push_back(transcribe::path_text(argv[i]));
    return entry(arguments);
}
#else
int main(int argc, char** argv) {
    return entry({argv + 1, argv + argc});
}
#endif
