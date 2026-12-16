#include "whisper_runtime.hpp"
#include "cli.hpp"
#include <whisper.h>
#include <fstream>
#include <limits>

namespace transcribe {
namespace {
class CApiBackend final : public WhisperBackend {
    std::unique_ptr<whisper_context, decltype(&whisper_free)> context_{nullptr, whisper_free};
    std::unique_ptr<whisper_state, decltype(&whisper_free_state)> state_{nullptr, whisper_free_state};
public:
    explicit CApiBackend(const std::filesystem::path& path) {
        // std::filesystem's native path preserves Windows Unicode names. The
        // loader is synchronous and never retains this borrowed stream.
        std::ifstream stream(path, std::ios::binary);
        if (!stream) throw std::runtime_error("Cannot open verified GGML model.");
        whisper_model_loader loader{};
        loader.context = &stream;
        loader.read = [](void* context, void* output, std::size_t size) -> std::size_t {
            if (size > static_cast<std::size_t>(std::numeric_limits<std::streamsize>::max())) return 0;
            auto& input = *static_cast<std::ifstream*>(context);
            input.read(static_cast<char*>(output), static_cast<std::streamsize>(size));
            return static_cast<std::size_t>(input.gcount());
        };
        loader.eof = [](void* context) { return static_cast<std::ifstream*>(context)->eof(); };
        loader.close = [](void*) {};
        auto params = whisper_context_default_params();
        params.use_gpu = false;
        context_.reset(whisper_init_with_params_no_state(&loader, params));
        if (!context_) throw std::runtime_error("whisper.cpp could not initialize the verified GGML model.");
    }
    void begin_file() override {
        // Release before allocating the next file; do not retain prompt, mel,
        // detected language or generated results across source files.
        state_.reset();
        state_.reset(whisper_init_state(context_.get()));
        if (!state_) throw std::runtime_error("whisper.cpp could not create per-file state.");
    }
    void end_file() noexcept override { state_.reset(); }
    std::vector<WhisperSegment> transcribe(std::span<const float> audio,
        const std::string& language, const WhisperCancellation& cancelled) override {
        validate_whisper_audio(audio);
        if (!state_) throw std::runtime_error("Whisper file state was not initialized.");
        if (language != "auto" && whisper_lang_id(language.c_str()) < 0)
            throw std::invalid_argument("Unsupported Whisper language: " + language);
        auto params = whisper_full_default_params(WHISPER_SAMPLING_GREEDY);
        params.translate = false;
        params.no_timestamps = false;
        params.single_segment = false;
        params.token_timestamps = false;
        params.no_context = true;
        params.n_max_text_ctx = 0;
        params.initial_prompt = nullptr;
        params.carry_initial_prompt = false;
        params.prompt_tokens = nullptr;
        params.prompt_n_tokens = 0;
        params.language = language.c_str();
        params.detect_language = false; // auto language must continue to transcription
        params.vad = false; // SSG already owns VAD and the source-clock windows
        // Already-windowed PCM only. No user-controlled backend offset/length.
        params.offset_ms = 0;
        params.duration_ms = 0;
        params.print_special = false;
        params.print_progress = false;
        params.print_realtime = false;
        params.print_timestamps = false;
        // The predicate lives through this synchronous API call. Never
        // let a C++ exception cross a C callback boundary.
        auto abort_predicate = cancelled;
        auto should_abort = [](void* data) noexcept {
            try {
                const auto& predicate = *static_cast<const WhisperCancellation*>(data);
                return predicate && predicate();
            } catch (...) { return true; }
        };
        params.abort_callback = should_abort;
        params.abort_callback_user_data = &abort_predicate;
        params.encoder_begin_callback = [](whisper_context*, whisper_state*, void* data) noexcept {
            try {
                const auto& predicate = *static_cast<const WhisperCancellation*>(data);
                return !predicate || !predicate();
            } catch (...) { return false; }
        };
        params.encoder_begin_callback_user_data = params.abort_callback_user_data;
        if (cancelled && cancelled()) throw Interrupted();
        const auto status = whisper_full_with_state(context_.get(), state_.get(), params,
            audio.data(), static_cast<int>(audio.size()));
        if (cancelled && cancelled()) throw Interrupted();
        if (status != 0) throw std::runtime_error("whisper.cpp inference failed (" + std::to_string(status) + ").");
        const auto count = whisper_full_n_segments_from_state(state_.get());
        if (count < 0 || count > static_cast<int>(whisper_max_segments))
            throw std::runtime_error("whisper.cpp returned an invalid segment count.");
        std::vector<WhisperSegment> segments;
        segments.reserve(static_cast<std::size_t>(count));
        std::size_t bytes = 0;
        for (int i = 0; i < count; ++i) {
            const char* text = whisper_full_get_segment_text_from_state(state_.get(), i);
            if (!text) throw std::runtime_error("whisper.cpp returned a null segment.");
            std::size_t length = 0;
            while (length < whisper_max_text_bytes - bytes && text[length]) ++length;
            if (length == whisper_max_text_bytes - bytes)
                throw std::runtime_error("whisper.cpp returned too much text for one window.");
            bytes += length;
            segments.push_back({whisper_full_get_segment_t0_from_state(state_.get(), i),
                whisper_full_get_segment_t1_from_state(state_.get(), i), std::string(text, length)});
        }
        return segments;
    }
};
} // namespace
std::shared_ptr<WhisperBackend> create_whisper_backend(const std::filesystem::path& model) {
    return std::make_shared<CApiBackend>(model);
}
} // namespace transcribe
