#include "whisper_runtime.hpp"
#include "cli.hpp"
#include "ggml_models.hpp"
#include <whisper.h>
#include <ggml-backend.h>
#include <algorithm>
#include <fstream>
#include <limits>
#include <tuple>
#if defined(_WIN32) && TRANSCRIBE_VULKAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <cstdlib>
#endif

namespace transcribe {
namespace {
void prepare_drivers() {
#if defined(_WIN32) && TRANSCRIBE_VULKAN
    // The pinned GGML registry enumerates Vulkan even for a CPU context.
    // Keep the system module loaded for all delayed imports, or disable
    // registration before the first GGML API call on a driverless system.
    static const bool safe = [] {
        if (std::getenv("GGML_DISABLE_VULKAN")) return true;
        if (LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) return true;
        return _putenv_s("GGML_DISABLE_VULKAN", "1") == 0;
    }();
    if (!safe) throw std::runtime_error("Could not disable the unavailable Vulkan runtime.");
#endif
}
class CApiBackend final : public WhisperBackend {
    std::unique_ptr<whisper_context, decltype(&whisper_free)> context_{nullptr, whisper_free};
    std::unique_ptr<whisper_state, decltype(&whisper_free_state)> state_{nullptr, whisper_free_state};
public:
    explicit CApiBackend(const std::filesystem::path& path, int gpu = -1) {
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
        prepare_drivers();
        auto params = whisper_context_default_params();
        params.use_gpu = gpu >= 0;
        if (params.use_gpu) params.gpu_device = gpu;
        context_.reset(whisper_init_with_params_no_state(&loader, params));
        if (!context_) throw std::runtime_error("whisper.cpp could not initialize the verified GGML model.");
        // Allocate the first GPU state before confirming the device. A failed
        // allocation can still fall back without replaying any file or output.
        if (params.use_gpu) begin_file();
    }
    void begin_file() override {
        // Release before allocating the next file; do not retain prompt, mel,
        // detected language or generated results across source files.
        if (state_) return; // the first file can use the unused setup state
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
std::optional<WhisperGpu> preferred_whisper_gpu() {
    prepare_drivers();
    // whisper.cpp numbers GPU and integrated GPU devices together, excluding
    // CPU and auxiliary accelerators from the ordinal.
    int index = 0;
    std::optional<WhisperGpu> best;
    const auto rank = [](const WhisperGpu& gpu) {
        const auto tiers = ggml_model_manifest();
        const auto fit = std::find_if(tiers.begin(),tiers.end(),[&](const auto& model) {
            return !gpu.free_bytes || gpu.free_bytes/(1024*1024) >= model.estimated_memory_mib;
        });
        return std::tuple{tiers.end()-fit,gpu.discrete,gpu.free_bytes};
    };
    for (std::size_t i = 0; i < ggml_backend_dev_count(); ++i) {
        const auto device = ggml_backend_dev_get(i);
        const auto type = ggml_backend_dev_type(device);
        if (type != GGML_BACKEND_DEVICE_TYPE_GPU && type != GGML_BACKEND_DEVICE_TYPE_IGPU) continue;
        std::size_t available = 0, total = 0;
        ggml_backend_dev_memory(device, &available, &total);
        WhisperGpu candidate{index,i,std::string(ggml_backend_dev_name(device)) + " / " +
            ggml_backend_dev_description(device),available,type==GGML_BACKEND_DEVICE_TYPE_GPU};
        if (!best || rank(candidate)>rank(*best)) best = std::move(candidate);
        ++index;
    }
    return best;
}
void check_whisper_gpu(const WhisperGpu& gpu) {
    // whisper.cpp can continue with CPU after a null GPU backend. Probe only
    // when attempting GPU setup, before acquisition and outside --device list.
    if (gpu.registry_index >= ggml_backend_dev_count())
        throw RuntimeCreationError("Selected GPU is no longer available.");
    auto* backend = ggml_backend_dev_init(ggml_backend_dev_get(gpu.registry_index),nullptr);
    if (!backend) throw RuntimeCreationError("Cannot initialize " + gpu.name);
    ggml_backend_free(backend);
}
std::shared_ptr<WhisperBackend> create_whisper_gpu_backend(const std::filesystem::path& model, int index) {
    return std::make_shared<CApiBackend>(model,index);
}
} // namespace transcribe
