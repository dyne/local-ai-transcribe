#pragma once
#include <cstddef>
#include <filesystem>
#include <istream>
#include <optional>
#include <ostream>
#include <string>
#include <vector>

namespace transcribe {
// UTF-8 input, universal newlines, one cue buffered at a time. Emits before
// reading the following cue; a malformed later cue may follow stdout already emitted.
void convert_srt(std::istream& source, std::ostream& output);
struct SrtSummary {
    std::size_t text_lines = 0;
    std::optional<double> last_end_seconds;
};
SrtSummary summarize_srt(std::istream& source);
bool convert_adjacent_srt(const std::filesystem::path& source);
int run_srt2txt(const std::vector<std::string>& arguments, std::ostream& output, std::ostream& errors);
} // namespace transcribe
