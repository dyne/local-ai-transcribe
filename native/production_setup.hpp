#pragma once
#include "cli.hpp"
#include "ggml_models.hpp"

namespace transcribe {
using GgmlModelResolver = std::function<GgmlModelArtifact(const ModelRequest&)>;
// Shared production CLI/desktop setup boundary. Resolves and reports an exact
// model identity, then refuses engine creation until the L4 adapter is present.
// The injected resolver/environment are native test seams, not runtime switches.
CliRuntimeFactory production_setup_factory(std::string engine_version,
    std::stop_token stop = {},
    const ModelEnvironment& environment = model_process_environment,
    GgmlModelResolver resolver = {});
} // namespace transcribe
