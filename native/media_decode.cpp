#include "media_decode.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/error.h>
#include <libavutil/log.h>
#include <libavutil/parseutils.h>
#include <libavutil/samplefmt.h>
}

#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <type_traits>

namespace transcribe {
namespace {

// FFmpeg has one process-wide log callback. Retain stderr and copy only errors
// from this synchronous decoder call (the waveform and transcription run concurrently).
struct DecoderLog {
    const AVCodecContext* codec = nullptr;
    std::array<char, 512> reason{};
};
thread_local DecoderLog* capturing = nullptr;

void capture_decoder_log(void* context, int level, const char* format, va_list args) {
    if (capturing && context == capturing->codec && level <= AV_LOG_ERROR) {
        va_list copy;
        va_copy(copy, args);
        std::vsnprintf(capturing->reason.data(), capturing->reason.size(), format, copy);
        va_end(copy);
    }
    av_log_default_callback(context, level, format, args);
}

struct CaptureDecoderLog {
    DecoderLog* previous;
    explicit CaptureDecoderLog(DecoderLog& log) : previous(capturing) {
        capturing = &log;
    }
    ~CaptureDecoderLog() { capturing = previous; }
};

void check(int result, const char* operation) {
    if (result < 0) {
        char message[AV_ERROR_MAX_STRING_SIZE]{};
        av_strerror(result, message, sizeof(message));
        throw std::runtime_error(std::string(operation) + ": " + message);
    }
}

double timestamp_seconds(std::int64_t timestamp, AVRational base) {
    // Multiply the integer numerator before division, as PyAV's Fraction does.
    return static_cast<double>(timestamp) * base.num / base.den;
}

void validate_chunk_seconds(double seconds) {
    if (!std::isfinite(seconds) || seconds <= 0 || seconds > 30) {
        throw std::invalid_argument("chunk_seconds must be greater than 0 and at most 30");
    }
}

template<class T>
T pairwise_sum(const auto& sample, std::size_t first, std::size_t count) {
    // NumPy 2.2.6 loops_utils.h.src reduction order, adapted to a sample accessor.
    // Copyright NumPy Developers; see third-party/NUMPY-LICENSE.txt.
    if (count < 8) {
        T sum = -0.0;
        for (std::size_t channel = 0; channel < count; ++channel) sum += static_cast<T>(sample(first + channel));
        return sum;
    }
    if (count <= 128) {
        std::array<T, 8> lanes;
        for (std::size_t lane = 0; lane < lanes.size(); ++lane) lanes[lane] = static_cast<T>(sample(first + lane));
        std::size_t channel = 8;
        for (; channel < count - count % 8; channel += 8) {
            for (std::size_t lane = 0; lane < lanes.size(); ++lane) {
                lanes[lane] += static_cast<T>(sample(first + channel + lane));
            }
        }
        T sum = ((lanes[0] + lanes[1]) + (lanes[2] + lanes[3])) +
                ((lanes[4] + lanes[5]) + (lanes[6] + lanes[7]));
        for (; channel < count; ++channel) sum += sample(first + channel);
        return sum;
    }
    const auto half = (count / 2) - (count / 2) % 8;
    return pairwise_sum<T>(sample, first, half) + pairwise_sum<T>(sample, first + half, count - half);
}

template<class T>
std::vector<float> normalize(const AVFrame& frame, bool planar) {
    const auto channels = static_cast<std::size_t>(frame.ch_layout.nb_channels);
    const auto count = static_cast<std::size_t>(frame.nb_samples);
    if (count > std::numeric_limits<std::size_t>::max() / channels / sizeof(T)) {
        throw std::runtime_error("Audio frame size overflow");
    }
    std::vector<float> output(count);
    // NumPy means accumulate integers/doubles in double and float32 in float32.
    using Accumulator = std::conditional_t<std::is_same_v<T, float>, float, double>;
    for (std::size_t i = 0; i < count; ++i) {
        const auto channel_sample = [&](std::size_t channel) -> T {
            const auto* data = frame.extended_data[planar ? channel : 0];
            if (!data) throw std::runtime_error("Missing audio sample plane");
            T sample;
            const auto offset = planar ? i : i * channels + channel;
            std::memcpy(&sample, data + offset * sizeof(T), sizeof(T));
            return sample;
        };
        float sample;
        if (channels == 1) {
            // v2 flattens mono without a mean: preserve signed zero and avoid
            // int64 -> double -> float32 double rounding at integer midpoints.
            sample = static_cast<float>(channel_sample(0));
        } else {
            Accumulator sum = 0;
            // Packed channels form the contiguous reduction axis. A one-sample
            // planar array has that same axis; other planar frames accumulate
            // channel planes sequentially while NumPy iterates across samples.
            if (!planar || count == 1) sum += pairwise_sum<Accumulator>(channel_sample, 0, channels);
            else {
                for (std::size_t channel = 0; channel < channels; ++channel) {
                    sum += static_cast<Accumulator>(channel_sample(channel));
                }
            }
            sample = static_cast<float>(sum / static_cast<Accumulator>(channels));
        }
        if constexpr (std::is_integral_v<T>) {
            if constexpr (std::is_unsigned_v<T>) {
                sample = (sample - 128.0F) / 128.0F;
            } else {
                sample /= std::ldexp(1.0F, std::numeric_limits<T>::digits);
            }
        }
        // std::clamp also preserves NaN for the later sanitation stage.
        output[i] = std::clamp(sample, -1.0F, 1.0F);
    }
    return output;
}

} // namespace

std::vector<float> decode_audio_frame(const AVFrame& frame) {
    if (frame.nb_samples < 0) throw std::runtime_error("Invalid audio sample count");
    if (frame.nb_samples == 0) return {};
    if (frame.ch_layout.nb_channels <= 0 || !frame.extended_data) {
        throw std::runtime_error("Invalid audio channel layout");
    }
    const auto format = static_cast<AVSampleFormat>(frame.format);
    const bool planar = av_sample_fmt_is_planar(format) != 0;
    switch (av_get_packed_sample_fmt(format)) {
    case AV_SAMPLE_FMT_U8: return normalize<std::uint8_t>(frame, planar);
    case AV_SAMPLE_FMT_S16: return normalize<std::int16_t>(frame, planar);
    case AV_SAMPLE_FMT_S32: return normalize<std::int32_t>(frame, planar);
    case AV_SAMPLE_FMT_S64: return normalize<std::int64_t>(frame, planar);
    case AV_SAMPLE_FMT_FLT: return normalize<float>(frame, planar);
    case AV_SAMPLE_FMT_DBL: return normalize<double>(frame, planar);
    default: throw std::runtime_error("Unsupported audio sample format");
    }
}

struct AudioReader::Impl {
    AVFormatContext* format = nullptr;
    AVCodecContext* codec = nullptr;
    AVPacket* packet = nullptr;
    AVFrame* frame = nullptr;
    int stream_index = -1;
    bool draining = false;
    bool finished = false;
    bool decoded = false;

