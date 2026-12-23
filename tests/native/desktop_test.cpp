#include "cli.hpp"
#include "desktop/job.hpp"
#include "desktop/waveform.hpp"
#include "native_job.hpp"
#include "resume.hpp"
#include "checkpoint_time.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <future>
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

void waveform_contract() {
    using namespace std::chrono_literals;
    const NpuPace::Clock::time_point start{};
    require(transfer_size(1624555275)=="1.62 GB" && transfer_size(77691713)=="77.7 MB" &&
            transfer_size(2500)=="2.50 kB" && transfer_size(0)=="0 B","human-readable model sizes");
    DownloadProgress transfer;
    transfer.update({"model",0,1000,start});
    require(!transfer.remaining(start+1s),"ETA invented before receiving data");
    transfer.update({"model",300,1000,start+1s});
    transfer.update({"model",401,1000,start+2s});
    require(transfer.history.back().speed==101 && transfer.average(start+2s)==200.5 &&
            transfer.remaining(start+2s)==3,"ETA must round up using overall average");
    require(transfer.stalled(start+7s) && !transfer.remaining(start+7s),"stale ETA during stall");
    transfer.update({"model",0,1000,start+8s});
    require(transfer.history.size()==1 && !transfer.remaining(start+9s),"retry retained stale rate");
    for(int i=1;i<=200;++i) transfer.update({"model",static_cast<std::uint64_t>(i),1000,start+8s+i*1s});
    require(transfer.history.size()==61,"bounded speed history");
    transfer.update({"next",0,0,start+209s});
    transfer.update({"next",1000,0,start+210s});
    require(!transfer.remaining(start+210s) && transfer.average(start+210s)==1000,"unknown length estimate");
    transfer.update({"resumed",700,1000,start+211s});
    require(!transfer.remaining(start+212s),"saved bytes must not invent a rate");
    transfer.update({"resumed",750,1000,start+212s});
    require(transfer.history.back().speed==50 && transfer.average(start+212s)==50 &&
            transfer.remaining(start+212s)==5,"resumed ETA uses only newly downloaded bytes");
    NpuPace pace;
    pace.begin(30., start);
    require(!pace.slow(start + 75s) && pace.slow(start + 76s), "in-flight audio is credited at the 0.4x boundary");
    pace.end(start + 76s);
    require(!pace.slow(start + 5min), "idle time counted as generation");
    pace.begin(3., start);
    pace.end(start + 8s);
    pace.begin(3., start + 9s);
    require(!pace.slow(start + 19s) && pace.slow(start + 20s), "short calls accumulate after the grace period");
    pace.end(start + 20s);
    pace.begin(1., start);
    pace.end(start + 1s);
    pace.begin(1., start + 30s);
    require(!pace.slow(start + 35s), "waiting for input reported as high generation duty");
    WaveformMotion motion;
    motion.advance(30., 60., .05, true);
    require(motion.cursor > 0 && motion.cursor < 30 && motion.section_end > motion.cursor &&
            motion.section_end < 60 && motion.opacity > 0 && motion.opacity < 1, "smooth confirmed boundaries");
    WaveformMotion slower_frames;
    slower_frames.advance(30., 60., .10, true);
    motion.advance(30., 60., .05, true);
    require(std::abs(motion.cursor - slower_frames.cursor) < 1e-8 &&
            std::abs(motion.section_end - slower_frames.section_end) < 1e-8 &&
            std::abs(motion.opacity - slower_frames.opacity) < 1e-8, "frame-rate independent waveform motion");
    const double alpha = motion.opacity;
    motion.advance(30., 0., .05, true);
    require(motion.opacity > 0 && motion.opacity < alpha && motion.cursor <= 30, "fade when the active window clears");
    motion.advance(30., 0., 2., true);
    require(motion.cursor == 30 && motion.section_end == 30, "settle on confirmed progress");
    motion.advance(45., 55., 0., false);
    require(motion.cursor == 45 && motion.section_end == 55 && motion.opacity == 1, "reduced motion is immediate");
    Waveform wave;
    wave.append({{.5f, -.75f}, 1000, {}}, 1.);
    require(wave.peaks[100].low == -.75f && wave.peaks[100].high == .5f, "signed source peaks");
    wave.append({{.8f}, 1000, {}}, 12.);
    require(wave.peaks[50].low == -.75f && wave.peaks[600].high == .8f, "adaptive bins preserve time gaps");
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
        }, "large-v3-turbo"};
    };
    CliOptions options;
    options.inputs = {root};
    options.recursive = true;
    options.format = TranscriptFormat::txt;
    std::string selected_model;
    options.runtime.on_model_selected = [&](auto device, auto model) {
        require(device == "CPU", "resolved desktop device");
        selected_model = model;
    };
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
    require(selected_model == "large-v3-turbo" &&
            errors.str().find("Selected model: large-v3-turbo") != std::string::npos &&
            errors.str().find("Using model: fixture") != std::string::npos,
            "shared CLI/desktop selected identity and path");
    require(discovered == 2 && setups == 1 && skipped == 1 && saved == 1 && cues == 1, "incorrect UI counts");
    require(seconds == std::vector{0., 3.}, "incorrect progress sequence");
    require(model_activity == std::vector<std::string>{"Using cached model", "Done"},
            "the GUI observer did not receive runtime activity without --verbose");
    std::string text;
    std::ifstream existing(root / "existing.txt");
    require(std::getline(existing, text) && text == "keep this", "existing transcript was changed");
    std::ifstream written(root / "nested" / "new.txt");
    std::string generated{std::istreambuf_iterator<char>(written),{}};
    require(generated.starts_with("# Transcription of new.WAV - 00:00:03.000") &&
            generated.find(" - Model: large-v3-turbo (CPU)") != std::string::npos &&
            generated.ends_with("\n\nText from test audio\n"), "TXT header or text differs");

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
void resume_contract(const fs::path& root) {
    using detail::checkpoint_ticks;
    using detail::same_checkpoint_ticks;
    require(checkpoint_ticks(std::numeric_limits<std::int64_t>::min()) == "-9223372036854775808" &&
            checkpoint_ticks(std::numeric_limits<std::int64_t>::max()) == "9223372036854775807" &&
            checkpoint_ticks(0) == "0", "signed file clock decimal format");
    require(same_checkpoint_ticks("+00123", "123") && same_checkpoint_ticks("-00123", "-123") &&
            same_checkpoint_ticks("-000", "0") && !same_checkpoint_ticks("123x", "123") &&
            !same_checkpoint_ticks("-", "0") && !same_checkpoint_ticks("124", "123") &&
            !same_checkpoint_ticks("18446744073709551616", "0"), "file clock tick validation");
#ifdef __SIZEOF_INT128__
    __extension__ typedef __int128 WideTick;
    require(checkpoint_ticks(std::numeric_limits<WideTick>::min()) == "-170141183460469231731687303715884105728" &&
            checkpoint_ticks(std::numeric_limits<WideTick>::max()) == "170141183460469231731687303715884105727",
            "wide file clock decimal format");
#endif
    fs::create_directories(root);
    for (const auto format : {TranscriptFormat::srt, TranscriptFormat::txt}) {
        const auto media = root / (format == TranscriptFormat::srt ? "s.wav" : "t.wav");
        auto target = media;
        target.replace_extension(format == TranscriptFormat::srt ? ".srt" : ".txt");
        std::ofstream(media) << "source";
        CliOptions options;
        options.inputs = {media};
        options.format = format;
        std::stop_source stop;
        double resumed = -1;
        const CliRuntimeFactory runtime = [&](const auto&, const auto&, const auto&) {
            return CliRuntime{"fixture",{},[&](const auto&,const auto& opts,auto&,const auto& emit,
                                                const auto& progress,const auto&) {
                resumed = opts.resume_seconds;
                if (resumed < 1.) emit({0.,1.,"First"});
                progress(1.,3.);
                emit({1.,3.,"Second"});
                progress(3.,3.);
                return FileResponse{};
            }};
        };
        BatchObserver observer;
        observer.resume_duration = [](const auto&) { return 3.; };
        observer.output_opened = [&](const auto& opened) {
            require(opened == target && fs::is_regular_file(opened), "live output unavailable");
        };
        observer.cue_written = [&] { stop.request_stop(); };
        std::istringstream input;
        std::ostringstream errors;
        const auto run = [&] {
            return run_batch(options,runtime,input,errors,false,false,observer,stop.get_token(),true);
        };
        require(run() == 130 && fs::is_regular_file(target), "Stop lost the partial transcript");
        const auto partial = find_resume(media,target,format,3.,[]{});
        require(partial && partial->seconds == 1. && partial->cues == 1 && !partial->complete, "invalid checkpoint");
        const auto sidecar = checkpoint_path(target);
        std::ifstream saved(sidecar,std::ios::binary);
        const std::string original_state(std::istreambuf_iterator<char>(saved), {});
        saved.close();
        std::istringstream fields(original_state);
        std::vector<std::string> tokens;
        for (std::string value; fields >> value;) tokens.push_back(std::move(value));
        require(tokens.size() == 11, "checkpoint wire format changed");
        const auto rewrite = [&] {
            std::ofstream file(sidecar,std::ios::binary);
            for (const auto& value : tokens) file << value << ' ';
            file << '\n';
        };
        const auto original_ticks = tokens[2];
        for (const auto* invalid : {"not-ticks", "170141183460469231731687303715884105728"}) {
            tokens[2] = invalid;
            rewrite();
            require(!find_resume(media,target,format,3.,[]{}), "invalid checkpoint ticks accepted");
        }
        tokens[2] = original_ticks.starts_with('-') ? "-000" + original_ticks.substr(1) : "+000" + original_ticks;
        rewrite();
        require(bool(find_resume(media,target,format,3.,[]{})), "equivalent decimal ticks rejected");
        std::ofstream(sidecar,std::ios::binary) << original_state;
        auto moved = media;
        moved += ".moved.wav";
        fs::rename(media, moved);
        require(!find_resume(moved,target,format,3.,[]{}), "moved media checkpoint accepted");
        fs::rename(moved, media);
        require(bool(find_resume(media,target,format,3.,[]{})), "restored media checkpoint rejected");
        if (format == TranscriptFormat::txt) {
            fs::remove(checkpoint_path(target));
            const auto imported = find_resume(media,target,format,3.,[]{});
            require(imported && imported->seconds == 1. && imported->cues == 1, "TXT header resume without a sidecar");
            require(!find_resume(media,target,format,.5,[]{}), "TXT header beyond media duration");
        }
        stop = {};
        observer.cue_written = {};
        require(run() == 0 && resumed == 1., "failed to resume saved output");
        const auto read = [&] {
            std::ifstream in(target,std::ios::binary);
            return std::string(std::istreambuf_iterator<char>(in), {});
        };
        const auto expected = format == TranscriptFormat::txt ? "First\nSecond\n" :
            "1\n00:00:00,000 --> 00:00:01,000\nFirst\n\n2\n00:00:01,000 --> 00:00:03,000\nSecond\n\n";
        if (format == TranscriptFormat::txt) {
            require(read().starts_with("# Transcription of t.wav - 00:00:03.000") &&
                    read().ends_with(std::string("\n\n") + expected), "TXT resume lost header time or duplicated text");
        } else require(read() == expected, "resume duplicated or lost transcript data");
        resumed = -1;
        require(run() == 0 && resumed == -1, "completed transcript ran again");
        std::ofstream(media,std::ios::app) << "changed";
        require(!find_resume(media,target,format,3.,[]{}), "stale source checkpoint accepted");
        fs::remove(checkpoint_path(target));
        if (format == TranscriptFormat::srt) {
            // Exact LF expectations need a binary fixture on Windows too.
            std::ofstream(target,std::ios::binary) << "1\n00:00:00,000 --> 00:00:01,000\nFirst";
            require(run() == 0 && resumed == 1. && read() == expected, "imported SRT boundary or numbering");
            fs::remove(checkpoint_path(target));
            const std::string crlf_prefix = "1\r\n00:00:00,000 --> 00:00:01,000\r\nFirst";
            std::ofstream(target,std::ios::binary) << crlf_prefix;
            resumed = -1;
            require(run() == 0 && resumed == 1. &&
                    read() == crlf_prefix + "\n\n2\n00:00:01,000 --> 00:00:03,000\nSecond\n\n",
                    "CRLF import changed prefix bytes or resumed numbering");
            fs::remove(checkpoint_path(target));
            for (const auto* end : {"999999:59:59,999","00:00:04,000","-1:00:00,000","00:99:00,000"}) {
                std::ofstream(target) << "1\n00:00:00,000 --> " << end << "\nFirst\n";
                require(!find_resume(media,target,format,3.,[]{}), "unsafe imported timestamp");
            }
        } else {
            std::ofstream(target) << "First";
            require(run() == 0 && resumed == 0 && read() == expected, "standalone TXT prefix replay");
            fs::remove(checkpoint_path(target));
            auto timed = media;
            timed.replace_extension(".srt");
            std::ofstream(timed) << "1\n00:00:00,000 --> 00:00:01,000\nFirst\n\n2\n00:00:01,000 --> 00:00:03,000\nSecond\n";
            std::ofstream(target) << "First";
            require(run() == 0 && resumed == 1. && read() == expected, "matching TXT companion");
            fs::remove(checkpoint_path(target));
            std::ofstream(target) << "Different text";
            require(run() != 0 && read() == "Different text", "unverified TXT changed");
        }
    }
}

