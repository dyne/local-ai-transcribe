#include "native_job.hpp"
#if TRANSCRIBE_HAS_OPENVINO
#include "openvino_runtime.hpp"
#include <openvino/genai/streamer_base.hpp>
#endif
#if !TRANSCRIBE_LOCAL_PREVIEW && !TRANSCRIBE_LEGACY_OPENVINO
#include <whisper.h>
#include "production_setup.hpp"
#endif

#include <algorithm>
#include <cmath>
#include <memory>

#if TRANSCRIBE_METAL
extern "C" bool transcribe_metal_device_visible(void);
#endif

namespace transcribe {
namespace {
#if TRANSCRIBE_HAS_OPENVINO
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
#if TRANSCRIBE_HAS_OPENVINO
    const NativeWhisperRuntime* runtime,
#endif
    WhisperBackend* backend, const CueConsumer& emit,
    const RuntimeLogger& logger, const WindowProgress& progress, const StageObserver& stage,
    const WindowInference& observe_window, std::stop_token stop,
    const WindowCueConsumer& emit_window = {}) {
    const auto cancelled = [&] { return interruption_requested() || stop.stop_requested(); };
    const auto check = [&] { if (cancelled()) throw Interrupted(); };
    struct FileStateGuard {
        WhisperBackend* backend;
        ~FileStateGuard() { if (backend) backend->end_file(); }
    } state_guard{backend};
    bool emitted = false;
#if TRANSCRIBE_HAS_OPENVINO
    ov::genai::StreamerVariant cancellation = std::make_shared<CancellationStreamer>(stop);
#endif
    int code = 2;
    std::string reason = "Audio decode failed.";
    try {
        if (backend) {
            check(); code = 5; reason = "Transcription failed.";
            (void)whisper_language(options.language);
            backend->begin_file();
            code = 2; reason = "Audio decode failed.";
        }
        stage("decode");
        MediaReader reader(path, options.chunk_seconds, [&](std::string_view detail) {
            if (logger) logger("Warning: " + path_text(path.filename()) + ": " + std::string(detail));
        }, [&](std::string_view detail) {
            if (logger) logger(path_text(path.filename()) + ": " + std::string(detail));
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
            bool window_delivered = false;
#if TRANSCRIBE_HAS_OPENVINO
            if (!backend && !window.processed.audio.empty()) {
                check(); code = 5; reason = "Transcription failed."; stage("inference");
                auto& pipe = *runtime->pipe;
                auto settings = pipe.get_generation_config();
                settings.task = "transcribe"; settings.return_timestamps = true;
#if TRANSCRIBE_LEGACY_OPENVINO
                if (options.language && !options.language->empty()) settings.language = *options.language;
#else
                const auto language = whisper_language(options.language);
                if (language != "auto") settings.language = "<|" + language + "|>";
#endif
                std::vector<float> padding;
                const auto& input = whisper_input(window.processed.audio, padding, runtime->fft_size);
                auto decoded = pipe.generate(input, settings, cancellation);
                check();
                TranscriptResult result;
                if (!decoded.texts.empty()) result.text = decoded.texts.front();
                if (decoded.chunks) for (const auto& segment : *decoded.chunks)
                    result.segments.push_back({segment.start_ts, segment.end_ts, segment.text});
                std::vector<SubtitleCue> cues;
                if (!should_suppress_transcript(result.text, window))
                    cues = result_to_cues(result, window.start_seconds, window.source_duration_seconds);
                code = 2; reason = "Output write failed.";
                if (emit_window) {
                    emit_window(cues,std::max(0.0,window.start_seconds + window.source_duration_seconds),window.total_seconds);
                    window_delivered = true;
                } else for (const auto& cue : cues) emit(cue);
                emitted = emitted || !cues.empty();
            }
#endif
            if (backend && !window.processed.audio.empty()) {
                check(); code = 5; reason = "Transcription failed."; stage("inference");
                const auto result = transcribe_whisper_window(*backend, window, options.language, cancelled);
                check();
                code = 2; reason = "Output write failed.";
                if (emit_window) {
                    std::vector<SubtitleCue> cues;
                    if (!should_suppress_transcript(result.text,window))
                        cues = result_to_cues(result,window.start_seconds,window.source_duration_seconds);
                    emit_window(cues,std::max(0.0,window.start_seconds + window.source_duration_seconds),window.total_seconds);
                    emitted = emitted || !cues.empty();
                    window_delivered = true;
                } else {
                    emit_window_result(result, window, [&](const auto& cue) { emit(cue); emitted = true; });
                }
            }
            if (!window_delivered)
                progress(std::max(0.0, chunk.start_seconds + chunk.audio.size() / static_cast<double>(chunk.sample_rate)), chunk.total_seconds);
            code = 2; reason = "Audio decode failed.";
        }
    } catch (const Interrupted&) { throw; }
    catch (const std::exception& error) {
        if (code == 5) return {code, reason, {std::string("Runtime error: ") + error.what(),
            backend ? "Check the whisper.cpp runtime and selected GGML model." :
                      "Ensure OpenVINO runtime, drivers, and model export are compatible."}};
        return {code, reason, {error.what()}};
    }
#if TRANSCRIBE_HAS_OPENVINO
    return (emitted || options.resume_seconds > 0) ? FileResponse{} : FileResponse{2, "No speech detected.", {}};
#else
    return !backend || emitted || options.resume_seconds > 0 ? FileResponse{} : FileResponse{2, "No speech detected.", {}};
#endif
}
} // namespace

void probe_native_media(const std::filesystem::path& path) {
    AudioReader reader(path);
    AudioFrame first;
    if (!reader.next(first)) throw std::runtime_error("The audio stream contains no samples.");
}

ProductionRuntimeBuilder whisper_runtime_builder(WhisperBackendFactory create,
    WindowInference observe_window, std::stop_token stop, std::string device) {
    return [create = std::move(create), observe_window = std::move(observe_window), stop, device=std::move(device)](
        const CliOptions& options, const GgmlModelArtifact& model, const RuntimeLogger& logger,
        const PreparationStarted& preparing) {
        check_interrupted();
        if (stop.stop_requested()) throw Interrupted();
        (void)whisper_language(options.language);
        if (preparing) preparing(device);
        check_interrupted();
        if (stop.stop_requested()) throw Interrupted();
        if (logger) logger("Initializing whisper.cpp on " + device);
        auto backend = [&] {
            try {
                auto result = create(model.path);
                if (!result) throw std::runtime_error("Whisper backend creation failed.");
                return result;
            } catch (const Interrupted&) { throw; }
            catch (const std::exception& error) { throw RuntimeCreationError(error.what()); }
        }();
        check_interrupted();
        if (stop.stop_requested()) throw Interrupted();
        const auto process_file = [backend = std::move(backend), observe_window, stop, logger](
            const std::filesystem::path& path, const CliOptions& opts, FilePreprocessor& pp,
            const CueConsumer& emit, const WindowProgress& progress, const StageObserver& stage,
            const WindowCueConsumer& emit_window) {
#if TRANSCRIBE_HAS_OPENVINO
            // GGML and OpenVINO share the same source clock and preprocessing.
            return transcribe_file(path, opts, pp, nullptr, backend.get(), emit, logger,
                                   progress, stage, observe_window, stop, emit_window);
#else
            return transcribe_file(path, opts, pp, backend.get(), emit, logger,
                                   progress, stage, observe_window, stop, emit_window);
#endif
        };
        CliRuntime runtime{device,model.path,
            [process_file](const auto& path,const auto& opts,auto& pp,const auto& emit,
                           const auto& progress,const auto& stage) {
                return process_file(path,opts,pp,emit,progress,stage,{});
            },model.name};
        runtime.transcribe_windows = [process_file](const auto& path,const auto& opts,auto& pp,
            const auto& emit_window,const auto& progress,const auto& stage) {
            return process_file(path,opts,pp,{},progress,stage,emit_window);
        };
        return runtime;
    };
}

CliRuntimeFactory native_runtime_factory(WindowInference observe_window, std::stop_token stop) {
#if TRANSCRIBE_HAS_OPENVINO
    const CliRuntimeFactory openvino = [observe_window, stop](const CliOptions& options,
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
                    if (preparing) preparing(event.attempt.device);
                    if (logger) logger("Loading or compiling Whisper on " + event.attempt.device +
                                       (event.attempt.static_pipeline ? "" : " (fallback)"));
                }
            },check));
        check();
        auto label = runtime->setup.model.repo_id.value_or(path_text(runtime->setup.model.path.filename()));
        if (runtime->setup.model.path.parent_path().filename()=="snapshots") {
            const auto directory=path_text(runtime->setup.model.path.parent_path().parent_path().filename());
            if (directory.starts_with("models--OpenVINO--")) label="OpenVINO/" + directory.substr(18);
        }
        CliRuntime result{runtime->setup.device.selected, runtime->setup.model.path,
            [runtime, observe_window, stop, logger](const auto& path, const auto& opts, auto& pp,
                         const auto& emit, const auto& progress, const auto& stage) {
                return transcribe_file(path, opts, pp, runtime.get(), nullptr, emit, logger, progress,
                                       stage, observe_window, stop);
            },label};
