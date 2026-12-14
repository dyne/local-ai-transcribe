#pragma once
#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <ostream>

namespace transcribe {
// Optional in-process sampler: samples the active operation at 100 Hz and
// attributes process CPU-time deltas to it. It needs no debugger/perf access.
class NativeProfile {
public:
    NativeProfile(bool enabled, bool available, std::filesystem::path output, std::ostream& errors,
                  const std::function<bool(const std::filesystem::path&)>& output_allowed);
    ~NativeProfile();
    void stage(const char* name) { stage_.store(name); }
private:
    struct Impl;
    std::atomic<const char*> stage_{"setup"};
    std::unique_ptr<Impl> impl_;
};
} // namespace transcribe
