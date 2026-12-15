#include "cli.hpp"
#include "desktop/job.hpp"
#include "native_job.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <numbers>
#include <sstream>

namespace {
using namespace transcribe;
using namespace transcribe::desktop;
namespace fs = std::filesystem;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void spectrum_contract() {
    require(analyze_spectrum({}).empty(), "a gated window should have no spectrum");
    std::vector<float> signal(16000);
    const auto quiet = analyze_spectrum(signal);
    require(!quiet.empty(), "PCM should yield at least one display frame");
    for (const auto& frame : quiet)
        require(std::ranges::all_of(frame, [](float level) { return level == 0; }), "silence produced energy");
    constexpr float tone = 1000;
    for (std::size_t i = 0; i < signal.size(); ++i)
        signal[i] = .25f * std::sin(2 * std::numbers::pi_v<float> * tone * i / 16000);
    const int expected = static_cast<int>(frequency_bands * std::log(tone / lowest_frequency) /
                                         std::log(highest_frequency / lowest_frequency));
    for (const auto& frame : analyze_spectrum(signal)) {
        const auto peak = std::ranges::max_element(frame);
        require(std::abs(static_cast<int>(peak - frame.begin()) - expected) <= 1 && *peak > .7f,
                "the spectrum missed the 1 kHz PCM tone");
    }
}

void batch_contract(const fs::path& root) {
    fs::create_directories(root / "nested");
    std::ofstream(root / "existing.wav") << "first input";
    std::ofstream(root / "existing.txt") << "keep this";
    std::ofstream(root / "nested" / "new.WAV") << "second input";
    std::ofstream(root / "nested" / "ignored.jpg") << "ignored";
    std::istringstream input;
    std::ostringstream errors;
    std::size_t setups = 0;
    const CliRuntimeFactory factory = [&](const auto&, const auto& log, const auto& preparing) {
        ++setups;
        log("Using cached model");
        preparing("CPU");
        return CliRuntime{"CPU", "fixture", [](const auto&, const auto&, auto&, const auto& emit,
                                             const auto& progress, const auto& stage) {
            stage("inference");
            progress(0, 3.);
            emit({.25, 1.5, "Text from test audio"});
            progress(3., 3.);
            return FileResponse{};
        }};
    };
    CliOptions options;
    options.inputs = {root};
    options.recursive = true;
    options.format = TranscriptFormat::txt;
    std::size_t discovered = 0, skipped = 0, saved = 0, cues = 0;
    std::vector<std::string> model_activity;
    std::vector<double> seconds;
    BatchObserver observer;
    observer.files_found = [&](auto count) { discovered = count; };
    observer.file_finished = [&](auto result, const auto&) {
        if (result == BatchFileResult::skipped) ++skipped;
        if (result == BatchFileResult::saved) ++saved;
    };
    observer.cue_written = [&] { ++cues; };
    observer.runtime_message = [&](const auto& message) { model_activity.push_back(message); };
    observer.progress = [&](double value, std::optional<double> duration) {
        require(duration == 3., "the UI did not receive the media duration");
        seconds.push_back(value);
    };
    require(run_batch(options, factory, input, errors, false, false, observer, {}, true) == 0, "batch failed");
    require(discovered == 2 && setups == 1 && skipped == 1 && saved == 1 && cues == 1, "incorrect UI counts");
    require(seconds == std::vector{0., 3.}, "incorrect progress sequence");
    require(model_activity == std::vector<std::string>{"Using cached model", "Done"},
            "the GUI observer did not receive runtime activity without --verbose");
    std::string text;
    std::ifstream existing(root / "existing.txt");
    require(std::getline(existing, text) && text == "keep this", "existing transcript was changed");
    std::ifstream written(root / "nested" / "new.txt");
    require(std::getline(written, text) && text == "Text from test audio", "TXT output differs");

    const auto cancelled = root / "cancel.wav";
    std::ofstream(cancelled) << "cancel input";
    options.inputs = {cancelled};
    options.recursive = false;
    options.format = TranscriptFormat::srt;
    std::stop_source stop;
    observer.cue_written = [&] { stop.request_stop(); };
    require(run_batch(options, factory, input, errors, false, false, observer, stop.get_token(), true) == 130,
            "cancellation did not interrupt the batch");
    require(!fs::exists(root / "cancel.srt"), "a cancelled output was published");
    for (const auto& file : fs::directory_iterator(root)) {
        const auto name = file.path().filename();
        require(name == "cancel.wav" || name == "existing.wav" || name == "existing.txt" || name == "nested",
                "cancellation left a temporary transcript");
    }

    const auto invalid = root / "invalid.wav";
    const auto blocked = root / "blocked.wav";
    const auto available = root / "available.wav";
    std::ofstream(invalid) << "invalid audio";
    std::ofstream(blocked) << "valid audio";
    std::ofstream(available) << "valid audio";
    fs::create_directory(root / "blocked.srt");
    options.inputs = {invalid, blocked};
    observer = {};
    observer.probe_input = [&](const auto& path) {
        if (path == invalid) throw std::runtime_error("invalid audio probe");
    };
    const auto previous_setups = setups;
    require(run_batch(options, factory, input, errors, false, false, observer, {}, true) == 2,
            "invalid media and occupied destination were accepted");
    require(setups == previous_setups, "the model loaded even though no input passed preflight");
    require(errors.str().find("invalid audio probe") != std::string::npos, "media failure detail was lost");
    require(errors.str().find("destination is occupied") != std::string::npos, "destination failure detail was lost");

    options.inputs.push_back(available);
    require(run_batch(options, factory, input, errors, false, false, observer, {}, true) == 2,
            "mixed batch should report its preflight failures");
    require(setups == previous_setups + 1 && fs::file_size(root / "available.srt") > 0,
            "valid media did not complete after the failed preflight checks");
    require(!fs::exists(root / "invalid.srt") && fs::is_directory(root / "blocked.srt"),
            "preflight altered an invalid output");
    for (const auto& file : fs::directory_iterator(root))
        require(!file.path().filename().string().starts_with(".transcribe-"), "preflight left a temporary transcript");
}
void preview_contract(const fs::path& root) {
    fs::create_directories(root);
    // Generate 20 ms of PCM silence without committing a media fixture.
    constexpr std::array<unsigned char, 44> wav_header{
        'R','I','F','F', 164,2,0,0, 'W','A','V','E', 'f','m','t',' ', 16,0,0,0,
        1,0,1,0, 128,62,0,0, 0,125,0,0, 2,0,16,0, 'd','a','t','a', 128,2,0,0
    };
    const auto write_media = [&](const fs::path& path) {
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(wav_header.data()), wav_header.size());
        std::array<char, 640> silence{};
        out.write(silence.data(), silence.size());
    };
    const auto media = root / "preview.wav", other = root / "existing.wav";
    write_media(media);
    write_media(other);
    std::ofstream(root / "existing.txt") << "keep this";
    std::size_t windows = 0, previewed = 0;
    double processed = 0;
    const auto factory = native_runtime_factory([&](const auto&) { ++windows; });
    CliOptions options;
    options.inputs = {media, other};
    options.format = TranscriptFormat::txt;
    options.preview = true;
    BatchObserver observer;
    observer.probe_input = probe_native_media;
    observer.file_finished = [&](auto result, const auto&) {
        require(result == BatchFileResult::previewed, "a preview file was not analyzed");
        ++previewed;
    };
    observer.progress = [&](double seconds, auto) { processed = std::max(processed, seconds); };
    std::istringstream input;
    std::ostringstream errors;
    require(run_batch(options, factory, input, errors, false, false, observer, {}, true) == 0,
            "model-free preview failed");
    require(windows == 2 && previewed == 2 && processed > 0, "preview missed PCM or timeline progress");
    require(!fs::exists(root / "preview.txt"), "preview created a transcript");
    std::string existing;
    require(std::getline(std::ifstream(root / "existing.txt"), existing) && existing == "keep this",
            "preview altered an existing transcript");
    options.runtime.model_arg = "OpenVINO/whisper-tiny-fp16-ov";
    require(run_batch(options, factory, input, errors, false, false, observer) == 2 &&
            windows == 2 && errors.str().find("selection require the Windows transcriber") != std::string::npos,
            "preview accepted a model selection");
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 1) spectrum_contract();
        else {
            const auto root = fs::path(argv[1]);
            fs::remove_all(root);
            batch_contract(root);
            if constexpr (native_media_preview) preview_contract(root / "preview");
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
