#include "transcript.hpp"
#include <nlohmann/json.hpp>

#include <bit>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>

using json = nlohmann::json;
namespace {
void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}
json read_json(const std::filesystem::path& path) {
    std::ifstream input(path);
    require(bool(input), "Cannot read " + path.string());
    return json::parse(input);
}
double number(const json& value) {
    return value.is_string() ? std::stod(value.get<std::string>()) : value.get<double>();
}
transcribe::TranscriptResult result(const json& window, bool oracle) {
    transcribe::TranscriptResult value;
    if (!window.at("text").is_null()) value.text = window.at("text").get<std::string>();
    for (const auto& segment : window.at("segments")) {
        value.segments.push_back(oracle ? transcribe::TranscriptSegment{
            number(segment.at("start")), number(segment.at("end")), segment.at("text")} :
            transcribe::TranscriptSegment{number(segment[0]), number(segment[1]), segment[2]});
    }
    return value;
}
transcribe::PreparedWindow prepared(const json& window) {
    transcribe::PreparedWindow value;
    value.start_seconds = window.at("start");
    value.source_duration_seconds = window.at("duration");
    value.settings.silence_detect = window.at("silence_detect");
    const auto& vad = window.at("vad");
    value.settings.vad.min_speech_frames = vad.at("min_speech_frames");
    value.settings.vad.min_speech_ratio = vad.at("min_speech_ratio");
    value.settings.vad.min_utterance_ms = vad.at("min_utterance_ms");
    const auto& stats = window.at("stats");
    value.processed.speech = {stats.at("last_speech_frames"), stats.at("last_total_frames"),
                             stats.at("last_max_run"), stats.at("last_was_hangover")};
    return value;
}
void fixture(const json& test) {
    for (const auto format : {transcribe::TranscriptFormat::srt, transcribe::TranscriptFormat::txt}) {
        const auto& expected = test.at("expected").at(format == transcribe::TranscriptFormat::srt ? "srt" : "txt");
        std::ostringstream output;
        transcribe::TranscriptWriter writer(output, format);
        std::string error;
        try {
            if (test.contains("raw_cues")) {
                for (const auto& cue : test.at("raw_cues")) writer.write({number(cue[0]), number(cue[1]), cue[2]});
            } else {
                for (const auto& w : test.at("windows")) {
                    if (!w.at("kept").get<bool>()) continue;
                    const auto window = prepared(w);
                    const auto transcript = result(w, false);
                    require(transcribe::should_suppress_transcript(transcript.text, window) == w.at("suppressed").get<bool>(),
                            "Whole-window suppression differs");
                    transcribe::emit_window_result(transcript, window, [&](const auto& cue) { writer.write(cue); });
                }
            }
        } catch (const std::invalid_argument& failure) { error = failure.what(); }
        require(error == (expected.at("error").is_null() ? "" : expected.at("error").get<std::string>()), "Error differs: " + error);
        require(output.str() == expected.at("bytes").get<std::string>(), "Serialized bytes differ");
        require(writer.count() == expected.at("count").get<std::uint64_t>(), "Writer count differs");
    }
}
std::vector<float> audio(const std::filesystem::path& path) {
    static_assert(std::endian::native == std::endian::little);
    const auto bytes = std::filesystem::file_size(path);
    require(bytes % sizeof(float) == 0, "Invalid audio fixture length");
    std::vector<float> data(bytes / sizeof(float));
    std::ifstream input(path, std::ios::binary);
    require(bool(input.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(bytes))), "Audio read failed");
    return data;
}
void oracle_case(const std::filesystem::path& root, const std::string& id) {
    const auto results = read_json(root / "reference/oracle/results.json");
    const auto corpus = read_json(root / "reference/corpus.json");
    json reference, config;
    for (const auto& item : results) if (item.at("id") == id) reference = item;
    for (const auto& item : corpus.at("cases")) if (item.at("id") == id) config = item;
    require(!reference.is_null() && !config.is_null(), "Unknown oracle case");
    transcribe::PreprocessingSettings settings;
    settings.silence_detect = config.at("silence_detect");
    if (config.contains("vad")) {
        const auto& v = config.at("vad");
        settings.vad.mode = v.value("vad_mode", 1);
        settings.vad.min_speech_frames = v.value("min_speech_frames", 3);
        settings.vad.min_speech_ratio = v.value("min_speech_ratio", 0.02);
        settings.vad.min_utterance_ms = v.value("min_utterance_ms", 180);
        settings.vad.hangover_ms = v.value("hangover_ms", 300);
    }
    std::ostringstream srt, txt;
    transcribe::TranscriptWriter sw(srt, transcribe::TranscriptFormat::srt), tw(txt, transcribe::TranscriptFormat::txt);
    std::size_t next = 0, current = 0, inferences = 0, expected_inferences = 0;
    for (const auto& window : reference.at("windows")) if (window.at("kept").get<bool>()) ++expected_inferences;
    transcribe::preprocess_file([&](transcribe::MediaChunk& chunk) {
        if (next == reference.at("windows").size()) return false;
        current = next++;
        const auto& w = reference.at("windows")[current];
        chunk.audio = audio(root / "reference/oracle" / w.at("stages").at("decoded").at("file").get<std::string>());
        chunk.sample_rate = w.at("rate");
        chunk.start_seconds = w.at("start");
        return true;
    }, settings, [&](const transcribe::PreparedWindow& window) {
        ++inferences;
        const auto& w = reference.at("windows")[current];
        require(w.at("kept").get<bool>(), "Skipped window sent to inference");
        require(transcribe::should_suppress_transcript(w.at("text").get<std::string>(), window) == w.at("suppressed").get<bool>(), "SSG policy differs");
        transcribe::emit_window_result(result(w, true), window, [&](const auto& cue) { sw.write(cue); tw.write(cue); });
    });
    require(inferences == expected_inferences, "Inference count differs");
    require(srt.str() == reference.at("srt").get<std::string>(), "Oracle SRT bytes differ");
    require(txt.str() == reference.at("txt").get<std::string>(), "Oracle TXT bytes differ");
    for (const auto* extension : {"srt", "txt"}) {
        std::ifstream input(root / "reference/oracle" / (id + "." + extension), std::ios::binary);
        require(bool(input), "Cannot read serialized oracle fixture");
        const std::string expected{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
        require((std::string(extension) == "srt" ? srt.str() : txt.str()) == expected, "Serialized oracle file differs");
    }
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
        if (mode == "--fixture" && argc == 4) {
            const auto cases = read_json(argv[2]).at("cases");
            bool found = false;
            for (const auto& test : cases) if (test.at("id") == argv[3]) { fixture(test); found = true; }
            require(found, "Unknown transcript fixture");
        } else if (mode == "--oracle" && argc == 4) oracle_case(argv[2], argv[3]);
        else if (mode == "--writer" && argc == 2) writer_contract();
        else throw std::runtime_error("Invalid transcript test arguments");
        std::cout << "PASS " << mode << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL transcript: " << error.what() << '\n';
        return 1;
    }
}