    DecoderLog log;
    std::int64_t packet_offset = -1, packet_pts = AV_NOPTS_VALUE;
    int packet_size = 0;
    unsigned invalid_run = 0;
    std::string last_invalid;
    Warning warning;
    Notice notice;
    bool short_aac_start_rejected = false;
    bool rejection_warned = false;
    bool damage_reported = false;
    std::optional<double> expected_end, decoded_end;

    std::string packet_error(const char* operation, int code) const {
        char message[AV_ERROR_MAX_STRING_SIZE]{};
        av_strerror(code, message, sizeof(message));
        std::ostringstream out;
        out << operation << ": " << message << " (format " << format->iformat->name << ", codec "
            << avcodec_get_name(codec->codec_id) << ", stream " << stream_index;
        if (packet_offset >= 0) out << ", byte " << packet_offset;
        out << ", " << packet_size << " bytes";
        if (packet_pts != AV_NOPTS_VALUE)
            out << ", PTS " << timestamp_seconds(packet_pts, format->streams[stream_index]->time_base) << " s";
        out << ")";
        std::string detail(log.reason.data());
        if (!detail.empty()) {
            detail.erase(detail.find_last_not_of("\r\n ") + 1);
            out << ": " << detail;
        }
        return out.str();
    }

    void report_damage() {
        if (warning && !damage_reported) {
            damage_reported = true;
            warning("FFmpeg flagged damaged audio. Continuing with decodable samples.");
        }
    }

