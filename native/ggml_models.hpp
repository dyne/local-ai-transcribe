#pragma once
#include "models.hpp"
#include "model_transfer.hpp"
#include <cstdint>
#include <span>

namespace transcribe {
class GgmlCacheMiss : public ModelSetupError {
public:
    using ModelSetupError::ModelSetupError;
};
struct GgmlModelIdentity {
    std::string_view name;
    std::string_view repo;
    std::string_view revision;
    std::string_view filename;
    std::string_view quantization;
    std::string_view sha256;
    std::uintmax_t bytes;
    std::string_view license;
    std::uintmax_t estimated_memory_mib;
};
std::span<const GgmlModelIdentity> ggml_model_manifest();
std::string ggml_model_selector(const GgmlModelIdentity& identity);
struct GgmlModelArtifact {
    std::filesystem::path path; // canonical, verified regular file; never an IR directory
    std::string name;
    std::string selector;
    std::string sha256;
    std::string source;
};
// The same selected-name/path text is suitable for the CLI and desktop run log.
std::string ggml_model_description(const GgmlModelArtifact& artifact);
struct GgmlResolutionOptions {
    std::function<GgmlModelArtifact(const GgmlModelIdentity&)> download;
    std::function<void(std::string_view)> observe_activity;
    std::function<void()> check_cancelled;
    ModelChooser choose_model{};
    std::size_t free_gpu_bytes = 0; // zero means the driver did not report a budget
};
// Cache discovery and verification only. Acquisition is a separate boundary;
// neither this call nor its injected manifest can initialize an engine.
// The manifest argument is a native test seam, never configured by environment.
GgmlModelArtifact resolve_ggml_model(const ModelRequest& request,
    const ModelEnvironment& environment = model_process_environment,
    std::span<const GgmlModelIdentity> manifest = ggml_model_manifest(),
    const GgmlResolutionOptions& options = {});
} // namespace transcribe
