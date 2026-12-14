#pragma once
#include <istream>
#include <ostream>
#include <string>
#include <vector>

namespace transcribe {
// UTF-8 input, universal newlines, one cue buffered at a time. Emits before
// reading the following cue; a malformed later cue may follow stdout already emitted.
void convert_srt(std::istream& source, std::ostream& output);
int run_srt2txt(const std::vector<std::string>& arguments, std::ostream& output, std::ostream& errors);
} // namespace transcribe
