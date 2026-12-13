#include "media_decode.hpp"

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/samplefmt.h>
}

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

template<class T>
void normalization(AVSampleFormat format, const std::vector<std::vector<T>>& planes,
                   int channels, const std::vector<float>& expected) {
    AVFrame frame{};
    frame.format = format;
    frame.ch_layout.nb_channels = channels;
    frame.nb_samples = static_cast<int>(expected.size());
    std::vector<std::uint8_t*> data;
    for (const auto& plane : planes) {
        data.push_back(reinterpret_cast<std::uint8_t*>(const_cast<T*>(plane.data())));
    }
    frame.extended_data = data.data();
    const auto actual = transcribe::decode_audio_frame(frame);
    require(actual.size() == expected.size(), "normalized length");
    for (std::size_t i = 0; i < actual.size(); ++i) {
        require((std::isnan(expected[i]) && std::isnan(actual[i])) || actual[i] == expected[i],
                std::string(av_get_sample_fmt_name(format)) + " normalized sample " + std::to_string(i));
        if (expected[i] == 0) require(std::signbit(actual[i]) == std::signbit(expected[i]), "zero sign");
    }
}

void unit_tests() {
    // Frozen NumPy 2.2.6 means distinguish contiguous channel reduction from
    // planar reduction across 64-sample planes. Cancellation makes order visible.
    const std::vector<float> cancellation{1e8F, -1e8F, 1, 1, -1e8F, 1e8F, 1, 1};
    normalization<float>(AV_SAMPLE_FMT_FLT, {cancellation}, 8, {0.5F});
    std::vector<std::vector<float>> planar;
    for (const auto value : cancellation) planar.emplace_back(64, value);
    normalization<float>(AV_SAMPLE_FMT_FLTP, planar, 8, std::vector<float>(64, 0.25F));
    for (auto& plane : planar) plane.resize(1);
    normalization<float>(AV_SAMPLE_FMT_FLTP, planar, 8, {0.5F});
    // Exercise both the eight-lane block and the recursive (>128) reduction.
    for (const auto channels : {16, 128, 256}) {
        std::vector<float> packed;
        for (int channel = 0; channel < channels; ++channel) packed.push_back(cancellation[channel % 8]);
        normalization<float>(AV_SAMPLE_FMT_FLT, {packed}, channels, {0.5F});
    }
    normalization<float>(AV_SAMPLE_FMT_FLT, {{1e8F, -1e8F, 1, 1, -1e8F, 1e8F, 1}}, 7, {1.0F / 7});
    normalization<float>(AV_SAMPLE_FMT_FLT, {{1e8F, -1e8F, 1, 1, -1e8F, 1e8F, 1, 1, .5F, .5F}}, 10, {.5F});
    std::vector<float> unbalanced;
    for (int channel = 0; channel < 128; ++channel) unbalanced.push_back(cancellation[channel % 8]);
    unbalanced.push_back(.5F);
    normalization<float>(AV_SAMPLE_FMT_FLT, {unbalanced}, 129, {.5F});
    normalization<double>(AV_SAMPLE_FMT_DBL, {{1e17, -1e17, 1, 1, -1e17, 1e17, 1, 1}}, 8, {0.5F});
    std::vector<std::vector<double>> double_planar;
    for (const double value : {1e17, -1e17, 1.0, 1.0, -1e17, 1e17, 1.0, 1.0}) {
        double_planar.emplace_back(64, value);
    }
    normalization<double>(AV_SAMPLE_FMT_DBLP, double_planar, 8, std::vector<float>(64, 0.25F));
    normalization<std::int64_t>(AV_SAMPLE_FMT_S64,
        {{100000000000000000LL, -100000000000000000LL, 1, 1,
          -100000000000000000LL, 100000000000000000LL, 1, 1}}, 8, {std::ldexp(0.5F, -63)});
    normalization<std::int64_t>(AV_SAMPLE_FMT_S64,
        {{(INT64_C(1) << 62) + (INT64_C(1) << 38) + 1}}, 1, {std::nextafter(0.5F, 1.0F)});
    normalization<float>(AV_SAMPLE_FMT_FLT, {{-0.0F}}, 1, {-0.0F});
    normalization<std::uint8_t>(AV_SAMPLE_FMT_U8, {{0, 128, 255}}, 1, {-1, 0, 127.0F / 128});
    normalization<std::uint8_t>(AV_SAMPLE_FMT_U8P, {{0, 255}, {255, 0}}, 2, {-1.0F / 256, -1.0F / 256});
    normalization<std::int16_t>(AV_SAMPLE_FMT_S16, {{32767, -32768, -32768, 32767}}, 2,
                                {-1.0F / 65536, -1.0F / 65536});
    normalization<std::int16_t>(AV_SAMPLE_FMT_S16P, {{0, 32767}, {0, 32767}}, 2,
                                {0, 32767.0F / 32768});
    normalization<std::int32_t>(AV_SAMPLE_FMT_S32, {{INT32_MIN, 0, INT32_MAX}}, 1, {-1, 0, 1});
    normalization<std::int32_t>(AV_SAMPLE_FMT_S32P, {{INT32_MIN, INT32_MAX}, {INT32_MIN, INT32_MAX}}, 2,
                                {-1, 1});
    normalization<std::int64_t>(AV_SAMPLE_FMT_S64, {{INT64_MIN, 0, INT64_MAX}}, 1, {-1, 0, 1});
    normalization<std::int64_t>(AV_SAMPLE_FMT_S64P, {{INT64_MIN}, {INT64_MAX}}, 2, {0});
    normalization<float>(AV_SAMPLE_FMT_FLT, {{1.3F, -1.6F, 0.25F}}, 1, {1, -1, 0.25F});
    normalization<float>(AV_SAMPLE_FMT_FLTP, {{0.5F, 2}, {-0.25F, 0}}, 2, {0.125F, 1});
    normalization<double>(AV_SAMPLE_FMT_DBL, {{2, -2, 0.1}}, 1, {1, -1, 0.1F});
    normalization<double>(AV_SAMPLE_FMT_DBLP, {{0.5, 2}, {-0.25, 0}}, 2, {0.125F, 1});
    normalization<float>(AV_SAMPLE_FMT_FLT, {{std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity()}}, 1,
        {std::numeric_limits<float>::quiet_NaN(), 1, -1});
    // More than AV_NUM_DATA_POINTERS channels requires extended_data.
    normalization<std::int16_t>(AV_SAMPLE_FMT_S16P, std::vector<std::vector<std::int16_t>>(10, {16384}),
                                10, {0.5F});
    AVFrame empty{};
    require(transcribe::decode_audio_frame(empty).empty(), "empty frame");
    empty.nb_samples = 1;
    try { transcribe::decode_audio_frame(empty); }
    catch (const std::runtime_error&) { return; }
    throw std::runtime_error("invalid layout accepted");
}

