#include "preprocess.hpp"

#include <algorithm>
#include <utility>

namespace transcribe {

FilePreprocessor::FilePreprocessor(PreprocessingSettings settings)
    try : settings_(settings), processor_(settings.silence_detect, settings.vad) {
} catch (const std::exception& error) {
    throw PreprocessingError(error.what());
}

PreparedWindow FilePreprocessor::process(const MediaChunk& chunk) {
    spectral_speech_gate::WindowResult result;
    try {
        result = processor_.process(chunk.audio, chunk.sample_rate);
    } catch (const std::exception& error) {
        throw PreprocessingError(error.what());
    }
    // Compute duration from the original source samples, never the resampled
    // length (rounding can change it) or a concatenated retained-audio clock.
    return {std::move(result), chunk.start_seconds,
            chunk.audio.size() / static_cast<double>(chunk.sample_rate),
            chunk.sample_rate, chunk.total_seconds, settings_};
}

const std::vector<float>& whisper_input(const std::vector<float>& audio, std::vector<float>& padding,
                                       std::optional<std::size_t> fft_size) {
    // OpenVINO reflect padding requires strictly more than half the FFT length.
    const auto min_samples = fft_size.value_or(400) / 2 + 1;
    if (audio.empty() || audio.size() >= min_samples) return audio;
    padding = audio;
    padding.resize(min_samples, 0.0f);
    return padding;
}

void preprocess_file(const WindowSource& next, const PreprocessingSettings& settings,
                     const WindowInference& infer, const WindowProgress& progress) {
    FilePreprocessor preprocessor(settings);
    MediaChunk chunk;
    while (next(chunk)) {
        if (progress) progress(std::max(0.0, chunk.start_seconds), chunk.total_seconds);
        const auto window = preprocessor.process(chunk);
        if (!window.processed.audio.empty()) infer(window);
        if (progress) progress(std::max(0.0, window.start_seconds + window.source_duration_seconds),
                               window.total_seconds);
    }
}

} // namespace transcribe