    void warn_rejection() {
        if (warning && !rejection_warned) {
            rejection_warned = true;
            warning("Skipping a rejected audio packet. " + last_invalid);
        }
    }

    ~Impl() {
        av_frame_free(&frame);
        av_packet_free(&packet);
        avcodec_free_context(&codec);
        avformat_close_input(&format);
    }
};

AudioReader::AudioReader(const std::filesystem::path& path, Warning warning, Notice notice) : impl_(std::make_unique<Impl>()) {
    static const bool installed = [] { av_log_set_callback(capture_decoder_log); return true; }();
    (void)installed;
    auto& state = *impl_;
    state.warning = std::move(warning);
    state.notice = std::move(notice);
    const auto utf8 = path.u8string();
    const std::string filename(utf8.begin(), utf8.end());
    check(avformat_open_input(&state.format, filename.c_str(), nullptr, nullptr), "Open media");
    check(avformat_find_stream_info(state.format, nullptr), "Read media streams");
    for (unsigned i = 0; i < state.format->nb_streams; ++i) {
        if (state.format->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
            state.stream_index = static_cast<int>(i);
            break;
        }
    }
    if (state.stream_index < 0) throw std::runtime_error("No decodable audio stream found");
    const auto* stream = state.format->streams[state.stream_index];
    // A longer video track can legitimately outlast the first audio stream.
    if (state.warning) {
        if (stream->duration != AV_NOPTS_VALUE || state.format->nb_streams == 1)
            state.expected_end = duration_seconds();
        // Matroska often stores the track end as a tag instead of AVStream duration.
        // Use it only for diagnostics, never for a seek, allocation or resume point.
        if (stream->duration == AV_NOPTS_VALUE && std::string_view(state.format->iformat->name) == "matroska,webm") {
            const auto* tag = av_dict_get(stream->metadata, "DURATION", nullptr, 0);
            std::int64_t micros = 0;
            if (tag && av_parse_time(&micros, tag->value, 1) == 0 && micros > 0)
                state.expected_end = static_cast<double>(micros) / AV_TIME_BASE - origin_seconds();
        }
    }
    const auto* parameters = stream->codecpar;
    const auto* decoder = avcodec_find_decoder(parameters->codec_id);
    if (!decoder) throw std::runtime_error("No decoder for " + std::string(avcodec_get_name(parameters->codec_id)) +
                                           " in " + state.format->iformat->name + " (stream " + std::to_string(state.stream_index) + ")");
    state.codec = avcodec_alloc_context3(decoder);
    state.packet = av_packet_alloc();
    state.frame = av_frame_alloc();
    if (!state.codec || !state.packet || !state.frame) throw std::bad_alloc();
    check(avcodec_parameters_to_context(state.codec, parameters), "Copy audio parameters");
    state.log.codec = state.codec;
    state.codec->pkt_timebase = state.format->streams[state.stream_index]->time_base;
    check(avcodec_open2(state.codec, decoder, nullptr), "Open audio decoder");
}

AudioReader::~AudioReader() = default;

std::string AudioReader::source_description() const {
    const auto& state = *impl_;
    const auto* params = state.format->streams[state.stream_index]->codecpar;
    std::string_view format = state.format->iformat->name;
    if (format == "mov,mp4,m4a,3gp,3g2,mj2") format = "MP4 / QuickTime";
    else if (format == "matroska,webm") format = "Matroska / WebM";
    else if (format == "aac") format = "ADTS";
    else if (format == "loas") format = "LOAS";
    const auto codec_id = params->codec_id;
    std::ostringstream out;
    const char* codec_name = codec_id == AV_CODEC_ID_AAC || codec_id == AV_CODEC_ID_AAC_LATM ?
        "AAC" : avcodec_get_name(codec_id);
    out << format << " · " << codec_name;
    if (const char* profile = avcodec_profile_name(codec_id, state.codec->profile)) out << " " << profile;
    const auto& layout = state.codec->ch_layout;
    if (layout.nb_channels > 0) {
        out << " · " << layout.nb_channels << (layout.nb_channels == 1 ? " channel" : " channels");
        if (layout.order != AV_CHANNEL_ORDER_UNSPEC) {
            char name[96]{};
            const int size = av_channel_layout_describe(&layout, name, sizeof(name));
            if (size >= 0 && static_cast<size_t>(size) < sizeof(name)) out << " (" << name << ")";
        }
    }
    if (state.codec->sample_rate > 0) out << " · " << state.codec->sample_rate << " Hz";
    const int bits = params->bits_per_raw_sample > 0 ? params->bits_per_raw_sample : av_get_exact_bits_per_sample(codec_id);
    if (bits > 0) out << " · " << bits << "-bit";
    if (params->bit_rate > 0) out << " · " << params->bit_rate / 1000 << " kb/s";
    return out.str();
}

double AudioReader::origin_seconds() const {
    const auto start = impl_->format->start_time;
    return start == AV_NOPTS_VALUE ? 0 : static_cast<double>(start) / AV_TIME_BASE;
}

std::optional<double> media_duration_seconds(const MediaTiming& timing) {
    std::optional<double> duration;
    if (timing.audio_duration_seconds) {
        const double start = timing.audio_start_seconds.value_or(timing.origin_seconds);
        duration = start - timing.origin_seconds + *timing.audio_duration_seconds;
    } else duration = timing.container_duration_seconds;
    if (duration && std::isfinite(*duration) && *duration > 0) return duration;
    return std::nullopt;
}

std::optional<double> AudioReader::duration_seconds() const {
    MediaTiming timing;
    timing.origin_seconds = origin_seconds();
    const auto* stream = impl_->format->streams[impl_->stream_index];
    if (stream->duration != AV_NOPTS_VALUE) {
        timing.audio_duration_seconds = timestamp_seconds(stream->duration, stream->time_base);
        if (stream->start_time != AV_NOPTS_VALUE) {
            timing.audio_start_seconds = timestamp_seconds(stream->start_time, stream->time_base);
        }
    }
    if (impl_->format->duration != AV_NOPTS_VALUE) {
        timing.container_duration_seconds = static_cast<double>(impl_->format->duration) / AV_TIME_BASE;
    }
    return media_duration_seconds(timing);
}

bool AudioReader::next(AudioFrame& output) {
    auto& state = *impl_;
    if (state.finished) return false;
    CaptureDecoderLog capture(state.log);
    while (true) {
        const int received = avcodec_receive_frame(state.codec, state.frame);
        if (received >= 0) {
            // Unref even if conversion or the caller's allocation fails.
            struct FrameRelease {
                AVFrame* frame;
                ~FrameRelease() { av_frame_unref(frame); }
            } release{state.frame};
            const bool damaged = (state.frame->flags & AV_FRAME_FLAG_CORRUPT) || state.frame->decode_error_flags;
            if (damaged) state.report_damage();
            auto audio = decode_audio_frame(*state.frame);
            if (audio.empty()) continue;
            if (state.frame->sample_rate <= 0) throw std::runtime_error("Invalid audio sample rate");
            output.audio = std::move(audio);
            output.sample_rate = state.frame->sample_rate;
            output.time_seconds.reset();
            if (state.frame->pts != AV_NOPTS_VALUE) {
                output.time_seconds = timestamp_seconds(state.frame->pts,
                    state.format->streams[state.stream_index]->time_base);
            }
            if (state.expected_end && output.time_seconds) {
                const double end = *output.time_seconds - origin_seconds() +
                    static_cast<double>(output.audio.size()) / output.sample_rate;
                state.decoded_end = std::max(state.decoded_end.value_or(end), end);
            }
            if (state.short_aac_start_rejected) {
                state.short_aac_start_rejected = false;
                if (!damaged && state.notice)
                    state.notice("Skipped a short, invalid AAC packet at the start. Audio decoding resumed.");
                else state.warn_rejection();
            }
            state.decoded = true;
            state.invalid_run = 0;
            return true;
        }
        if (received == AVERROR_EOF) {
            state.finished = true;
            if (state.expected_end && state.decoded_end &&
                *state.expected_end - *state.decoded_end > std::max(2., .01 * *state.expected_end))
                state.warning("Audio ended before its declared duration. Check the file or its metadata.");
            if (!state.decoded && !state.last_invalid.empty()) throw std::runtime_error(state.last_invalid);
            if (!state.decoded) throw std::runtime_error("No decodable audio stream found");
            return false;
        }
        if (received != AVERROR(EAGAIN)) throw std::runtime_error(state.packet_error("Decode audio frame", received));
        if (state.draining) throw std::runtime_error("Audio decoder requested input after drain");

        int read;
        do {
            av_packet_unref(state.packet);
            read = av_read_frame(state.format, state.packet);
        } while (read >= 0 && state.packet->stream_index != state.stream_index);
        if (read == AVERROR_EOF) {
            if (state.format->pb && state.format->pb->error < 0 && state.format->pb->error != AVERROR_EOF)
                check(state.format->pb->error, "Read media");
            check(avcodec_send_packet(state.codec, nullptr), "Drain audio decoder");
            state.draining = true;
        } else {
            check(read, "Read media packet");
            if (state.packet->flags & AV_PKT_FLAG_CORRUPT) state.report_damage();
            state.packet_offset = state.packet->pos;
            state.packet_pts = state.packet->pts;
            state.packet_size = state.packet->size;
            state.log.reason.front() = 0;
            const int sent = avcodec_send_packet(state.codec, state.packet);
            av_packet_unref(state.packet);
            // receive_frame already requested input, so send cannot return EAGAIN.
            if (sent == AVERROR_INVALIDDATA) {
                state.last_invalid = state.packet_error("Submit audio packet", sent);
                // A damaged packet at the start must not hide valid speech after it.
                // Bound recovery so a bad file fails during the early probe.
                if (++state.invalid_run >= 8)
                    throw std::runtime_error("8 consecutive rejected audio packets. " + state.last_invalid);
                // A raw ADTS packet this short carries at most two payload bytes.
                // Defer this exact startup case until a clean frame confirms recovery.
                state.short_aac_start_rejected = !state.decoded && state.invalid_run == 1 &&
                    state.packet_offset == 0 && state.packet_size == 9 && state.codec->codec_id == AV_CODEC_ID_AAC &&
                    std::string_view(state.format->iformat->name) == "aac";
                if (!state.short_aac_start_rejected) state.warn_rejection();
            } else if (sent < 0) throw std::runtime_error(state.packet_error("Submit audio packet", sent));
        }
    }
}

namespace {
// Search at most the last five seconds for a quiet 100 ms interval. Make
// the decision in source samples so it is independent of codec packet sizes.
std::size_t choose_cut(const std::vector<float>& audio, std::size_t latest, int rate) {
    const auto block = std::max<std::size_t>(1, rate / 10);
    const auto search = std::min(latest / 2, static_cast<std::size_t>(rate) * 5);
    const auto blocks = search / block;
    if (blocks < 2) return latest;

    std::vector<double> energies(blocks);
    double total = 0;
    for (std::size_t i = 0; i < blocks; ++i) {
        const auto end = latest - i * block;
        for (auto j = end - block; j < end; ++j) {
            const double sample = audio[j];
            energies[i] += sample * sample;
        }
        total += energies[i];
    }
    // Prefer the latest qualifying pause. Seeking an even quieter pause
    // earlier in the window needlessly increases the number of Whisper calls.
    const double threshold = 0.1 * (total / blocks);
    for (std::size_t i = 0; i < blocks; ++i)
        if (energies[i] < threshold) return latest - i * block - block / 2;
    return latest;
}
} // namespace

struct MediaReader::Impl {
    std::unique_ptr<AudioReader> reader;
    FrameSource source;
    double origin = 0;
    std::optional<double> duration;
    double chunk_seconds = 30;
    AudioFrame frame;
    std::vector<float> buffer;
    std::size_t used = 0;
    std::size_t position = 0;
    int sample_rate = 0;
    std::size_t max_window = 0;
    std::size_t reserve = 0;
    struct Span { std::size_t samples; double start; };
    std::deque<Span> spans;
    double frame_start = 0;
    double next_time = 0;
    bool have_frame = false;
    bool reconfigure = false;
    bool eof = false;
    bool decoded = false;

