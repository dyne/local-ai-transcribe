#pragma once
#include "cli.hpp"
#include "ggml_models.hpp"
#include "hub_download.hpp"

namespace transcribe {
using GgmlModelResolver = std::function<GgmlModelArtifact(const ModelRequest&)>;
using ProductionRuntimeBuilder = std::function<CliRuntime(const CliOptions&,
    const GgmlModelArtifact&, const RuntimeLogger&, const PreparationStarted&)>;
// Shared production CLI/desktop setup boundary. Resolves and reports an exact
// model identity before calling the explicitly supplied engine builder.
// Injected dependencies are native fixture seams, never environment switches.
// A custom manifest must outlive the returned factory.
CliRuntimeFactory production_setup_factory(std::string engine_version,
    std::stop_token stop = {},
    const ModelEnvironment& environment = model_process_environment,
    GgmlModelResolver resolver = {},
    const HubDownloadOptions& transfer_options = {},
    std::span<const GgmlModelIdentity> manifest = ggml_model_manifest(),
    ProductionRuntimeBuilder build_runtime = {});
} // namespace transcribe
