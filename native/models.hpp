#pragma once

#include <array>
#include <filesystem>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace transcribe {

inline constexpr std::array<std::string_view, 10> required_whisper_files{
    "openvino_encoder_model.xml", "openvino_encoder_model.bin",
    "openvino_decoder_model.xml", "openvino_decoder_model.bin",
    "openvino_tokenizer.xml", "openvino_tokenizer.bin",
    "openvino_detokenizer.xml", "openvino_detokenizer.bin",
    "config.json", "generation_config.json"};

struct ModelArtifact {
    std::filesystem::path path;
    std::string source;
    std::optional<std::string> repo_id;
};

class ModelSetupError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// Injected environment and download boundary keep cache selection testable with
// no network, OpenVINO, or process-wide environment changes. Empty values are
// treated as unset, matching the Python resolver and Hub environment handling.
using ModelEnvironment = std::function<std::string(std::string_view)>;
using ModelDownload = std::function<ModelArtifact(
    const std::string& repo_id, const std::optional<std::string>& token)>;

struct ModelRequest {
    std::optional<std::string> model_arg;
    std::string selected_device;
    std::filesystem::path base_dir;
    bool offline = false;
};

std::string model_process_environment(std::string_view name);
std::vector<std::string> missing_whisper_files(const std::filesystem::path& path);
bool is_whisper_export(const std::filesystem::path& path);
std::filesystem::path hf_cache_root(const ModelEnvironment& environment = model_process_environment);
std::optional<std::string> huggingface_token(const ModelEnvironment& environment = model_process_environment);
bool hub_offline(const ModelEnvironment& environment = model_process_environment);
std::optional<std::filesystem::path> cached_whisper_export(
    const std::string& repo_id, const std::filesystem::path& cache_root);
std::string default_whisper_model_name(std::string_view device);
ModelArtifact resolve_model_artifact(
    const ModelRequest& request,
    const ModelEnvironment& environment = model_process_environment,
    const ModelDownload& download = {});

} // namespace transcribe
