#include "media_decode.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>
#ifdef __unix__
#include <sys/resource.h>
#endif

namespace {
void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

std::optional<double> optional_number(std::istream& input) {
    std::string value;
    require(static_cast<bool>(input >> value), "missing numeric field");
    return value == "none" ? std::nullopt : std::optional<double>(std::stod(value));
}

transcribe::MediaChunk expected_chunk(std::istream& input) {
    transcribe::MediaChunk expected;
    std::size_t count;
    require(static_cast<bool>(input >> expected.sample_rate >> expected.start_seconds), "window metadata");
    expected.total_seconds = optional_number(input);
    require(static_cast<bool>(input >> count), "window length");
    expected.audio.resize(count);
    for (auto& sample : expected.audio) require(static_cast<bool>(input >> sample), "window sample");
    return expected;
}

void compare(const transcribe::MediaChunk& actual, const transcribe::MediaChunk& expected) {
    require(actual.sample_rate == expected.sample_rate, "window sample rate");
    require(actual.start_seconds == expected.start_seconds, "window start");
    require(actual.total_seconds == expected.total_seconds, "window progress duration");
    require(actual.audio == expected.audio, "window samples");
}

void synthetic(const char* path) {
    std::ifstream input(path);
    double seconds;
    transcribe::MediaTiming timing;
    require(static_cast<bool>(input >> seconds >> timing.origin_seconds), "synthetic header");
    timing.container_duration_seconds = optional_number(input);
    std::size_t frame_count;
    input >> frame_count;
    std::vector<transcribe::AudioFrame> frames(frame_count);
    for (auto& frame : frames) {
        input >> frame.sample_rate;
        frame.time_seconds = optional_number(input);
        std::size_t count;
        input >> count;
        frame.audio.resize(count);
        for (auto& sample : frame.audio) require(static_cast<bool>(input >> sample), "frame sample");
    }
    std::size_t position = 0;
    transcribe::MediaReader reader([&](transcribe::AudioFrame& frame) {
        if (position == frames.size()) return false;
        frame = frames[position++];
        return true;
    }, timing, seconds);
    std::size_t windows;
    require(static_cast<bool>(input >> windows), "window count");
    transcribe::MediaChunk actual;
    for (std::size_t i = 0; i < windows; ++i) {
        const auto expected = expected_chunk(input);
        require(reader.next(actual), "missing window");
        compare(actual, expected);
    }
    require(!reader.next(actual) && !reader.next(actual), "extra window / unstable EOF");
    std::cout << "windows=" << windows << " exact metadata and samples\n";
}

void reference_file(int argc, char** argv) {
    require(argc >= 6, "file reference arguments");
    transcribe::MediaReader reader(argv[2], std::stod(argv[3]));
    std::ifstream manifest(argv[4]);
    require(static_cast<bool>(manifest), "open window manifest");
    transcribe::MediaChunk actual;
    for (int i = 5; i < argc; ++i) {
        transcribe::MediaChunk expected;
        std::size_t samples;
        require(static_cast<bool>(manifest >> expected.sample_rate >> expected.start_seconds), "window metadata");
        expected.total_seconds = optional_number(manifest);
        require(static_cast<bool>(manifest >> samples), "window length");
        expected.audio.resize(samples);
        std::ifstream raw(argv[i], std::ios::binary);
        require(static_cast<bool>(raw.read(reinterpret_cast<char*>(expected.audio.data()),
            static_cast<std::streamsize>(samples * sizeof(float)))), "read expected samples");
        require(raw.peek() == std::char_traits<char>::eof(), "extra oracle samples");
        require(reader.next(actual), "missing reference window");
        compare(actual, expected);
    }
    require(!reader.next(actual), "extra reference window");
    std::cout << "windows=" << argc - 5 << " exact starts, rates, duration and samples\n";
}

template<class Function>
void rejects(Function function) {
    bool rejected = false;
    try { function(); } catch (const std::exception&) { rejected = true; }
    require(rejected, "invalid input accepted");
}

void contracts() {
    using transcribe::MediaTiming;
    using transcribe::media_duration_seconds;
    require(media_duration_seconds(MediaTiming{1, 2, 10, 50}) == 11, "audio end and origin");
    require(media_duration_seconds(MediaTiming{1, {}, 10, 50}) == 10, "unknown audio start");
    require(media_duration_seconds(MediaTiming{0, {}, {}, 12.5}) == 12.5, "container duration fallback");
    require(!media_duration_seconds(MediaTiming{}), "unknown duration");
    const auto infinity = std::numeric_limits<double>::infinity();
    const auto nan = std::numeric_limits<double>::quiet_NaN();
    for (const double invalid : {-1.0, 0.0, infinity, nan}) {
        require(!media_duration_seconds(MediaTiming{0, {}, invalid, 50}), "invalid audio duration fallback");
        require(!media_duration_seconds(MediaTiming{0, {}, {}, invalid}), "invalid container duration");
    }
    for (const double invalid : {-1.0, 0.0, 30.00001, infinity, -infinity, nan}) {
        rejects([&] { transcribe::MediaReader reader([](auto&) { return false; }, {}, invalid); });
    }
    rejects([] { transcribe::MediaReader reader(transcribe::MediaReader::FrameSource{}, {}); });
    for (const int invalid_rate : {0, -1}) {
        rejects([&] {
            transcribe::MediaReader reader([&](auto& frame) {
                frame = transcribe::AudioFrame{{0}, invalid_rate, {}}; return true;
            }, {});
            transcribe::MediaChunk chunk; reader.next(chunk);
        });
    }
    for (const double invalid : {infinity, -infinity, nan}) {
        rejects([&] {
            transcribe::MediaReader reader([&](auto& frame) {
                frame = transcribe::AudioFrame{{0}, 16000, invalid}; return true;
            }, {});
            transcribe::MediaChunk chunk; reader.next(chunk);
        });
    }
    rejects([] {
        transcribe::MediaReader reader([](auto&) { return false; }, {});
        transcribe::MediaChunk chunk; reader.next(chunk);
    });
    // A window pulls exactly the needed frames, never the rest of the stream.
    std::size_t decoded = 0;
    auto lifetime = std::make_shared<int>(0);
    std::weak_ptr<int> weak = lifetime;
    {
        transcribe::MediaReader reader([&, owned = lifetime](auto& frame) {
            if (decoded == 10000) return false;
            ++decoded;
            frame = transcribe::AudioFrame{std::vector<float>(16000, .25F), 16000, {}};
            return true;
        }, {});
        lifetime.reset();
        transcribe::MediaChunk chunk;
        require(reader.next(chunk), "lazy first window");
        require(decoded == 30 && chunk.audio.size() == 480000 && chunk.start_seconds == 0, "read ahead");
    }
    require(weak.expired(), "source ownership not released on early stop");
    std::cout << "duration, validation, 30-second ceiling, lazy read and early-stop contracts passed\n";
}

void write_integer(std::ofstream& output, std::uint32_t value, int bytes) {
    for (int i = 0; i < bytes; ++i) output.put(static_cast<char>((value >> (i * 8)) & 255));
}

void memory_profile(int seconds, const std::filesystem::path& path) {
    const std::uint32_t rate = 16000;
    const auto sample_count = static_cast<std::uint32_t>(seconds) * rate;
    const auto bytes = sample_count * 2;
    {
        std::ofstream output(path, std::ios::binary);
        output.write("RIFF", 4); write_integer(output, bytes + 36, 4); output.write("WAVEfmt ", 8);
        write_integer(output, 16, 4); write_integer(output, 1, 2); write_integer(output, 1, 2);
        write_integer(output, rate, 4); write_integer(output, rate * 2, 4);
        write_integer(output, 2, 2); write_integer(output, 16, 2);
        output.write("data", 4); write_integer(output, bytes, 4);
        // A sparse PCM silence file exercises real demuxing without a large artifact.
        output.seekp(static_cast<std::streamoff>(bytes) - 1, std::ios::cur); output.put(0);
        require(static_cast<bool>(output), "create sparse media");
    }
    std::size_t count = 0, samples = 0;
    {
        transcribe::MediaReader reader(path);
        transcribe::MediaChunk chunk;
        while (reader.next(chunk)) {
            require(chunk.sample_rate == 16000 && chunk.audio.size() <= 480000, "window memory bound");
            require(chunk.start_seconds == static_cast<double>(samples) / rate, "long-media clock");
            require(chunk.total_seconds == seconds, "long-media progress duration");
            require(std::all_of(chunk.audio.begin(), chunk.audio.end(), [](float x) { return x == 0; }), "silence samples");
            samples += chunk.audio.size(); ++count;
        }
    }
    require(samples == sample_count && count == static_cast<std::size_t>((seconds + 29) / 30), "long-media length");
    std::filesystem::remove(path);
    std::cout << "seconds=" << seconds << " windows=" << count << " samples=" << samples << '\n';
#ifdef __unix__
    rusage usage{};
    require(getrusage(RUSAGE_SELF, &usage) == 0, "read peak RSS");
    std::cout << "peak_rss_kib=" << usage.ru_maxrss << '\n';
#else
    std::cout << "peak_rss_kib=unavailable\n";
#endif
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 1) contracts();
        else if (argc == 3 && std::string(argv[1]) == "--synthetic") synthetic(argv[2]);
        else if (std::string(argv[1]) == "--file") reference_file(argc, argv);
        else if (argc == 4 && std::string(argv[1]) == "--memory") memory_profile(std::stoi(argv[2]), argv[3]);
        else throw std::runtime_error("invalid test arguments");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
