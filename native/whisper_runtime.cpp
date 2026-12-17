#include "whisper_runtime.hpp"
#include "cli.hpp"
#include <algorithm>
#include <cmath>

namespace transcribe {
std::string whisper_language(const std::optional<std::string>& language) {
    if (!language || language->empty()) return "auto";
    auto value = *language;
    if (value.starts_with("<|") && value.ends_with("|>"))
        value = value.substr(2, value.size() - 4);
    if (value.empty() || value.size() > 32 ||
        !std::all_of(value.begin(), value.end(), [](char c) { return c >= 'a' && c <= 'z'; }))
        throw std::invalid_argument("Invalid Whisper language; use auto, a language code, or <|code|>.");
    return value;
}

void validate_whisper_audio(std::span<const float> audio) {
    // Keep signed C API sizes and all upstream offset arithmetic bounded.
    if (audio.size() < whisper_minimum_samples || audio.size() > whisper_window_samples)
        throw std::invalid_argument("Whisper input must contain 1920..480000 samples at 16 kHz.");
    for (float sample : audio)
        if (!std::isfinite(sample) || sample < -1 || sample > 1)
            throw std::invalid_argument("Whisper input must contain finite normalized samples.");
}

TranscriptResult transcribe_whisper_window(WhisperBackend& backend,
    const PreparedWindow& window, const std::optional<std::string>& language,
    const WhisperCancellation& cancelled) {
    if (cancelled && cancelled()) throw Interrupted();
    const auto selected_language = whisper_language(language);
    if (!std::isfinite(window.start_seconds) ||
        std::abs(window.start_seconds) >= 0x1p63 / 1000 - 31 ||
        !std::isfinite(window.source_duration_seconds) ||
        window.source_duration_seconds <= 0 || window.source_duration_seconds > 30 ||
        window.source_sample_rate <= 0)
        throw std::invalid_argument("Invalid bounded Whisper source interval.");
    const auto& audio = window.processed.audio;
    if (audio.size() > whisper_window_samples ||
        audio.size() > std::ceil(window.source_duration_seconds * 16000) + 1)
        throw std::invalid_argument("Whisper samples exceed their source window.");
    if (audio.empty()) return {}; // SSG has already gated silence once.
    std::vector<float> padding;
    const auto* input = &audio;
    if (audio.size() < whisper_minimum_samples) {
        padding = audio;
        padding.resize(whisper_minimum_samples, 0);
        input = &padding;
    }
    validate_whisper_audio(*input);
    const auto segments = backend.transcribe(*input, selected_language, cancelled);
    // Aborted calls may return status zero with a partial upstream result.
    // Replay that uncommitted window on resume instead of publishing it.
    if (cancelled && cancelled()) throw Interrupted();
    if (segments.size() > whisper_max_segments)
        throw std::runtime_error("Whisper returned too many segments for one window.");
    TranscriptResult result;
    std::size_t text_bytes = 0;
    for (const auto& segment : segments) {
        if (segment.start_centiseconds < 0 || segment.end_centiseconds < segment.start_centiseconds)
            throw std::runtime_error("Whisper returned invalid segment timestamps.");
        if (segment.text.size() > whisper_max_text_bytes - text_bytes)
            throw std::runtime_error("Whisper returned too much text for one window.");
        text_bytes += segment.text.size();
        // Convert units exactly once here. Output owns source offset/clamping,
        // normalization, suppression and serialization through emit_window_result.
        result.segments.push_back({segment.start_centiseconds / 100.0,
                                   segment.end_centiseconds / 100.0, segment.text});
        result.text += segment.text;
        result.text += ' ';
    }
    return result;
}
} // namespace transcribe