    void emit(MediaChunk& output) {
        const auto count = used <= max_window ? used :
            choose_cut(buffer, std::min(max_window, used - reserve), sample_rate);
        output.audio.assign(buffer.begin(), buffer.begin() + count);
        output.sample_rate = sample_rate;
        output.start_seconds = spans.front().start;
        output.total_seconds = duration;
        used -= count;
        if (used) std::move(buffer.begin() + count, buffer.begin() + count + used, buffer.begin());

        // Preserve the actual frame clock at every new boundary, including
        // small codec timestamp rounding differences within a continuous run.
        auto consumed = count;
        while (consumed && consumed >= spans.front().samples) {
            consumed -= spans.front().samples;
            spans.pop_front();
        }
        if (consumed) {
            spans.front().samples -= consumed;
            spans.front().start += static_cast<double>(consumed) / sample_rate;
        }
    }
};

MediaReader::MediaReader(const std::filesystem::path& path, double chunk_seconds,
                         AudioReader::Warning warning, AudioReader::Notice notice)
    : impl_(std::make_unique<Impl>()) {
    validate_chunk_seconds(chunk_seconds);
    auto& state = *impl_;
    state.chunk_seconds = chunk_seconds;
    state.reader = std::make_unique<AudioReader>(path, std::move(warning), std::move(notice));
    state.origin = state.reader->origin_seconds();
    state.duration = state.reader->duration_seconds();
    state.source = [reader = state.reader.get()](AudioFrame& frame) { return reader->next(frame); };
}

MediaReader::MediaReader(FrameSource source, MediaTiming timing, double chunk_seconds)
    : impl_(std::make_unique<Impl>()) {
    validate_chunk_seconds(chunk_seconds);
    if (!source) throw std::invalid_argument("Missing decoded frame source");
    impl_->source = std::move(source);
    impl_->origin = timing.origin_seconds;
    impl_->duration = media_duration_seconds(timing);
    impl_->chunk_seconds = chunk_seconds;
}

MediaReader::~MediaReader() = default;

bool MediaReader::next(MediaChunk& output) {
    auto& state = *impl_;
    while (true) {
        if (state.have_frame) {
            if (state.reconfigure) {
                if (state.used) {
                    state.emit(output);
                    return true;
                }
                state.max_window = std::max<std::size_t>(1,
                    static_cast<std::size_t>(state.frame.sample_rate * state.chunk_seconds));
                state.reserve = std::min<std::size_t>(state.frame.sample_rate, state.max_window / 4);
                std::vector<float>(state.max_window + state.reserve).swap(state.buffer);
                state.sample_rate = state.frame.sample_rate;
                state.reconfigure = false;
            }
            if (state.position == state.frame.audio.size()) {
                state.next_time = state.frame_start +
                    static_cast<double>(state.frame.audio.size()) / state.sample_rate;
                state.have_frame = false;
                state.decoded = true;
                continue;
            }
            const auto count = std::min(state.buffer.size() - state.used,
                state.frame.audio.size() - state.position);
            state.spans.push_back({count, state.frame_start +
                static_cast<double>(state.position) / state.sample_rate});
            std::copy_n(state.frame.audio.begin() + static_cast<std::ptrdiff_t>(state.position), count,
                state.buffer.begin() + static_cast<std::ptrdiff_t>(state.used));
            state.used += count;
            state.position += count;
            if (state.used == state.buffer.size()) {
                state.emit(output);
                return true;
            }
        } else if (state.eof) {
            if (state.used) {
                state.emit(output);
                return true;
            }
            if (!state.decoded) throw std::runtime_error("No decodable audio stream found");
            return false;
        } else {
            if (!state.source(state.frame)) {
                state.eof = true;
                continue;
            }
            if (state.frame.audio.empty()) continue;
            const int rate = state.frame.sample_rate;
            if (rate <= 0) throw std::runtime_error("Invalid audio sample rate");
            state.frame_start = state.frame.time_seconds ? *state.frame.time_seconds - state.origin : state.next_time;
            if (!std::isfinite(state.frame_start)) throw std::runtime_error("Invalid audio frame timestamp");
            state.reconfigure = rate != state.sample_rate ||
                std::abs(state.frame_start - state.next_time) > std::max(0.01, 1.0 / rate);
            state.position = 0;
            state.have_frame = true;
        }
    }
}

} // namespace transcribe