#if !TRANSCRIBE_LEGACY_OPENVINO
        result.transcribe_windows = [runtime,observe_window,stop,logger](const auto& path,const auto& opts,
            auto& pp,const auto& emit_window,const auto& progress,const auto& stage) {
            return transcribe_file(path,opts,pp,runtime.get(),nullptr,{},logger,progress,stage,observe_window,stop,emit_window);
        };
#endif
        return result;
    };
#endif
#if TRANSCRIBE_LEGACY_OPENVINO
    return openvino;
#elif TRANSCRIBE_LOCAL_PREVIEW
    return [observe_window = std::move(observe_window), stop](const CliOptions& options,
                    const RuntimeLogger& logger, const PreparationStarted&) {
        if (!options.preview) throw std::invalid_argument("This build requires model-free media preview.");
        return CliRuntime{{}, {}, [observe_window, stop, logger](const auto& path, const auto& opts,
                    auto& preprocessor, const auto& emit, const auto& progress, const auto& stage) {
            return transcribe_file(path, opts, preprocessor, nullptr, emit, logger, progress, stage, observe_window, stop);
        }};
    };
#else
    HardwareLoaders loaders;
    loaders.cpu = production_setup_factory(whisper_version(), stop, model_process_environment,
        {}, {}, ggml_model_manifest(), whisper_runtime_builder(create_whisper_backend,observe_window,stop));
