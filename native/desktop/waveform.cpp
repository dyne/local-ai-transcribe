#include "waveform.hpp"
#include <algorithm>
#include <cmath>

namespace transcribe::desktop {
void Waveform::append(const AudioFrame& frame, double start) {
    if (frame.sample_rate <= 0 || !std::isfinite(start)) return;
    const auto end = start + static_cast<double>(frame.audio.size()) / frame.sample_rate;
    duration = std::max(duration, end);
    while (end > peaks.size() * bin_seconds) {
        for (std::size_t i = 0; i < peaks.size() / 2; ++i)
            peaks[i] = {std::min(peaks[2*i].low, peaks[2*i+1].low),
                        std::max(peaks[2*i].high, peaks[2*i+1].high)};
        std::fill(peaks.begin() + peaks.size() / 2, peaks.end(), Peak{});
        bin_seconds *= 2;
    }
    const double scale = 1. / (frame.sample_rate * bin_seconds);
    const double first = start / bin_seconds;
    for (std::size_t i = 0; i < frame.audio.size(); ++i) {
        const double bin = first + i * scale;
        if (bin < 0 || bin >= peaks.size()) continue;
        auto& peak = peaks[static_cast<std::size_t>(bin)];
        peak.low = std::min(peak.low, frame.audio[i]);
        peak.high = std::max(peak.high, frame.audio[i]);
    }
}

WaveformLoader::WaveformLoader() : worker_([this](std::stop_token stop) { run(stop); }) {}
WaveformLoader::~WaveformLoader() { worker_.request_stop(); wake_.notify_all(); }
void WaveformLoader::select(std::filesystem::path path) {
    std::lock_guard lock(mutex_);
    path_ = std::move(path);
    ++revision_;
    published_.reset();
    wake_.notify_all();
}
std::shared_ptr<const Waveform> WaveformLoader::snapshot() {
    std::lock_guard lock(mutex_);
    return published_;
}
void WaveformLoader::run(std::stop_token stop) {
    std::uint64_t seen = 0;
    while (!stop.stop_requested()) {
        std::unique_lock lock(mutex_);
        if (!wake_.wait(lock, stop, [&]{ return revision_ != seen; })) break;
        seen = revision_;
        const auto path = path_;
        lock.unlock();
        if (path.empty()) continue;
        Waveform wave;
        const auto publish = [&] {
            std::lock_guard guard(mutex_);
            if (revision_ == seen) published_ = std::make_shared<const Waveform>(wave);
        };
        try {
            AudioReader reader(path);
            if (const auto total = reader.duration_seconds(); total && *total > 0) {
                wave.duration = *total;
                wave.bin_seconds = *total / wave.peaks.size();
            }
            auto next_update = std::chrono::steady_clock::now();
            AudioFrame frame;
            double next = 0;
            while (!stop.stop_requested() && revision_ == seen && reader.next(frame)) {
                const double start = frame.time_seconds ? *frame.time_seconds - reader.origin_seconds() : next;
                wave.append(frame, start);
                next = start + static_cast<double>(frame.audio.size()) / frame.sample_rate;
                if (std::chrono::steady_clock::now() >= next_update) {
                    publish();
                    next_update = std::chrono::steady_clock::now() + std::chrono::milliseconds(200);
                }
            }
            wave.complete = true;
        } catch (const std::exception& e) { wave.error = e.what(); }
        publish();
    }
}
}
