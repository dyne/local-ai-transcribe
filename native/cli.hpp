#pragma once
#include "runtime_policy.hpp"
#include "transcript.hpp"
#include <atomic>
#include <istream>
#include <span>
#include <stop_token>

namespace transcribe {
struct CliOptions {
    std::vector<std::filesystem::path> inputs;
    RuntimeRequest runtime;
    PreprocessingSettings preprocessing;
    TranscriptFormat format = TranscriptFormat::srt;
    std::optional<std::filesystem::path> output_dir, profile_output;
    std::optional<std::string> language;
    double chunk_seconds = 30;
    double resume_seconds = 0;
    bool recursive = false, yes = false, profile = false, verbose = false;
    bool preview = false;
};
struct FileResponse {
    int exit_code = 0;
    std::string reason;
    std::vector<std::string> details;
};
class RuntimeCreationError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};
void check_interrupted();
bool interruption_requested();
using StageObserver = std::function<void(const char*)>;
// Borrowed, synchronous output for one completely decoded source window.
// Once delivery begins, all cues and source-end progress form one stop boundary.
using WindowCueConsumer = std::function<void(std::span<const SubtitleCue>, double, std::optional<double>)>;
struct CliRuntime {
    std::string device;
    std::filesystem::path model;
    std::function<FileResponse(const std::filesystem::path&, const CliOptions&, FilePreprocessor&,
        const CueConsumer&, const WindowProgress&, const StageObserver&)> transcribe;
    std::string model_label{};
    // Optional bounded-window route. Legacy and existing injected callers keep
    // the individual-cue route above and its established stop semantics.
    std::function<FileResponse(const std::filesystem::path&, const CliOptions&, FilePreprocessor&,
        const WindowCueConsumer&, const WindowProgress&, const StageObserver&)> transcribe_windows{};
};
using PreparationStarted = std::function<void(const std::string&)>;
using CliRuntimeFactory = std::function<CliRuntime(const CliOptions&, const RuntimeLogger&, const PreparationStarted&)>;
inline constexpr std::string_view media_extensions = "3g2;3gp;aac;ac3;adts;aif;aiff;amr;ape;asf;au;avi;caf;flac;flv;latm;loas;m2ts;m4a;m4b;m4v;mka;mkv;mov;mp2;mp3;mp4;mpeg;mpg;mts;mxf;oga;ogg;ogv;opus;ts;vob;wav;wave;weba;webm;wma;wmv";
enum class BatchFileResult { saved, previewed, skipped, failed };
// All notifications are synchronous on the calling thread. Arguments are borrowed.
struct BatchObserver {
    std::function<void(std::size_t)> files_found;
    std::function<void(const std::filesystem::path&)> file_started;
    std::function<void(BatchFileResult, const std::filesystem::path&)> file_finished;
    std::function<void(std::string_view)> stage;
    std::function<void(std::string_view)> device;
    std::function<void(std::string_view)> error;
    std::function<void(std::string_view)> warning;
    WindowProgress progress;
    std::function<void()> cue_written;
    std::function<void(const std::filesystem::path&)> output_opened;
    std::function<std::optional<double>(const std::filesystem::path&)> resume_duration;
    RuntimeLogger runtime_message;
    // When supplied, check each pending file and its destination before model setup.
    std::function<void(const std::filesystem::path&)> probe_input;
    // Confirmed only after successful factory return and the post-setup stop
    // check. device and on_model_selected retain their preparation callbacks.
    std::function<void(std::string_view device, std::string_view model)> runtime_ready;
};
int run_batch(CliOptions options, const CliRuntimeFactory& factory, std::istream& input,
              std::ostream& errors, bool terminal, bool sampling_available,
              const BatchObserver& observer = {}, std::stop_token stop = {},
              bool keep_existing = false);
int run_cli(const std::vector<std::string>& arguments, const std::filesystem::path& base_dir,
            const CliRuntimeFactory& factory, std::istream& input, std::ostream& output,
            std::ostream& errors, bool terminal, bool sampling_available = true,
            bool preview = false, const BatchObserver& observer = {});
std::string path_text(const std::filesystem::path& path);
std::filesystem::path path_from_utf8(std::string_view text);
bool stderr_is_terminal();
} // namespace transcribe
