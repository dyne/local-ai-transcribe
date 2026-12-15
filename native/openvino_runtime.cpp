#include "openvino_runtime.hpp"
#include "hub_download.hpp"
#include <openvino/openvino.hpp>
#include <iomanip>
#include <sstream>

namespace transcribe {
namespace {
std::unique_ptr<ov::genai::WhisperPipeline> construct(const PipelineAttempt& attempt) {
    std::filesystem::create_directories(attempt.cache_dir);
    const auto cache=attempt.cache_dir.u8string();
    ov::AnyMap properties{{"CACHE_DIR",std::string(cache.begin(),cache.end())}};
    if(attempt.static_pipeline)properties.emplace("STATIC_PIPELINE",true);
    return std::make_unique<ov::genai::WhisperPipeline>(attempt.model_dir,attempt.device,properties);
}
} // namespace
std::vector<std::string> query_openvino_devices() {
    try {return ov::Core().get_available_devices();}
    catch(const std::exception&){return {};}
}
NativePipeline create_native_pipeline(const std::filesystem::path& model,const std::string& device,
    const std::filesystem::path& cache,const PipelineObserver& observer) {
    std::filesystem::create_directories(cache);
    NativePipeline result;
    result.attempt=create_pipeline_with_retry(model,device,cache,
        [&](const PipelineAttempt& attempt){result.pipe=construct(attempt);},observer);
    return result;
}
NativeWhisperRuntime create_native_whisper_runtime(const RuntimeRequest& request,
    const ModelEnvironment& environment,const RuntimeLogger& logger,const PipelineObserver& observer) {
    NativeWhisperRuntime result;
    result.setup=prepare_whisper_runtime(request,query_openvino_devices,
        [&](const ModelRequest& model) {
            if (logger) logger("Checking local model files and the Hugging Face cache for " + model.selected_device);
            auto artifact = resolve_model_artifact(model,environment,[&](const std::string& repo,const std::optional<std::string>& token){
                HubDownloadOptions options;
                if (logger) {
                    logger("Model missing from cache. Downloading "+repo);
                    options.observe_activity = [&](std::string_view message) { logger(std::string(message)); };
                    options.observe_progress = [&](std::string_view file, std::uint64_t bytes, std::uint64_t total) {
                        constexpr double mib = 1024. * 1024.;
                        std::ostringstream line;
                        line << "Downloading " << file << " · " << std::fixed << std::setprecision(1)
                             << bytes / mib << " / " << total / mib << " MiB";
                        logger(line.str());
                    };
                }
                return download_hub_export(repo,hf_cache_root(environment),token,options);
            });
            if (logger) {
                const auto path = artifact.path.u8string();
                const char* source = artifact.source == "hf-cache" ? "Using model from the Hugging Face cache: " :
                    artifact.source == "bundled" ? "Using model beside the application: " : "Using local model: ";
                logger(source + std::string(path.begin(), path.end()));
            }
            return artifact;
        },[&](const PipelineAttempt& attempt){result.pipe=construct(attempt);},environment,{},logger,observer);
    return result;
}
} // namespace transcribe
