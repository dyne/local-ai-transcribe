#include "native_job.hpp"
#include "resume.hpp"
#include "transcript_output.hpp"
#include <array>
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
    require(rejected, "unsafe operation was accepted");
}
std::string read(const fs::path& path) {
    std::ifstream in(path,std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
}
void write(const fs::path& path, std::string_view bytes) {
    std::ofstream out(path,std::ios::binary); out.write(bytes.data(),static_cast<std::streamsize>(bytes.size()));
    require(bool(out), "fixture write failed");
}
void wav(const fs::path& path, bool silence = false) {
    std::ofstream out(path,std::ios::binary);
    const auto integer = [&](std::uint32_t value, int bytes) {
        for (int i = 0; i < bytes; ++i) out.put(static_cast<char>(value >> (i * 8)));
    };
    out << "RIFF"; integer(36 + 3 * 16000 * 2,4); out << "WAVEfmt ";
    integer(16,4); integer(1,2); integer(1,2); integer(16000,4); integer(32000,4);
    integer(2,2); integer(16,2); out << "data"; integer(3 * 16000 * 2,4);
    for (int i = 0; i < 3 * 16000; ++i) integer(silence ? 0 : 8192,2);
    require(bool(out), "synthetic WAV write failed");
}
void clean(const fs::path& root) {
    for (const auto& entry : fs::recursive_directory_iterator(root))
        require(!entry.path().filename().generic_u8string().starts_with(u8".transcribe-"), "staging file leaked");
}
struct Probe {
    int created = 0, destroyed = 0, begun = 0, ended = 0, active = 0, calls = 0, abort_seen = 0;
    bool fail_second = false, stop_second = false, multiple_cues = false;
    std::stop_source* stop = nullptr;
    void settled() const {
        require(created == destroyed && begun == ended && active == 0, "backend/file resource leaked");
    }
};
struct Backend final : WhisperBackend {
    Probe& probe;
    bool active = false;
    explicit Backend(Probe& value) : probe(value) { ++probe.created; }
    ~Backend() override { ++probe.destroyed; }
    void begin_file() override { require(!active,"file state overlapped"); active = true; ++probe.begun; ++probe.active; }
    void end_file() noexcept override {
        if (active) { active = false; ++probe.ended; --probe.active; }
    }
    std::vector<WhisperSegment> transcribe(std::span<const float> audio, const std::string&,
                                         const WhisperCancellation& cancelled) override {
        require(active,"inference without file state"); validate_whisper_audio(audio); ++probe.calls;
        require(bool(cancelled),"product cancellation predicate was not connected");
        if (probe.stop_second && probe.calls == 2) {
            probe.stop->request_stop();
            require(cancelled(),"inference did not observe product stop");
            ++probe.abort_seen;
            return {{0,50,"Uncommitted partial inference"}};
        }
        if (probe.fail_second && probe.calls == 2) throw std::runtime_error("injected inference failure");
        if (probe.multiple_cues) {
            const auto samples = std::to_string(audio.size());
            return {{0,40,"First " + samples}, {40,80,"Second " + samples}};
        }
        return {{0,100,"Speech"}};
    }
};
struct Job {
    fs::path root, media, target;
    CliOptions options;
    BatchObserver observer;
    std::string phase;
    std::stop_source stop;
    Probe probe;
    int written = 0;
    explicit Job(const fs::path& directory, TranscriptFormat format) : root(directory) {
        fs::create_directories(root/"output"); fs::create_directories(root/"baseline");
        media = root/fs::path(u8"音声.wav"); wav(media);
        target = root/"output"/media.filename(); target.replace_extension(format == TranscriptFormat::srt ? ".srt" : ".txt");
        options.inputs = {media}; options.output_dir = root/"output"; options.format = format;
        options.chunk_seconds = 1; options.preprocessing.silence_detect = false;
        observer.probe_input = probe_native_media;
        observer.resume_duration = [](const auto&) { return 3.; };
        observer.cue_written = [&] { ++written; if (phase == "written" && written == 1) stop.request_stop(); };
        observer.stage = [&](std::string_view stage) {
            if ((phase == "preparing" && stage == "compile") ||
                (written == 1 && ((phase == "decode" && stage == "decode") ||
                                  (phase == "output" && stage == "output")))) stop.request_stop();
        };
    }
    int run(std::string label = "creation-model", bool keep = true) {
        probe.stop = &stop; probe.stop_second = phase == "inference";
        const auto builder = whisper_runtime_builder([&](const auto&) {
            auto result = std::make_shared<Backend>(probe);
            if (phase == "preparing_inside") stop.request_stop();
            return result;
        }, {}, stop.get_token());
        const auto factory = production_setup_factory("injected-engine",stop.get_token(),model_process_environment,
            [&, label](const auto&) { return GgmlModelArtifact{root/"synthetic-model",label}; },
            {},ggml_model_manifest(),builder);
        std::istringstream input; std::ostringstream errors;
        const auto code = run_batch(options,factory,input,errors,false,false,observer,stop.get_token(),keep);
        probe.settled(); clean(root);
        return code;
    }
    std::string baseline() {
        options.output_dir = root/"baseline";
        require(run() == 0,"uninterrupted fixture failed");
        const auto output = root/"baseline"/target.filename();
        const auto expected = read(output);
        options.output_dir = root/"output";
        probe = {}; written = 0;
        return expected;
    }
};
void cancel(const fs::path& root, const std::string& phase) {
    for (const auto format : {TranscriptFormat::srt,TranscriptFormat::txt}) {
        Job job(root/(format == TranscriptFormat::srt ? "srt" : "txt"),format);
        const auto expected = job.baseline();
        job.phase = phase;
        require(job.run() == 130,"stop did not retain the established exit code");
        if (phase.starts_with("preparing")) {
            require(!fs::exists(job.target) && !fs::exists(checkpoint_path(job.target)) && job.probe.calls == 0,
                    "preparation stop created output or entered inference");
            require(job.probe.created == (phase == "preparing_inside" ? 1 : 0), "preparation stop boundary not exercised");
        } else {
            const auto partial = find_resume(job.media,job.target,format,3.,[]{});
            require(partial && partial->seconds == 1. && partial->cues == 1 && !partial->complete,
                    "stop advanced past the committed cue or lost the prefix");
            require(job.probe.begun == 1 && job.written == 1,"stop phase did not follow one durable cue");
            if (phase == "inference") require(job.probe.abort_seen == 1,"controlled inference abort was not observed");
        }
        job.stop = {}; job.phase.clear(); job.written = 0;
        require(job.run(phase.starts_with("preparing") ? "creation-model" : "replacement-model") == 0 &&
                read(job.target) == expected,
                "resumed output differs from uninterrupted output or replaced creation metadata");
        const auto completed = find_resume(job.media,job.target,format,3.,[]{});
        require(completed && completed->complete && completed->seconds == 3. && completed->cues == 3,
                "resume did not create a complete source-bound checkpoint");
        const auto calls = job.probe.calls;
        require(job.run() == 0 && job.probe.calls == calls,"completed output was transcribed again");
    }
}
void window_output_failure(const fs::path& root,TranscriptFormat format) {
    Job job(root,format);
    job.probe.multiple_cues = true;
    const auto expected = job.baseline();
    job.probe.multiple_cues = true;
    const auto original_observer = job.observer.cue_written;
    job.observer.cue_written = [&] {
        if (++job.written == 1) throw std::runtime_error("injected failure between cues in one output window");
    };
    require(job.run() == 2 && !fs::exists(job.target) && !fs::exists(checkpoint_path(job.target)),
            "new incomplete output window was published after output failure");
    job.observer.cue_written = original_observer; job.written = 0; job.phase = "written";
    require(job.run() == 130,"complete prefix fixture did not stop");
    const auto prefix = read(job.target), state = read(checkpoint_path(job.target));
    const auto point = find_resume(job.media,job.target,format,3.,[]{});
    require(point && point->seconds == 1. && point->cues == 2,"prefix did not end at a complete window");
    job.stop = {}; job.phase.clear(); job.written = 0;
    job.observer.cue_written = [&] {
        if (++job.written == 1) throw std::runtime_error("injected failure between resumed window cues");
    };
    require(job.run() == 2 && read(job.target) == prefix && read(checkpoint_path(job.target)) == state,
            "incomplete resumed output window changed verified prefix/checkpoint");
    job.observer.cue_written = original_observer; job.written = 0;
    require(job.run() == 0 && read(job.target) == expected,"retry after output failure lost window equivalence");
}
void window_batch(const fs::path& root) {
    bool equivalent = true;
    for (const auto format : {TranscriptFormat::srt,TranscriptFormat::txt}) {
        Job job(root/(format == TranscriptFormat::srt ? "srt" : "txt"),format);
        job.probe.multiple_cues = true;
        const auto expected = job.baseline();
        job.probe.multiple_cues = true;
        job.phase = "written";
        require(job.run() == 130,"multi-cue stop did not retain exit130");
        const auto partial = find_resume(job.media,job.target,format,3.,[]{});
        require(bool(partial),"multi-cue partial checkpoint missing");
        const bool boundary = partial->seconds == 1. && partial->cues == 2;
        job.stop = {}; job.phase.clear(); job.written = 0;
        require(job.run() == 0,"multi-cue resume failed");
        const bool same = read(job.target) == expected;
        std::cout << (format == TranscriptFormat::srt ? "SRT" : "TXT")
                  << ": stopped_seconds=" << partial->seconds << ", stopped_cues=" << partial->cues
                  << ", uninterrupted_equivalent=" << same << '\n';
        equivalent = equivalent && boundary && same;
        if (boundary && same)
            window_output_failure(job.root/"output-failure",format);
    }
    require(equivalent,"multi-cue window resume changed PCM/cues or committed inside the decoded window");
}
void failures(const fs::path& root) {
    for (const auto format : {TranscriptFormat::srt,TranscriptFormat::txt}) {
        Job job(root/(format == TranscriptFormat::srt ? "srt" : "txt"),format);
        const auto expected = job.baseline();
        const auto good = job.root/"good.wav"; wav(good);
        job.options.inputs.push_back(good); job.probe.fail_second = true;
        require(job.run() == 5,"partial batch did not retain inference failure status");
        const auto partial = find_resume(job.media,job.target,format,3.,[]{});
        auto good_output = job.root/"output"/"good.wav";
        good_output.replace_extension(format == TranscriptFormat::srt ? ".srt" : ".txt");
        require(partial && partial->cues == 1 && partial->seconds == 1. && !partial->complete &&
                fs::is_regular_file(good_output), "file failure lost committed cues or stopped the remaining batch");
        job.probe.fail_second = false;
        require(job.run("another-model") == 0 && read(job.target) == expected,"failed file did not resume exactly");
        const auto original = read(job.target);
        job.options.inputs = {job.media}; job.options.yes = true; job.probe.fail_second = true;
        job.probe.calls = 0;
        // Explicit overwrite failure preserves the previous completed output.
        require(job.run("another-model",false) == 5 && read(job.target) == original,
                "failed explicit overwrite changed existing output");
    }
}
void compatibility(const fs::path& root) {
    for (const auto format : {TranscriptFormat::srt,TranscriptFormat::txt}) {
        Job job(root/(format == TranscriptFormat::srt ? "srt" : "txt"),format);
        job.phase = "written";
        require(job.run() == 130,"prefix fixture did not stop");
        job.stop = {}; job.phase.clear();
        const auto sidecar = checkpoint_path(job.target);
        const auto metadata = read(sidecar), prefix = read(job.target);
        const auto original_source = read(job.media);
        const auto modified = fs::last_write_time(job.media);
        const auto source_stamp = stamp(job.media), target_stamp = stamp(job.target);
        const auto verified = find_resume(job.media,job.target,format,3.,[]{});
        require(bool(verified),"fixture checkpoint missing");
        for (const double invalid : {-1.,3.6e9 + 1,std::numeric_limits<double>::quiet_NaN(),
                                     std::numeric_limits<double>::infinity()}) {
            auto invalid_point = *verified; invalid_point.seconds = invalid;
            rejects([&] { save_resume(source_stamp,job.target,invalid_point); });
            require(read(sidecar) == metadata,"invalid progress replaced an existing checkpoint");
            const CliRuntimeFactory invalid_progress = [invalid](const auto&,const auto&,const auto&) {
                return CliRuntime{"fixture",{},[invalid](const auto&,const auto&,auto&,const auto&,
                                                         const auto& progress,const auto&) {
                    progress(invalid,3.); return FileResponse{};
                }};
            };
            std::istringstream input; std::ostringstream errors;
            require(run_batch(job.options,invalid_progress,input,errors,false,false,job.observer,{},true) == 2 &&
                    read(job.target) == prefix && read(sidecar) == metadata,
                    "invalid source progress changed verified output/checkpoint");
            clean(job.root);
        }
        auto invalid_point = *verified; invalid_point.last_end_ms = std::numeric_limits<std::int64_t>::max();
        rejects([&] { save_resume(source_stamp,job.target,invalid_point); });
        invalid_point = *verified; invalid_point.cues = std::numeric_limits<std::uint64_t>::max();
        rejects([&] { save_resume(source_stamp,job.target,invalid_point); });
        require(read(sidecar) == metadata,"invalid cue bounds replaced an existing checkpoint");
        std::istringstream fields(metadata); std::vector<std::string> tokens;
        for (std::string value; fields >> value;) tokens.push_back(value);
        require(tokens.size() == 11,"checkpoint wire format changed");
        for (const auto* invalid : {"nan","1e309","3600000001","-1"}) {
            auto changed = tokens; changed[9] = invalid;
            std::string record; for (const auto& value : changed) record += value + ' ';
            write(sidecar,record);
            require(!find_resume(job.media,job.target,format,3.,[]{}),"invalid checkpoint source progress accepted");
        }
        auto oversized = tokens; oversized[8] = "9223372036854775807";
        std::string record; for (const auto& value : oversized) record += value + ' ';
        write(sidecar,record);
        require(!find_resume(job.media,job.target,format,3.,[]{}),"oversized cue timestamp accepted");
        write(sidecar,metadata);
        auto other_format = job.target;
        other_format.replace_extension(format == TranscriptFormat::srt ? ".txt" : ".srt");
        write(other_format,prefix); write(checkpoint_path(other_format),metadata);
        require(!find_resume(job.media,other_format,
                format == TranscriptFormat::srt ? TranscriptFormat::txt : TranscriptFormat::srt,3.,[]{}),
                "checkpoint from a different output path/format was accepted");
        write(job.media,original_source + "changed");
        require(!find_resume(job.media,job.target,format,3.,[]{}),"changed media accepted");
        require(job.run() == 0 && read(job.target) == prefix,"unverified changed-media prefix was replaced");
        write(job.media,original_source); fs::last_write_time(job.media,modified);
        require(stamp(job.media) == source_stamp,"source fixture was not restored");
        write(job.target,prefix + "edited");
        require(!find_resume(job.media,job.target,format,3.,[]{}),"edited output accepted");
        require(job.run() == 0 && read(job.target) == prefix + "edited","unverified edited output was replaced");
        write(job.target,prefix); fs::last_write_time(job.target,target_stamp.modified);
        require(bool(find_resume(job.media,job.target,format,3.,[]{})),"restored prefix identity rejected");
        require(job.run("different-backend-model") == 0,"verified prefix did not survive a model change");
    }
}
void transactions(const fs::path& root) {
    fs::create_directories(root);
    const auto target = root/"prefix.txt";
    const std::string prefix = "# creation header\nverified prefix\n";
    write(target,prefix);
    {
        auto output = TranscriptOutput::append(target);
        output->stream() << "partial new cue";
        output->patch_header(2,"changed ");
        require(read(target) == prefix,"staged append changed the original before commit");
        output->stream().setstate(std::ios::badbit);
        rejects([&] { output->commit(); });
    }
    require(read(target) == prefix,"interrupted write/header patch changed the verified prefix"); clean(root);
    {
        auto output = TranscriptOutput::append(target);
        output->stream() << "new cue\n"; output->commit();
    }
    require(read(target) == prefix + "new cue\n","append commit lost original bytes");
    {
        auto output = TranscriptOutput::append(target);
        output->stream() << "stale cue\n";
        fs::rename(target,root/"moved.txt"); write(target,"user edit\n");
        rejects([&] { output->commit(); });
    }
    require(read(target) == "user edit\n","commit overwrote an externally replaced target"); clean(root);
    write(target,std::string(200000,'a'));
    int checks = 0;
    rejects([&] { (void)TranscriptOutput::append(target,[&] { if (++checks == 3) throw Interrupted(); }); });
    require(checks == 3 && read(target) == std::string(200000,'a'),"copy cancellation changed prefix or missed the controlled boundary");
    clean(root);
}
void silence(const fs::path& root) {
    for (const auto format : {TranscriptFormat::srt,TranscriptFormat::txt}) {
        Job job(root/(format == TranscriptFormat::srt ? "srt" : "txt"),format);
        wav(job.media,true); job.options.preprocessing.silence_detect = true;
        write(job.target,{}); // Existing empty output must remain resumable.
        job.observer.progress = [&](double seconds,const auto&) { if (seconds == 1.) job.stop.request_stop(); };
        require(job.run() == 130 && job.probe.calls == 0,"silence entered inference or did not stop");
        const auto partial = find_resume(job.media,job.target,format,3.,[]{});
        require(partial && partial->seconds == 1. && partial->cues == 0,"gated silence progress was lost");
        job.stop = {}; job.observer.progress = {};
        require(job.run() == 0 && job.probe.calls == 0,"silent resumed tail entered inference");
        const auto complete = find_resume(job.media,job.target,format,3.,[]{});
        require(complete && complete->complete && complete->seconds == 3. && complete->cues == 0,
                "silent completion checkpoint invalid");
        const auto created = job.probe.created;
        require(job.run() == 0 && job.probe.created == created,"verified empty completed output requested runtime setup");
    }
}
} // namespace
int main(int argc,char** argv) {
    try {
        require(argc == 3,"case and work required"); const std::string name = argv[1]; const fs::path root(argv[2]);
        if (name == "preparation") { cancel(root/"before","preparing"); cancel(root/"inside","preparing_inside"); }
        else if (name == "decode" || name == "inference" || name == "output" || name == "written") cancel(root,name);
        else if (name == "failures") failures(root);
        else if (name == "compatibility") compatibility(root);
        else if (name == "transactions") transactions(root);
        else if (name == "silence") silence(root);
        else if (name == "window_batch") window_batch(root);
        else throw std::runtime_error("unknown case");
        std::cout << "PASS controlled cancellation/recovery " << name << '\n';
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
    return 0;
}