void confirmed_engine_contract(const fs::path& root) {
    using namespace std::chrono_literals;
    fs::create_directories(root);
    // Both waits are bounded. Release on every assertion/error before Job's
    // joining destructor, so a failed precondition cannot strand its worker.
    struct Gate {
        std::promise<void> entered, release;
        std::shared_future<void> released = release.get_future().share();
        bool opened = false;
        void open() { if (!opened) { opened=true;release.set_value(); } }
        ~Gate() { open(); }
    };
    for (const auto* outcome : {"fallback", "failed", "stopped"}) {
        const auto media=root/(std::string(outcome)+".wav");
        constexpr std::array<unsigned char,44> header{
            'R','I','F','F',164,2,0,0,'W','A','V','E','f','m','t',' ',16,0,0,0,
            1,0,1,0,128,62,0,0,0,125,0,0,2,0,16,0,'d','a','t','a',128,2,0,0};
        { std::ofstream out(media,std::ios::binary);
          out.write(reinterpret_cast<const char*>(header.data()),header.size());
          const std::array<char,640> silence{};out.write(silence.data(),silence.size()); }
        Gate gate;
        auto entered=gate.entered.get_future();
        std::vector<std::string> attempts;
        Job job;
        if (std::string_view(outcome)=="stopped") {
            job.start(media,root,false,TranscriptFormat::srt,{1,false},
                [](const CliOptions& options,const RuntimeLogger&,const PreparationStarted&) -> CliRuntime {
                    options.runtime.choose_model({"","large-v3-turbo",1624555275});
                    throw std::runtime_error("cancelled prompt continued");
                });
            const auto deadline=std::chrono::steady_clock::now()+5s;
            while(!job.snapshot().offer && std::chrono::steady_clock::now()<deadline)std::this_thread::sleep_for(5ms);
            require(job.snapshot().offer.has_value(),"legacy model prompt absent");
            job.stop();
            while(job.snapshot().state==RunState::running && std::chrono::steady_clock::now()<deadline)std::this_thread::sleep_for(5ms);
            require(job.snapshot().state==RunState::stopped && !job.snapshot().offer,"stop did not dismiss model prompt");
        }
        struct ReleaseBeforeJoin { Gate& gate; ~ReleaseBeforeJoin() { gate.open(); } } cleanup{gate};
        const CliRuntimeFactory factory=[&](const CliOptions& options,const RuntimeLogger& log,const PreparationStarted& preparing) {
            const auto setup=prepare_whisper_runtime(options.runtime,[]{return std::vector<std::string>{"NPU","GPU","CPU"};},
                [&](const auto&) { return ModelArtifact{root/"synthetic-model","fixture",{}}; },
                [&](const PipelineAttempt& attempt) {
                    attempts.push_back(attempt.device);
                    const auto tentative=job.snapshot();
                    require(tentative.device.empty() && tentative.model.empty(),"preparation exposed a confirmed desktop engine");
                    if(attempts.size()==1) {
                        gate.entered.set_value();
                        require(gate.released.wait_for(5s)==std::future_status::ready,"fixture release timed out");
                    }
                    if(std::string_view(outcome)=="failed" ||
                        (std::string_view(outcome)=="fallback" && attempt.device=="NPU"))
                        throw std::runtime_error("synthetic initialization failure");
                },[&](auto){return path_text(root);},[](const auto&){},log,
                [&](const PipelineEvent& event){
                    if(!event.error) { preparing(event.attempt.device);log("Loading synthetic model on "+event.attempt.device); }
                });
            return CliRuntime{setup.device.selected,setup.model.path,
                [](const auto&,const auto&,auto&,const auto& emit,const auto& progress,const auto& stage) {
                    stage("inference");emit({.001,.015,"Injected speech"});progress(.02,.02);return FileResponse{};
                },"fixture-"+setup.device.selected};
        };
        job.start(media,root,false,TranscriptFormat::srt,{1,false},factory);
        const auto observed=entered.wait_for(5s);
        if(observed!=std::future_status::ready) { job.stop();gate.open(); }
        require(observed==std::future_status::ready,"preparation gate was not reached");
        const auto preparing=job.snapshot();
        require(preparing.state==RunState::running && preparing.device.empty() && preparing.model.empty() &&
                preparing.activity.find("NPU")!=std::string::npos,"attempt must be preparation activity only");
        if(std::string_view(outcome)=="stopped")job.stop();
        gate.open();
        const auto deadline=std::chrono::steady_clock::now()+5s;
        while(job.snapshot().state==RunState::running && std::chrono::steady_clock::now()<deadline)
            std::this_thread::sleep_for(2ms);
        const auto terminal=job.snapshot();
        require(terminal.state!=RunState::running,"released desktop worker did not settle");
        const bool succeeded=std::string_view(outcome)=="fallback";
        require(terminal.state==(succeeded?RunState::finished:std::string_view(outcome)=="stopped"?RunState::stopped:RunState::failed),"wrong preparation outcome");
        require(terminal.warning.empty(),"preparation hints produced an NPU pace warning");
        if(succeeded) {
            require(attempts==std::vector<std::string>{"NPU","GPU"} && terminal.device=="GPU" && terminal.model=="fixture-GPU", "confirmed engine differs from successful fallback");
            require(fs::exists(root/"fallback.srt") && terminal.output_path==path_text(root/"fallback.srt"),"injected output differs from advertised path");
        }else {
            require(terminal.device.empty() && terminal.model.empty(),"failed/stopped preparation retained a confirmed engine");
            require(!fs::exists(root/(std::string(outcome)+".srt")),"failed/stopped preparation emitted output");
        }
        const auto logs=job.log();
        require(std::any_of(logs.entries.begin(),logs.entries.end(),[](const auto& entry){return entry.text.find("Model attempt:")!=std::string::npos;}),"attempted model missing from desktop log");
    }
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
    const auto source = AudioReader(media).source_description();
    for (const auto* detail : {"wav", "pcm_s16le", "1 channel", "16000 Hz", "16-bit"})
        require(source.find(detail) != std::string::npos, "source waveform lacks native PCM metadata");
    // Make valid ADTS framing with invalid AAC payloads. The probe must stop
    // after a bounded run and identify the actual rejected packet in the log.
    const auto invalid = root / "invalid.aac";
    {
        std::ofstream out(invalid, std::ios::binary);
        const std::array<unsigned char, 32> packet{0xff, 0xf1, 0x50, 0x80, 4, 0x1f, 0xfc};
        for (int i = 0; i < 10; ++i)
            out.write(reinterpret_cast<const char*>(packet.data()), packet.size());
    }
    std::string diagnostic;
    try { probe_native_media(invalid); }
    catch (const std::runtime_error& error) { diagnostic = error.what(); }
    for (const auto* detail : {"8 consecutive rejected", "codec aac", "stream 0", "byte 224", "32 bytes"})
        require(diagnostic.find(detail) != std::string::npos, "rejected AAC lacks packet context");
    const auto aac = root / "startup.aac";
    constexpr std::array<unsigned char, 9> short_packet{0xff, 0xf1, 0x50, 0x80, 0x01, 0x3f, 0xfc, 0, 0};
    constexpr std::array<unsigned char, 13> silence_packet{
        0xff, 0xf1, 0x50, 0x80, 0x01, 0xbf, 0xfc, 0x21, 0x10, 0x04, 0x60, 0x8c, 0x1c};
    for (const auto [preceding_frames, rejected_packets] : {std::pair{0, 1}, std::pair{0, 2}, std::pair{12, 1}}) {
        {
            std::ofstream out(aac, std::ios::binary);
            const auto write = [&](const auto& packet) {
                out.write(reinterpret_cast<const char*>(packet.data()), packet.size());
            };
            for (int i = 0; i < preceding_frames; ++i) write(silence_packet);
            for (int i = 0; i < rejected_packets; ++i) write(short_packet);
            for (int i = 0; i < 12; ++i) write(silence_packet);
            require(bool(out), "could not write AAC test packets");
        }
        std::vector<std::string> warnings, notices;
        AudioReader reader(aac, [&](auto message) { warnings.emplace_back(message); },
                           [&](auto message) { notices.emplace_back(message); });
        AudioFrame frame;
        int frames = 0;
        while (reader.next(frame)) ++frames;
        require(frames == preceding_frames + 12, "invalid AAC packet changed the number of decoded frames");
        if (preceding_frames == 0 && rejected_packets == 1)
            require(warnings.empty() && notices.size() == 1, "isolated startup packet should only emit a notice");
        else
            require(warnings.size() == 1 && notices.empty(), "repeated or midstream invalid AAC lost its warning");
    }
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
    double covered = 0;
    const auto trim_factory = native_runtime_factory([&](const PreparedWindow& window) {
        covered += window.source_duration_seconds;
        require(window.start_seconds >= .0125, "decoded prefix reached preprocessing");
    });
    options.resume_seconds = .0125;
    FilePreprocessor pp;
    const auto trim_runtime = trim_factory(options, [](const auto&){}, [](const auto&){});
    auto trimmed = trim_runtime.transcribe(media,options,pp,[](const auto&){},[](double,auto){},[](const char*){});
    require(trimmed.exit_code == 0 && std::abs(covered - .0075) < 1e-8, "wrong decoded suffix");
    covered = 0;
    options.resume_seconds = 1000000000.;
    trimmed = trim_runtime.transcribe(media,options,pp,[](const auto&){},[](double,auto){},[](const char*){});
    require(trimmed.exit_code == 0 && covered == 0, "offset beyond EOF reached preprocessing");
    Job job;
    job.start(media, root, false, TranscriptFormat::srt, AudioSettings{1, false});
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (job.snapshot().state == RunState::running && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    const auto result = job.snapshot();
    require(result.state == RunState::finished && !result.silence_detect && result.windows == 1 &&
            result.quiet == 0 && std::abs(result.completed_seconds - .02) < 1e-8 &&
            result.active_end == 0 && result.waveform_file == path_text(media),
            "settings, completed audio or retained timeline differ");
    options.runtime.model_arg = "OpenVINO/whisper-tiny-fp16-ov";
    require(run_batch(options, factory, input, errors, false, false, observer) == 2 &&
            windows == 2 && errors.str().find("Model setup options require a production build") != std::string::npos,
            "preview accepted a model selection");
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 1) waveform_contract();
        else {
            const auto root = fs::path(argv[1]);
            fs::remove_all(root);
            batch_contract(root);
            resume_contract(root / "resume");
            confirmed_engine_contract(root / "confirmed-engine");
            if constexpr (native_media_preview) preview_contract(root / "preview");
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
