#include "transcript.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace transcribe {
namespace {
// Python 3.11 str.split/strip use Unicode White_Space plus U+001C..U+001F.
// Decode only to identify whitespace; retain every other UTF-8 byte unchanged.
bool unicode_space(std::uint32_t c) {
    return (c >= 9 && c <= 13) || (c >= 0x1c && c <= 0x20) || c == 0x85 ||
           c == 0xa0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200a) ||
           c == 0x2028 || c == 0x2029 || c == 0x202f || c == 0x205f || c == 0x3000;
}

std::pair<std::uint32_t, std::size_t> codepoint(std::string_view text, std::size_t at) {
    const auto first = static_cast<unsigned char>(text[at]);
    std::size_t size = first < 0x80 ? 1 : first >= 0xc2 && first <= 0xdf ? 2 :
                       first >= 0xe0 && first <= 0xef ? 3 : first >= 0xf0 && first <= 0xf4 ? 4 : 1;
    if (at + size > text.size()) return {first, 1};
    std::uint32_t value = first & (size == 1 ? 0xff : size == 2 ? 0x1f : size == 3 ? 0xf : 7);
    for (std::size_t i = 1; i < size; ++i) {
        const auto next = static_cast<unsigned char>(text[at + i]);
        if ((next & 0xc0) != 0x80) return {first, 1};
        value = (value << 6) | (next & 0x3f);
    }
    return {value, size};
}

bool common_weak_hallucination(std::string_view text) {
    auto normalized = normalize_transcript_text(text);
    if (normalized.empty()) return false;
    // The common-word set is ASCII; non-ASCII lowercasing cannot produce one
    // of these words. Keep matching independent of the process locale.
    for (char& c : normalized) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    for (const auto* weak : {".", ",", "?", "!", "...", "you", "uh", "um", "hmm", "hm"}) {
        if (normalized == weak) return true;
    }
    return normalized.find_first_not_of(".,!?:;-'\"()[]{} ") == std::string::npos;
}

std::int64_t milliseconds(double seconds) {
    const double scaled = seconds * 1000;
    if (!std::isfinite(scaled)) throw std::invalid_argument("Non-finite subtitle timestamp.");
    // Python round(x) uses ties-to-even, independent of the floating-point
    // environment; std::round instead rounds ties away from zero.
    const double lower = std::floor(scaled);
    const double fraction = scaled - lower;
    const double rounded = lower + (fraction > 0.5 ||
        (fraction == 0.5 && std::fmod(lower, 2.0) != 0.0) ? 1.0 : 0.0);
    if (rounded < -0x1p63 || rounded >= 0x1p63)
        throw std::overflow_error("Subtitle timestamp exceeds signed 64-bit milliseconds.");
    return static_cast<std::int64_t>(rounded);
}

std::string format_srt_time(std::int64_t ms) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setfill('0') << std::setw(2) << ms / 3600000 << ':'
        << std::setw(2) << (ms / 60000) % 60 << ':'
        << std::setw(2) << (ms / 1000) % 60 << ',' << std::setw(3) << ms % 1000;
    return out.str();
}
} // namespace

std::string normalize_transcript_text(std::string_view text) {
    std::string normalized;
    bool space = false;
    for (std::size_t at = 0; at < text.size();) {
        const auto [value, size] = codepoint(text, at);
        if (unicode_space(value)) {
            space = !normalized.empty();
        } else {
            if (space) normalized += ' ';
            normalized.append(text.substr(at, size));
            space = false;
        }
        at += size;
    }
    return normalized;
}

bool should_suppress_transcript(std::string_view text, const PreparedWindow& window) {
    const auto& stats = window.processed.speech;
    if (!window.settings.silence_detect || stats.total_frames == 0 || !common_weak_hallucination(text))
        return false;
    const auto& settings = window.settings.vad;
    constexpr double frame_ms = 30;
    const double min_duration_frames = std::max(1.0, std::ceil(settings.min_utterance_ms / frame_ms));
    const bool weak_ratio = stats.speech_frames / static_cast<double>(stats.total_frames) <=
                            settings.min_speech_ratio + 0.08;
    const bool weak_frames = stats.speech_frames <= min_duration_frames + 1;
    const bool weak_run = static_cast<double>(stats.max_run) <= static_cast<double>(settings.min_speech_frames) + 1;
    const bool weak_duration = stats.speech_frames * frame_ms <= static_cast<double>(settings.min_utterance_ms) + 60;
    return stats.used_hangover || ((weak_ratio && weak_frames) || (weak_run && weak_duration));
}

std::vector<SubtitleCue> result_to_cues(const TranscriptResult& result, double offset, double duration) {
    if (result.segments.empty() && !normalize_transcript_text(result.text).empty())
        throw std::invalid_argument("Whisper returned text without segment timestamps; check model timestamp support.");
    std::vector<SubtitleCue> cues;
    cues.reserve(result.segments.size());
    for (const auto& segment : result.segments) {
        auto text = normalize_transcript_text(segment.text);
        if (text.empty()) continue;
        if (!std::isfinite(segment.start_seconds) || !std::isfinite(segment.end_seconds))
            throw std::invalid_argument("Whisper returned non-finite segment timestamps.");
        const double start = std::min(duration, std::max(0.0, segment.start_seconds));
        const double end = segment.end_seconds < 0 ? duration : std::min(duration, segment.end_seconds);
        const double absolute_start = std::max(0.0, offset + start);
        const double absolute_end = std::max(0.0, offset + end);
        if (absolute_end > absolute_start) cues.push_back({absolute_start, absolute_end, std::move(text)});
    }
    return cues;
}

void emit_window_result(const TranscriptResult& result, const PreparedWindow& window, const CueConsumer& emit) {
    if (should_suppress_transcript(result.text, window)) return;
    const auto cues = result_to_cues(result, window.start_seconds, window.source_duration_seconds);
    for (const auto& cue : cues) emit(cue);
}

TranscriptWriter::TranscriptWriter(std::ostream& output, TranscriptFormat format, std::uint64_t count, std::int64_t last_end)
    : output_(output), format_(format), count_(count), last_end_ms_(last_end) {}

void TranscriptWriter::write(const SubtitleCue& cue) {
    if (format_ == TranscriptFormat::txt) {
        const auto text = normalize_transcript_text(cue.text);
        if (text.empty()) return;
        output_ << text << '\n';
        output_.flush();
        if (!output_) throw std::runtime_error("Output write failed.");
        last_end_ms_ = std::max(last_end_ms_, milliseconds(cue.end_seconds));
        ++count_;
        return;
    }
    const auto start = std::max(last_end_ms_, milliseconds(cue.start_seconds));
    const auto end = milliseconds(cue.end_seconds);
    if (end <= start || normalize_transcript_text(cue.text).empty()) return;
    // Build numeric fields with a classic locale even if the caller's stream
    // has grouping or a different decimal separator.
    output_ << std::to_string(count_ + 1) << '\n' << format_srt_time(start) << " --> " << format_srt_time(end)
            << '\n' << cue.text << "\n\n";
    output_.flush();
    if (!output_) throw std::runtime_error("Output write failed.");
    ++count_;
    last_end_ms_ = end;
}
} // namespace transcribe