#if TRANSCRIBE_HAS_OPENVINO
    loaders.openvino_devices = query_openvino_devices;
    loaders.openvino = openvino;
#endif
#if TRANSCRIBE_METAL
    loaders.gpu_visible = transcribe_metal_device_visible;
#endif
#if TRANSCRIBE_METAL || TRANSCRIBE_VULKAN
    loaders.gpu = [observe_window, stop]() -> HardwareLoaders::Gpu {
        const auto gpu = preferred_whisper_gpu();
        if (!gpu) return {};
        auto create = [gpu](const auto& path) { return create_whisper_gpu_backend(path,gpu->index); };
        auto setup = production_setup_factory(whisper_version(),stop,model_process_environment,{}, {},ggml_model_manifest(),
            whisper_runtime_builder(create,observe_window,stop,"GPU"),gpu->name,gpu->free_bytes);
        return {[gpu,setup=std::move(setup)](const auto& options, const auto& logger, const auto& preparing) {
            try { check_whisper_gpu(*gpu); }
            catch (const Interrupted&) { throw; }
            catch (const std::exception& e) { throw RuntimeCreationError(e.what()); }
            return setup(options,logger,preparing);
        },gpu->discrete};
    };
#endif
    return hardware_setup_factory(std::move(loaders),stop);
#endif
}
} // namespace transcribe
