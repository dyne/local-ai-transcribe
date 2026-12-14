// Test adapter only: every invocation exercises the production CLI engine in a
// separate process; no test options/environment are present in the real entry.
#include "cli.hpp"
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <thread>

namespace {
void trace(const std::string& line) {
    if (const char* path = std::getenv("TRANSCRIBE_TEST_TRACE")) { std::ofstream out(transcribe::path_from_utf8(path), std::ios::app); out << line << '\n'; }
}
int entry(const std::vector<std::string>& args) {
    return transcribe::run_cli(args, std::filesystem::current_path(),
        [](const transcribe::CliOptions& options, const transcribe::RuntimeLogger&, const transcribe::PreparationStarted& preparing) {
            trace("runtime");
            auto selection = transcribe::resolve_device_selection(options.runtime.device_preference, [] { return std::vector<std::string>{"CPU", "GPU"}; });
            if (options.runtime.model_arg == "__setup_fail__") throw transcribe::ModelSetupError("Model download required but offline mode is enabled.");
            if (options.runtime.model_arg == "__pipeline_fail__") throw transcribe::ModelSetupError("Failed to create WhisperPipeline on CPU.");
            preparing(selection.selected);
            const auto* delay = std::getenv("TRANSCRIBE_TEST_PREPARE_DELAY_MS");
            std::this_thread::sleep_for(std::chrono::milliseconds(delay ? std::stoi(delay) : 25));
            return transcribe::CliRuntime{selection.selected, "model", [](const auto& path, const transcribe::CliOptions& opts, auto&, const auto& emit, const auto& progress, const auto& stage) {
                trace("file " + transcribe::path_text(path) + " chunk=" + std::to_string(opts.chunk_seconds));
                std::ifstream in(path); std::string mode; std::getline(in, mode);
                stage("inference"); progress(0, 65);
                if (mode == "nospeech") return transcribe::FileResponse{2, "No speech detected.", {}};
                emit(transcribe::SubtitleCue{0.25, 1.5, "caff\xc3\xa8"});
                progress(3, 65);
                if (mode == "interrupt") { std::raise(SIGINT); transcribe::check_interrupted(); }
                if (mode == "terminate") { std::raise(SIGTERM); transcribe::check_interrupted(); }
                if (mode == "failure") return transcribe::FileResponse{5, "Inference failed.", {"test inference failure"}};
                if (mode == "slow") for (int i = 0; i < 500; ++i) { transcribe::check_interrupted(); std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
                progress(65, 65); return transcribe::FileResponse{};
            }};
        }, std::cin, std::cout, std::cerr, transcribe::stderr_is_terminal(),
#ifdef TRANSCRIBE_TEST_NO_PROFILE
        false
#else
        true // Exercise the available registration even in a profiling-OFF build.
#endif
    );
}
} // namespace
#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) args.push_back(transcribe::path_text(argv[i]));
    return entry(args);
}
#else
int main(int argc, char** argv) { return entry({argv + 1, argv + argc}); }
#endif
