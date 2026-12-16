#include "resume.hpp"
#include "native_filesystem.hpp"
#include "checkpoint_time.hpp"
#include "cli.hpp"
#include "transcript_output.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>

namespace transcribe {
namespace fs = std::filesystem;
TranscriptStamp stamp(const fs::path& path) {
    // A local identity check, including the path and both ends of the file.
    // The fingerprint is not used as authority for a seek or allocation.
    const auto size = fs::file_size(path);
    std::uint64_t hash = 14695981039346656037ULL;
    const auto mix = [&](unsigned char byte) { hash = (hash ^ byte) * 1099511628211ULL; };
    for (auto c : filesystem_weakly_canonical(path).generic_u8string()) mix(static_cast<unsigned char>(c));
    std::array<char,4096> bytes;
    const auto read = static_cast<std::streamsize>(std::min<std::uintmax_t>(size,bytes.size()));
    std::ifstream in(path,std::ios::binary);
    const auto hash_block = [&] {
        if (!in.read(bytes.data(),read)) throw std::runtime_error("Cannot fingerprint file.");
        for (std::streamsize i = 0; i < read; ++i) mix(static_cast<unsigned char>(bytes[i]));
    };
    hash_block();
    if (size > bytes.size()) { in.seekg(-read,std::ios::end); hash_block(); }
    return {size,fs::last_write_time(path),hash};
}
std::string append_separator(const fs::path& path, TranscriptFormat format) {
    const auto length = static_cast<std::streamsize>(std::min<std::uintmax_t>(fs::file_size(path),4));
    if (!length) return {};
    std::array<char,4> bytes{};
    std::ifstream in(path,std::ios::binary);
    in.seekg(-length,std::ios::end);
    if (!in.read(bytes.data(),length)) throw std::runtime_error("Cannot read transcript ending.");
    const std::string_view suffix(bytes.data(),static_cast<std::size_t>(length));
    if (format == TranscriptFormat::txt) return suffix.ends_with('\n') ? "" : "\n";
    if (suffix.ends_with("\n\n") || suffix.ends_with("\n\r\n")) return {};
    return suffix.ends_with('\n') ? "\n" : "\n\n";
}
fs::path checkpoint_path(fs::path output) { return output += ".local-ai-state"; }

namespace {
std::string txt_field(std::string text) {
    for (auto& c : text) if (static_cast<unsigned char>(c) < 32 || c == 127) c = ' ';
    return text;
}
std::string txt_prefix(const fs::path& source) {
    auto utf8 = source.filename().u8string();
    return "# Transcription of " + txt_field(std::string(utf8.begin(),utf8.end())) + " - ";
}
std::string txt_time(double seconds) {
    if (!std::isfinite(seconds) || seconds < 0 || seconds > 3599999999.999)
        throw std::runtime_error("TXT timestamp exceeds the supported range.");
    const auto ms = std::llround(seconds * 1000);
    std::ostringstream out;
    out << std::setfill('0') << std::setw(2) << ms / 3600000 << ':' << std::setw(2) << ms / 60000 % 60
        << ':' << std::setw(2) << ms / 1000 % 60 << '.' << std::setw(3) << ms % 1000;
    auto time = out.str();
    time.resize(16,' '); // Reserve the timestamp field without moving the transcript body.
    return time;
}
constexpr char signature[] = "local-ai-transcribe/1";
bool valid_progress(const ResumePoint& point, std::uintmax_t output_bytes) {
    return point.cues <= output_bytes && point.last_end_ms >= 0 &&
        std::isfinite(point.seconds) && point.seconds >= 0 && point.seconds <= 3.6e9 &&
        point.last_end_ms / 1000. <= point.seconds + .001;
}
bool plain(const fs::path& path) {
    return fs::is_regular_file(filesystem_symlink_status(path)) && fs::hard_link_count(path) == 1;
}
bool number(std::string_view text, unsigned& result) {
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), result);
    return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size();
}
std::optional<std::int64_t> timestamp(std::string_view text) {
    const auto h = text.find(':');
    if (h < 2 || h > 6 || text.size() != h + 10 || text[h+3] != ':' || text[h+6] != ',') return {};
    unsigned hours, minutes, seconds, millis;
    if (!number(text.substr(0,h), hours) || !number(text.substr(h+1,2), minutes) || minutes >= 60 ||
        !number(text.substr(h+4,2), seconds) || seconds >= 60 || !number(text.substr(h+7,3), millis)) return {};
    return ((hours * 60LL + minutes) * 60 + seconds) * 1000 + millis;
}
// Fixed line and block limits apply before parsing imported files.
bool line(std::istream& in, std::string& value) {
    std::array<char,8192> bytes;
    if (!in.getline(bytes.data(), bytes.size())) return false;
    auto length = static_cast<std::size_t>(in.gcount() - (in.eof() ? 0 : 1));
    value.assign(bytes.data(), length);
    if (!value.empty() && value.back() == '\r') value.pop_back();
    if (value.find('\0') != std::string::npos) { in.setstate(std::ios::badbit); return false; }
    return true;
}
bool clean_end(std::istream& input) { return input.eof() && !input.bad(); }
std::optional<ResumePoint> import_srt(const fs::path& srt, const fs::path* txt,
                                     double duration, const std::function<void()>& check) {
    constexpr auto max_bytes = 64ULL * 1024 * 1024;
    if (!plain(srt) || fs::file_size(srt) > max_bytes || (txt && fs::file_size(*txt) > max_bytes)) return {};
    std::ifstream input(srt, std::ios::binary), text;
    if (txt) text.open(*txt, std::ios::binary);
    ResumePoint point;
    std::string row;
    while (line(input,row)) {
        check();
        if (row.empty()) continue;
        // A shorter TXT can be a verified prefix of a longer SRT companion.
        if (txt && point.cues && text.peek() == std::char_traits<char>::eof()) break;
        if (!point.cues && row.starts_with("\xef\xbb\xbf")) row.erase(0,3);
        unsigned index;
        if (!number(row,index) || index != point.cues + 1 || !line(input,row)) return {};
        const auto sep = row.find(" --> ");
        if (sep == std::string::npos) return {};
        const std::string_view times(row);
        const auto start = timestamp(times.substr(0,sep)), end = timestamp(times.substr(sep+5));
        if (!start || !end || *start < point.last_end_ms || *end <= *start || *end / 1000. > duration) return {};
        std::string cue;
        while (line(input,row) && !row.empty()) {
            if (cue.size() + row.size() > 32768) return {};
            cue += ' ';
            cue += row;
        }
        if ((!input && !clean_end(input)) || normalize_transcript_text(cue).empty()) return {};
        if (txt && (!line(text,row) || normalize_transcript_text(row) != normalize_transcript_text(cue))) return {};
        ++point.cues;
        point.last_end_ms = *end;
        point.seconds = *end / 1000.;
    }
    if ((!clean_end(input) && !(txt && clean_end(text))) || !point.cues) return {};
    if (txt && (line(text,row) || !clean_end(text))) return {};
    point.complete = point.seconds >= duration;
    return point;
}
}
TxtHeader::TxtHeader(TranscriptOutput& destination, const fs::path& path, const fs::path& target,
                     const CliOptions& options, const CliRuntime& runtime, double seconds, bool create)
    : output_(destination) {
    const auto prefix = txt_prefix(path);
    last_time_ = txt_time(seconds);
    if (create) {
        const auto model = runtime.model_label.empty() ? path_text(runtime.model.filename()) : runtime.model_label;
        const auto& vad = options.preprocessing.vad;
        destination.stream() << prefix << last_time_ << '\n'
            << "# Local AI Transcribe " TRANSCRIBE_APP_VERSION " - Model: " << txt_field(model)
            << " (" << txt_field(runtime.device) << ")\n# Settings: chunk=" << options.chunk_seconds
            << "s, silence detection=" << (options.preprocessing.silence_detect ? "on" : "off")
            << ", language=" << txt_field(options.language.value_or("auto"));
        if (options.preprocessing.silence_detect)
            destination.stream() << ", VAD mode=" << vad.mode << ", min frames=" << vad.min_speech_frames
                << ", min ratio=" << vad.min_speech_ratio << ", min speech=" << vad.min_utterance_ms
                << "ms, hangover=" << vad.hangover_ms << "ms";
        destination.stream() << "\n\n" << std::flush;
        if (!destination.stream()) throw std::runtime_error("Cannot write TXT header.");
        offset_ = prefix.size();
    } else {
        // Only patch the timestamp when the exact, fixed-width header
        // matches. Imported headerless text keeps its original bytes.
        const auto expected = prefix + last_time_ + '\n';
        std::string actual(expected.size(),'\0');
        std::ifstream input_header(target,std::ios::binary);
        if (input_header.read(actual.data(),static_cast<std::streamsize>(actual.size())) && actual == expected)
            offset_ = prefix.size();
    }
}
void TxtHeader::advance(double seconds) {
    if (!offset_) return;
    const auto time = txt_time(seconds);
    if (time != last_time_) {
        output_.patch_header(*offset_,time);
        last_time_ = time;
    }
}
bool next_transcript_line(std::istream& input, std::string& value) {
    while (line(input,value)) {
        value = normalize_transcript_text(value);
        if (!value.empty()) return true;
    }
    if (!clean_end(input)) throw std::runtime_error("TXT contains an invalid or oversized line.");
    return false;
}
std::optional<ResumePoint> find_resume(const fs::path& source, const fs::path& target, TranscriptFormat format,
                                       std::optional<double> duration, std::function<void()> check) {
    if (!plain(target)) return {};
    const auto metadata = checkpoint_path(target);
    if (fs::exists(filesystem_symlink_status(metadata))) {
        if (!plain(metadata) || fs::file_size(metadata) > 512) return {};
        std::ifstream file(metadata,std::ios::binary);
        std::array<char,513> record{};
        file.read(record.data(),record.size());
        if (!file.eof() || file.gcount() == 0) return {};
        std::istringstream in(std::string(record.data(),static_cast<std::size_t>(file.gcount())));
        std::string key;
        auto src = stamp(source), out = stamp(target);
        std::string st, ot;
        std::uintmax_t sb, ob;
        std::uint64_t sh, oh;
        ResumePoint p;
        if (!(in >> key >> sb >> st >> sh >> ob >> ot >> oh >> p.cues >> p.last_end_ms >> p.seconds >> p.complete) ||
            key != signature || sh != src.fingerprint || oh != out.fingerprint || sb != src.bytes ||
            !detail::same_checkpoint_ticks(st, detail::checkpoint_ticks(src.modified.time_since_epoch().count())) ||
            ob != out.bytes || !detail::same_checkpoint_ticks(ot, detail::checkpoint_ticks(out.modified.time_since_epoch().count())) ||
            !valid_progress(p,ob)) return {};
        // Container duration can be rounded. Decoding still bounds the actual position.
        if (duration && p.seconds > *duration + 1.) return {};
        return p;
    }
    if (fs::last_write_time(target) < fs::last_write_time(source)) return {};
    if (format == TranscriptFormat::txt && fs::file_size(target) <= 64ULL * 1024 * 1024) {
        std::ifstream in(target,std::ios::binary);
        std::string row;
        if (line(in,row) && row.starts_with("# Transcription of ")) {
            const auto prefix = txt_prefix(source);
            if (!row.starts_with(prefix) || !duration || !std::isfinite(*duration)) return {};
            auto stamp_text = row.substr(prefix.size());
            while (!stamp_text.empty() && stamp_text.back() == ' ') stamp_text.pop_back();
            if (stamp_text.size() < 4 || stamp_text[stamp_text.size()-4] != '.') return {};
            stamp_text[stamp_text.size()-4] = ',';
            const auto ms = timestamp(stamp_text);
            if (!ms || row.substr(prefix.size()) != txt_time(*ms / 1000.) || *ms / 1000. > *duration + .0005 ||
                !line(in,row) || !row.starts_with("# Local AI Transcribe ") || row.find(" - Model: ") == std::string::npos ||
                !line(in,row) || !row.starts_with("# Settings: ") || !line(in,row) || !row.empty()) return {};
            ResumePoint point;
            point.seconds = *ms / 1000.;
            while (next_transcript_line(in,row)) { check(); ++point.cues; }
            point.complete = point.seconds + .0005 >= *duration;
            return point;
        }
    }
    auto srt = target;
    srt.replace_extension(".srt");
    if (duration && std::isfinite(*duration) && *duration > 0) {
        if (auto timed = import_srt(srt, format == TranscriptFormat::txt ? &target : nullptr, *duration, check))
            return timed;
    }
    if (format != TranscriptFormat::txt || fs::file_size(target) > 64ULL * 1024 * 1024) return {};
    std::ifstream text(target, std::ios::binary);
    ResumePoint p;
    std::string row;
    while (next_transcript_line(text,row)) { check(); ++p.cues; }
    if (!p.cues) return {};
    p.replay_text = true;
    return p;
}
void save_resume(const TranscriptStamp& source, const fs::path& target, const ResumePoint& point) {
    const auto out = stamp(target);
    if (!valid_progress(point,out.bytes)) throw std::invalid_argument("Invalid checkpoint source progress.");
    const auto path = checkpoint_path(target);
    if (fs::exists(filesystem_symlink_status(path))) {
        if (!plain(path) || fs::file_size(path) > 512) throw std::runtime_error("Checkpoint path is occupied.");
        std::ifstream old(path);
        std::string key;
        if (!(old >> key) || key != signature) throw std::runtime_error("Unrecognized checkpoint file.");
    }
    auto file = TranscriptOutput::open(path,true,false,[]{ return false; });
    file->stream() << signature << ' ' << source.bytes << ' ' << detail::checkpoint_ticks(source.modified.time_since_epoch().count())
        << ' ' << source.fingerprint << ' ' << out.bytes << ' ' << detail::checkpoint_ticks(out.modified.time_since_epoch().count()) << ' ' << out.fingerprint << ' ' << point.cues << ' '
        << point.last_end_ms << ' ' << std::setprecision(17) << point.seconds << ' ' << point.complete << '\n';
    file->commit();
}
}
