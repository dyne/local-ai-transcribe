#include "srt2txt.hpp"
#include "srt2txt_data.hpp"
#include "path_casefold.hpp"
#include "transcript_output.hpp"
#include <algorithm>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <set>
#include <stdexcept>
#include <string_view>

namespace transcribe {
namespace {
namespace fs = std::filesystem;
volatile std::sig_atomic_t interrupted = 0;
void signal_interrupt(int) { interrupted = 1; }
struct Interrupted {};
void check_interrupt() { if (interrupted) throw Interrupted{}; }
std::string utf8(const fs::path& path) { const auto text = path.u8string(); return {text.begin(), text.end()}; }
fs::path path(std::string_view text) { return text.empty() ? fs::path(".") : fs::path(std::u8string(text.begin(), text.end())); }
void append_utf8(std::string& out, char32_t value) {
    if (value < 0x80) out += static_cast<char>(value);
    else if (value < 0x800) { out += static_cast<char>(0xc0 | (value >> 6)); out += static_cast<char>(0x80 | (value & 63)); }
    else if (value < 0x10000) { out += static_cast<char>(0xe0 | (value >> 12)); out += static_cast<char>(0x80 | ((value >> 6) & 63)); out += static_cast<char>(0x80 | (value & 63)); }
    else { out += static_cast<char>(0xf0 | (value >> 18)); out += static_cast<char>(0x80 | ((value >> 12) & 63)); out += static_cast<char>(0x80 | ((value >> 6) & 63)); out += static_cast<char>(0x80 | (value & 63)); }
}
std::string encode(std::u32string_view text) { std::string out; for (const auto value : text) append_utf8(out, value); return out; }
std::u32string decode(std::string_view text) {
    std::u32string out;
    for (std::size_t at = 0; at < text.size();) {
        const auto first = static_cast<unsigned char>(text[at++]);
        if (first < 0x80) { out += first; continue; }
        const unsigned size = first >= 0xc2 && first <= 0xdf ? 2 : first >= 0xe0 && first <= 0xef ? 3 : first >= 0xf0 && first <= 0xf4 ? 4 : 0;
        if (!size || at + size - 1 > text.size()) throw std::runtime_error("Invalid UTF-8 input.");
        char32_t value = first & (size == 2 ? 31 : size == 3 ? 15 : 7);
        for (unsigned i = 1; i < size; ++i) {
            const auto next = static_cast<unsigned char>(text[at++]);
            if ((next & 0xc0) != 0x80) throw std::runtime_error("Invalid UTF-8 input.");
            value = (value << 6) | (next & 63);
        }
        if ((size == 3 && value < 0x800) || (size == 4 && value < 0x10000) || value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff))
            throw std::runtime_error("Invalid UTF-8 input.");
        out += value;
    }
    return out;
}
bool space(char32_t value) {
    return (value >= 9 && value <= 13) || (value >= 0x1c && value <= 0x20) || value == 0x85 || value == 0xa0 || value == 0x1680 ||
        (value >= 0x2000 && value <= 0x200a) || value == 0x2028 || value == 0x2029 || value == 0x202f || value == 0x205f || value == 0x3000;
}
std::u32string trim(std::u32string text) {
    const auto first = std::find_if_not(text.begin(), text.end(), space);
    const auto last = std::find_if_not(text.rbegin(), text.rend(), space).base();
    return first < last ? std::u32string(first, last) : std::u32string{};
}
bool decimal(char32_t value) {
    const auto found = std::lower_bound(srt_detail::decimal_ranges.begin(), srt_detail::decimal_ranges.end(), value,
        [](const auto& range, auto code) { return range.second < code; });
    return found != srt_detail::decimal_ranges.end() && found->first <= value;
}
struct CueTiming { double start, end; };
std::optional<CueTiming> timing(std::u32string_view text) {
    std::size_t at = 0;
    const auto literal = [&](std::u32string_view part) {
        if (text.substr(at, part.size()) != part) return false;
        at += part.size();
        return true;
    };
    const auto digits = [&](std::size_t count) -> std::optional<double> {
        double value = 0;
        for (std::size_t i = 0; i < count; ++i) {
            if (at == text.size()) return {};
            const auto code = text[at++];
            const auto range = std::lower_bound(srt_detail::decimal_ranges.begin(), srt_detail::decimal_ranges.end(), code,
                [](const auto& range, auto digit) { return range.second < digit; });
            if (range == srt_detail::decimal_ranges.end() || range->first > code) return {};
            value = value * 10 + (code - range->first) % 10;
        }
        return value;
    };
    const auto timestamp = [&]() -> std::optional<double> {
        const auto start = at;
        while (at < text.size() && decimal(text[at])) ++at;
        const auto length = at - start;
        at = start;
        if (!length) return {};
        const auto hours = digits(length);
        if (!hours || !literal(U":")) return {};
        const auto minutes = digits(2);
        if (!minutes || !literal(U":")) return {};
        const auto seconds = digits(2);
        if (!seconds || (!literal(U",") && !literal(U"."))) return {};
        const auto milliseconds = digits(3);
        if (!milliseconds) return {};
        return *hours * 3600 + *minutes * 60 + *seconds + *milliseconds / 1000;
    };
    const auto start = timestamp();
    if (!start) return {};
    while (at < text.size() && space(text[at])) ++at;
    if (!literal(U"-->")) return {};
    while (at < text.size() && space(text[at])) ++at;
    const auto end = timestamp();
    if (!end || (at < text.size() && !space(text[at]))) return {};
    return CueTiming{*start, *end};
}
char32_t lower_tag(char32_t value) {
    if (value >= U'A' && value <= U'Z') return value + 32;
    // Python re.IGNORECASE also matches these two Unicode forms of i.
    return value == 0x130 || value == 0x131 ? U'i' : value;
}
std::u32string strip_styles(std::u32string_view text) {
    std::u32string out;
    for (std::size_t at = 0; at < text.size();) {
        std::size_t end = at;
        if (text[at] == U'<') {
            std::size_t start = at + 1;
            if (start < text.size() && text[start] == U'/') ++start;
            for (const auto name : {U"b", U"i", U"u", U"font"}) {
                const std::u32string_view tag(name);
                if (start + tag.size() > text.size() || !std::equal(tag.begin(), tag.end(), text.begin() + static_cast<std::ptrdiff_t>(start),
                    [](auto a, auto b) { return a == lower_tag(b); })) continue;
                auto close = start + tag.size();
                if (close < text.size() && space(text[close])) while (close < text.size() && text[close] != U'>') ++close;
                if (close < text.size() && text[close] == U'>') end = close + 1;
            }
        }
        if (end > at) at = end;
        else out += text[at++];
    }
    return out;
}
std::string numeric(std::string_view digits, unsigned base) {
    std::uint32_t value = 0;
    for (auto byte : digits) {
        const auto digit = static_cast<unsigned>(byte <= '9' ? byte - '0' : (byte | 32) - 'a' + 10);
        if (value > (0x110000 - digit) / base) { value = 0x110000; break; }
        value = value * base + digit;
    }
    if (value == 0 || value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff)) return "\xef\xbf\xbd";
    const auto found = std::lower_bound(srt_detail::numeric_replacements.begin(), srt_detail::numeric_replacements.end(), value,
        [](const auto& entry, auto code) { return entry.first < code; });
    if (found != srt_detail::numeric_replacements.end() && found->first == value) return std::string(found->second);
    std::string out; append_utf8(out, value); return out;
}
std::string unescape(std::string_view text) {
    std::string out;
    for (std::size_t at = 0; at < text.size();) {
        if (text[at] != '&') { out += text[at++]; continue; }
        auto end = at + 1;
        if (end < text.size() && text[end] == '#') {
            ++end; unsigned base = 10;
            if (end < text.size() && (text[end] == 'x' || text[end] == 'X')) { base = 16; ++end; }
            const auto start = end;
            while (end < text.size() && ((text[end] >= '0' && text[end] <= '9') || (base == 16 && ((text[end] | 32) >= 'a' && (text[end] | 32) <= 'f')))) ++end;
            if (end == start) { out += text[at++]; continue; }
            out += numeric(text.substr(start, end - start), base);
            if (end < text.size() && text[end] == ';') ++end;
        } else {
            // Python's HTML5 parser consumes at most 32 named-reference characters.
            while (end < text.size() && end - at <= 32 && std::string_view("\t\n\f <&#;").find(text[end]) == std::string_view::npos) ++end;
            if (end == at + 1) { out += text[at++]; continue; }
            if (end < text.size() && text[end] == ';') ++end;
            auto name = text.substr(at + 1, end - at - 1);
            bool replaced = false;
            for (auto length = name.size(); length > 0; --length) {
                const auto key = name.substr(0, length);
                const auto found = std::lower_bound(srt_detail::entities.begin(), srt_detail::entities.end(), key,
                    [](const auto& entry, auto value) { return entry.first < value; });
                if (found != srt_detail::entities.end() && found->first == key) {
                    out += found->second; out += name.substr(length); replaced = true; break;
                }
            }
            if (!replaced) out += text.substr(at, end - at);
        }
        at = end;
    }
    return out;
}
std::string caption(std::u32string_view text) {
    const auto unescaped = decode(unescape(encode(strip_styles(text))));
    std::u32string out; bool pending_space = false;
    for (const auto value : unescaped) {
        if (space(value)) pending_space = !out.empty();
        else { if (pending_space) out += U' '; out += value; pending_space = false; }
    }
    return encode(out);
}
bool line(std::istream& input, std::string& out) {
    out.clear(); char byte;
    while (input.get(byte)) {
        if (byte == '\n') return true;
        if (byte == '\r') { if (input.peek() == '\n') input.get(); return true; }
        out += byte;
    }
    if (input.bad()) throw std::runtime_error("Input read failed.");
    return !out.empty();
}
bool convert_file(const fs::path& source, const fs::path& target, bool recursive, bool require_new = false) {
    if (fs::weakly_canonical(source) == fs::weakly_canonical(target)) throw std::runtime_error("Input and output paths must be different.");
    auto output = TranscriptOutput::open(target, false, recursive, [] { throw std::runtime_error("Output file already exists."); return false; }, {}, require_new);
    if (!output) return false;
    std::ifstream input(source, std::ios::binary);
    if (!input) throw std::runtime_error("Cannot open input: " + utf8(source));
    convert_srt(input, output->stream()); output->commit(); return true;
}
bool srt_extension(const fs::path& source) {
    const auto extension = utf8(source.extension());
    // Python uses suffix.lower(), not casefold(): long-s must not become s.
    // Only the ASCII letters S/R/T have lowercase mappings to this suffix.
    return extension.size() == 4 && extension[0] == '.' &&
        (extension[1] == 's' || extension[1] == 'S') &&
        (extension[2] == 'r' || extension[2] == 'R') &&
        (extension[3] == 't' || extension[3] == 'T');
}
void visit(const fs::path& root, std::set<fs::path>& visited, int& status, std::ostream& errors) {
    if (!visited.insert(fs::canonical(root)).second) return;
    std::vector<fs::path> directories, files;
    for (const auto& entry : fs::directory_iterator(root)) {
        check_interrupt();
        if (entry.is_symlink()) continue;
        if (entry.is_directory()) directories.push_back(entry.path());
        else if (entry.is_regular_file() && srt_extension(entry.path())) files.push_back(entry.path());
    }
    const auto order = [](const auto& a, const auto& b) { return path_casefold(utf8(a.filename())) < path_casefold(utf8(b.filename())); };
    std::stable_sort(files.begin(), files.end(), order); std::stable_sort(directories.begin(), directories.end(), order);
    for (const auto& source : files) {
        check_interrupt(); auto target = source; target.replace_extension(".txt");
        try { const auto converted = convert_file(source, target, true); errors << (converted ? "Saved text: " : "Skipped: ") << utf8(target) << '\n'; }
        catch (const std::exception& error) { errors << "Error: " << utf8(source) << ": " << error.what() << '\n'; status = 2; }
    }
    for (const auto& directory : directories) visit(directory, visited, status, errors);
}
constexpr std::string_view help = "usage: srt2txt [-h] [-o OUTPUT] input\n\nConvert an SRT file or folder to text.\n\n"
    "positional arguments:\n  input                 UTF-8 SRT file, or a folder to convert recursively.\n\n"
    "options:\n  -h, --help            show this help message and exit\n"
    "  -o, --output OUTPUT   Single-file mode: write TXT instead of stdout; replace empty files only.\n";
} // namespace

