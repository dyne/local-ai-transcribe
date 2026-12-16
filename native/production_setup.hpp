#pragma once
#include "cli.hpp"
#include "ggml_models.hpp"
#include "hub_download.hpp"

namespace transcribe {
using GgmlModelResolver = std::function<GgmlModelArtifact(const ModelRequest&)>;
// Shared production CLI/desktop setup boundary. Resolves and reports an exact
// model identity, then refuses engine creation until the L4 adapter is present.
// Injected dependencies are native fixture seams, never environment switches.
// A custom manifest must outlive the returned factory.
CliRuntimeFactory production_setup_factory(std::string engine_version,
    std::stop_token stop = {},
    const ModelEnvironment& environment = model_process_environment,
    GgmlModelResolver resolver = {},
    const HubDownloadOptions& transfer_options = {},
    std::span<const GgmlModelIdentity> manifest = ggml_model_manifest());
} // namespace transcribe
