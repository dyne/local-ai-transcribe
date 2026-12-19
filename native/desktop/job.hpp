#pragma once
#include "cli.hpp"

#include <array>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <span>
#include <thread>

namespace transcribe::desktop {
constexpr std::size_t spectrum_samples = 256;
struct SpectrumSlices {
    std::vector<std::array<float, spectrum_samples>> frames;
    double playback_seconds = 0;
    std::chrono::steady_clock::time_point started;
};
struct AudioSettings {
    int chunk_seconds = 30;
    bool silence_detect = true;
    bool operator==(const AudioSettings&) const = default;
};

enum class RunState { idle, running, stopped, finished, failed };
struct LogEntry {
    double elapsed;
    std::string text;
};
struct RunLog {
    std::vector<LogEntry> entries;
    std::size_t omitted = 0;
};
// Group short generation calls and sample long ones while they are still active.
struct NpuPace {
    using Clock = std::chrono::steady_clock;
    void begin(double audio_seconds, Clock::time_point now);
    void end(Clock::time_point now);
    bool slow(Clock::time_point now) const;
private:
    std::optional<Clock::time_point> first_, active_;
    double input_seconds_ = 0, busy_seconds_ = 0;
};

struct DownloadProgress {
    using Clock = std::chrono::steady_clock;
    struct Point { Clock::time_point time; double speed; };
    std::string file;
    std::uint64_t received = 0, total = 0;
    Clock::time_point started, changed;
    std::deque<Point> history;
    void update(const TransferSample& sample);
    double average(Clock::time_point now) const;
    bool stalled(Clock::time_point now) const;
    std::optional<double> remaining(Clock::time_point now) const;
private:
    std::uint64_t baseline_ = 0, previous_ = 0;
};

struct JobSnapshot {
    bool silence_detect = true;
    RunState state = RunState::idle;
    TranscriptFormat format = TranscriptFormat::srt;
    // device/model identify a successfully returned runtime only. Tentative
    // selections belong to preparation activity and the session log.
    std::string stage, activity, device, model, current_file, latest_file, error, warning;
    std::size_t found = 0, saved = 0, previewed = 0, skipped = 0, failed = 0;
    std::size_t cues = 0, pending_cues = 0, windows = 0, quiet = 0;
    std::size_t speech_frames = 0, vad_frames = 0;
    double seconds = 0, analyzed_seconds = 0;
    std::optional<double> duration, first_position;
    std::string waveform_file, output_path;
    std::shared_ptr<const SpectrumSlices> spectrum;
    std::optional<DownloadProgress> download;
    std::optional<ModelOffer> offer;
    double completed_seconds = 0, active_end = 0;
    std::chrono::steady_clock::time_point started, ended;
};

class Job {
public:
    using RuntimeProvider = std::function<CliRuntimeFactory(WindowInference, std::stop_token)>;
    // An explicitly injected factory exercises the same desktop worker with
    // synthetic runtime/output only; ordinary launches use the native profile.
    void start(std::filesystem::path input, std::filesystem::path base_dir, bool folder, TranscriptFormat format, AudioSettings settings,
               CliRuntimeFactory injected_runtime = {}, RuntimeProvider injected_provider = {});
    void stop() { worker_.request_stop(); }
    void choose_model(ModelChoice choice);
    JobSnapshot snapshot();
    RunLog log() const;

private:
    void run(std::stop_token stop, const std::filesystem::path& input,
             const std::filesystem::path& base_dir, bool folder, TranscriptFormat format, AudioSettings settings,
             const CliRuntimeFactory& injected_runtime, const RuntimeProvider& injected_provider);
    void log_locked(std::string_view message);
    mutable std::mutex mutex_;
    std::condition_variable_any answered_;
    std::optional<ModelChoice> choice_;
    std::string kept_model_;
    void check_pace_locked(std::chrono::steady_clock::time_point now);
    JobSnapshot data_;
    NpuPace pace_;
    bool warned_slow_ = false;
    std::deque<LogEntry> messages_;
    std::size_t omitted_ = 0;
    // Destroy first so the worker finishes before its state is released.
    std::jthread worker_;
};
} // namespace transcribe::desktop