namespace {
void read_srt(std::istream& source, std::ostream* output, SrtSummary* summary) {
    std::vector<std::u32string> cue; std::size_t number = 0;
    const auto emit = [&] {
        if (cue.empty()) return;
        ++number;
        const std::size_t index = std::all_of(cue[0].begin(), cue[0].end(), decimal) ? 1 : 0;
        const auto times = index < cue.size() ? timing(cue[index]) : std::nullopt;
        if (!times) throw std::runtime_error("Invalid SRT timing in cue " + std::to_string(number) + ".");
        if (summary) {
            if (!std::isfinite(times->start) || !std::isfinite(times->end) || times->start > times->end)
                throw std::runtime_error("Invalid SRT timestamp range in cue " + std::to_string(number) + ".");
            summary->last_end_seconds = times->end;
            summary->text_lines += cue.size() - index - 1;
        }
        if (output) {
            std::u32string text;
            for (auto i = index + 1; i < cue.size(); ++i) { if (!text.empty()) text += U' '; text += cue[i]; }
            const auto result = caption(text);
            if (!result.empty()) {
                *output << result << '\n';
                if (!*output) throw std::runtime_error("Output write failed.");
            }
        }
        cue.clear();
    };
    std::string bytes; bool first = true;
    while (line(source, bytes)) {
        check_interrupt();
        if (first && bytes.starts_with("\xef\xbb\xbf")) bytes.erase(0, 3);
        first = false;
        auto text = trim(decode(bytes));
        if (text.empty()) emit(); else cue.push_back(std::move(text));
    }
    check_interrupt(); emit();
}
} // namespace

