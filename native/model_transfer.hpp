#pragma once
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace transcribe {
inline std::string transfer_size(double bytes) {
    constexpr const char* units[]{"B", "kB", "MB", "GB", "TB"};
    int unit = 0;
    while (bytes >= 999.5 && unit < 4) {
        bytes /= 1000;
        ++unit;
    }
    char result[48];
    const int decimals = !unit || bytes >= 100 ? 0 : bytes >= 10 ? 1 : 2;
    std::snprintf(result, sizeof(result), "%.*f %s", decimals, bytes, units[unit]);
    return result;
}

struct TransferSample {
    std::string_view file;
    std::uint64_t received, total;
    std::chrono::steady_clock::time_point time = std::chrono::steady_clock::now();
    bool begin = false; // Attempt starts at received, possibly a saved prefix.
};
// No sample ends the transfer before verification.
using TransferObserver = std::function<void(std::optional<TransferSample>)>;

struct ModelOffer {
    std::string cached; // empty if only an incompatible OpenVINO export exists
    std::string recommended;
    std::uintmax_t bytes;
    std::string device{};
};
enum class ModelChoice { use_cached, download };
using ModelChooser = std::function<ModelChoice(const ModelOffer&)>;
} // namespace transcribe
