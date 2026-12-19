#include "job.hpp"
#include "native_job.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <map>
#include <sstream>

namespace transcribe::desktop {
namespace {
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

void NpuPace::begin(double audio_seconds, Clock::time_point now) {
    if (!first_) first_ = now;
    active_ = now;
    input_seconds_ += audio_seconds;
}

bool NpuPace::slow(Clock::time_point now) const {
    if (!active_) return false;
    const double wall = std::chrono::duration<double>(now - *first_).count();
    const double busy = busy_seconds_ + std::chrono::duration<double>(now - *active_).count();
    // Credit all audio in flight, so an ordinary first window cannot appear stalled.
    return wall >= 20 && busy >= .8 * wall && input_seconds_ < .4 * wall;
}

void NpuPace::end(Clock::time_point now) {
    if (!active_) return;
    busy_seconds_ += std::chrono::duration<double>(now - *active_).count();
    active_.reset();
    if (now - *first_ >= std::chrono::seconds(20)) *this = {};
}

void Job::check_pace_locked(std::chrono::steady_clock::time_point now) {
    if (warned_slow_ || !pace_.slow(now)) return;
    warned_slow_ = true;
    data_.warning = "NPU transcription below 0.4x. Check the media and run timing.";
    log_locked("Warning: " + data_.current_file + " — " + data_.warning);
}

void DownloadProgress::update(const TransferSample& sample) {
    if (history.empty() || sample.begin || !sample.received || sample.file != file ||
        sample.total != total || sample.received < received) {
        *this = {};
        file = sample.file;
        total = sample.total;
        started = changed = sample.time;
        baseline_ = previous_ = sample.received;
        history.push_back({started, 0});
    }
    if (received != sample.received) changed = sample.time;
    received = sample.received;
    const double interval = std::chrono::duration<double>(sample.time - history.back().time).count();
    if (interval < .5) return;
    history.push_back({sample.time, (received - previous_) / interval});
    previous_ = received;
    while (history.size() > 61) history.pop_front();
}

double DownloadProgress::average(Clock::time_point now) const {
    const double seconds = std::chrono::duration<double>(now - started).count();
    return seconds >= 1 ? (received - baseline_) / seconds : 0;
}

bool DownloadProgress::stalled(Clock::time_point now) const {
    return now - changed >= std::chrono::seconds(5);
}

std::optional<double> DownloadProgress::remaining(Clock::time_point now) const {
    const auto speed = average(now);
    if (!total || !speed || stalled(now)) return {};
    return std::ceil((total - std::min(total, received)) / speed);
}

void Job::choose_model(ModelChoice choice) {
    std::lock_guard lock(mutex_);
    if (!data_.offer) return;
    choice_ = choice;
    data_.offer.reset();
    answered_.notify_one();
}

JobSnapshot Job::snapshot() {
    std::lock_guard lock(mutex_);
    check_pace_locked(std::chrono::steady_clock::now());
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

void Job::start(std::filesystem::path input, std::filesystem::path base_dir, bool folder, TranscriptFormat format, AudioSettings settings,
                CliRuntimeFactory injected_runtime, RuntimeProvider injected_provider) {
    if (worker_.joinable()) worker_.join();
    {
        std::lock_guard lock(mutex_);
        data_ = {};
        pace_ = {};
        warned_slow_ = false;
        messages_.clear();
        omitted_ = 0;
        data_.state = RunState::running;
        data_.format = format;
        data_.silence_detect = settings.silence_detect;
        data_.stage = "scan";
        data_.started = std::chrono::steady_clock::now();
        log_locked("Selected " + path_text(input));
        log_locked("Maximum chunk " + std::to_string(settings.chunk_seconds) +
                   " s, silence detection and denoising " + (settings.silence_detect ? "on" : "off"));
    }
    try {
        worker_ = std::jthread([this, input = std::move(input), base_dir = std::move(base_dir), folder, format, settings,
                                injected_runtime = std::move(injected_runtime), injected_provider=std::move(injected_provider)](std::stop_token stop) {
            run(stop, input, base_dir, folder, format, settings, injected_runtime, injected_provider);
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
              const std::filesystem::path& base_dir, bool folder, TranscriptFormat format, AudioSettings settings,
              const CliRuntimeFactory& injected_runtime, const RuntimeProvider& injected_provider) {
    int status = 2;
    try {
        CliOptions options;
        options.chunk_seconds = settings.chunk_seconds;
        options.preprocessing.silence_detect = settings.silence_detect;
        double pending_seconds = 0;
        double previous_audio_seconds = 0, audio_speed = 1;
        std::chrono::steady_clock::time_point previous_window;
        std::size_t inference_calls = 0;
        std::map<std::string, double> stage_seconds;
        std::string timed_stage;
        auto since = std::chrono::steady_clock::now();
        const auto record_stage = [&] {
            const auto now = std::chrono::steady_clock::now();
            if (!timed_stage.empty()) stage_seconds[timed_stage] += std::chrono::duration<double>(now - since).count();
            since = now;
        };
        options.inputs = {input};
        options.runtime.base_dir = base_dir;
        options.runtime.on_transfer = [this, stop](std::optional<TransferSample> sample) {
            if (stop.stop_requested()) throw Interrupted();
            std::lock_guard lock(mutex_);
            if (!sample) data_.download.reset();
            else {
                if (!data_.download) data_.download.emplace();
                data_.download->update(*sample);
            }
        };
        options.runtime.choose_model = [this, stop](const ModelOffer& offer) {
            std::unique_lock lock(mutex_);
            const auto choice_key = offer.cached + "/" + offer.recommended;
            if (!offer.cached.empty() && kept_model_ == choice_key) return ModelChoice::use_cached;
            choice_.reset();
            data_.offer = offer;
            if (!answered_.wait(lock, stop, [&] { return choice_.has_value(); }) || stop.stop_requested())
                throw Interrupted();
            if (*choice_ == ModelChoice::use_cached) kept_model_ = choice_key;
            log_locked(*choice_ == ModelChoice::use_cached ? "Using cached Whisper " + offer.cached :
                       "Downloading Whisper " + offer.recommended);
            return *choice_;
        };
        options.runtime.on_model_selected = [this](auto device, auto model) {
            std::lock_guard lock(mutex_);
            data_.activity = "Model attempt: " + std::string(model) + " (" + std::string(device) + ")";
            log_locked(data_.activity);
        };
        options.recursive = folder;
        options.format = format;
        options.preview = native_media_preview && !injected_runtime && !injected_provider;
        BatchObserver observer;
        observer.files_found = [this](std::size_t count) {
            std::lock_guard lock(mutex_); data_.found = count;
        };
        observer.file_started = [&](const auto& path) {
            std::lock_guard lock(mutex_);
            data_.current_file = path_text(path);
            pace_ = {};
            warned_slow_ = false;
            data_.output_path.clear();
            data_.spectrum.reset();
            previous_audio_seconds = 0;
            audio_speed = 1;
            data_.seconds = 0;
            data_.duration.reset();
            data_.first_position.reset();
            data_.waveform_file = data_.current_file;
            data_.active_end = pending_seconds = 0;
        };
        observer.file_finished = [&](auto result, const auto& path) {
            std::lock_guard lock(mutex_);
            check_pace_locked(std::chrono::steady_clock::now());
            pace_ = {};
            switch (result) {
                case BatchFileResult::saved:
                    ++data_.saved; data_.latest_file = path_text(path); data_.cues += data_.pending_cues; break;
                case BatchFileResult::previewed: ++data_.previewed; data_.latest_file = path_text(path); break;
                case BatchFileResult::skipped: ++data_.skipped; break;
                case BatchFileResult::failed: ++data_.failed; break;
            }
            data_.pending_cues = 0;
            data_.current_file.clear();
            data_.active_end = pending_seconds = 0;
        };
        observer.stage = [&](auto name) {
            record_stage();
            timed_stage = name;
            if (timed_stage == "inference") ++inference_calls;
            std::lock_guard lock(mutex_);
            const auto now = std::chrono::steady_clock::now();
            check_pace_locked(now);
            pace_.end(now);
            if (name == "inference" && data_.device == "NPU" && pending_seconds > 0) pace_.begin(pending_seconds, now);
            if (data_.stage != name) data_.activity.clear();
            data_.stage = name;
        };
        observer.device = [this](auto name) {
            std::lock_guard lock(mutex_);
            data_.activity = "Preparing device: " + std::string(name);
            log_locked(data_.activity);
        };
        observer.runtime_ready = [this](auto device, auto model) {
            std::lock_guard lock(mutex_);
            data_.device = device;
            data_.model = model;
        };
        observer.error = [this](auto message) {
            std::lock_guard lock(mutex_); data_.error = message;
        };
        observer.progress = [&](double seconds, std::optional<double> total) {
            std::lock_guard lock(mutex_);
            if (!data_.first_position) data_.first_position = seconds;
            data_.seconds = std::max(data_.seconds, seconds);
            data_.duration = total;
            data_.completed_seconds += pending_seconds;
            data_.active_end = pending_seconds = 0;
        };
        observer.cue_written = [this] {
            std::lock_guard lock(mutex_); ++data_.pending_cues;
        };
        observer.runtime_message = [this](const std::string& message) {
            std::lock_guard lock(mutex_);
            if (data_.stage == "model" || data_.stage == "compile") data_.activity = message;
            log_locked(message);
        };
        observer.warning = [this](auto message) {
            std::lock_guard lock(mutex_); data_.warning = message;
        };
        observer.output_opened = [&](const auto& target) {
            std::lock_guard lock(mutex_);
            data_.output_path = path_text(target);
        };
        if (!options.preview)
            observer.resume_duration = [](const auto& path) { return AudioReader(path).duration_seconds(); };
        observer.probe_input = [this](const auto& path) {
            {
                std::lock_guard lock(mutex_);
                data_.activity = "Checking " + path_text(path.filename());
            }
            probe_native_media(path);
        };
        const WindowInference observe_window = [&](const PreparedWindow& window) {
            const auto& pcm = window.processed.audio;
            // Sample the post-gate signal at 12 Hz. Only the two FFTs bracketing
            // the displayed instant need to be evaluated on the render thread.
            auto slices = std::make_shared<SpectrumSlices>();
            slices->started = std::chrono::steady_clock::now();
            if (previous_audio_seconds > 0) {
                const double elapsed = std::chrono::duration<double>(slices->started - previous_window).count();
                if (elapsed > 0) audio_speed = previous_audio_seconds / elapsed;
            }
            previous_window = slices->started;
            previous_audio_seconds = pcm.empty() ? 0 : window.source_duration_seconds;
            slices->playback_seconds = window.source_duration_seconds / audio_speed;
            if (!pcm.empty()) {
                const auto length = std::min(pcm.size(), spectrum_samples);
                constexpr auto stride = spectral_speech_gate::target_sample_rate / 12;
                const auto count = 1 + (pcm.size() - length + stride - 1) / stride;
                slices->frames.resize(count);
                for (std::size_t i = 0; i < count; ++i) {
                    const auto start = count == 1 ? 0 : (pcm.size() - length) * i / (count - 1);
                    std::copy_n(pcm.begin() + start, length, slices->frames[i].begin());
                }
            }

            std::lock_guard lock(mutex_);
            data_.spectrum = std::move(slices);
            ++data_.windows;
            if (pcm.empty()) ++data_.quiet;
            data_.speech_frames += window.processed.speech.speech_frames;
            data_.vad_frames += window.processed.speech.total_frames;
            data_.analyzed_seconds += window.source_duration_seconds;
            pending_seconds = window.source_duration_seconds;
            data_.active_end = window.start_seconds + pending_seconds;
        };
        const auto factory = injected_provider ? injected_provider(observe_window,stop) : native_runtime_factory(observe_window,stop);
        std::istringstream input_stream;
        DiagnosticLog sink([this](std::string_view message) {
            std::lock_guard lock(mutex_);
            log_locked(message);
        });
        std::ostream diagnostics(&sink);
        status = run_batch(std::move(options), injected_runtime ? injected_runtime : factory,
                           input_stream, diagnostics, false, false, observer, stop, true);
        record_stage();
        std::ostringstream timing;
        timing << "Run timing (seconds)" << std::fixed << std::setprecision(2);
        for (const auto& [stage, seconds] : stage_seconds) timing << "  " << stage << " " << seconds;
        if constexpr (!native_media_preview) timing << "  Whisper calls " << inference_calls;
        std::lock_guard lock(mutex_);
        log_locked(timing.str());
    } catch (const std::exception& error) {
        std::lock_guard lock(mutex_);
        data_.error = error.what();
        log_locked(data_.error);
    }
    std::lock_guard lock(mutex_);
    data_.ended = std::chrono::steady_clock::now();
    data_.download.reset();
    data_.offer.reset();
    check_pace_locked(data_.ended);
    pace_ = {};
    data_.state = status == 0 ? RunState::finished : status == 130 ? RunState::stopped : RunState::failed;
    log_locked(status == 0 ? "Run complete" : status == 130 ? "Run stopped" : "Run finished with errors");
    if (status == 130) data_.cues += data_.pending_cues;
    data_.pending_cues = 0;
    data_.active_end = 0;
}
} // namespace transcribe::desktop