void convert_srt(std::istream& source, std::ostream& output) {
    read_srt(source, &output, nullptr);
}
SrtSummary summarize_srt(std::istream& source) {
    SrtSummary summary;
    read_srt(source, nullptr, &summary);
    return summary;
}
bool convert_adjacent_srt(const fs::path& source) {
    auto target = source;
    target.replace_extension(".txt");
    return convert_file(source, target, true, true);
}
int run_srt2txt(const std::vector<std::string>& arguments, std::ostream& output, std::ostream& errors) {
    interrupted = 0;
    const auto previous = std::signal(SIGINT, signal_interrupt);
    struct RestoreSignal { decltype(previous) handler; ~RestoreSignal() { std::signal(SIGINT, handler); } } restore{previous};
    try {
        std::optional<fs::path> input, destination; bool positional = false;
        for (std::size_t at = 0; at < arguments.size(); ++at) {
            const auto& argument = arguments[at];
            if (!positional && argument == "--") { positional = true; continue; }
            const auto equals = argument.find('=');
            const auto key = std::string_view(argument).substr(0, equals);
            const bool long_option = key.starts_with("--") && key.size() > 2;
            if (!positional && (argument == "-h" || (long_option && std::string_view("--help").starts_with(key) && equals == std::string::npos))) {
                output << help; return 0;
            }
            if (!positional && ((long_option && std::string_view("--output").starts_with(key)) || argument.starts_with("-o"))) {
                std::string value;
                if (long_option && equals != std::string::npos) value = argument.substr(equals + 1);
                else if (!long_option && argument.size() > 2) value = argument.substr(argument[2] == '=' ? 3 : 2);
                else { if (++at == arguments.size() || (arguments[at].starts_with('-') && arguments[at] != "-")) throw std::runtime_error("--output requires a path"); value = arguments[at]; }
                destination = path(value); continue;
            }
            if ((!positional && argument.starts_with('-') && argument != "-") || input) throw std::runtime_error("unrecognized argument: " + argument);
            input = path(argument);
        }
        if (!input) throw std::runtime_error("the following arguments are required: input");
        if (fs::is_directory(*input)) {
            if (destination) throw std::runtime_error("--output is only supported for a single input file");
            int status = 0; std::set<fs::path> visited; visit(*input, visited, status, errors); return status;
        }
        if (destination) convert_file(*input, *destination, false);
        else { std::ifstream source(*input, std::ios::binary); if (!source) throw std::runtime_error("Cannot open input: " + utf8(*input)); convert_srt(source, output); }
        return 0;
    } catch (const Interrupted&) { return 130; }
    catch (const std::exception& error) { errors << "Error: " << error.what() << '\n'; return 2; }
}
} // namespace transcribe
