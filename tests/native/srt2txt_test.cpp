#include "srt2txt.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;
const std::string sample = "1\n00:00:01,000 --> 00:00:02,500\nHello\nworld.\n\n2\n00:00:03,000 --> 00:00:04,000\n2026\n\n";
const std::string expected = "Hello world.\n2026\n";
void require(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
std::string text(const fs::path& path) { const auto bytes = path.u8string(); return {bytes.begin(), bytes.end()}; }
void write(const fs::path& path, const std::string& value) {
    std::ofstream out(path, std::ios::binary); out << value; require(static_cast<bool>(out), "fixture write failed");
}
std::string read(const fs::path& path) { std::ifstream in(path, std::ios::binary); require(static_cast<bool>(in), "read failed"); return {std::istreambuf_iterator<char>(in), {}}; }
std::string convert(const std::string& value) { std::istringstream in(value); std::ostringstream out; transcribe::convert_srt(in, out); return out.str(); }
struct Result { int status; std::string output, error; };
Result run(const std::vector<std::string>& arguments) {
    std::ostringstream out, err; const auto code = transcribe::run_srt2txt(arguments, out, err); return {code, out.str(), err.str()};
}
void test(const std::string& name, const fs::path& work) {
    fs::remove_all(work); fs::create_directories(work);
    const auto source = work / "video.srt", target = work / "video.txt";
    write(source, sample);
    if (name == "numeric_captions") {
        require(convert(sample) == expected, "wrapped or numeric caption changed");
        std::istringstream input(sample);
        const auto summary = transcribe::summarize_srt(input);
        require(summary.text_lines == 3 && summary.last_end_seconds == 4., "wrong subtitle lines or last timestamp");
    }
    else if (name == "styles_entities") require(convert("\xef\xbb\xbf" "1\r\n00:00:00,000 --> 00:00:01,000\r\n<i>caffè</i> &amp; <font color=\"red\">tea</font>\r\n") == "caffè & tea\n", "BOM, CRLF, styles or entities");
    else if (name == "timing") {
        require(convert("100:00:00.000 --> 100:00:01.000\nHello") == "Hello\n", "missing index or long hour");
        require(convert("١\n١:٠٠:٠٠,٠٠٠ --> ١:٠٠:٠١,٠٠٠ position:1\nHello") == "Hello\n", "Unicode timing or trailing setting");
        require(convert("1\r00:00:00,000 --> 00:00:01,000\rHello\r") == "Hello\n", "CR universal newline");
    } else if (name == "empty") require(convert("\n\n") == "", "empty subtitles changed");
    else if (name == "invalid") {
        try { convert("1\nnot timestamps\nhello"); throw std::logic_error("malformed timing accepted"); }
        catch (const std::runtime_error& error) { require(std::string(error.what()) == "Invalid SRT timing in cue 1.", "wrong timing diagnostic"); }
    } else if (name == "stdout") {
        const auto result = run({text(source)});
        require(result.status == 0 && result.output == expected && result.error.empty(), "stdout contract");
    } else if (name == "output") {
        require(transcribe::convert_adjacent_srt(source) && read(target) == expected, "adjacent conversion differs");
        write(target, "keep");
        require(!transcribe::convert_adjacent_srt(source) && read(target) == "keep", "adjacent conversion overwrote TXT");
        write(target, "");
        require(!transcribe::convert_adjacent_srt(source) && fs::file_size(target) == 0, "adjacent conversion replaced empty TXT");
        fs::remove(target);
        require(run({text(source), "-o", text(target)}).status == 0 && read(target) == expected, "create output");
        write(target, "keep"); const auto result = run({text(source), "-o", text(target)});
        require(result.status == 2 && read(target) == "keep" && result.error.starts_with("Error:"), "nonempty output overwritten");
    } else if (name == "invalid_cleanup") {
        write(source, "not SRT"); require(run({text(source), "-o", text(target)}).status == 2 && !fs::exists(target), "partial output survived");
    } else if (name == "streaming") {
        std::istringstream in(sample + "3\ninvalid\nbad cue"); std::ostringstream out;
        try { transcribe::convert_srt(in, out); throw std::logic_error("later malformed cue accepted"); }
        catch (const std::runtime_error& error) { require(std::string(error.what()) == "Invalid SRT timing in cue 3.", "later cue diagnostic"); }
        require(out.str() == expected, "first cues were not emitted before later invalid cue");
    } else if (name == "later_cleanup") {
        write(source, sample + "3\ninvalid\nbad cue"); require(run({text(source), "-o", text(target)}).status == 2 && !fs::exists(target), "incomplete output survived later error");
    } else if (name == "replace_empty") {
        write(target, ""); require(run({text(source), "-o", text(target)}).status == 0 && read(target) == expected, "empty output was not replaced");
    } else if (name == "recursive") {
        fs::remove(source); fs::create_directory(work / "nested");
        write(work / "done.srt", sample); write(work / "done.txt", "keep text");
        write(work / "nested/empty.SRT", sample); write(work / "nested/empty.txt", "");
        write(work / "nested/missing.srt", sample); write(work / "nested/notes.txt", "not subtitles");
        const auto result = run({text(work)});
        require(result.status == 0 && result.output.empty(), "recursive status or stdout");
        require(read(work / "done.txt") == "keep text" && read(work / "nested/empty.txt") == expected && read(work / "nested/missing.txt") == expected && read(work / "nested/notes.txt") == "not subtitles", "recursive skip/replace/discovery");
        require(result.error.find("Skipped:") != std::string::npos && result.error.find("Saved text:") != std::string::npos, "recursive diagnostics");
    } else if (name == "recursive_errors") {
        write(work / "bad.srt", "not SRT");
        require(run({text(work)}).status == 2 && !fs::exists(work / "bad.txt") && read(target) == expected, "recursive did not continue after error");
    } else if (name == "placeholder") {
        write(source, "not SRT"); write(target, "");
        require(run({text(work)}).status == 2 && fs::exists(target) && fs::file_size(target) == 0, "empty placeholder lost");
    } else if (name == "output_override") {
        const auto result = run({text(work), "-o", text(target)});
        require(result.status == 2 && !fs::exists(target) && result.error.find("--output is only supported for a single input file") != std::string::npos, "folder output override accepted");
    } else if (name == "same_input") {
        require(run({text(source), "-o", text(source)}).status == 2 && read(source) == sample, "input overwritten");
    } else if (name == "unicode_paths") {
        const auto unicode = work / fs::path(u8"caffè_日本語_😀.SRT"); write(unicode, sample);
        auto output = unicode; output.replace_extension(".txt");
        require(run({text(work)}).status == 0 && read(output) == expected, "Unicode discovery or output failed");
    } else if (name == "invalid_utf8") {
        for (const auto& bad : {"\xc0\xaf", "\xed\xa0\x80", "\xf4\x90\x80\x80", "\xe2\x82"}) {
            write(source, sample + bad); write(target, ""); const auto result = run({text(source), "-o", text(target)});
            require(result.status == 2 && fs::file_size(target) == 0 && result.error.find("Invalid UTF-8") != std::string::npos, "invalid UTF-8 accepted or placeholder lost");
        }
    } else if (name == "file_errors") {
        require(run({text(work / "missing.srt")}).status == 2, "missing input accepted");
        fs::create_directory(target); require(run({text(source), "-o", text(target)}).status == 2 && fs::is_directory(target), "directory output accepted");
    } else if (name == "arguments") {
        require(run({"--help"}).status == 0 && run({"--help"}).output.find("UTF-8 SRT file") != std::string::npos, "help");
        for (const auto& args : std::vector<std::vector<std::string>>{{}, {"-o"}, {text(source), "--unknown"}, {text(source), text(source)}, {"-o", "--help", text(source)}})
            require(run(args).status == 2, "invalid argument accepted");
        require(run({"--output=" + text(target), text(source)}).status == 0, "output equals option");
        fs::remove(target); require(run({"-o" + text(target), "--", text(source)}).status == 0, "short attached output or --");
    } else if (name == "symlinks") {
        std::error_code error; fs::create_symlink(source, work / "link.srt", error);
        if (!error) {
            fs::create_directory_symlink(work, work / "loop", error);
            require(run({text(work)}).status == 0 && !fs::exists(work / "link.txt"), "followed recursive symlink");
            require(run({text(work / "link.srt")}).output == expected, "explicit symlink input rejected");
        } else std::cout << "SKIP: symlink privilege unavailable\n";
    } else if (name == "long") {
        std::ofstream out(source, std::ios::binary);
        for (int i = 0; i < 100000; ++i) out << "1\n00:00:00,000 --> 00:00:01,000\nhello\n\n";
        out.close(); require(run({text(source), "-o", text(target)}).status == 0 && fs::file_size(target) == 600000, "long conversion changed output");
    } else throw std::runtime_error("unknown case");
    for (const auto& entry : fs::directory_iterator(work)) require(entry.path().extension() != ".tmp", "temporary output survived");
}
} // namespace
int main(int argc, char** argv) {
    if (argc != 3) return 2;
    try { test(argv[1], fs::path(argv[2])); std::cout << argv[1] << ": passed\n"; return 0; }
    catch (const std::exception& error) { std::cerr << argv[1] << ": " << error.what() << '\n'; return 1; }
}
