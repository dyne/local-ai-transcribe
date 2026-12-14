#pragma once
#include "models.hpp"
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
};

ModelArtifact download_hub_export(const std::string& repo_id,
    const std::filesystem::path& cache_root, const std::optional<std::string>& token,
    const HubDownloadOptions& options = {});
} // namespace transcribe
