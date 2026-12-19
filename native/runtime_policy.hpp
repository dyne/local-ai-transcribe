#pragma once
#include "models.hpp"
#include "model_transfer.hpp"
#include <utility>

namespace transcribe {
class Interrupted : public std::exception {
public:
    const char* what() const noexcept override { return "Interrupted"; }
};
class PipelineInitializationError : public ModelSetupError {
public:
    using ModelSetupError::ModelSetupError;
};
inline constexpr std::string_view default_device_preference = "NPU,GPU,CPU";

struct DeviceSelection {
    std::vector<std::string> requested;
    std::vector<std::string> available;
    std::string selected;
};
class DeviceListRequested : public std::exception {
public:
    std::vector<std::string> devices;
    explicit DeviceListRequested(std::vector<std::string> values) : devices(std::move(values)) {}
    const char* what() const noexcept override { return "OpenVINO device list requested."; }
};
using DeviceQuery = std::function<std::vector<std::string>()>;
std::vector<std::string> parse_device_preference(std::string raw);
DeviceSelection resolve_device_selection(const std::string& raw, const DeviceQuery& query);

enum class CachePlatform { posix, windows };
#ifdef _WIN32
inline constexpr auto native_cache_platform = CachePlatform::windows;
#else
inline constexpr auto native_cache_platform = CachePlatform::posix;
#endif
std::filesystem::path compiled_model_cache_dir(const std::string& device,
    const ModelEnvironment& environment = model_process_environment,
    CachePlatform platform = native_cache_platform);

struct PipelineAttempt {
    std::filesystem::path model_dir;
    std::string device;
    std::filesystem::path cache_dir;
    bool static_pipeline = true;
};
using PipelineConstructor = std::function<void(const PipelineAttempt&)>;
struct PipelineEvent {
    PipelineAttempt attempt;
    std::optional<std::string> error; // unset before construction; set on failure
};
using PipelineObserver = std::function<void(const PipelineEvent&)>;
PipelineAttempt create_pipeline_with_retry(const std::filesystem::path& model,
    const std::string& selected, const std::filesystem::path& cache,
    const PipelineConstructor& construct, const PipelineObserver& observer = {});

struct RuntimeRequest {
    std::string device_preference{default_device_preference};
    std::optional<std::string> model_arg;
    std::filesystem::path base_dir;
    bool offline = false;
    std::function<void(std::string_view device, std::string_view model)> on_model_selected{};
    TransferObserver on_transfer{};
    ModelChooser choose_model{};
};
struct RuntimeSetup {
    DeviceSelection device;
    ModelArtifact model;
    std::filesystem::path compiled_cache;
    PipelineAttempt pipeline;
};
using ModelResolver = std::function<ModelArtifact(const ModelRequest&)>;
using CachePreparation = std::function<void(const std::filesystem::path&)>;
using RuntimeLogger = std::function<void(const std::string&)>;

// Device listing throws before touching models, environment/cache paths, or
// pipeline construction. The returned setup borrows no backend state: the
// constructor callback owns its successfully created pipeline. Initialization
// failures try each available requested kind once, in order (CPU retains its
// static-property retry). Resolution/cache failures never change the model.
RuntimeSetup prepare_whisper_runtime(const RuntimeRequest& request,
    const DeviceQuery& query, const ModelResolver& resolve_model,
    const PipelineConstructor& construct,
    const ModelEnvironment& environment = model_process_environment,
    const CachePreparation& prepare_cache = {}, const RuntimeLogger& logger = {},
    const PipelineObserver& observer = {});
} // namespace transcribe
