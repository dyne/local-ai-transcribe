#pragma once
#include "cli.hpp"

namespace transcribe {
inline constexpr bool native_media_preview = TRANSCRIBE_LOCAL_PREVIEW != 0;

// The optional observer borrows each post-gate window before Whisper inference.
CliRuntimeFactory native_runtime_factory(WindowInference observe_window = {}, std::stop_token stop = {});
void probe_native_media(const std::filesystem::path& path);
} // namespace transcribe
