#pragma once
#include "models.hpp"
#include "ggml_models.hpp"
#include <chrono>
#include <cstdint>

namespace transcribe {
struct HubTransferEvent {
    std::string origin; // scheme/host/effective port only; no signed URL/query
    long status;
    std::uint64_t bytes;
    int curl_code;
};
struct HubDownloadOptions {
    std::string endpoint = "https://huggingface.co";
    // Controlled native fixtures only; HTTP is limited to loopback addresses.
    bool allow_loopback_http = false;
    unsigned attempts = 3;
    std::chrono::milliseconds retry_delay{100};
    long connect_timeout_seconds = 30;
    long transfer_timeout_seconds = 1800;
    std::function<void(const HubTransferEvent&)> observe_response;
    std::function<void(std::string_view)> observe_activity;
    std::function<void(std::string_view, std::uint64_t, std::uint64_t)> observe_progress;
    // Called at bounded transfer/lock/retry/hash boundaries; may throw to cancel.
    std::function<void()> check_cancelled;
    TransferObserver on_transfer{};
};

ModelArtifact download_hub_export(const std::string& repo_id,
    const std::filesystem::path& cache_root, const std::optional<std::string>& token,
    const HubDownloadOptions& options = {});
GgmlModelArtifact download_hub_ggml(const GgmlModelIdentity& identity,
    const std::filesystem::path& cache_root, const std::optional<std::string>& token,
    const HubDownloadOptions& options = {});
} // namespace transcribe
