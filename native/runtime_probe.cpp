#include "openvino_runtime.hpp"
#include <openvino/genai/version.hpp>
#include <openvino/openvino.hpp>
#include <nlohmann/json.hpp>
#include <iostream>

namespace {
namespace fs=std::filesystem;
using json=nlohmann::json;
std::string text(const fs::path& path){const auto value=path.u8string();return {value.begin(),value.end()};}
fs::path utf8_path(const std::string& value){return fs::path(std::u8string(value.begin(),value.end()));}
json describe() {
    ov::Core core;
    const auto available=core.get_available_devices();
    json result={{"openvino_version",ov::get_openvino_version().buildNumber},
        {"genai_version",ov::genai::get_version().buildNumber},{"available",available},{"plugins",json::object()}};
    for(const auto* kind:{"CPU","GPU","NPU"}) {
        json detail;
        try {
            detail["versions"]=json::object();
            for(const auto& [name,version]:core.get_versions(kind))
                detail["versions"][name]={{"description",version.description},{"build",version.buildNumber}};
        }catch(const std::exception& error){detail["version_error"]=error.what();}
        for(const auto* property:{"FULL_DEVICE_NAME","DEVICE_ARCHITECTURE","DRIVER_VERSION","NPU_DRIVER_VERSION",
                "INFERENCE_PRECISION_HINT","EXECUTION_MODE_HINT","PERFORMANCE_HINT","NUM_STREAMS","INFERENCE_NUM_THREADS"}) {
            try {detail[property]=core.get_property(kind,property).as<std::string>();}
            catch(const std::exception& error){detail[std::string(property)+"_error"]=error.what();}
        }
        try {detail["OPTIMIZATION_CAPABILITIES"]=core.get_property(kind,"OPTIMIZATION_CAPABILITIES").as<std::vector<std::string>>();}
        catch(const std::exception& error){detail["OPTIMIZATION_CAPABILITIES_error"]=error.what();}
        detail["property_scope"]="Core/plugin defaults; GenAI internal compiled-model properties are not exposed by this probe";
        result["plugins"][kind]=std::move(detail);
    }
    return result;
}
int run(int argc,char** argv) {
    try {
        transcribe::RuntimeRequest request;request.base_dir=fs::absolute(utf8_path(argv[0])).parent_path();
        for(int i=1;i<argc;++i) {
            const std::string flag(argv[i]);
            if(flag=="--offline"){request.offline=true;continue;}
            if(flag=="--describe"){std::cout<<describe().dump(2)<<'\n';return 0;}
            if(flag=="--help"){std::cout<<"native-runtime-probe [--device NPU,GPU,CPU|list] [--model PATH|ORG/NAME] [--base-dir DIR] [--offline] [--describe]\n";return 0;}
            if(i+1==argc)throw std::invalid_argument("Missing runtime option value.");
            const std::string value(argv[++i]);
            if(flag=="--device")request.device_preference=value;
            else if(flag=="--model")request.model_arg=value;
            else if(flag=="--base-dir")request.base_dir=utf8_path(value);
            else throw std::invalid_argument("Unknown runtime option.");
        }
        const auto observer=[](const transcribe::PipelineEvent& event) {
            if(event.error)std::cerr<<(event.attempt.static_pipeline?"static_error=":"fallback_error=")<<*event.error<<'\n';
            else std::cerr<<"attempt="<<(event.attempt.static_pipeline?"static":"fallback")<<" device="<<event.attempt.device
                <<" cache="<<text(event.attempt.cache_dir)<<'\n';
        };
        auto runtime=transcribe::create_native_whisper_runtime(request,transcribe::model_process_environment,
            [](const std::string& line){std::cerr<<line<<'\n';},observer);
        std::cout<<json{{"selected",runtime.setup.device.selected},{"requested",runtime.setup.device.requested},
            {"available",runtime.setup.device.available},{"model",text(runtime.setup.model.path)},
            {"model_source",runtime.setup.model.source},{"model_repo",runtime.setup.model.repo_id?json(*runtime.setup.model.repo_id):json(nullptr)},
            {"cache",text(runtime.setup.compiled_cache)},{"pipeline_cache",text(runtime.setup.pipeline.cache_dir)},
            {"static_pipeline",runtime.setup.pipeline.static_pipeline}}.dump(2)<<'\n';
        return 0;
    }catch(const transcribe::DeviceListRequested& listed) {
        if(listed.devices.empty()){std::cerr<<"Error: No OpenVINO devices detected.\n";return 1;}
        for(const auto& device:listed.devices)std::cerr<<device<<'\n';
        return 0;
    }catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}
} // namespace
#ifdef _WIN32
int wmain(int argc,wchar_t** argv) {
    std::vector<std::string> values;std::vector<char*> pointers;
    for(int i=0;i<argc;++i)values.push_back(text(fs::path(argv[i])));
    for(auto& value:values)pointers.push_back(value.data());
    return run(argc,pointers.data());
}
#else
int main(int argc,char** argv){return run(argc,argv);}
#endif
