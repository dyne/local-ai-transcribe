#pragma once
#include "media_decode.hpp"
#include <array>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace transcribe::desktop {
struct WaveformMotion {
    double cursor = 0, section_end = 0, opacity = 0;
    void advance(double confirmed, double active_end, double delta_seconds, bool animate);
};

struct Peak { float low = 0, high = 0; };
struct Waveform {
    std::array<Peak, 1024> peaks{};
    double bin_seconds = .01, duration = 0;
    std::optional<double> media_duration;
    bool complete = false;
    std::string source_description, error;
    void append(const AudioFrame& frame, double start);
};

// The UI only posts a path and reads immutable snapshots. A newer request
// supersedes the old decode at the next audio frame.
class WaveformLoader {
public:
    WaveformLoader();
    ~WaveformLoader();
    void select(std::filesystem::path path);
    std::shared_ptr<const Waveform> snapshot();
private:
    void run(std::stop_token stop);
    std::mutex mutex_;
    std::condition_variable_any wake_;
    std::filesystem::path path_;
    std::atomic_uint64_t revision_{0};
    std::shared_ptr<const Waveform> published_;
    std::jthread worker_;
};
}
