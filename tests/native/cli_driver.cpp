// Test adapter only: every invocation exercises the production CLI engine in a
// separate process; no test options/environment are present in the real entry.
#include "cli.hpp"
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <streambuf>
#include <string_view>
#include <thread>
#ifdef TRANSCRIBE_TEST_WRAP_READ
#include <cerrno>
#include <unistd.h>
extern "C" ssize_t __real_read(int, void*, size_t);
extern "C" ssize_t __wrap_read(int fd, void* buffer, size_t count) {
    static unsigned stdin_reads = 0;
    if (fd == STDIN_FILENO && std::getenv("TRANSCRIBE_TEST_STDIN_ERROR") && stdin_reads++ == 1) {
        constexpr char marker[] = "TEST injected stdin EIO after partial answer\n";
        write(STDERR_FILENO, marker, sizeof(marker) - 1);
        errno = EIO;
        return -1;
    }
    return __real_read(fd, buffer, count);
}
#endif

namespace {
// Test-only delivery at the precise prompt-flush/input-wait boundary. No
// readiness delay or control environment is added to the production entrypoint.
class InterruptPromptBuffer final : public std::streambuf {
public:
    explicit InterruptPromptBuffer(std::streambuf* sink) : sink_(sink) {}
protected:
    std::streamsize xsputn(const char* data, std::streamsize count) override {
        if (std::string_view(data, static_cast<std::size_t>(count)).find("Overwrite? (Y/n)") != std::string_view::npos)
            pending_ = true;
        return sink_->sputn(data, count);
    }
    int_type overflow(int_type value) override {
        return traits_type::eq_int_type(value, traits_type::eof()) ? traits_type::not_eof(value) : sink_->sputc(traits_type::to_char_type(value));
    }
    int sync() override {
        const int result = sink_->pubsync();
        if (pending_ && !sent_) { sent_ = true; std::raise(SIGINT); }
        return result;
    }
private:
    std::streambuf* sink_;
    bool pending_ = false, sent_ = false;
};
void trace(const std::string& line) {
    if (const char* path = std::getenv("TRANSCRIBE_TEST_TRACE")) { std::ofstream out(transcribe::path_from_utf8(path), std::ios::app); out << line << '\n'; }
}
int entry(const std::vector<std::string>& args) {
    InterruptPromptBuffer prompt_buffer(std::cerr.rdbuf());
    std::ostream prompt_errors(&prompt_buffer);
    auto& errors = std::getenv("TRANSCRIBE_TEST_INTERRUPT_PROMPT") ? prompt_errors : std::cerr;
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
        }, std::cin, std::cout, errors, transcribe::stderr_is_terminal(),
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
