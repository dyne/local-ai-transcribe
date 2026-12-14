#pragma once
#include "runtime_policy.hpp"
#include "transcript.hpp"
#include <atomic>
#include <istream>

namespace transcribe {
struct CliOptions {
    std::vector<std::filesystem::path> inputs;
    RuntimeRequest runtime;
    PreprocessingSettings preprocessing;
    TranscriptFormat format = TranscriptFormat::srt;
    std::optional<std::filesystem::path> output_dir, profile_output;
    std::optional<std::string> language;
    double chunk_seconds = 30;
    bool recursive = false, yes = false, profile = false, verbose = false;
};
struct FileResponse {
    int exit_code = 0;
    std::string reason;
    std::vector<std::string> details;
};
class Interrupted : public std::exception {
public:
    const char* what() const noexcept override { return "Interrupted"; }
};
void check_interrupted();
bool interruption_requested();
using StageObserver = std::function<void(const char*)>;
struct CliRuntime {
    std::string device;
    std::filesystem::path model;
    std::function<FileResponse(const std::filesystem::path&, const CliOptions&, FilePreprocessor&,
        const CueConsumer&, const WindowProgress&, const StageObserver&)> transcribe;
};
using PreparationStarted = std::function<void(const std::string&)>;
using CliRuntimeFactory = std::function<CliRuntime(const CliOptions&, const RuntimeLogger&, const PreparationStarted&)>;
int run_cli(const std::vector<std::string>& arguments, const std::filesystem::path& base_dir,
            const CliRuntimeFactory& factory, std::istream& input, std::ostream& output,
            std::ostream& errors, bool terminal, bool sampling_available = true);
std::string path_text(const std::filesystem::path& path);
std::filesystem::path path_from_utf8(std::string_view text);
bool stderr_is_terminal();
} // namespace transcribe
