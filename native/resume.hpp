#pragma once
#include "transcript.hpp"

namespace transcribe {
struct CliOptions;
struct CliRuntime;
class TranscriptOutput;
class TxtHeader {
public:
    TxtHeader(TranscriptOutput& destination, const std::filesystem::path& path,
              const std::filesystem::path& target, const CliOptions& options, const CliRuntime& runtime,
              double seconds, bool create);
    void advance(double seconds);
private:
    TranscriptOutput& output_;
    std::optional<std::size_t> offset_;
    std::string last_time_;
};
struct ResumePoint {
    double seconds = 0;
    std::uint64_t cues = 0;
    std::int64_t last_end_ms = 0;
    bool complete = false;
    bool replay_text = false;
};
struct TranscriptStamp {
    std::uintmax_t bytes;
    std::filesystem::file_time_type modified;
    std::uint64_t fingerprint;
    bool operator==(const TranscriptStamp&) const = default;
};
bool next_transcript_line(std::istream& input, std::string& value);
std::string append_separator(const std::filesystem::path& path, TranscriptFormat format);
TranscriptStamp stamp(const std::filesystem::path& path);
std::filesystem::path checkpoint_path(std::filesystem::path output);
std::optional<ResumePoint> find_resume(const std::filesystem::path& source,
    const std::filesystem::path& target, TranscriptFormat format, std::optional<double> duration,
    std::function<void()> check);
void save_resume(const TranscriptStamp& source, const std::filesystem::path& target, const ResumePoint& point);
}
