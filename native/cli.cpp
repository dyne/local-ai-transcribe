#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif
#include "cli.hpp"
#include "native_profile.hpp"
#include "path_casefold.hpp"
#include "transcript_output.hpp"
#include "resume.hpp"
#include <fstream>

#include <algorithm>
#include <chrono>
#include <cerrno>
#include <cmath>
#include <condition_variable>
#include <csignal>
#include <iomanip>
#include <iostream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>
#ifdef _WIN32
#include <io.h>
#include <windows.h>
#else
#include <poll.h>
#include <unistd.h>
#endif

namespace transcribe {
namespace {
namespace fs = std::filesystem;
static_assert(std::atomic<std::sig_atomic_t>::is_always_lock_free);
std::atomic<std::sig_atomic_t> received_signal{0};
void signal_handler(int value) { received_signal.store(value, std::memory_order_relaxed); }
struct SignalScope {
#ifdef _WIN32
    using Handler = void (*)(int);
    Handler interrupt, terminate;
    SignalScope() : interrupt(std::signal(SIGINT, signal_handler)), terminate(std::signal(SIGTERM, signal_handler)) { received_signal = 0; }
    ~SignalScope() { std::signal(SIGINT, interrupt); std::signal(SIGTERM, terminate); }
#else
    struct sigaction interrupt{}, terminate{};
    SignalScope() {
        received_signal = 0;
        struct sigaction action{};
        action.sa_handler = signal_handler;
        sigemptyset(&action.sa_mask);
        // Do not restart a blocked overwrite prompt after cancellation.
        sigaction(SIGINT, &action, &interrupt); sigaction(SIGTERM, &action, &terminate);
    }
    ~SignalScope() { sigaction(SIGINT, &interrupt, nullptr); sigaction(SIGTERM, &terminate, nullptr); }
#endif
};
std::string trim(std::string value) {
    const auto first = value.find_first_not_of(" \t\r\n\v\f");
    if (first == std::string::npos) return {};
    return value.substr(first, value.find_last_not_of(" \t\r\n\v\f") - first + 1);
}
std::string lower(std::string value) {
    for (char& c : value) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return value;
}
bool listing(const CliOptions& options) { return lower(trim(options.runtime.device_preference)) == "list"; }
const char* usage = "usage: local-ai-transcribe [-h] [-R] [-y] [--format {srt,txt}] [options] [input_paths ...]\n";
void help(std::ostream& out, bool preview) {
    out << usage << '\n';
    if (preview) out << "Preview local media without a model or transcript output. Inference requires a production build.\n\n";
#if TRANSCRIBE_LEGACY_OPENVINO
    else out << "Transcribe local audio/video files to SRT subtitles or plain text beside each input using OpenVINO Whisper.\n\n";
#else
    else out << "Production transcription with whisper.cpp CPU fallback. Transcribe local audio/video to SRT or TXT.\n\n";
#endif
    out << R"(
positional arguments:
  input_paths           Local media files, or directories when --recursive is set.

options:
  -h, --help            show this help message and exit
  -R, --recursive       Find eligible audio/video files recursively within input directories.
  -y, --yes             Approve overwrite prompts for explicit files; recursive mode still skips non-empty output.
  --format {srt,txt}    Output format (default: srt).
)";
    if (preview) out << "  --device list         Show that preview has no inference devices.\n";
#if TRANSCRIBE_LEGACY_OPENVINO
    else out << R"(
  --device DEVICE       Device preference order, or 'list' (default: NPU,GPU,CPU).
  --model MODEL         OpenVINO model directory or Hugging Face org/repo; otherwise download the device default.
  --offline             Use local/cached models only; never download.
  --language LANGUAGE   Whisper language token, e.g. <|en|>.
)";
#else
    else out <<
#if TRANSCRIBE_HAS_OPENVINO
                "  --device DEVICE       NPU,GPU,CPU in preference order or 'list'. OpenVINO on supported Intel hardware.\n"
#if TRANSCRIBE_VULKAN
                "                        Vulkan on supported GPUs.\n"
#endif
                "  --model MODEL         OpenVINO export directory, OpenVINO/repo, exact GGML file or pinned repo@revision/filename.\n"
#else
#if TRANSCRIBE_METAL
                "  --device DEVICE       GPU,CPU in preference order or 'list'. Metal on supported GPUs.\n"
#elif TRANSCRIBE_VULKAN
                "  --device DEVICE       GPU,CPU in preference order or 'list'. Vulkan on supported GPUs.\n"
#else
                "  --device DEVICE       Preference order or 'list'; this build supports CPU only.\n"
#endif
                "  --model MODEL         Exact local GGML file or pinned repo@revision/filename; fetch only that file if absent.\n"
#endif
                "  --offline             Resolve only local/shared-cache weights; never fetch.\n"
                "  --language LANGUAGE   Auto detection (default), language code or legacy <|code|> token.\n"
                "  whisper.cpp uses verified GGML models and segment timestamps.\n";
#endif
    out << R"(
  --chunk-seconds CHUNK_SECONDS
                        Audio window in seconds, greater than 0 and at most 30 (default: 30).
  --silence-detect      Enable noise reduction and speech detection (default).
  --no-silence-detect   Disable noise reduction and speech detection.
  --vad-mode {0,1,2,3}
  --vad-min-speech-frames VAD_MIN_SPEECH_FRAMES
  --vad-min-speech-ratio VAD_MIN_SPEECH_RATIO
  --vad-min-utterance-ms VAD_MIN_UTTERANCE_MS
  --vad-hangover-ms VAD_HANGOVER_MS
  --output-dir OUTPUT_DIR
                        Override the default directory for output files.
  --profile             Record this run using optional native operation sampling (100 Hz).
  --profile-output PROFILE_OUTPUT
                        Profiling SVG path (default: profiles/<timestamp>.svg).
  --verbose             Print progress to stderr.
)";
}
int integer(const std::string& value) {
    std::size_t end = 0;
    const auto cleaned = trim(value);
    const int parsed = std::stoi(cleaned, &end);
    if (end != cleaned.size()) throw std::invalid_argument("invalid integer value: " + value);
    return parsed;
}
double real(const std::string& value) {
    std::size_t end = 0;
    const auto cleaned = trim(value);
    const double parsed = std::stod(cleaned, &end);
    if (end != cleaned.size()) throw std::invalid_argument("invalid float value: " + value);
    return parsed;
}
// argparse treats decimal negative numbers as values even for string options;
// other leading '-' tokens (known or unknown) are options. A lone '-' is a
// positional value. Its negative-number grammar deliberately excludes exponent
// notation and a trailing decimal point unless supplied with explicit '='.
bool negative_number(std::string_view value) {
    if (value.size() < 2 || value.front() != '-') return false;
    bool digit = false, point = false, fraction = false;
    for (const char c : value.substr(1)) {
        if (c >= '0' && c <= '9') { digit = true; if (point) fraction = true; }
        else if (c == '.' && !point) point = true;
        else return false;
    }
    return digit && (!point || fraction);
}
bool parse(const std::vector<std::string>& arguments, CliOptions& options) {
    const std::set<std::string> flags{"--help", "--recursive", "--yes", "--offline", "--timestamps", "--silence-detect", "--no-silence-detect", "--profile", "--verbose"};
    const std::set<std::string> values{"--format", "--device", "--model", "--language", "--chunk-seconds", "--vad-mode", "--vad-min-speech-frames", "--vad-min-speech-ratio", "--vad-min-utterance-ms", "--vad-hangover-ms", "--output-dir", "--profile-output"};
    const auto option_like = [&](const std::string& value) {
        if (value.size() < 2 || value.front() != '-') return false;
        if (!value.starts_with("--") && (value[1] == 'h' || value[1] == 'R' || value[1] == 'y')) return true;
        const auto prefix = value.substr(0, value.find('='));
        if (flags.contains(prefix) || values.contains(prefix)) return true;
        for (const auto& candidate : flags) if (candidate.starts_with(prefix)) return true;
        for (const auto& candidate : values) if (candidate.starts_with(prefix)) return true;
        return !negative_number(value) && value.find(' ') == std::string::npos;
    };
    bool positional = false, silence_on = false, silence_off = false;
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        auto key = arguments[i];
        if (positional || !option_like(key)) { options.inputs.push_back(path_from_utf8(key)); continue; }
        if (key == "--") { positional = true; continue; }
        if (!key.starts_with("--")) {
            bool show_help = false;
            for (std::size_t n = 1; n < key.size(); ++n) {
                if (key[n] == 'h') show_help = true;
                else if (key[n] == 'R') options.recursive = true;
                else if (key[n] == 'y') options.yes = true;
                else throw std::invalid_argument("unrecognized arguments: " + key);
            }
            if (show_help) return true;
            continue;
        }
        const auto equals = key.find('=');
        std::optional<std::string> value;
        if (equals != std::string::npos) { value = key.substr(equals + 1); key.resize(equals); }
        if (!flags.contains(key) && !values.contains(key)) {
            std::vector<std::string> matches;
            for (const auto& candidate : flags) if (candidate.starts_with(key)) matches.push_back(candidate);
            for (const auto& candidate : values) if (candidate.starts_with(key)) matches.push_back(candidate);
            if (matches.size() != 1) throw std::invalid_argument((matches.empty() ? "unrecognized arguments: " : "ambiguous option: ") + key);
            key = matches.front();
        }
        if (flags.contains(key)) {
            if (value) throw std::invalid_argument(key + ": ignored explicit argument '" + *value + "'");
            if (key == "--help") return true;
            if (key == "--recursive") options.recursive = true;
            if (key == "--yes") options.yes = true;
            if (key == "--offline") options.runtime.offline = true;
            if (key == "--profile") options.profile = true;
            if (key == "--verbose") options.verbose = true;
            if (key == "--silence-detect") { options.preprocessing.silence_detect = true; silence_on = true; }
            if (key == "--no-silence-detect") { options.preprocessing.silence_detect = false; silence_off = true; }
            continue;
        }
        if (!value) {
            if (i + 1 == arguments.size() || option_like(arguments[i + 1])) throw std::invalid_argument("argument " + key + ": expected one argument");
            value = arguments[++i];
        }
        try {
            if (key == "--format") {
                if (*value != "srt" && *value != "txt") throw std::invalid_argument("invalid choice: " + *value);
                options.format = *value == "srt" ? TranscriptFormat::srt : TranscriptFormat::txt;
            } else if (key == "--device") {
                if (options.preview && lower(trim(*value)) != "list")
                    throw std::invalid_argument("device selection requires a production build");
                options.runtime.device_preference = *value;
            }
            else if (key == "--model") options.runtime.model_arg = *value;
            else if (key == "--language") options.language = *value;
            else if (key == "--output-dir") options.output_dir = path_from_utf8(*value);
            else if (key == "--profile-output") options.profile_output = path_from_utf8(*value);
            else if (key == "--chunk-seconds") options.chunk_seconds = real(*value);
            else if (key == "--vad-mode") { options.preprocessing.vad.mode = integer(*value); if (options.preprocessing.vad.mode < 0 || options.preprocessing.vad.mode > 3) throw std::invalid_argument("invalid choice: " + *value); }
            else if (key == "--vad-min-speech-frames") options.preprocessing.vad.min_speech_frames = integer(*value);
            else if (key == "--vad-min-speech-ratio") options.preprocessing.vad.min_speech_ratio = real(*value);
            else if (key == "--vad-min-utterance-ms") options.preprocessing.vad.min_utterance_ms = integer(*value);
            else if (key == "--vad-hangover-ms") options.preprocessing.vad.hangover_ms = integer(*value);
        } catch (const std::exception& error) { throw std::invalid_argument("argument " + key + ": " + error.what()); }
    }
    if (silence_on && silence_off) throw std::invalid_argument("argument --no-silence-detect: not allowed with argument --silence-detect");
    if (options.inputs.empty() && !listing(options)) throw std::invalid_argument("provide one or more input files, or use --device list");
    if (!std::isfinite(options.chunk_seconds) || options.chunk_seconds <= 0 || options.chunk_seconds > 30)
        throw std::invalid_argument("--chunk-seconds must be greater than 0 and at most 30");
    return false;
}
fs::path output_path(const fs::path& input, const CliOptions& options) {
    auto output = options.output_dir ? *options.output_dir / input.filename() : input;
    output.replace_extension(options.format == TranscriptFormat::srt ? ".srt" : ".txt");
    return output;
}
bool paths_alias(const fs::path& left, const fs::path& right) {
    auto a = fs::weakly_canonical(left), b = fs::weakly_canonical(right);
#ifdef _WIN32
    a.make_preferred(); b.make_preferred();
    // Planned transcript paths may not exist yet, so equivalent() alone cannot
    // protect case aliases on Windows. Use the OS's ordinal case comparison.
    if (CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL) return true;
#else
    if (a == b) return true;
#endif
    std::error_code error;
    return fs::equivalent(left, right, error) && !error;
}
std::vector<fs::path> discover(const std::vector<fs::path>& roots,
                             const std::function<void()>& check, const BatchObserver& observer) {
    std::set<std::string> extensions;
    std::istringstream patterns{std::string(media_extensions)};
    for (std::string extension; std::getline(patterns, extension, ';');) extensions.insert("." + extension);
    for (const auto& root : roots) if (!fs::is_directory(root)) throw std::invalid_argument("Recursive input is not a directory: " + path_text(root));
    std::vector<fs::path> files;
    std::set<fs::path> visited;
    const auto visit = [&](auto&& self, const fs::path& directory) -> void {
        check();
        if (!visited.insert(fs::weakly_canonical(directory)).second) return;
        std::vector<fs::path> directories, media;
        for (const auto& entry : fs::directory_iterator(directory)) {
            check();
            if (entry.is_symlink()) continue;
            if (entry.is_directory()) directories.push_back(entry.path());
            else if (extensions.contains(lower(path_text(entry.path().extension()))) && entry.is_regular_file()) media.push_back(entry.path());
        }
        const auto order = [](const auto& a, const auto& b) { return path_casefold(path_text(a.filename())) < path_casefold(path_text(b.filename())); };
        std::stable_sort(media.begin(), media.end(), order); std::stable_sort(directories.begin(), directories.end(), order);
        files.insert(files.end(), media.begin(), media.end());
        if (observer.files_found) observer.files_found(files.size());
        for (const auto& child : directories) self(self, child);
    };
    for (const auto& root : roots) visit(visit, root);
    return files;
}
int fail(std::ostream& errors, const std::string& reason, const std::vector<std::string>& details = {}, int code = 1) {
    std::istringstream lines(reason); std::string line;
    if (std::getline(lines, line)) errors << "Error: " << line << '\n';
    while (std::getline(lines, line)) errors << "- " << line << '\n';
    for (const auto& detail : details) errors << "- " << detail << '\n';
    return code;
}
bool confirmation_line(std::istream& input, std::string& answer) {
#ifndef _WIN32
    if (&input == &std::cin) {
        // A signal can arrive after the prompt/check but before a blocking
        // getline starts. Poll and recheck cancellation even when no new input
        // arrives. Read one byte at a time so partial redirected lines cannot
        // enter another uninterruptible line read or hide buffered answers.
        answer.clear();
        while (true) {
            check_interrupted();
            pollfd descriptor{STDIN_FILENO, POLLIN, 0};
            const int ready = poll(&descriptor, 1, 100);
            check_interrupted();
            if (ready < 0) { if (errno == EINTR) continue; return false; }
            if (!ready) continue;
            char byte;
            const auto count = read(STDIN_FILENO, &byte, 1);
            check_interrupted();
            if (count < 0) { if (errno == EINTR) continue; return false; }
            if (count == 0) return !answer.empty();
            if (byte == '\n') return true;
            answer += byte;
        }
    }
#endif
    return static_cast<bool>(std::getline(input, answer));
}
bool confirm(const fs::path& path, std::istream& input, std::ostream& errors) {
    errors << "File exists: " << path_text(path) << '\n';
    while (true) {
        check_interrupted(); errors << "Overwrite? (Y/n) " << std::flush;
        std::string answer;
        if (!confirmation_line(input, answer)) { check_interrupted(); errors << '\n'; return false; }
        answer = path_casefold(normalize_transcript_text(answer));
        if (answer.empty() || answer == "y" || answer == "yes") return true;
        if (answer == "n" || answer == "no") return false;
        errors << "Please answer y or n.\n";
    }
}
class Preparation {
public:
    Preparation(std::ostream& errors, bool terminal) : errors_(errors), terminal_(terminal) {}
    void start(const std::string& device) {
        if (started_ && device_ == device) return;
        if (started_) finish(false);
        stopped_ = false;
        started_ = true; device_ = device;
        errors_ << "Preparing Whisper model on " << device << "...\n" << std::flush;
        if (terminal_) worker_ = std::thread([this] {
            std::unique_lock lock(mutex_); unsigned frame = 0;
            while (!changed_.wait_for(lock, std::chrono::milliseconds(200), [&] { return stopped_; })) {
                const auto glyph = "/-\\|"[frame % 4]; ++frame;
                errors_ << "\rPreparing model (" << device_ << "): " << glyph << " elapsed " << std::fixed << std::setprecision(1) << frame * 0.2 << "s" << std::flush;
            }
        });
    }
    void finish(bool success) {
        { std::lock_guard lock(mutex_); stopped_ = true; } changed_.notify_one();
        if (worker_.joinable()) { worker_.join(); errors_ << '\n'; }
        if (started_ && success) errors_ << "Model ready (" << device_ << ").\n";
        started_ = false;
    }
    ~Preparation() { finish(false); }
private:
    std::ostream& errors_; bool terminal_, started_ = false, stopped_ = false;
    std::string device_; std::mutex mutex_; std::condition_variable changed_; std::thread worker_;
};
} // namespace

