#pragma once

#include "preprocess.hpp"
#include <cstdint>
#include <functional>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

namespace transcribe {

struct TranscriptSegment {
    double start_seconds = 0;
    double end_seconds = 0;
    std::string text;
};

// One Whisper window only; the native runtime adapter copies its public result.
struct TranscriptResult {
    std::string text;
    std::vector<TranscriptSegment> segments;
};

struct SubtitleCue {
    double start_seconds = 0;
    double end_seconds = 0;
    std::string text;
};

std::string normalize_transcript_text(std::string_view text);
bool should_suppress_transcript(std::string_view text, const PreparedWindow& window);
std::vector<SubtitleCue> result_to_cues(const TranscriptResult& result,
                                      double offset, double duration);
using CueConsumer = std::function<void(const SubtitleCue&)>;
// Apply whole-window policy before mapping or emitting any segments. The
// PreparedWindow must be the same one supplied to inference by preprocess_file.
void emit_window_result(const TranscriptResult& result, const PreparedWindow& window,
                        const CueConsumer& emit);

enum class TranscriptFormat { srt, txt };

class TranscriptWriter {
public:
    TranscriptWriter(std::ostream& output, TranscriptFormat format, std::uint64_t count = 0, std::int64_t last_end = 0);
    void write(const SubtitleCue& cue);
    std::uint64_t count() const { return count_; }
    std::int64_t last_end_ms() const { return last_end_ms_; }

private:
    std::ostream& output_;
    TranscriptFormat format_;
    std::uint64_t count_ = 0;
    std::int64_t last_end_ms_ = 0;
};

} // namespace transcribe
