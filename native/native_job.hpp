#pragma once
#include "cli.hpp"
#include "production_setup.hpp"
#include "whisper_runtime.hpp"

namespace transcribe {
inline constexpr bool native_media_preview = TRANSCRIBE_LOCAL_PREVIEW != 0;

// The optional observer borrows each post-gate window before Whisper inference.
CliRuntimeFactory native_runtime_factory(WindowInference observe_window = {}, std::stop_token stop = {});
using WhisperBackendFactory = std::function<std::shared_ptr<WhisperBackend>(const std::filesystem::path&)>;
// Explicit injection for model-free contracts; never selected by app arguments
// or environment. Production supplies the C API backend at composition time.
ProductionRuntimeBuilder whisper_runtime_builder(WhisperBackendFactory create,
    WindowInference observe_window = {}, std::stop_token stop = {}, std::string device = "CPU");
void probe_native_media(const std::filesystem::path& path);
} // namespace transcribe
