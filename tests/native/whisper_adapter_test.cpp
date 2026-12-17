#include "native_job.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>

namespace {
using namespace transcribe;
namespace fs = std::filesystem;
void require(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
template<class F> void rejects(F action) {
    bool rejected = false;
    try { action(); } catch (const std::exception&) { rejected = true; }
    require(rejected, "invalid decoder input accepted");
}
struct FixtureBackend final : WhisperBackend {
    std::size_t files = 0, calls = 0, file_calls = 0;
    std::vector<std::size_t> sizes;
    std::vector<std::string> languages;
    std::vector<float> last_audio;
    std::vector<WhisperSegment> result{{0, 3000, " 語音 "}};
    void begin_file() override { ++files; file_calls = 0; last_audio.clear(); }
    void end_file() noexcept override { last_audio.clear(); }
    std::vector<WhisperSegment> transcribe(std::span<const float> audio,
        const std::string& language, const WhisperCancellation&) override {
        validate_whisper_audio(audio);
        ++calls; ++file_calls; sizes.push_back(audio.size()); languages.push_back(language);
        last_audio.assign(audio.begin(), audio.end());
        return result;
    }
};
PreparedWindow window(std::size_t samples, double offset = 2.5) {
    PreparedWindow value;
    value.processed.audio.assign(samples, .25f);
    value.start_seconds = offset;
    value.source_duration_seconds = samples ? samples / 16000. : 1.;
    value.source_sample_rate = 16000;
    value.settings.silence_detect = false;
    return value;
}
std::vector<SubtitleCue> decode(FixtureBackend& backend, const PreparedWindow& input,
                              std::optional<std::string> language = {}) {
    const auto result = transcribe_whisper_window(backend, input, language);
    std::vector<SubtitleCue> cues;
    emit_window_result(result, input, [&](const auto& cue) { cues.push_back(cue); });
    return cues;
}
void boundaries() {
    FixtureBackend backend;
    for (const std::size_t count : {0, 1, 139, 200, 201, 1599, 1600, 1760, 1800, 1920, 480000}) {
        const auto input = window(count);
        const auto before = backend.calls;
        const auto cues = decode(backend, input);
        require(backend.calls == before + (count != 0), "empty input entered backend");
        if (!count) { require(cues.empty(), "empty input emitted text"); continue; }
        require(backend.last_audio.size() == std::max(count, whisper_minimum_samples), "backend minimum/ceiling");
        require(std::equal(input.processed.audio.begin(), input.processed.audio.end(), backend.last_audio.begin()),
                "short padding changed source samples");
        require(std::all_of(backend.last_audio.begin() + count, backend.last_audio.end(),
                           [](float value) { return value == 0; }), "padding is not silence");
        require(cues.size() == 1 && cues[0].start_seconds == input.start_seconds &&
                std::abs(cues[0].end_seconds - (input.start_seconds + input.source_duration_seconds)) < 1e-12,
                "padding or backend timestamp escaped source interval");
    }
    FilePreprocessor pp;
    const auto silence = pp.process({std::vector<float>(16000, 0), 16000, 10., 11.});
    require(silence.processed.audio.empty(), "silence fixture did not exercise SSG gate");
    const auto before = backend.calls;
    require(decode(backend, silence).empty() && backend.calls == before, "silence was decoded twice");
}
void timestamps() {
    FixtureBackend backend;
    backend.result = {{0, 10, " \t"}, {1, 15, "  caffè  "}, {15, 50, "日本語"},
                      {50, 80, " same "}, {80, 999999, "same"}, {200, 201, "outside"}};
    const auto input = window(16000, 12.25);
    const auto cues = decode(backend, input, "<|ja|>");
    require(backend.languages.back() == "ja", "legacy language token not mapped");
    std::ostringstream srt, txt;
    TranscriptWriter srt_writer(srt, TranscriptFormat::srt), txt_writer(txt, TranscriptFormat::txt);
    for (const auto& cue : cues) { srt_writer.write(cue); txt_writer.write(cue); }
    require(srt.str() == "1\n00:00:12,260 --> 00:00:12,400\ncaffè\n\n"
        "2\n00:00:12,400 --> 00:00:12,750\n日本語\n\n"
        "3\n00:00:12,750 --> 00:00:13,050\nsame\n\n"
        "4\n00:00:13,050 --> 00:00:13,250\nsame\n\n", "exact SRT/time conversion changed");
    require(txt.str() == "caffè\n日本語\nsame\nsame\n", "exact TXT/blank/repeated text changed");
    backend.result.clear();
    require(decode(backend, input).empty(), "empty backend result inherited prior text");
    for (const auto& token : {"auto", "<|auto|>", "en", "german", "<|fr|>"})
        require(!whisper_language(std::string(token)).empty(), "valid language mapping rejected");
    require(whisper_language({}) == "auto" && whisper_language(std::string{}) == "auto", "auto language mapping");
}
void validation() {
    FixtureBackend backend;
    for (const auto* language : {"<|translate|><|en|>", "<||>", "<|en", "EN", "en-US"})
        rejects([&] { (void)decode(backend, window(16000), language); });
    for (const double invalid : {-1., 0., 30.001, std::numeric_limits<double>::quiet_NaN(),
                                  std::numeric_limits<double>::infinity()}) {
        auto value = window(16000); value.source_duration_seconds = invalid;
        rejects([&] { (void)decode(backend, value); });
    }
    for (const double invalid : {0x1p63, std::numeric_limits<double>::quiet_NaN(),
                                 std::numeric_limits<double>::infinity()}) {
        auto value = window(16000); value.start_seconds = invalid;
        rejects([&] { (void)decode(backend, value); });
    }
    auto value = window(480001);
    rejects([&] { (void)decode(backend, value); });
    value = window(32000); value.source_duration_seconds = 1;
    rejects([&] { (void)decode(backend, value); });
    value = window(16000); value.source_sample_rate = 0;
    rejects([&] { (void)decode(backend, value); });
    for (float invalid : {1.01f, -1.01f, std::numeric_limits<float>::quiet_NaN(),
                         std::numeric_limits<float>::infinity()}) {
        value = window(16000); value.processed.audio[100] = invalid;
        rejects([&] { (void)decode(backend, value); });
    }
    require(backend.calls == 0, "invalid window entered backend");
    backend.result = {{-1, 10, "bad"}};
    rejects([&] { (void)decode(backend, window(16000)); });
    backend.result = {{10, 9, "bad"}};
    rejects([&] { (void)decode(backend, window(16000)); });
    backend.result.assign(whisper_max_segments + 1, {0, 1, "bad"});
    rejects([&] { (void)decode(backend, window(16000)); });
    backend.result = {{0, 1, std::string(whisper_max_text_bytes + 1, 'a')}};
    rejects([&] { (void)decode(backend, window(16000)); });
}
void media() {
    FixtureBackend backend;
    PreprocessingSettings settings; settings.silence_detect = false;
    FilePreprocessor pp(settings);
    int step = 0;
    MediaReader reader([&](AudioFrame& frame) {
        if (++step == 1) frame = {std::vector<float>(8000 * 31 + 1, .25f), 8000, 7.};
        else if (step == 2) frame = {std::vector<float>(22050, .25f), 22050, 50.};
        else return false;
        return true;
    }, {});
    MediaChunk chunk;
    double previous_end = 0;
    std::size_t windows = 0, source_samples = 0;
    bool saw_gap = false;
    while (reader.next(chunk)) {
        ++windows; source_samples += chunk.audio.size();
        const auto input = pp.process(chunk);
        require(input.processed.audio.size() <= whisper_window_samples, "resampling exceeded window bound");
        const auto cues = decode(backend, input);
        require(cues.size() == 1 && cues.front().start_seconds >= previous_end &&
                cues.front().end_seconds <= chunk.start_seconds + chunk.audio.size() / double(chunk.sample_rate),
                "source clock changed across resampling/window boundary");
        if (chunk.start_seconds == 50.) saw_gap = true;
        previous_end = cues.back().end_seconds;
    }
    require(windows == 3 && source_samples == 8000 * 31 + 1 + 22050 && saw_gap && previous_end == 51.,
            "whole window/tail/discontinuity lost source samples");
}
void write_wav(const fs::path& path, int rate, std::size_t samples, std::uint32_t amplitude = 8192) {
    std::ofstream out(path, std::ios::binary);
    const auto integer = [&](std::uint32_t value, int bytes) {
        for (int i = 0; i < bytes; ++i) out.put(static_cast<char>(value >> (i * 8)));
    };
    out << "RIFF"; integer(36 + static_cast<std::uint32_t>(samples * 2), 4);
    out << "WAVEfmt "; integer(16, 4); integer(1, 2); integer(1, 2);
    integer(rate, 4); integer(rate * 2, 4); integer(2, 2); integer(16, 2);
    out << "data"; integer(static_cast<std::uint32_t>(samples * 2), 4);
    for (std::size_t i = 0; i < samples; ++i) integer(amplitude, 2);
    require(bool(out), "cannot write synthetic PCM");
}
std::string read(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), {});
}
void batch(const fs::path& root) {
    fs::create_directories(root);
    auto backend = std::make_shared<FixtureBackend>();
    backend->result = {{0, 3000, " 語音 "}};
    std::size_t creations = 0, resolutions = 0, observed = 0;
    const auto builder = whisper_runtime_builder([&](const auto&) {
        ++creations; return backend;
    }, [&](const auto&) { ++observed; });
    const auto factory = production_setup_factory("injected-only", {}, model_process_environment,
        [&](const auto&) { ++resolutions; return GgmlModelArtifact{root/"synthetic-model", "fixture"}; },
        {}, ggml_model_manifest(), builder);
    const auto a = root/fs::path(u8"第一.wav"), b = root/"tail.wav";
    write_wav(a, 8000, 8000); write_wav(b, 16000, 201);
    CliOptions options; options.inputs = {a, b}; options.yes = true;
    options.preprocessing.silence_detect = false; options.language = "<|zh|>";
    BatchObserver observer; observer.probe_input = probe_native_media;
    std::istringstream input; std::ostringstream errors;
    const auto status = run_batch(options, factory, input, errors, false, false, observer);
    require(status == 0, errors.str().c_str());
    require(creations == 1 && resolutions == 1 && backend->files == 2 && backend->calls == 2 &&
            backend->file_calls == 1 && observed == 2, "batch/file lifecycle not bounded");
    require(backend->languages == std::vector<std::string>{"zh", "zh"}, "per-file language mapping");
    require(read(root/fs::path(u8"第一.srt")) == "1\n00:00:00,000 --> 00:00:01,000\n語音\n\n" &&
            read(root/"tail.srt") == "1\n00:00:00,000 --> 00:00:00,013\n語音\n\n", "native SRT output differs");
    // Both corrupt codecs are rejected before setup; valid files still continue.
    const auto aac = root/"invalid.aac", webm = root/"invalid.webm";
    {
        std::ofstream out(aac, std::ios::binary);
        const std::array<unsigned char, 32> packet{0xff, 0xf1, 0x50, 0x80, 4, 0x1f, 0xfc};
        for (int i = 0; i < 10; ++i) out.write(reinterpret_cast<const char*>(packet.data()), packet.size());
    }
    std::ofstream(webm, std::ios::binary) << "\x1a\x45\xdf\xa3" "corrupt synthetic WebM";
    options.inputs = {aac, webm};
    const auto before = backend->calls;
    require(run_batch(options, factory, input, errors, false, false, observer) == 2 &&
            backend->calls == before && creations == 1 && resolutions == 1 &&
            !fs::exists(root/"invalid.srt"), "corrupt media entered runtime or wrote output");
    options.inputs = {a};
    const auto failing_factory = production_setup_factory("injected-only", {}, model_process_environment,
        [&](const auto&) { return GgmlModelArtifact{root/"synthetic-model", "fixture"}; },
        {}, ggml_model_manifest(), whisper_runtime_builder([](const auto&) -> std::shared_ptr<WhisperBackend> {
            throw std::runtime_error("injected engine initialization failure");
        }));
    require(run_batch(options, failing_factory, input, errors, false, false, observer) == 4 &&
            read(root/fs::path(u8"第一.srt")) == "1\n00:00:00,000 --> 00:00:01,000\n語音\n\n",
            "engine initialization failure lost exit code or changed existing output");
    const auto silence = root/"silence.wav";
    write_wav(silence, 16000, 16000, 0);
    options.inputs = {silence}; options.preprocessing.silence_detect = true;
    double progressed = 0;
    observer.progress = [&](double position, const auto&) { progressed = position; };
    require(run_batch(options, factory, input, errors, false, false, observer) == 2 &&
            backend->calls == before && progressed == 1. && !fs::exists(root/"silence.srt"),
            "gated silence did not advance source progress without inference/output");
}
} // namespace
int main(int argc, char** argv) {
    try {
        require(argc == 3, "case and work required");
        const std::string name = argv[1];
        if (name == "boundaries") boundaries();
        else if (name == "timestamps") timestamps();
        else if (name == "validation") validation();
        else if (name == "media") media();
        else if (name == "batch") batch(fs::path(argv[2]));
        else throw std::runtime_error("unknown case");
        std::cout << "PASS injected whisper adapter " << name << '\n';
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
    return 0;
}
