#pragma once

#include "media_decode.hpp"
#include <spectral_speech_gate/preprocessor.hpp>

#include <functional>
#include <stdexcept>

namespace transcribe {

struct PreprocessingSettings {
    // --[no-]silence-detect and --vad-{mode,min-speech-frames,
    // min-speech-ratio,min-utterance-ms,hangover-ms}, respectively.
    bool silence_detect = true;
    spectral_speech_gate::VadSettings vad;
};

class PreprocessingError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
    static constexpr int exit_code = 6;
};

struct PreparedWindow {
    // SSG's final 16 kHz audio; empty for a skipped source window.
    spectral_speech_gate::WindowResult processed;
    double start_seconds = 0;
    double source_duration_seconds = 0;
    int source_sample_rate = 0;
    std::optional<double> total_seconds;
    PreprocessingSettings settings;
};

// State belongs to one media file. SSG owns sanitation, denoising, VAD and
// interpolation; this adapter retains the source clock and effective settings.
class FilePreprocessor {
public:
    explicit FilePreprocessor(PreprocessingSettings settings = {});
    PreparedWindow process(const MediaChunk& chunk);

private:
    PreprocessingSettings settings_;
    spectral_speech_gate::Preprocessor processor_;
};

using WindowSource = std::function<bool(MediaChunk&)>;
using WindowInference = std::function<void(const PreparedWindow&)>;
using WindowProgress = std::function<void(double, std::optional<double>)>;

// Zero-pad short 16 kHz windows only for the Whisper feature extractor.
// The returned audio borrows either the original samples or caller-owned padding.
const std::vector<float>& whisper_input(const std::vector<float>& audio, std::vector<float>& padding,
                                       std::optional<std::size_t> fft_size = {});

// Call once per file with a lazy source, e.g. [&reader](auto& c) { return
// reader.next(c); }. The inference callback borrows the result for this call
// only. Decoder, inference and progress errors retain their own exception types.
void preprocess_file(const WindowSource& next, const PreprocessingSettings& settings,
                     const WindowInference& infer, const WindowProgress& progress = {});

} // namespace transcribe