void file_test(int argc, char** argv) {
    require(argc >= 5, "file test requires media, frame manifest, and raw waveforms");
    std::ifstream manifest(argv[3]);
    require(static_cast<bool>(manifest), "open frame manifest");
    std::vector<float> expected;
    for (int i = 4; i < argc; ++i) {
        std::ifstream input(argv[i], std::ios::binary);
        require(static_cast<bool>(input), "open expected waveform");
        float sample;
        while (input.read(reinterpret_cast<char*>(&sample), sizeof(sample))) expected.push_back(sample);
        require(input.eof() && input.gcount() == 0, "truncated expected waveform");
    }
    transcribe::AudioReader reader(argv[2]);
    transcribe::AudioFrame frame;
    std::size_t offset = 0, frames = 0;
    double square_error = 0, maximum_error = 0;
    while (reader.next(frame)) {
        std::size_t samples;
        int rate;
        require(static_cast<bool>(manifest >> samples >> rate), "unexpected decoded frame");
        require(samples == frame.audio.size(), "frame length at " + std::to_string(frames));
        require(rate == frame.sample_rate, "frame rate");
        require(offset + samples <= expected.size(), "extra decoded samples");
        for (const auto sample : frame.audio) {
            const double error = std::abs(static_cast<double>(sample) - expected[offset++]);
            require(std::isfinite(error), "non-finite sample error");
            maximum_error = std::max(maximum_error, error);
            square_error += error * error;
        }
        ++frames;
    }
    std::size_t extra;
    require(!(manifest >> extra), "missing decoded frame");
    require(offset == expected.size() && offset > 0, "total decoded sample count");
    const double rms_error = std::sqrt(square_error / static_cast<double>(offset));
    require(maximum_error <= 1e-6 && rms_error <= 1e-7, "reference sample bounds");
    require(!reader.next(frame), "EOF must be stable");
    std::cout << "frames=" << frames << " samples=" << offset << " max_error=" << maximum_error
              << " rms_error=" << rms_error << '\n';
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 1) unit_tests();
        else if (std::string(argv[1]) == "--file") file_test(argc, argv);
        else if (argc == 3 && std::string(argv[1]) == "--reject") {
            try {
                transcribe::AudioReader reader(argv[2]);
                transcribe::AudioFrame frame;
                while (reader.next(frame)) {}
            } catch (const std::runtime_error& error) {
                std::cout << "rejected: " << error.what() << '\n';
                return 0;
            }
            throw std::runtime_error("invalid media accepted");
        } else throw std::runtime_error("unknown test arguments");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
