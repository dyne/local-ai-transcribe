#pragma once
#include "cli.hpp"
#include "ggml_models.hpp"
#include "hub_download.hpp"

namespace transcribe {
using GgmlModelResolver = std::function<GgmlModelArtifact(const ModelRequest&)>;
using ProductionRuntimeBuilder = std::function<CliRuntime(const CliOptions&,
    const GgmlModelArtifact&, const RuntimeLogger&, const PreparationStarted&)>;
class GgmlInitializationError : public RuntimeCreationError {
public:
    std::filesystem::path verified_model;
    GgmlInitializationError(const char* message, const std::filesystem::path& path)
        : RuntimeCreationError(message), verified_model(path) {}
};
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
    ProductionRuntimeBuilder build_runtime = {}, std::string gpu_backend = {},
    std::size_t free_gpu_bytes = 0);

// Probe at setup time, never at launch or during media validation. The GPU
// probe returns an empty factory if the native GGML accelerator is unavailable.
struct HardwareLoaders {
    struct Gpu {
        CliRuntimeFactory create;
        bool discrete = false;
    };
    CliRuntimeFactory cpu;
    DeviceQuery openvino_devices;
    CliRuntimeFactory openvino;
    std::function<Gpu()> gpu;
    // Use a lightweight device query when GGML registration compiles shaders.
    std::function<bool()> gpu_visible;
};
CliRuntimeFactory hardware_setup_factory(HardwareLoaders loaders, std::stop_token stop = {},
    const ModelEnvironment& environment = model_process_environment);
} // namespace transcribe
