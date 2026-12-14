#include "cli.hpp"
#include "executable_path.hpp"
#include "openvino_runtime.hpp"
#include <algorithm>
#include <exception>
#include <filesystem>
#include <functional>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {
transcribe::FileResponse transcribe_file(const std::filesystem::path& path,
    const transcribe::CliOptions& options, transcribe::FilePreprocessor& preprocessor,
    ov::genai::WhisperPipeline& pipe, const transcribe::CueConsumer& emit,
    const transcribe::WindowProgress& progress, const transcribe::StageObserver& stage) {
    bool emitted = false;
    int code = 2;
    std::string reason = "Audio decode failed.";
    try {
        stage("decode"); transcribe::MediaReader reader(path, options.chunk_seconds);
        transcribe::MediaChunk chunk;
        while (true) {
            transcribe::check_interrupted(); stage("decode");
            if (!reader.next(chunk)) break;
            progress(std::max(0.0, chunk.start_seconds), chunk.total_seconds);
            code = 6; reason = "Audio preprocessing failed."; stage("preprocess");
            const auto window = preprocessor.process(chunk);
            if (!window.processed.audio.empty()) {
                transcribe::check_interrupted(); code = 5; reason = "Transcription failed."; stage("inference");
                auto settings = pipe.get_generation_config();
                settings.task = "transcribe"; settings.return_timestamps = true;
                if (options.language && !options.language->empty()) settings.language = *options.language;
                const auto decoded = pipe.generate(window.processed.audio, settings,
                    std::function<ov::genai::StreamingStatus(std::string)>([](const std::string&) {
                        return transcribe::interruption_requested() ? ov::genai::StreamingStatus::CANCEL : ov::genai::StreamingStatus::RUNNING;
                    }));
                transcribe::check_interrupted();
                transcribe::TranscriptResult result;
                if (!decoded.texts.empty()) result.text = decoded.texts.front();
                if (decoded.chunks) for (const auto& segment : *decoded.chunks)
                    result.segments.push_back({segment.start_ts, segment.end_ts, segment.text});
                if (!transcribe::should_suppress_transcript(result.text, window)) {
                    const auto cues = transcribe::result_to_cues(result, window.start_seconds, window.source_duration_seconds);
                    code = 2; reason = "Output write failed.";
                    for (const auto& cue : cues) { emit(cue); emitted = true; }
                }
            }
            progress(std::max(0.0, chunk.start_seconds + chunk.audio.size() / static_cast<double>(chunk.sample_rate)), chunk.total_seconds);
            code = 2; reason = "Audio decode failed.";
        }
    } catch (const transcribe::Interrupted&) { throw; }
    catch (const std::exception& error) {
        if (code == 5) return {code, reason, {std::string("Runtime error: ") + error.what(), "Ensure OpenVINO runtime, drivers, and model export are compatible."}};
        return {code, reason, {error.what()}};
    }
    return emitted ? transcribe::FileResponse{} : transcribe::FileResponse{2, "No speech detected.", {}};
}
int entry(const std::vector<std::string>& arguments) {
    std::filesystem::path base_dir;
    try { base_dir = transcribe::executable_path().parent_path(); }
    catch (const std::exception& error) {
        std::cerr << "Error: " << error.what() << '\n';
        return 2;
    }
    return transcribe::run_cli(arguments, base_dir,
        [](const transcribe::CliOptions& options, const transcribe::RuntimeLogger& logger, const transcribe::PreparationStarted& preparing) {
            auto runtime = std::make_shared<transcribe::NativeWhisperRuntime>(transcribe::create_native_whisper_runtime(
                options.runtime, transcribe::model_process_environment, logger,
                [&](const transcribe::PipelineEvent& event) { transcribe::check_interrupted(); if (!event.error) preparing(event.attempt.device); }));
            return transcribe::CliRuntime{runtime->setup.device.selected, runtime->setup.model.path,
                [runtime](const auto& path, const auto& opts, auto& pp, const auto& emit, const auto& progress, const auto& stage) {
                    return transcribe_file(path, opts, pp, *runtime->pipe, emit, progress, stage);
                }};
        }, std::cin, std::cout, std::cerr, transcribe::stderr_is_terminal(), TRANSCRIBE_NATIVE_PROFILING != 0);
}
} // namespace
#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    std::vector<std::string> arguments;
    for (int i = 1; i < argc; ++i) arguments.push_back(transcribe::path_text(argv[i]));
    return entry(arguments);
}
#else
int main(int argc, char** argv) {
    return entry({argv + 1, argv + argc});
}
#endif
