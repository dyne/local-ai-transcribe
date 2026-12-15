#include "preprocess.hpp"

#include <algorithm>
#include <array>
#include <iostream>
#include <limits>
#include <string>

namespace {
using namespace transcribe;

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

bool equal(const PreprocessingSettings& a, const PreprocessingSettings& b) {
    return a.silence_detect == b.silence_detect && a.vad.mode == b.vad.mode &&
        a.vad.min_speech_frames == b.vad.min_speech_frames &&
        a.vad.min_speech_ratio == b.vad.min_speech_ratio &&
        a.vad.min_utterance_ms == b.vad.min_utterance_ms && a.vad.hangover_ms == b.vad.hangover_ms;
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

    // A partial Opus/WebM tail of 417 source samples becomes 139 at 16 kHz.
    const auto tail = disabled.process({std::vector<float>(417, .25F), 48000, 30.0075, {}});
    const auto& original = tail.processed.audio;
    std::vector<float> padding;
    const auto& input = whisper_input(original, padding);
    require(original.size() == 139 && input.size() == 201, "short tail passes Whisper's reflect padding minimum");
    require(std::equal(original.begin(), original.end(), input.begin()), "original speech is preserved");
    require(std::all_of(input.begin() + 139, input.end(), [](float sample) { return sample == 0; }),
            "only silence is appended");
    require(tail.start_seconds == 30.0075 && tail.source_duration_seconds == 417. / 48000,
            "Whisper input padding does not change the source timeline");
    for (const std::size_t size : {0, 201, 400, 480000}) {
        const std::vector<float> audio(size, .25F);
        require(&whisper_input(audio, padding) == &audio, "empty and conforming windows pass through unchanged");
    }
    const std::vector<float> boundary(200, .25F);
    require(whisper_input(boundary, padding).size() == 201, "exactly 200 samples still need one more");
    const std::vector<float> custom(256, .25F);
    require(whisper_input(custom, padding, 512).size() == 257, "honor the model's configured FFT length");
    std::cout << "settings, typed errors, bypass and exception boundaries passed\n";
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string(argv[1]) == "--contracts") {
            contracts();
        } else {
            throw std::invalid_argument("Expected --contracts");
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
