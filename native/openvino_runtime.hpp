#pragma once
#include "runtime_policy.hpp"
#include <openvino/genai/whisper_pipeline.hpp>
#include <memory>

namespace transcribe {
std::vector<std::string> query_openvino_devices();
struct NativePipeline {
    std::unique_ptr<ov::genai::WhisperPipeline> pipe;
    PipelineAttempt attempt;
};
NativePipeline create_native_pipeline(const std::filesystem::path& model,
    const std::string& device,const std::filesystem::path& cache,
    const PipelineObserver& observer = {});
struct NativeWhisperRuntime {
    RuntimeSetup setup;
    std::unique_ptr<ov::genai::WhisperPipeline> pipe;
    std::optional<std::size_t> fft_size;
};
NativeWhisperRuntime create_native_whisper_runtime(const RuntimeRequest& request,
    const ModelEnvironment& environment = model_process_environment,
    const RuntimeLogger& logger = {},const PipelineObserver& observer = {},
    const std::function<void()>& check_cancelled = {});
} // namespace transcribe
