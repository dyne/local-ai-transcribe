#include "transcript.hpp"

#include <cstdint>
#include <iostream>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>

namespace {
void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}
struct TrackingBuffer : std::stringbuf {
    std::size_t flushes = 0;
    int sync() override { ++flushes; return 0; }
};
struct Grouping : std::numpunct<char> {
    char do_thousands_sep() const override { return '_'; }
    std::string do_grouping() const override { return "\3"; }
};
void writer_contract() {
    // A long stream verifies immediate emission and constant-size writer state;
    // the sink discards history between writes, as a file would.
    TrackingBuffer buffer;
    std::ostream output(&buffer);
    output.imbue(std::locale(std::locale::classic(), new Grouping));
    transcribe::TranscriptWriter writer(output, transcribe::TranscriptFormat::srt);
    for (int i = 0; i < 10001; ++i) {
        writer.write({double(i), double(i + 1), "line"});
        const auto bytes = buffer.str();
        require(bytes.starts_with(std::to_string(i + 1) + "\n"), "Counter affected by locale or previous history");
        buffer.str("");
    }
    require(writer.count() == 10001 && writer.last_end_ms() == 10001000 && buffer.flushes == 10001, "Incremental writer state differs");
    TrackingBuffer txt_buffer;
    std::ostream txt_output(&txt_buffer);
    transcribe::TranscriptWriter txt(txt_output, transcribe::TranscriptFormat::txt);
    txt.write({0, 0, "same"}); txt.write({0, 0, "same"}); txt.write({0, 0, " "});
    require(txt_buffer.str() == "same\nsame\n" && txt.count() == 2 && txt_buffer.flushes == 2, "TXT flush/repetition differs");
    for (const auto format : {transcribe::TranscriptFormat::srt, transcribe::TranscriptFormat::txt}) {
        std::ostringstream failed;
        failed.setstate(std::ios::badbit);
        transcribe::TranscriptWriter broken(failed, format);
        bool threw = false;
        try { broken.write({0, 1, "speech"}); } catch (const std::runtime_error&) { threw = true; }
        require(threw, "Failed output stream silently accepted");
    }
    for (const double value : {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity()}) {
        for (const bool start : {true, false}) {
            bool threw = false;
            try { writer.write(start ? transcribe::SubtitleCue{value, 1, "bad"} : transcribe::SubtitleCue{0, value, "bad"}); }
            catch (const std::invalid_argument&) { threw = true; }
            require(threw, "Nonfinite writer input silently accepted");
        }
    }
}
} // namespace

int main(int argc, char** argv) {
    try {
        require(argc >= 2, "Expected test mode");
        const std::string mode = argv[1];
        if (mode == "--writer" && argc == 2) writer_contract();
        else throw std::runtime_error("Invalid transcript test arguments");
        std::cout << "PASS " << mode << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL transcript: " << error.what() << '\n';
        return 1;
    }
}
