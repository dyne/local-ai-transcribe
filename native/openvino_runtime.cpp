#include "openvino_runtime.hpp"
#include "hub_download.hpp"
#include <nlohmann/json.hpp>
#include <openvino/openvino.hpp>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace transcribe {
namespace {
std::optional<std::size_t> model_fft_size(const std::filesystem::path& model) {
    const auto path = model / "preprocessor_config.json";
    if (!std::filesystem::exists(path)) return {};
    std::ifstream input(path);
    if (!input) throw ModelSetupError("Cannot read Whisper preprocessor configuration.");
    try {
        const auto config = nlohmann::json::parse(input);
        const auto field = config.find("n_fft");
        if (field == config.end() || field->is_null()) return {};
        if (!field->is_number()) throw ModelSetupError("Invalid n_fft in Whisper preprocessor configuration.");
        const auto size = field->get<double>();
        // The reflection minimum must fit the largest supported source window.
        if (!(size >= 1 && size < 2 * 30 * 16000))
            throw ModelSetupError("Invalid n_fft for a Whisper window of up to 30 seconds.");
        return static_cast<std::size_t>(size);
    } catch (const nlohmann::json::exception& error) {
        throw ModelSetupError(std::string("Invalid Whisper preprocessor configuration: ") + error.what());
    }
}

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
    catch(const std::exception& error){throw ModelSetupError(std::string("OpenVINO device query failed: ")+error.what());}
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
                options.on_transfer = request.on_transfer;
                if (logger) {
                    logger("Model missing from cache. Downloading "+repo);
                    options.observe_activity = [&](std::string_view message) { logger(std::string(message)); };
                    if (!options.on_transfer) options.observe_progress = [&](std::string_view file, std::uint64_t bytes, std::uint64_t total) {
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
            result.fft_size = model_fft_size(artifact.path);
            return artifact;
        },[&](const PipelineAttempt& attempt){result.pipe=construct(attempt);},environment,{},logger,observer);
    return result;
}
} // namespace transcribe