std::string path_text(const fs::path& path) { const auto text = path.u8string(); return {text.begin(), text.end()}; }
fs::path path_from_utf8(std::string_view text) { return text.empty() ? fs::path(".") : fs::path(std::u8string(text.begin(), text.end())); }
bool stderr_is_terminal() {
#ifdef _WIN32
    return _isatty(_fileno(stderr)) != 0;
#else
    return isatty(STDERR_FILENO) != 0;
#endif
}
bool interruption_requested() { return received_signal != 0; }
void check_interrupted() { if (interruption_requested()) throw Interrupted(); }

int run_cli(const std::vector<std::string>& arguments, const fs::path& base_dir,
            const CliRuntimeFactory& factory, std::istream& input, std::ostream& output,
            std::ostream& errors, bool terminal, bool sampling_available, bool preview,
            const BatchObserver& observer) {
    SignalScope signals;
    CliOptions options; options.runtime.base_dir = base_dir; options.preview = preview;
    try {
        if (parse(arguments, options)) { help(output, preview); return 0; }
    } catch (const std::invalid_argument& error) {
        errors << usage << "local-ai-transcribe: error: " << error.what() << '\n';
        return 2;
    } catch (const std::exception& error) { return fail(errors, error.what(), {}, 2); }
    return run_batch(std::move(options), factory, input, errors, terminal, sampling_available, observer);
}

