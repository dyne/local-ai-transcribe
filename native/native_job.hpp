#pragma once
#include "cli.hpp"

namespace transcribe {
// The optional observer borrows each post-gate window before Whisper inference.
CliRuntimeFactory native_runtime_factory(WindowInference observe_window = {}, std::stop_token stop = {});
} // namespace transcribe
