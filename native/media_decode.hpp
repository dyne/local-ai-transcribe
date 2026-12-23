#pragma once

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <vector>
#include <string>
#include <string_view>

struct AVFrame;

namespace transcribe {

// Channel mean, float32 conversion, integer normalization and clipping, in v2 order.
std::vector<float> decode_audio_frame(const AVFrame& frame);

struct AudioFrame {
    std::vector<float> audio;
    int sample_rate = 0;
    std::optional<double> time_seconds;
};

struct MediaTiming {
    double origin_seconds = 0;
    std::optional<double> audio_start_seconds;
    std::optional<double> audio_duration_seconds;
    std::optional<double> container_duration_seconds;
};

std::optional<double> media_duration_seconds(const MediaTiming& timing);

// Owns one demuxer, decoder, packet and frame. next() never reads the whole file.
class AudioReader {
public:
    using Warning = std::function<void(std::string_view)>;
    using Notice = std::function<void(std::string_view)>;
    explicit AudioReader(const std::filesystem::path& path, Warning warning = {}, Notice notice = {});
    ~AudioReader();
    AudioReader(const AudioReader&) = delete;
    AudioReader& operator=(const AudioReader&) = delete;
    bool next(AudioFrame& output);
    std::string source_description() const;
    double origin_seconds() const;
    std::optional<double> duration_seconds() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

struct MediaChunk {
    std::vector<float> audio;
    int sample_rate = 0;
    double start_seconds = 0;
    std::optional<double> total_seconds;
};

// Lazy windows on the original media clock. Owns one decoded frame and at most
// chunk_seconds plus one second of lookahead in buffered mono audio; callers own each returned window.
class MediaReader {
public:
    using FrameSource = std::function<bool(AudioFrame&)>;
    explicit MediaReader(const std::filesystem::path& path, double chunk_seconds = 30,
                         AudioReader::Warning warning = {}, AudioReader::Notice notice = {});
    // Adapter seam for decoded streams, including timestamp/rate transitions.
    MediaReader(FrameSource source, MediaTiming timing, double chunk_seconds = 30);
    ~MediaReader();
    MediaReader(const MediaReader&) = delete;
    MediaReader& operator=(const MediaReader&) = delete;
    bool next(MediaChunk& output);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace transcribe
