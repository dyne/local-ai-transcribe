#include "native_job.hpp"
#ifdef _WIN32
#include "openvino_runtime.hpp"
#include <openvino/genai/streamer_base.hpp>
#include <chrono>
#include <iomanip>
#include <sstream>
#endif

#include <algorithm>
#include <cmath>
#include <memory>

namespace transcribe {
namespace {
#ifdef _WIN32
// Whisper already returns the final decoded text. Its streamer is needed only
// to notice cancellation, so consume token IDs without detokenizing them again.
class CancellationStreamer final : public ov::genai::StreamerBase {
public:
    explicit CancellationStreamer(std::stop_token stop) : stop_(stop) {}
    ov::genai::StreamingStatus write(std::int64_t) override { return status(); }
    ov::genai::StreamingStatus write(const std::vector<std::int64_t>&) override { return status(); }
    void end() override {}
private:
    ov::genai::StreamingStatus status() const {
        return stop_.stop_requested() || interruption_requested() ? ov::genai::StreamingStatus::CANCEL :
                                                                    ov::genai::StreamingStatus::RUNNING;
    }
    std::stop_token stop_;
};
#endif
FileResponse transcribe_file(const std::filesystem::path& path,
    const CliOptions& options, FilePreprocessor& preprocessor,
#ifdef _WIN32
    const NativeWhisperRuntime& runtime, const CueConsumer& emit,
#endif
    const RuntimeLogger& logger, const WindowProgress& progress, const StageObserver& stage,
    const WindowInference& observe_window, std::stop_token stop) {
    const auto cancelled = [&] { return interruption_requested() || stop.stop_requested(); };
    const auto check = [&] { if (cancelled()) throw Interrupted(); };
#ifdef _WIN32
    bool emitted = false;
    ov::genai::StreamerVariant cancellation = std::make_shared<CancellationStreamer>(stop);
#endif
    int code = 2;
    std::string reason = "Audio decode failed.";
    try {
        stage("decode");
        MediaReader reader(path, options.chunk_seconds, [&](std::string_view detail) {
            if (logger) logger("Warning: " + path_text(path.filename()) + ": " + std::string(detail));
        });
        MediaChunk chunk;
        while (true) {
            check(); stage("decode");
            if (!reader.next(chunk)) break;
            if (options.resume_seconds > 0 && chunk.start_seconds < options.resume_seconds) {
                const double offset = (options.resume_seconds - chunk.start_seconds) * chunk.sample_rate;
                // Check against this actual decoded buffer before converting to an index.
                if (offset >= static_cast<double>(chunk.audio.size())) continue;
                const auto skip = static_cast<std::size_t>(std::ceil(offset));
                if (skip >= chunk.audio.size()) continue;
                chunk.audio.erase(chunk.audio.begin(), chunk.audio.begin() + skip);
                chunk.start_seconds += static_cast<double>(skip) / chunk.sample_rate;
            }
            progress(std::max(0.0, chunk.start_seconds), chunk.total_seconds);
            code = 6; reason = "Audio preprocessing failed."; stage("preprocess");
            const auto window = preprocessor.process(chunk);
            check();
            if (observe_window) observe_window(window);
#ifdef _WIN32
            if (!window.processed.audio.empty()) {
                check(); code = 5; reason = "Transcription failed."; stage("inference");
                auto& pipe = *runtime.pipe;
                auto settings = pipe.get_generation_config();
                settings.task = "transcribe"; settings.return_timestamps = true;
                if (options.language && !options.language->empty()) settings.language = *options.language;
                std::vector<float> padding;
                const auto& input = whisper_input(window.processed.audio, padding, runtime.fft_size);
                const auto begin = std::chrono::steady_clock::now();
                auto decoded = pipe.generate(input, settings, cancellation);
                check();
                if (logger) {
                    const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
                    std::ostringstream line;
                    line << std::fixed << std::setprecision(2) << "Whisper at " << window.start_seconds
                         << " s: " << static_cast<double>(input.size()) / spectral_speech_gate::target_sample_rate
                         << " s input, " << elapsed << " s generation, "
                         << decoded.perf_metrics.get_num_generated_tokens() << " generated tokens";
                    logger(line.str());
                }
                TranscriptResult result;
                if (!decoded.texts.empty()) result.text = decoded.texts.front();
                if (decoded.chunks) for (const auto& segment : *decoded.chunks)
                    result.segments.push_back({segment.start_ts, segment.end_ts, segment.text});
                if (!should_suppress_transcript(result.text, window)) {
                    const auto cues = result_to_cues(result, window.start_seconds, window.source_duration_seconds);
                    code = 2; reason = "Output write failed.";
                    for (const auto& cue : cues) { emit(cue); emitted = true; }
                }
            }
#endif
            progress(std::max(0.0, chunk.start_seconds + chunk.audio.size() / static_cast<double>(chunk.sample_rate)), chunk.total_seconds);
            code = 2; reason = "Audio decode failed.";
        }
    } catch (const Interrupted&) { throw; }
    catch (const std::exception& error) {
        if (code == 5) return {code, reason, {std::string("Runtime error: ") + error.what(), "Ensure OpenVINO runtime, drivers, and model export are compatible."}};
        return {code, reason, {error.what()}};
    }
#ifdef _WIN32
    return (emitted || options.resume_seconds > 0) ? FileResponse{} : FileResponse{2, "No speech detected.", {}};
#else
    return {};
#endif
}
} // namespace

void probe_native_media(const std::filesystem::path& path) {
    AudioReader reader(path);
    AudioFrame first;
    if (!reader.next(first)) throw std::runtime_error("The audio stream contains no samples.");
}

CliRuntimeFactory native_runtime_factory(WindowInference observe_window, std::stop_token stop) {
#ifdef _WIN32
    return [observe_window = std::move(observe_window), stop](const CliOptions& options,
                  const RuntimeLogger& logger, const PreparationStarted& preparing) {
        const auto check = [&] {
            check_interrupted();
            if (stop.stop_requested()) throw Interrupted();
        };
        check();
        if (logger) logger("Finding available OpenVINO devices");
        auto runtime = std::make_shared<NativeWhisperRuntime>(create_native_whisper_runtime(
            options.runtime, model_process_environment,
            [&](const std::string& message) { check(); if (logger) logger(message); },
            [&](const PipelineEvent& event) {
                check();
                if (event.error) {
                    if (logger) logger("OpenVINO setup attempt failed: " + *event.error);
                } else {
                    preparing(event.attempt.device);
                    if (logger) logger("Loading or compiling Whisper on " + event.attempt.device +
                                       (event.attempt.static_pipeline ? "" : " (fallback)"));
                }
            }));
        check();
        return CliRuntime{runtime->setup.device.selected, runtime->setup.model.path,
            [runtime, observe_window, stop, logger](const auto& path, const auto& opts, auto& pp,
                         const auto& emit, const auto& progress, const auto& stage) {
                return transcribe_file(path, opts, pp, *runtime, emit, logger, progress,
                                       stage, observe_window, stop);
            }, runtime->setup.model.repo_id.value_or(path_text(runtime->setup.model.path.filename()))};
    };
#else
    return [observe_window = std::move(observe_window), stop](const CliOptions& options,
                    const RuntimeLogger& logger, const PreparationStarted&) {
        if (!options.preview) throw std::invalid_argument("This build requires model-free media preview.");
        return CliRuntime{{}, {}, [observe_window, stop, logger](const auto& path, const auto& opts,
                    auto& preprocessor, const auto&, const auto& progress, const auto& stage) {
            return transcribe_file(path, opts, preprocessor, logger, progress, stage, observe_window, stop);
        }};
    };
#endif
}
} // namespace transcribe
