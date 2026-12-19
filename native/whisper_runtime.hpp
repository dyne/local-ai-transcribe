#pragma once
#include "transcript.hpp"
#include <memory>
#include <span>

namespace transcribe {
inline constexpr std::size_t whisper_window_samples = 30 * 16000;
// v1.9.6's mel frame count and decode loop require >10 frames. 120 ms
// produces 11 original mel frames; the 201-sample OpenVINO minimum does not.
inline constexpr std::size_t whisper_minimum_samples = 1920;
inline constexpr std::size_t whisper_max_segments = 4096;
inline constexpr std::size_t whisper_max_text_bytes = 1024 * 1024;
struct WhisperSegment {
    std::int64_t start_centiseconds = 0, end_centiseconds = 0;
    std::string text;
};
using WhisperCancellation = std::function<bool()>;
// One model per batch, one fresh inference state per file. No output history
// belongs here. The concrete C API implementation exists only in production.
class WhisperBackend {
public:
    virtual ~WhisperBackend() = default;
    virtual void begin_file() = 0;
    virtual void end_file() noexcept = 0;
    virtual std::vector<WhisperSegment> transcribe(std::span<const float> audio,
        const std::string& language, const WhisperCancellation& cancelled) = 0;
};
std::string whisper_language(const std::optional<std::string>& language);
void validate_whisper_audio(std::span<const float> audio);
TranscriptResult transcribe_whisper_window(WhisperBackend& backend,
    const PreparedWindow& window, const std::optional<std::string>& language,
    const WhisperCancellation& cancelled = {});
// Only production links this constructor; tests inject a synthetic backend.
std::shared_ptr<WhisperBackend> create_whisper_backend(const std::filesystem::path& model);
struct WhisperGpu {
    int index;
    std::size_t registry_index;
    std::string name;
    std::size_t free_bytes;
    bool discrete;
};
std::optional<WhisperGpu> preferred_whisper_gpu();
void check_whisper_gpu(const WhisperGpu& gpu);
std::shared_ptr<WhisperBackend> create_whisper_gpu_backend(const std::filesystem::path& model, int index);
} // namespace transcribe
