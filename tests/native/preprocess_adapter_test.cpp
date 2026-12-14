#include "preprocess.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>
#include <utility>

namespace {
namespace fs = std::filesystem;
using namespace transcribe;

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

std::vector<float> read_floats(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    require(static_cast<bool>(input), "open waveform " + path.string());
    std::vector<float> audio;
    std::array<unsigned char, 4> bytes{};
    while (input.read(reinterpret_cast<char*>(bytes.data()), bytes.size())) {
        const auto word = std::uint32_t(bytes[0]) | (std::uint32_t(bytes[1]) << 8) |
                          (std::uint32_t(bytes[2]) << 16) | (std::uint32_t(bytes[3]) << 24);
        audio.push_back(std::bit_cast<float>(word));
    }
    require(!input.bad() && input.gcount() == 0, "complete waveform " + path.string());
    return audio;
}

bool equal(const PreprocessingSettings& a, const PreprocessingSettings& b) {
    return a.silence_detect == b.silence_detect && a.vad.mode == b.vad.mode &&
        a.vad.min_speech_frames == b.vad.min_speech_frames &&
        a.vad.min_speech_ratio == b.vad.min_speech_ratio &&
        a.vad.min_utterance_ms == b.vad.min_utterance_ms && a.vad.hangover_ms == b.vad.hangover_ms;
}

struct Expected {
    int rate;
    double start, duration;
    std::optional<double> total;
    std::size_t decoded_samples, samples;
    spectral_speech_gate::SpeechStats speech;
    fs::path input, output;
};

struct Fixture {
    PreprocessingSettings settings;
    std::vector<Expected> windows;
};

Fixture read_fixture(const fs::path& path, const fs::path& root) {
    std::ifstream input(path);
    Fixture fixture;
    auto& settings = fixture.settings;
    require(static_cast<bool>(input >> settings.silence_detect >> settings.vad.mode >>
        settings.vad.min_speech_frames >> settings.vad.min_speech_ratio >>
        settings.vad.min_utterance_ms >> settings.vad.hangover_ms), "fixture settings");
    std::size_t count;
    require(static_cast<bool>(input >> count) && count > 0, "fixture window count");
    for (std::size_t i = 0; i < count; ++i) {
        Expected window;
        std::string total, source, output;
        require(static_cast<bool>(input >> window.rate >> window.start >> window.duration >> total >>
            window.decoded_samples >> window.samples >> window.speech.speech_frames >>
            window.speech.total_frames >> window.speech.max_run >> window.speech.used_hangover >>
            source >> output), "fixture window");
        if (total != "none") window.total = std::stod(total);
        window.input = root / source;
        window.output = root / output;
        fixture.windows.push_back(window);
    }
    std::string extra;
    require(!(input >> extra), "extra manifest fields");
    return fixture;
}

MediaChunk source_chunk(const Expected& expected) {
    auto input = read_floats(expected.input);
    require(input.size() == expected.decoded_samples, "decoded sample count");
    return {std::move(input), expected.rate, expected.start, expected.total};
}

struct ErrorBounds {
    double maximum = 0, rms = 0;
};

void compare(const PreparedWindow& actual, const Expected& expected,
             const PreprocessingSettings& settings, ErrorBounds& bounds) {
    const auto& result = actual.processed;
    require(actual.start_seconds == expected.start &&
            actual.source_duration_seconds == expected.duration &&
            actual.source_sample_rate == expected.rate && actual.total_seconds == expected.total,
            "original source clock/rate/duration");
    require(equal(actual.settings, settings), "effective settings (silence switch and all five VAD values)");
    require(result.speech.speech_frames == expected.speech.speech_frames &&
            result.speech.total_frames == expected.speech.total_frames &&
            result.speech.max_run == expected.speech.max_run &&
            result.speech.used_hangover == expected.speech.used_hangover, "exact speech statistics");
    const auto oracle = read_floats(expected.output);
    require(result.audio.size() == expected.samples && oracle.size() == expected.samples,
            "exact kept/skipped decisions and 16 kHz sample count");
    double largest = 0, squared = 0;
    for (std::size_t i = 0; i < oracle.size(); ++i) {
        const double error = std::abs(static_cast<double>(result.audio[i]) - oracle[i]);
        require(std::isfinite(error), "finite final waveform error");
        largest = std::max(largest, error);
        squared += error * error;
    }
    const double rms = oracle.empty() ? 0 : std::sqrt(squared / oracle.size());
    bounds.maximum = std::max(bounds.maximum, largest);
    bounds.rms = std::max(bounds.rms, rms);
    require(largest <= 1e-6 && rms <= 1e-7, "final waveform error exceeds frozen bounds");
}

void run_fixture(const fs::path& manifest, const fs::path& root,
                 WindowSource source = {}) {
    const auto fixture = read_fixture(manifest, root);
    ErrorBounds bounds;
    // The per-file adapter returns stats for skipped windows too.
    FilePreprocessor preprocessor(fixture.settings);
    for (const auto& expected : fixture.windows) {
        compare(preprocessor.process(source_chunk(expected)), expected, fixture.settings, bounds);
    }
    std::size_t supplied = 0, inferred = 0, progress_calls = 0;
    std::size_t window_inferences = 0;
    bool awaiting_end = false;
    preprocess_file([&](MediaChunk& chunk) {
        require(!awaiting_end, "finish progress before reading another window");
        bool available = false;
        if (source) {
            available = source(chunk);
        } else if (supplied < fixture.windows.size()) {
            chunk = source_chunk(fixture.windows[supplied]);
            available = true;
        }
        if (available) {
            require(supplied < fixture.windows.size(), "no extra source windows");
            ++supplied;
        }
        return available;
    }, fixture.settings, [&](const PreparedWindow& window) {
        require(awaiting_end, "infer between source start/end progress");
        require(window_inferences++ == 0, "at most one inference per retained window");
        const auto& expected = fixture.windows.at(supplied - 1);
        require(expected.samples > 0, "no inference for a skipped window");
        compare(window, expected, fixture.settings, bounds);
        ++inferred;
    }, [&](double value, std::optional<double> total) {
        const auto& expected = fixture.windows.at(supplied - 1);
        const bool begin = progress_calls % 2 == 0;
        if (begin) window_inferences = 0;
        else require(window_inferences == (expected.samples > 0 ? 1U : 0U),
                     "exactly one inference for each retained window");
        require(value == std::max(0.0, expected.start + (begin ? 0 : expected.duration)) &&
                total == expected.total, "exact progress on original media clock");
        awaiting_end = begin;
        ++progress_calls;
    });
    const auto kept = static_cast<std::size_t>(std::count_if(fixture.windows.begin(), fixture.windows.end(),
        [](const auto& w) { return w.samples > 0; }));
    require(supplied == fixture.windows.size() && inferred == kept && progress_calls == supplied * 2,
            "one process per supplied window, one inference per retained window, progress for every window");
    std::cout << manifest.stem().string() << " | windows " << supplied << " | inference " << inferred
              << " | max " << bounds.maximum << " | RMS " << bounds.rms << '\n';
}

template<class Exception, class Action>
void throws(Action action, const std::string& message) {
    try { action(); } catch (const Exception&) { return; }
    throw std::runtime_error(message);
}

void contracts() {
    const PreprocessingSettings defaults;
    require(defaults.silence_detect && defaults.vad.mode == 1 && defaults.vad.min_speech_frames == 3 &&
            defaults.vad.min_speech_ratio == .02 && defaults.vad.min_utterance_ms == 180 &&
            defaults.vad.hangover_ms == 300, "v2 default settings");
    std::array<PreprocessingSettings, 7> invalid;
    invalid[0].vad.mode = -1;
    invalid[1].vad.mode = 4;
    invalid[2].vad.min_speech_frames = 0;
    invalid[3].vad.min_speech_ratio = 0;
    invalid[4].vad.min_speech_ratio = std::numeric_limits<double>::quiet_NaN();
    invalid[5].vad.min_utterance_ms = 0;
    invalid[6].vad.hangover_ms = -1;
    for (const auto& settings : invalid) {
        throws<PreprocessingError>([&] { FilePreprocessor p(settings); }, "settings error maps to exit 6");
    }
    require(PreprocessingError::exit_code == 6, "typed CLI exit code");
    FilePreprocessor processor;
    MediaChunk invalid_chunk{{.5F}, 0, 0, {}};
    throws<PreprocessingError>([&] { processor.process(invalid_chunk); }, "bad rate maps to exit 6");
    invalid_chunk = {std::vector<float>(31, .5F), 1, 0, {}};
    throws<PreprocessingError>([&] { processor.process(invalid_chunk); }, "overlong window maps to exit 6");
    const WindowInference unused = [](const PreparedWindow&) { throw std::runtime_error("unexpected inference"); };
    throws<std::logic_error>([&] {
        preprocess_file([](MediaChunk&) -> bool { throw std::logic_error("decode"); }, {}, unused);
    }, "decoder error retains type");
    const WindowSource one = [](MediaChunk& c) { c = {{.5F}, 16000, 0, {}}; return true; };
    PreprocessingSettings bypass;
    bypass.silence_detect = false;
    throws<std::logic_error>([&] {
        preprocess_file(one, bypass, [](const PreparedWindow&) { throw std::logic_error("inference"); });
    }, "inference error retains type");
    throws<std::logic_error>([&] {
        preprocess_file(one, bypass, unused, [](double, auto) { throw std::logic_error("progress"); });
    }, "progress error retains type");
    // v2 ignores unused invalid VAD settings when the silence switch is off.
    bypass.vad.mode = 99;
    FilePreprocessor disabled(bypass);
    const auto result = disabled.process({{.5F}, 16000, 0, {}});
    require(result.processed.audio == std::vector<float>{.5F} && equal(result.settings, bypass),
            "disabled VAD preserves settings and audio");
    std::cout << "settings, typed errors, bypass and exception boundaries passed\n";
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string(argv[1]) == "--contracts") {
            contracts();
        } else if (argc == 4 && std::string(argv[1]) == "--reference") {
            run_fixture(argv[2], argv[3]);
        } else if (argc == 5 && std::string(argv[1]) == "--two-files") {
            run_fixture(argv[2], argv[4]);
            run_fixture(argv[3], argv[4]);
#ifdef TRANSCRIBE_WITH_MEDIA
        } else if (argc == 6 && std::string(argv[1]) == "--media") {
            MediaReader reader(argv[4], std::stod(argv[5]));
            run_fixture(argv[2], argv[3], [&](MediaChunk& c) { return reader.next(c); });
#endif
        } else {
            throw std::invalid_argument("Expected --contracts, --reference, --two-files or --media");
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
