#pragma once
#include "transcript.hpp"

#include <array>
#include <chrono>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <span>
#include <thread>

namespace transcribe::desktop {
constexpr std::size_t frequency_bands = 36;
constexpr float lowest_frequency = 62.5f;
constexpr float highest_frequency = 8000.f;
using Bands = std::array<float, frequency_bands>;
using Spectrum = std::vector<Bands>;
Spectrum analyze_spectrum(std::span<const float> audio);

enum class RunState { idle, running, stopped, finished, failed };
struct LogEntry {
    double elapsed;
    std::string text;
};
struct RunLog {
    std::vector<LogEntry> entries;
    std::size_t omitted = 0;
};
struct JobSnapshot {
    RunState state = RunState::idle;
    TranscriptFormat format = TranscriptFormat::srt;
    std::string stage, activity, device, current_file, latest_file, error;
    std::size_t found = 0, saved = 0, previewed = 0, skipped = 0, failed = 0;
    std::size_t cues = 0, pending_cues = 0, windows = 0, quiet = 0;
    std::size_t speech_frames = 0, vad_frames = 0;
    double seconds = 0, analyzed_seconds = 0;
    std::optional<double> duration;
    std::shared_ptr<const Spectrum> spectrum;
    std::chrono::steady_clock::time_point started, ended;
};

class Job {
public:
    void start(std::filesystem::path input, std::filesystem::path base_dir, bool folder, TranscriptFormat format);
    void stop() { worker_.request_stop(); }
    JobSnapshot snapshot() const;
    RunLog log() const;

private:
    void run(std::stop_token stop, const std::filesystem::path& input,
             const std::filesystem::path& base_dir, bool folder, TranscriptFormat format);
    void log_locked(std::string_view message);
    mutable std::mutex mutex_;
    JobSnapshot data_;
    std::deque<LogEntry> messages_;
    std::size_t omitted_ = 0;
    // Destroy first so the worker finishes before its state is released.
    std::jthread worker_;
};
} // namespace transcribe::desktop