int run_batch(CliOptions options, const CliRuntimeFactory& factory, std::istream& input,
              std::ostream& errors, bool terminal, bool sampling_available,
              const BatchObserver& observer, std::stop_token stop, bool keep_existing) {
    const auto check = [&] {
        check_interrupted();
        if (stop.stop_requested()) throw Interrupted();
    };
    const auto report = [&](const std::string& reason, const std::vector<std::string>& details, int code) {
        if (observer.error) observer.error(details.empty() ? reason : reason + "\n" + details.front());
        return fail(errors, reason, details, code);
    };
    const auto finished = [&](BatchFileResult result, const fs::path& path) {
        if (observer.file_finished) observer.file_finished(result, path);
    };
    try {
        if (options.preview) {
            if (options.runtime.model_arg || options.language || options.runtime.offline)
                return report("Model setup options require a production build.", {}, 2);
            if (listing(options)) {
                errors << "Media preview has no inference devices. Transcription requires a production build.\n";
                return 0;
            }
            if (options.runtime.device_preference != default_device_preference)
                return report("Device selection requires a production build.", {}, 2);
            errors << "Media preview. Audio is analyzed without a model or transcript output.\n";
            if (options.output_dir && !fs::is_directory(*options.output_dir))
                return report("Choose an existing directory to preview the output destination: " +
                              path_text(*options.output_dir), {}, 2);
        }
        std::vector<fs::path> protected_inputs;
        struct ResumeCandidate { ResumePoint point; TranscriptStamp output, source; };
        std::map<fs::path, ResumeCandidate> candidates;
        const bool resumable = !options.preview && bool(observer.resume_duration);
        try {
            check();
            protected_inputs = options.inputs;
            if (options.recursive && !options.inputs.empty()) {
                options.inputs = discover(options.inputs, check, observer);
                if (options.inputs.empty()) throw std::invalid_argument("no eligible audio or video files found in the input directories");
                protected_inputs = options.inputs;
            } else if (observer.files_found) observer.files_found(options.inputs.size());
            if (!options.preview && (options.recursive || keep_existing || resumable) && !listing(options)) {
                std::vector<fs::path> pending;
                for (const auto& path : options.inputs) {
                    check();
                    const auto target = output_path(path, options);
                    const bool existing = fs::is_regular_file(fs::symlink_status(target));
                    // Explicit CLI overwrite choices retain precedence over importing an adjacent file.
                    if (resumable && existing && !paths_alias(path,target) &&
                        ((keep_existing || options.recursive) || (!options.yes && fs::exists(checkpoint_path(target))))) {
                        try {
                            const auto before = stamp(target);
                            const auto source = stamp(path);
                            const auto point = find_resume(path,target,options.format,observer.resume_duration(path),check);
                            if (!point && before.bytes) errors << "Could not verify resume information for " << path_text(target) << '\n';
                            if (point && before == stamp(target) && source == stamp(path)) {
                                if (point->complete) {
                                    errors << "Skipped: " << path_text(path) << " (verified complete output: " << path_text(target) << ")\n";
                                    finished(BatchFileResult::skipped,target);
                                    continue;
                                }
                                candidates.emplace(path, ResumeCandidate{*point,before,source});
                                pending.push_back(path);
                                continue;
                            }
                        } catch (const Interrupted&) { throw; }
                        catch (const std::exception& e) { errors << "Resume check: " << e.what() << '\n'; }
                    }
                    if ((keep_existing || options.recursive) && existing && fs::file_size(target) > 0 &&
                        (!keep_existing || !paths_alias(path, target))) {
                        errors << "Skipped: " << path_text(path) << " (existing output: " << path_text(target) << ")\n";
                        finished(BatchFileResult::skipped, target);
                    } else pending.push_back(path);
                }
                options.inputs = std::move(pending);
                if (options.inputs.empty()) return 0;
            }
        } catch (const std::invalid_argument& error) {
            if (observer.error) observer.error(error.what());
            errors << usage << "local-ai-transcribe: error: " << error.what() << '\n'; return 2;
        } catch (const fs::filesystem_error& error) {
            if (observer.error) observer.error(error.what());
            errors << usage << "local-ai-transcribe: error: " << error.what() << '\n'; return 2;
        }
        int status = 0;
        if (observer.probe_input && !listing(options)) {
            std::vector<fs::path> pending;
            if (observer.stage) observer.stage("validate");
            for (const auto& path : options.inputs) {
                check();
                const auto target = output_path(path, options);
                std::string operation = "Cannot read media: " + path_text(path);
                try {
                    if (!fs::is_regular_file(path)) throw std::invalid_argument("File does not exist or is not a regular file.");
                    errors << "Checking media: " << path_text(path) << '\n';
                    observer.probe_input(path);
                    check();
                    operation = "Cannot write transcript: " + path_text(target);
                    if (paths_alias(path, target)) throw std::invalid_argument("The transcript would replace the input.");
                    TranscriptOutput::probe(target,candidates.contains(path));
                    pending.push_back(path);
                } catch (const Interrupted&) { throw; }
                catch (const std::exception& error) {
                    status = report(operation, {error.what()}, 2);
                    finished(BatchFileResult::failed, path);
                }
            }
            options.inputs = std::move(pending);
            if (options.inputs.empty()) return status;
        }
        const auto safe_profile_output = [&](const fs::path& profile_path) {
            for (const auto& path : protected_inputs) {
                if (paths_alias(profile_path, path) || paths_alias(profile_path, output_path(path, options)) ||
                    (resumable && paths_alias(profile_path,checkpoint_path(output_path(path,options))))) {
                    errors << "Warning: profile output would replace input or transcript; profiling disabled.\n";
                    return false;
                }
            }
            return true;
        };
        NativeProfile profile(options.profile, sampling_available, options.profile_output.value_or(fs::path{}), errors, safe_profile_output);
        const StageObserver stage = [&](const char* name) { profile.stage(name); if (observer.stage) observer.stage(name); };
        const auto start = std::chrono::steady_clock::now();
        const auto logger = [&](const std::string& message) {
            constexpr std::string_view warning_prefix = "Warning: ";
            if (message.starts_with(warning_prefix)) {
                if (observer.warning) observer.warning(std::string_view(message).substr(warning_prefix.size()));
                errors << message << '\n';
                return;
            }
            if (observer.runtime_message) observer.runtime_message(message);
            if (options.verbose) {
                const auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
                std::ostringstream line; line << "[transcribe t+" << std::fixed << std::setprecision(2) << elapsed << "s] " << message << '\n'; errors << line.str();
            } else if (!observer.runtime_message && (message.starts_with("Model discovery") ||
                       message.starts_with("Model fetching") || message.starts_with("Model verification") ||
                       message.starts_with("Model ready") || message.starts_with("Model failure") ||
                       message.starts_with("Requested device order:") || message.starts_with("Available devices:") ||
                       message.starts_with("Backend:") || message.starts_with("Device ") ||
                       message.starts_with("Acceleration:"))) {
                errors << message << '\n' << std::flush;
            }
        };
        CliRuntime runtime;
        try {
            Preparation preparing(errors, terminal);
            if (observer.stage && !options.preview) observer.stage("model");
            runtime = factory(options, logger, [&](const auto& device) {
                preparing.start(device);
                if (observer.device) observer.device(device);
                if (observer.stage) observer.stage("compile");
            });
            check(); preparing.finish(true);
        } catch (const DeviceListRequested& listed) {
            if (listed.devices.empty()) return report("No OpenVINO devices detected.", {}, 1);
            for (const auto& device : listed.devices) errors << device << '\n';
            return 0;
        } catch (const ModelSetupError& error) {
            const std::string reason = error.what();
            return report(reason, {}, reason.starts_with("Model directory not found:") ? 2 : reason.starts_with("Failed to create WhisperPipeline on ") ? 4 : 3);
        } catch (const RuntimeCreationError& error) { return report(error.what(), {}, 4); }
        catch (const std::invalid_argument& error) { return report(error.what(), {}, 2); }
        if (!options.preview) {
            if (observer.device) observer.device(runtime.device);
            const auto label = runtime.model_label.empty() ? path_text(runtime.model.filename()) : runtime.model_label;
            if (options.runtime.on_model_selected) options.runtime.on_model_selected(runtime.device, label);
            if (observer.runtime_ready) observer.runtime_ready(runtime.device, label);
            errors << "Using device: " << runtime.device << "\nSelected model: " << label
                   << "\nUsing model: " << path_text(runtime.model) << '\n' << std::flush;
        }
        if (options.output_dir && !options.preview) {
            try { fs::create_directories(*options.output_dir); }
            catch (const fs::filesystem_error& error) { return report("Cannot create output directory.", {error.what()}, 2); }
        }
        for (std::size_t index = 0; index < options.inputs.size(); ++index) {
            check(); const auto& path = options.inputs[index];
            if (observer.file_started) observer.file_started(path);
            const auto file_failed = [&](const std::string& reason, const std::vector<std::string>& details, int code) {
                report(reason, details, code);
                finished(BatchFileResult::failed, path);
                if (!status) status = code;
            };
            std::error_code file_error;
            if (!fs::is_regular_file(path, file_error)) { file_failed("Input file not found or not a regular file: " + path_text(path), {}, 2); continue; }
            const auto target = output_path(path, options);
            try {
                if (fs::weakly_canonical(target) == fs::weakly_canonical(path) || (keep_existing && paths_alias(target, path))) { file_failed("Output would replace input: " + path_text(path), {}, 2); continue; }
            } catch (const fs::filesystem_error& error) { file_failed("Cannot write output: " + path_text(target), {error.what()}, 2); continue; }
            std::unique_ptr<FilePreprocessor> preprocessor;
            try { preprocessor = std::make_unique<FilePreprocessor>(options.preprocessing); }
            catch (const std::exception& error) { file_failed("Audio preprocessing failed.", {error.what()}, 6); return 6; }
            try {
                std::unique_ptr<TranscriptOutput> destination;
                std::optional<TranscriptWriter> writer;
                options.resume_seconds = 0;
                ResumePoint point;
                std::string separator;
                std::ifstream old_text;
                std::string expected_text;
                const auto candidate = candidates.find(path);
                const auto source = resumable ? std::optional(stamp(path)) : std::nullopt;
                const auto append_target = [&] {
                    const auto original = stamp(target);
                    return TranscriptOutput::append(target,check,[&, original] {
                        if (stamp(target) != original)
                            throw std::runtime_error("Transcript changed during resume. Original kept.");
                    });
                };
                if (candidate != candidates.end()) {
                    destination = append_target();
                    if (stamp(target) != candidate->second.output || source != candidate->second.source)
                        throw std::runtime_error("Media or transcript changed since the resume check.");
                    point = candidate->second.point;
                    options.resume_seconds = point.seconds;
                    separator = append_separator(target,options.format);
                    if (point.replay_text) {
                        old_text.open(target,std::ios::binary);
                        if (!next_transcript_line(old_text,expected_text))
                            throw std::runtime_error("Cannot verify the existing TXT prefix.");
                        errors << "Matching existing TXT against newly transcribed speech.\n";
                    }
                    errors << "Resuming " << path_text(target) << " at " << point.seconds << " s\n";
                } else if (resumable && keep_existing && fs::is_regular_file(fs::symlink_status(target)) && fs::file_size(target) == 0) {
                    destination = append_target();
                    if (fs::file_size(target) != 0) throw std::runtime_error("Transcript changed during setup.");
                } else if (!options.preview) {
                    destination = TranscriptOutput::open(target, options.yes, options.recursive || keep_existing,
                        [&] { return confirm(target, input, errors); },
                        [&](const std::string& message) { report("Cannot remove incomplete output: " + path_text(target), {message}, 2); if (!status) status = 2; });
                    if (!destination) { errors << "Skipped: " << path_text(path) << '\n'; finished(BatchFileResult::skipped, target); continue; }
                }
                std::optional<TxtHeader> header;
                if (destination && options.format == TranscriptFormat::txt)
                    header.emplace(*destination,path,target,options,runtime,point.seconds,candidate == candidates.end());
                if (destination) {
                    writer.emplace(destination->stream(), options.format, point.cues, point.last_end_ms);
                    if (observer.output_opened) observer.output_opened(target);
                }
                errors << (options.preview ? "Analyzing: " : "Transcribing: ") << path_text(path) << '\n' << std::flush;
                bool rendered = false;
                const auto checkpoint = [&](bool complete) {
                    if (!source) return;
                    try {
                        if (*source != stamp(path)) errors << "Source changed during transcription. Checkpoint belongs to the original media.\n";
                        point.cues = writer->count();
                        point.last_end_ms = writer->last_end_ms();
                        if (!runtime.transcribe_windows)
                            point.seconds = std::max(point.seconds, point.last_end_ms / 1000.);
                        point.complete = complete;
                        save_resume(*source,target,point);
                    } catch (const std::exception& e) {
                        const std::string warning = std::string("Transcript saved, but checkpoint could not be written: ") + e.what();
                        errors << warning << '\n';
                        if (observer.warning) observer.warning(warning);
                        else if (observer.error) observer.error(warning);
                    }
                };
                const auto initial_cues = point.cues;
                const auto initial_seconds = point.seconds;
                bool incomplete_window_output = false;
                const auto save_partial = [&](bool intentional_stop) {
                    if (!resumable || !destination || incomplete_window_output || point.replay_text || !destination->stream() ||
                        (!intentional_stop && destination->replacing()) ||
                        (writer->count() <= initial_cues && point.seconds <= initial_seconds)) return;
                    destination->commit();
                    checkpoint(false);
                    errors << "Partial transcript saved: " << path_text(target) << '\n';
                };
                const auto validate_progress = [&](double seconds) {
                    if (!std::isfinite(seconds) || seconds < 0 || (resumable && seconds > 3.6e9))
                        throw std::invalid_argument("Runtime returned invalid source progress.");
                };
                const auto advance_source = [&](double seconds) {
                    validate_progress(seconds);
                    point.seconds = std::max(point.seconds,seconds);
                    if (header) header->advance(std::max(point.seconds,writer->last_end_ms() / 1000.));
                };
                const auto notify_progress = [&](double seconds,std::optional<double> total) {
                    if (observer.progress) observer.progress(seconds, total);
                    if (!terminal) return;
                    std::ostringstream line; line.imbue(std::locale::classic());
                    line << '\r' << index + 1 << '/' << options.inputs.size() << ' ' << path_text(path.filename()) << ' ' << std::fixed << std::setprecision(2) << seconds;
                    if (total) line << '/' << std::max(*total, seconds);
                    line << "s"; errors << line.str() << std::flush; rendered = true;
                };
                const auto progress = [&](double seconds,std::optional<double> total) {
                    check(); advance_source(seconds); notify_progress(seconds,total);
                };
                const auto write_cue = [&](const SubtitleCue& cue) {
                    if (!writer) throw std::logic_error("Preview attempted to emit a transcript cue.");
                    if (point.replay_text) {
                        if (normalize_transcript_text(cue.text) != expected_text)
                            throw std::runtime_error("Existing TXT differs from transcription. Original kept.");
                        if (!next_transcript_line(old_text,expected_text)) {
                            point.replay_text = false;
                            point.seconds = std::max(point.seconds,cue.end_seconds);
                            old_text.close();
                        }
                        return;
                    }
                    const auto previous = writer->count();
                    if (!separator.empty()) {
                        destination->stream() << separator;
                        separator.clear();
                    }
                    writer->write(cue);
                    if (header) header->advance(std::max(point.seconds,writer->last_end_ms() / 1000.));
                    if (observer.cue_written && writer->count() != previous) observer.cue_written();
                };
                FileResponse response;
                try {
                    if (runtime.transcribe_windows) {
                        response = runtime.transcribe_windows(path,options,*preprocessor,
                            [&](std::span<const SubtitleCue> cues,double end,std::optional<double> total) {
                                check(); stage("output"); check(); validate_progress(end);
                                // All already-decoded cues are bounded by one source window.
                                // A new Stop cannot split its PCM/context at a cue boundary.
                                // On any output/header/observer failure, abandon this output
                                // transaction instead of publishing an incomplete window.
                                incomplete_window_output = true;
                                for (const auto& cue : cues) write_cue(cue);
                                advance_source(end);
                                incomplete_window_output = false;
                                notify_progress(end,total);
                            },progress,stage);
                    } else {
                        response = runtime.transcribe(path,options,*preprocessor,[&](const auto& cue) {
                            check(); stage("output"); check(); write_cue(cue);
                        },progress,stage);
                    }
                    check();
                } catch (const Interrupted&) {
                    save_partial(true);
                    throw;
                }
                catch (...) { if (rendered) errors << '\n'; throw; }
                if (rendered) errors << '\n';
                if (response.exit_code) {
                    // Keep successfully written windows for resumable jobs. An
                    // unsuccessful explicit overwrite still preserves its old
                    // target, and a failed stream is never published.
                    save_partial(false);
                    file_failed(path_text(path) + ": " + response.reason, response.details, response.exit_code);
                    continue;
                }
                if (point.replay_text) { file_failed("Existing TXT extends beyond verified speech. Original kept.", {}, 2); continue; }
                if (destination) {
                    stage("output"); destination->commit();
                    if (keep_existing || options.recursive || candidate != candidates.end() || fs::exists(checkpoint_path(target))) checkpoint(true);
                    errors << (options.format == TranscriptFormat::srt ? "Saved subtitles: " : "Saved text: ") << path_text(target) << " (" << writer->count() << (options.format == TranscriptFormat::srt ? " cues)\n" : " segments)\n");
                    finished(BatchFileResult::saved, target);
                } else {
                    errors << "Previewed: " << path_text(path) << '\n';
                    finished(BatchFileResult::previewed, path);
                }
            } catch (const Interrupted&) { throw; }
            catch (const std::exception& error) { file_failed("Cannot write output: " + path_text(target), {error.what()}, 2); }
        }
        logger("Done"); return status;
    } catch (const Interrupted&) { return received_signal == SIGTERM ? 143 : 130; }
    catch (const std::exception& error) { return report(error.what(), {}, 2); }
}
} // namespace transcribe
