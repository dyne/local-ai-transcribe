#include "job.hpp"
#include "native_job.hpp"

#include <algorithm>
#include <cmath>
#include <complex>
#include <numbers>
#include <sstream>

namespace transcribe::desktop {
namespace {
constexpr std::size_t fft_size = 512;
constexpr auto sample_rate = spectral_speech_gate::target_sample_rate;
using Bin = std::complex<float>;

// Each display frame is a Hann-windowed FFT of real post-gate PCM. Limit the
// number of sampled frames so plotting work and storage stay bounded per window.
Bands measure(std::span<const float> audio) {
    std::array<Bin, fft_size> bins{};
    const auto count = std::min(fft_size, audio.size());
    for (std::size_t i = 0; i < count; ++i) {
        const float angle = 2 * std::numbers::pi_v<float> * i / static_cast<float>(fft_size - 1);
        bins[i] = audio[i] * (.5f - .5f * std::cos(angle));
    }
    for (std::size_t i = 1, bit_reversed = 0; i < fft_size; ++i) {
        std::size_t bit = fft_size >> 1;
        for (; (bit_reversed & bit) != 0; bit >>= 1) bit_reversed ^= bit;
        bit_reversed ^= bit;
        if (i < bit_reversed) std::swap(bins[i], bins[bit_reversed]);
    }
    for (std::size_t size = 2; size <= fft_size; size *= 2) {
        const Bin step = std::polar(1.f, -2 * std::numbers::pi_v<float> / static_cast<float>(size));
        for (std::size_t block = 0; block < fft_size; block += size) {
            Bin twiddle(1, 0);
            for (std::size_t i = block; i < block + size / 2; ++i, twiddle *= step) {
                const auto even = bins[i], odd = twiddle * bins[i + size / 2];
                bins[i] = even + odd;
                bins[i + size / 2] = even - odd;
            }
        }
    }
    Bands bands{};
    const auto edge = [](std::size_t index) {
        const float frequency = lowest_frequency *
            std::pow(highest_frequency / lowest_frequency, static_cast<float>(index) / frequency_bands);
        return static_cast<std::size_t>(std::ceil(frequency * fft_size / sample_rate));
    };
    for (std::size_t band = 0; band < bands.size(); ++band) {
        float peak = 0;
        const auto first = std::min(edge(band), fft_size / 2);
        const auto end = std::min(std::max(first + 1, edge(band + 1)), fft_size / 2 + 1);
        for (std::size_t bin = first; bin < end; ++bin) peak = std::max(peak, std::abs(bins[bin]));
        const float db = 20 * std::log10(std::max(peak * 4 / fft_size, 1e-6f));
        bands[band] = std::clamp((db + 66) / 66, 0.f, 1.f);
    }
    return bands;
}

class DiagnosticLog : public std::streambuf {
public:
    explicit DiagnosticLog(std::function<void(std::string_view)> receive) : receive_(std::move(receive)) {}
private:
    int_type overflow(int_type value) override {
        if (!traits_type::eq_int_type(value, traits_type::eof())) {
            const char byte = traits_type::to_char_type(value);
            xsputn(&byte, 1);
        }
        return traits_type::not_eof(value);
    }
    std::streamsize xsputn(const char* bytes, std::streamsize count) override {
        auto text = std::string_view(bytes, static_cast<std::size_t>(count));
        while (!text.empty()) {
            const auto eol = text.find('\n');
            line_.append(text.substr(0, std::min(eol, 4096 - line_.size())));
            if (eol == std::string_view::npos) break;
            sync();
            text.remove_prefix(eol + 1);
        }
        return count;
    }
    int sync() override {
        if (!line_.empty()) receive_(line_);
        line_.clear();
        return 0;
    }
    std::function<void(std::string_view)> receive_;
    std::string line_;
};
} // namespace

Spectrum analyze_spectrum(std::span<const float> audio) {
    if (audio.empty()) return {};
    constexpr std::size_t max_frames = 48;
    const std::size_t count = std::min(max_frames, 1 + (audio.size() - 1) / (sample_rate / 16));
    const std::size_t available = audio.size() - std::min(fft_size, audio.size());
    Spectrum frames;
    frames.reserve(count);
    for (std::size_t i = 0; i < count; ++i)
        frames.push_back(measure(audio.subspan(count == 1 ? 0 : i * available / (count - 1))));
    return frames;
}

JobSnapshot Job::snapshot() const {
    std::lock_guard lock(mutex_);
    return data_;
}
RunLog Job::log() const {
    std::lock_guard lock(mutex_);
    return {{messages_.begin(), messages_.end()}, omitted_};
}

void Job::log_locked(std::string_view message) {
    constexpr std::size_t max_entries = 512;
    if (messages_.size() == max_entries) {
        messages_.pop_front();
        ++omitted_;
    }
    const auto now = std::chrono::steady_clock::now();
    const auto elapsed = std::chrono::duration<double>(now - data_.started).count();
    messages_.push_back({elapsed, std::string(message.substr(0, 4096))});
}

void Job::start(std::filesystem::path input, std::filesystem::path base_dir, bool folder, TranscriptFormat format) {
    if (worker_.joinable()) worker_.join();
    {
        std::lock_guard lock(mutex_);
        data_ = {};
        messages_.clear();
        omitted_ = 0;
        data_.state = RunState::running;
        data_.format = format;
        data_.stage = "scan";
        data_.started = std::chrono::steady_clock::now();
        log_locked("Selected " + path_text(input));
    }
    try {
        worker_ = std::jthread([this, input = std::move(input), base_dir = std::move(base_dir), folder, format](std::stop_token stop) {
            run(stop, input, base_dir, folder, format);
        });
    } catch (const std::exception& error) {
        std::lock_guard lock(mutex_);
        data_.error = error.what();
        log_locked(data_.error);
        data_.state = RunState::failed;
        data_.ended = std::chrono::steady_clock::now();
    }
}

void Job::run(std::stop_token stop, const std::filesystem::path& input,
              const std::filesystem::path& base_dir, bool folder, TranscriptFormat format) {
    int status = 2;
    try {
        CliOptions options;
        options.inputs = {input};
        options.runtime.base_dir = base_dir;
        options.recursive = folder;
        options.format = format;
        options.preview = native_media_preview;
        BatchObserver observer;
        observer.files_found = [this](std::size_t count) {
            std::lock_guard lock(mutex_); data_.found = count;
        };
        observer.file_started = [this](const auto& path) {
            std::lock_guard lock(mutex_);
            data_.current_file = path_text(path);
            data_.seconds = 0;
            data_.duration.reset();
            data_.spectrum.reset();
        };
        observer.file_finished = [this](auto result, const auto& path) {
            std::lock_guard lock(mutex_);
            switch (result) {
                case BatchFileResult::saved:
                    ++data_.saved; data_.latest_file = path_text(path); data_.cues += data_.pending_cues; break;
                case BatchFileResult::previewed: ++data_.previewed; data_.latest_file = path_text(path); break;
                case BatchFileResult::skipped: ++data_.skipped; break;
                case BatchFileResult::failed: ++data_.failed; break;
            }
            data_.pending_cues = 0;
            data_.current_file.clear();
            data_.seconds = 0;
            data_.duration.reset();
            data_.spectrum.reset();
        };
        observer.stage = [this](auto name) {
            std::lock_guard lock(mutex_);
            if (data_.stage != name) data_.activity.clear();
            data_.stage = name;
        };
        observer.device = [this](auto name) {
            std::lock_guard lock(mutex_); data_.device = name;
        };
        observer.error = [this](auto message) {
            std::lock_guard lock(mutex_); data_.error = message;
        };
        observer.progress = [this](double seconds, std::optional<double> total) {
            std::lock_guard lock(mutex_);
            data_.seconds = std::max(data_.seconds, seconds);
            data_.duration = total;
        };
        observer.cue_written = [this] {
            std::lock_guard lock(mutex_); ++data_.pending_cues;
        };
        observer.runtime_message = [this](const std::string& message) {
            std::lock_guard lock(mutex_);
            if (data_.stage == "model" || data_.stage == "compile") data_.activity = message;
            log_locked(message);
        };
        observer.probe_input = [this](const auto& path) {
            {
                std::lock_guard lock(mutex_);
                data_.activity = "Checking " + path_text(path.filename());
            }
            probe_native_media(path);
        };
        const auto factory = native_runtime_factory([this](const PreparedWindow& window) {
            const auto& pcm = window.processed.audio;
            auto frames = pcm.empty() ? nullptr : std::make_shared<const Spectrum>(analyze_spectrum(pcm));
            std::lock_guard lock(mutex_);
            ++data_.windows;
            if (pcm.empty()) ++data_.quiet;
            data_.speech_frames += window.processed.speech.speech_frames;
            data_.vad_frames += window.processed.speech.total_frames;
            data_.analyzed_seconds += window.source_duration_seconds;
            data_.spectrum = std::move(frames);
        }, stop);
        std::istringstream input_stream;
        DiagnosticLog sink([this](std::string_view message) {
            std::lock_guard lock(mutex_);
            log_locked(message);
        });
        std::ostream diagnostics(&sink);
        status = run_batch(std::move(options), factory, input_stream, diagnostics, false, false, observer, stop, true);
    } catch (const std::exception& error) {
        std::lock_guard lock(mutex_);
        data_.error = error.what();
        log_locked(data_.error);
    }
    std::lock_guard lock(mutex_);
    data_.ended = std::chrono::steady_clock::now();
    data_.state = status == 0 ? RunState::finished : status == 130 ? RunState::stopped : RunState::failed;
    log_locked(status == 0 ? "Run complete" : status == 130 ? "Run stopped" : "Run finished with errors");
    data_.pending_cues = 0;
    data_.spectrum.reset();
}
} // namespace transcribe::desktop
