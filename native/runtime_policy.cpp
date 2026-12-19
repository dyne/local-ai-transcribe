#include "runtime_policy.hpp"
#include <algorithm>
#include <cctype>
#include <sstream>
#ifndef _WIN32
#include <pwd.h>
#include <unistd.h>
#endif

namespace transcribe {
namespace {
namespace fs = std::filesystem;
std::string text(const fs::path& path) { const auto value=path.u8string(); return {value.begin(),value.end()}; }
fs::path utf8_path(const std::string& value) { return fs::path(std::u8string(value.begin(),value.end())); }
std::string trim(std::string value) {
    const auto space=[](unsigned char ch){return std::isspace(ch)!=0;};
    value.erase(value.begin(),std::find_if_not(value.begin(),value.end(),space));
    value.erase(std::find_if_not(value.rbegin(),value.rend(),space).base(),value.end());
    return value;
}
std::string join(const std::vector<std::string>& values) {
    std::string result;
    for(const auto& value:values){if(!result.empty())result+=", ";result+=value;}
    return result;
}
fs::path user_home(const ModelEnvironment& environment) {
#ifdef _WIN32
    auto home=environment("USERPROFILE");
    if(home.empty())home=environment("HOMEDRIVE")+environment("HOMEPATH");
#else
    auto home=environment("HOME");
    if(home.empty())if(const auto* account=getpwuid(getuid()))home=account->pw_dir;
#endif
    if(home.empty())throw ModelSetupError("Cannot determine home directory for OpenVINO cache.");
    return utf8_path(home);
}
std::string pipeline_error(const std::string& selected,const std::string& error) {
    std::string message="Failed to create WhisperPipeline on "+selected+".\nRuntime error: "+error;
    if(error.find("Upper bounds were not specified")!=std::string::npos)
        message+="\nNPU compiler rejected dynamic bounds for this model/runtime combination.";
    if(error.find("Unsupported property STATIC_PIPELINE by CPU plugin")!=std::string::npos)
        message+="\nThis OpenVINO CPU plugin version does not support STATIC_PIPELINE.";
    return message+"\nEnsure OpenVINO runtime, drivers, and model export are compatible.";
}
} // namespace

std::vector<std::string> parse_device_preference(std::string raw) {
    raw=trim(std::move(raw));
    std::transform(raw.begin(),raw.end(),raw.begin(),[](unsigned char ch){return static_cast<char>(std::toupper(ch));});
    if(raw=="LIST")return {"LIST"};
    std::istringstream input(raw);std::vector<std::string> result,invalid;
    for(std::string part;std::getline(input,part,',');) {
        part=trim(std::move(part));if(part.empty())continue;
        result.push_back(part);
        if(part!="NPU"&&part!="GPU"&&part!="CPU")invalid.push_back(part);
    }
    if(result.empty())throw std::invalid_argument("Device list is empty.");
    if(!invalid.empty())throw std::invalid_argument("Unsupported device value(s): "+join(invalid)+". Use only NPU,GPU,CPU or list.");
    return result;
}
DeviceSelection resolve_device_selection(const std::string& raw,const DeviceQuery& query) {
    auto requested=parse_device_preference(raw);
    const auto available=query();
    if(requested==std::vector<std::string>{"LIST"})throw DeviceListRequested(available);
    if(available.empty())throw ModelSetupError("No OpenVINO devices detected.\nCheck OpenVINO installation and drivers.");
    for(const auto& want:requested)for(const auto& device:available)
        if(device==want||device.starts_with(want+"."))return {requested,available,want};
    throw ModelSetupError("No requested device is available.\nRequested order: "+join(requested)+"\nDetected devices: "+join(available));
}
fs::path compiled_model_cache_dir(const std::string& device,const ModelEnvironment& environment,CachePlatform platform) {
    if(platform==CachePlatform::windows) {
        const auto value=environment("LOCALAPPDATA");
        const auto root=value.empty()?user_home(environment)/"AppData"/"Local":utf8_path(value);
        return root/"local-ai-transcribe"/"cache"/"openvino"/device;
    }
    const auto value=environment("XDG_CACHE_HOME");
    const auto root=value.empty()?user_home(environment)/".cache":utf8_path(value);
    return root/"local-ai-transcribe"/"openvino"/device;
}
PipelineAttempt create_pipeline_with_retry(const fs::path& model,const std::string& selected,
    const fs::path& cache,const PipelineConstructor& construct,const PipelineObserver& observer) {
    PipelineAttempt attempt{model,selected,cache,true};
    if(observer)observer({attempt,std::nullopt});
    try {construct(attempt);return attempt;}
    catch(const Interrupted&) { throw; }
    catch(const std::exception& error) {
        if(observer)observer({attempt,std::string(error.what())});
        if(selected!="CPU")throw ModelSetupError(pipeline_error(selected,error.what()));
    }
    attempt.cache_dir=cache/"fallback";attempt.static_pipeline=false;
    if(observer)observer({attempt,std::nullopt});
    try {construct(attempt);return attempt;}
    catch(const Interrupted&) { throw; }
    catch(const std::exception& error) {
        if(observer)observer({attempt,std::string(error.what())});
        throw ModelSetupError(pipeline_error(selected,error.what()));
    }
}
RuntimeSetup prepare_whisper_runtime(const RuntimeRequest& request,const DeviceQuery& query,
    const ModelResolver& resolve_model,const PipelineConstructor& construct,
    const ModelEnvironment& environment,const CachePreparation& prepare_cache,
    const RuntimeLogger& logger,const PipelineObserver& observer) {
    auto selection=resolve_device_selection(request.device_preference,query);
    std::vector<std::string> candidates;
    for (const auto& wanted : selection.requested) {
        const bool available = std::any_of(selection.available.begin(), selection.available.end(),
            [&](const auto& device) { return device == wanted || device.starts_with(wanted + "."); });
        if (available && std::find(candidates.begin(), candidates.end(), wanted) == candidates.end())
            candidates.push_back(wanted);
    }
    if (logger) {
        logger("Requested device order: " + join(selection.requested));
        logger("Available devices: " + join(selection.available));
        logger("Backend: openvino");
    }
    std::string failures;
    for (std::size_t index = 0; index < candidates.size(); ++index) {
        selection.selected = candidates[index];
        if (logger) logger("Device attempt: " + selection.selected);
        if (request.on_model_selected)
            request.on_model_selected(selection.selected, request.model_arg.value_or("OpenVINO/" + default_whisper_model_name(selection.selected)));
        const auto model=resolve_model({request.model_arg,selection.selected,request.base_dir,request.offline});
        const auto cache=compiled_model_cache_dir(selection.selected,environment);
        try {
            if(prepare_cache)prepare_cache(cache);else fs::create_directories(cache);
        }catch(const fs::filesystem_error& error) {
            throw ModelSetupError("Cannot create model compilation cache.\nCache directory: "+text(cache)+"\nFilesystem error: "+error.what());
        }
        if(logger)logger("Compilation cache: "+text(cache));
        PipelineAttempt pipeline;
        try {
            pipeline=create_pipeline_with_retry(model.path,selection.selected,cache,construct,
                [&](const PipelineEvent& event) {
                    if (observer) observer(event);
                    if (logger && event.error)
                        logger("Device initialization attempt failed: " + event.attempt.device +
                            (event.attempt.static_pipeline ? " (static): " : " (CPU property retry): ") + *event.error);
                });
        }
        catch (const ModelSetupError& error) {
            // Only initialization failure permits the next requested device.
            // Model resolution/cache errors remain fatal; explicit models are
            // never replaced, and interruption is never an initialization failure.
            if (logger) logger("Device initialization failed: " + std::string(error.what()));
            if (!failures.empty()) failures += "\n";
            failures += error.what();
            if (index + 1 == candidates.size()) throw PipelineInitializationError(failures);
            if (logger) logger("Device fallback: " + selection.selected + " -> " + candidates[index + 1]);
            continue;
        }
        if(logger) {
            logger("Selected device: "+selection.selected);logger("Model directory: "+text(model.path));
            logger("Acceleration: OpenVINO pipeline target " + selection.selected +
                "; encoder/decoder placement unverified (requires human qualification)");
        }
        return {selection,model,cache,pipeline};
    }
    throw ModelSetupError("No requested device could be initialized.");
}
} // namespace transcribe
