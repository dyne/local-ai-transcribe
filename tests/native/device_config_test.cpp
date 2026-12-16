#include "runtime_policy.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <fstream>
#include <iostream>
#include <map>

namespace {
namespace fs=std::filesystem;
using namespace transcribe;
using json=nlohmann::json;
std::string text(const fs::path& path){const auto bytes=path.u8string();return {bytes.begin(),bytes.end()};}
fs::path utf8_path(const std::string& value){return fs::path(std::u8string(value.begin(),value.end()));}
void require(bool value,const std::string& message){if(!value)throw std::runtime_error(message);}
void write(const fs::path& path,const std::string& value){fs::create_directories(path.parent_path());std::ofstream stream(path,std::ios::binary);stream<<value;require(static_cast<bool>(stream),"write device fixture");}
void seed_export(const fs::path& path){for(const auto name:required_whisper_files)write(path/name,"fixture");}

json observe(const json& input) {
    json output={{"events",json::array()}};
    const ModelEnvironment environment=[&](std::string_view key) {
        if(input.value("forbid_environment",false))throw std::runtime_error("device list touched environment/cache");
        return input.at("environment").value(std::string(key),std::string{});
    };
    if(input.value("operation",std::string{})=="cache") {
        const auto platform=input.at("platform")=="windows"?CachePlatform::windows:CachePlatform::posix;
        output["cache"]=text(compiled_model_cache_dir(input.at("device"),environment,platform));return output;
    }
    RuntimeRequest request;request.device_preference=input.value("preference",std::string(default_device_preference));
    request.base_dir=utf8_path(input.at("base"));request.offline=input.value("offline",false);
    if(input.contains("model")&&!input["model"].is_null())request.model_arg=input["model"].get<std::string>();
    std::string announced_device, announced_model;
    request.on_model_selected = [&](auto device, auto model) {
        announced_device = device;
        announced_model = model;
    };
    std::size_t pipeline_calls=0;
    try {
        const auto setup=prepare_whisper_runtime(request,[&] {
            if(input.value("query_error",false))throw ModelSetupError("OpenVINO device query failed: synthetic driver error");
            output["events"].push_back({{"kind","query"}});return input.at("available").get<std::vector<std::string>>();
        },[&](const ModelRequest& model) {
            require(announced_device == model.selected_device &&
                    announced_model == model.model_arg.value_or(announced_device == "NPU" ?
                        "OpenVINO/whisper-large-v3-turbo-int8-ov" : "OpenVINO/whisper-tiny-fp16-ov"),
                    "device and full model name must be announced before model resolution");
            output["events"].push_back({{"kind","model"},{"selected",model.selected_device},{"base",text(model.base_dir)},
                {"model",model.model_arg?json(*model.model_arg):json(nullptr)},{"offline",model.offline}});
            if(input.contains("model_error") && (!input.contains("model_error_device") || input.at("model_error_device")==model.selected_device))
                throw ModelSetupError(input.at("model_error").get<std::string>());
            return resolve_model_artifact(model,environment);
        },[&](const PipelineAttempt& attempt) {
            json properties={{"CACHE_DIR",text(attempt.cache_dir)}};
            if(attempt.static_pipeline)properties["STATIC_PIPELINE"]=true;
            output["events"].push_back({{"kind","pipeline"},{"model",text(attempt.model_dir)},{"device",attempt.device},{"properties",properties}});
            if(input.value("interrupt",false))throw Interrupted();
            const auto failures=input.value("pipeline_errors",std::vector<std::string>{});
            const auto index=pipeline_calls++;
            if(index<failures.size()&&!failures[index].empty())throw std::runtime_error(failures[index]);
        },environment,[&](const fs::path& path) {
            output["events"].push_back({{"kind","cache"},{"path",text(path)}});fs::create_directories(path);
        },[&](const std::string& line){output["events"].push_back({{"kind","log"},{"message",line}});});
        output["status"]="ready";output["selection"]={{"requested",setup.device.requested},{"available",setup.device.available},{"selected",setup.device.selected}};
        output["model"]={{"path",text(setup.model.path)},{"source",setup.model.source},{"repo",setup.model.repo_id?json(*setup.model.repo_id):json(nullptr)}};
        output["compiled_cache"]=text(setup.compiled_cache);output["pipeline_cache"]=text(setup.pipeline.cache_dir);
        output["static_pipeline"]=setup.pipeline.static_pipeline;
    }catch(const DeviceListRequested& listed){output["status"]="listed";output["devices"]=listed.devices;}
    catch(const Interrupted&){output["status"]="interrupted";}
    catch(const std::invalid_argument& error){output["status"]="argument-error";output["reason"]=error.what();}
    catch(const ModelSetupError& error){output["status"]="error";output["reason"]=error.what();}
    return output;
}
json fixture(const fs::path& root) {
    seed_export(root/"bundle/whisper-tiny-fp16-ov");seed_export(root/"bundle/whisper-large-v3-turbo-int8-ov");
    return {{"base",text(root/"bundle")},{"available",{"CPU"}},
        {"environment",{{"HOME",text(root/"home")},{"USERPROFILE",text(root/"home")},
            {"HF_HUB_CACHE",text(root/"hub")},{"HF_HOME",text(root/"hf-home")},
            {"XDG_CACHE_HOME",text(root/"xdg")},{"LOCALAPPDATA",text(root/"local")}}}};
}
std::vector<json> events(const json& output,const std::string& kind) {
    std::vector<json> result;for(const auto& item:output.at("events"))if(item.at("kind")==kind)result.push_back(item);return result;
}
void run(const std::string& name,const fs::path& root) {
    auto input=fixture(root);
    if(name.starts_with("default_")||name.starts_with("qualified_")) {
        auto kind=name.substr(name.find('_')+1);for(auto& ch:kind)ch=static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        input["available"]={kind+(name.starts_with("qualified_")?".0":"")};
        const auto result=observe(input);require(result.at("selection").at("selected")==kind,"resolved base kind");
        require(result.at("model").at("repo")=="OpenVINO/"+(kind=="NPU"?std::string("whisper-large-v3-turbo-int8-ov"):std::string("whisper-tiny-fp16-ov")),"default export by resolved kind");
        require(events(result,"pipeline").at(0).at("device")==kind,"pipeline uses same base kind");
    }else if(name=="order"||name=="duplicates") {
        input["preference"]=name=="order"?" cpu, GPU,npu ":"gpu,, cpu, GPU,";input["available"]={"NPU.0","GPU.0","CPU"};
        const auto result=observe(input);require(result.at("selection").at("selected")== (name=="order"?"CPU":"GPU"),"requested order retained");
        if(name=="duplicates")require(result.at("selection").at("requested")==json({"GPU","CPU","GPU"}),"empty fields skipped but duplicates preserved");
    }else if(name=="parse_empty"||name=="parse_invalid"||name=="parse_qualified") {
        input["preference"]=name=="parse_empty"?" , , ":name=="parse_invalid"?"gpu,tpu,list":"GPU.0";
        const auto result=observe(input);require(result.at("status")=="argument-error"&&result.at("events").empty(),"invalid preference fails before enumeration/model/cache");
    }else if(name=="list"||name=="list_empty") {
        input["preference"]=" LiSt ";input["forbid_environment"]=true;input["model"]="missing/model";
        input["available"]=name=="list"?json({"GPU.0","CPU"}):json::array();
        const auto result=observe(input);require(result.at("status")=="listed"&&result.at("devices")==input["available"],"list preserves query result");
        require(result.at("events")==json::array({{{"kind","query"}}}),"list exits before models/cache/environment/pipeline");
        require(!fs::exists(root/"xdg")&&!fs::exists(root/"hub")&&!fs::exists(root/"local"),"list creates no app caches");
    }else if(name=="no_devices"||name=="unavailable") {
        input["available"]=name=="no_devices"?json::array():json({"GPUX","CPU"});input["preference"]="NPU,GPU";
        const auto result=observe(input);require(result.at("status")=="error"&&events(result,"model").empty(),"missing device stops model setup");
        require(result.at("reason").get<std::string>().starts_with(name=="no_devices"?"No OpenVINO devices detected.":"No requested device is available."),"device diagnostic");
    }else if(name=="cpu_static"||name=="cpu_retry"||name=="cpu_both_fail"||name=="gpu_no_retry"||name=="npu_no_retry"||name=="npu_bounds") {
        const auto kind=name.starts_with("cpu_")?"CPU":name.starts_with("gpu_")?"GPU":"NPU";
        input["preference"]=kind; // one explicit device may not fall back to another
        input["available"]={std::string(kind)+".0","CPU"};
        if(name!="cpu_static")input["pipeline_errors"]={name=="npu_bounds"?"Upper bounds were not specified":"static rejected"};
        if(name=="cpu_both_fail")input["pipeline_errors"]={"static rejected","fallback rejected"};
        const auto result=observe(input);const auto calls=events(result,"pipeline");
        require(calls.size()==(name=="cpu_retry"||name=="cpu_both_fail"?2u:1u),"only CPU retries exactly once after failure");
        for(const auto& call:calls)require(call.at("device")==kind,"retry never changes selected device");
        require(calls.at(0).at("properties").at("STATIC_PIPELINE")==true,"static property true first");
        if(calls.size()==2)require(calls[1].at("properties").size()==1&&calls[1].at("properties").at("CACHE_DIR")==text(utf8_path(events(result,"cache").at(0).at("path"))/"fallback"),"fallback omits static and uses subdirectory");
        if(name=="cpu_retry"||name=="cpu_static")require(result.at("status")=="ready","CPU success");
        else require(result.at("status")=="error","non-CPU failure and failed CPU retry are fatal");
        if(name=="cpu_retry") {
            const auto logs=events(result,"log");
            require(std::any_of(logs.begin(),logs.end(),[](const auto& event) {
                return event.at("message").template get<std::string>().find("CPU (static): static rejected")!=std::string::npos;
            }),"CPU static failure remains observable after successful retry");
        }
    }else if(name=="ordered_fallback"||name=="explicit_failure"||name=="exhausted"||name=="fallback_model") {
        input["available"]={"CPU","GPU.0","NPU.0"}; // availability order must not win
        input["preference"]=name=="explicit_failure"?"NPU":"NPU,GPU,NPU,CPU";
        input["pipeline_errors"]={"NPU initialization rejected","GPU initialization rejected"};
        if(name=="exhausted")input["pipeline_errors"]={"npu failed","gpu failed","cpu static failed","cpu fallback failed"};
        if(name=="fallback_model") {
            // Explicit requests keep their bytes; resolved paths may use
            // native separators and omit '.' while identifying the same file.
            input["model"]=text(root/"bundle/./whisper-large-v3-turbo-int8-ov");
        }
        const auto result=observe(input);const auto calls=events(result,"pipeline");
        require(calls.size()==(name=="explicit_failure"?1u:name=="exhausted"?4u:3u),"one attempt per requested available kind plus CPU static retry");
        require(calls[0].at("device")=="NPU","Windows default prefers NPU");
        if(calls.size()>1)require(calls[1].at("device")=="GPU" && calls[2].at("device")=="CPU","ordered deduplicated fallback");
        if(name=="explicit_failure" || name=="exhausted") {
            require(result.at("status")=="error","unavailable initialization fails without unrequested fallback");
            require(result.at("reason").get<std::string>().find(name=="exhausted"?"cpu fallback failed":"NPU initialization rejected")!=std::string::npos,"retain failure details");
        }else {
            require(result.at("selection").at("selected")=="CPU","reported device is initialized device");
            const auto logs=events(result,"log");std::string messages;
            for(const auto& log:logs)messages+=log.at("message").get<std::string>()+'\n';
            require(messages.find("Device fallback: NPU -> GPU")!=std::string::npos &&
                messages.find("Device fallback: GPU -> CPU")!=std::string::npos &&
                messages.find("encoder/decoder placement unverified")!=std::string::npos,"truthful fallback and placement diagnostics");
            require(messages.find("NPU initialization rejected")!=std::string::npos,"initialization failure reported");
            if(name=="fallback_model") {
                const auto requests=events(result,"model");
                require(requests.size()==3,"explicit model resolved once per attempted device");
                for(std::size_t i=0;i<requests.size();++i) {
                    require(requests[i].at("model")==input.at("model") &&
                        requests[i].at("selected")==calls[i].at("device"),"exact explicit model request survives every device attempt");
                    require(fs::equivalent(utf8_path(calls[i].at("model").get<std::string>()),
                        utf8_path(input.at("model").get<std::string>())),"explicit model filesystem identity survives fallback");
                }
            }
            else require(calls[0].at("model")!=calls[1].at("model") && calls[1].at("model")==calls[2].at("model"),"default models follow attempted device");
        }
        // Failure to resolve the requested model on a later device must not
        // silently select another model or continue to CPU.
        input["preference"]="NPU,GPU,CPU";input["model_error"]="forced model failure";input["model_error_device"]="GPU";
        const auto missing=observe(input);
        require(missing.at("status")=="error" && events(missing,"model").size()==2 && events(missing,"pipeline").size()==1,"resolution failure stops ordered fallback");
    }else if(name=="query_failure") {
        input["query_error"]=true;
        const auto query=observe(input);
        require(query.at("status")=="error" && query.at("reason").get<std::string>().find("synthetic driver error")!=std::string::npos && events(query,"model").empty(),"query failure preserves driver error before model setup");
        input.erase("query_error");input["available"]={"NPU","GPU","CPU"};input["interrupt"]=true;
        const auto stopped=observe(input);
        require(stopped.at("status")=="interrupted" && events(stopped,"pipeline").size()==1,"stop must not fall through to a different device");
    }else if(name=="cache_layouts"||name=="cache_unicode") {
        if(name=="cache_unicode")input["environment"]["XDG_CACHE_HOME"]=text(root/utf8_path("cache-\xc3\xa8 \xe6\x97\xa5\xe6\x9c\xac"));
        const auto env=[&](std::string_view key){return input["environment"].value(std::string(key),std::string{});};
        for(const auto* kind:{"CPU","GPU","NPU"}) {
            require(compiled_model_cache_dir(kind,env,CachePlatform::posix)==utf8_path(env("XDG_CACHE_HOME"))/"local-ai-transcribe"/"openvino"/kind,"XDG cache path");
            require(compiled_model_cache_dir(kind,env,CachePlatform::windows)==root/"local/local-ai-transcribe/cache/openvino"/kind,"LOCALAPPDATA cache path");
        }
        input["environment"]["XDG_CACHE_HOME"]="";input["environment"]["LOCALAPPDATA"]="";
        require(compiled_model_cache_dir("CPU",env,CachePlatform::posix)==root/"home/.cache/local-ai-transcribe/openvino/CPU","home POSIX default");
        require(compiled_model_cache_dir("CPU",env,CachePlatform::windows)==root/"home/AppData/Local/local-ai-transcribe/cache/openvino/CPU","home Windows default");
        require(!fs::exists(root/"home")&&!fs::exists(root/"hf-home"),"cache lookup only; Hub roots ignored");
    }else if(name=="model_failure"||name=="offline_model_miss") {
        if(name=="model_failure")input["model_error"]="forced model failure";
        else {input["model"]="custom/missing";input["offline"]=true;}
        const auto result=observe(input);require(result.at("status")=="error"&&events(result,"model").size()==1&&events(result,"cache").empty()&&events(result,"pipeline").empty(),"model failure precedes cache and pipeline effects");
    }else if(name=="cache_failure") {
        write(root/"blocked","not a directory");input["environment"]["XDG_CACHE_HOME"]=text(root/"blocked");input["environment"]["LOCALAPPDATA"]=text(root/"blocked");
        const auto result=observe(input);require(result.at("status")=="error"&&result.at("reason").get<std::string>().starts_with("Cannot create model compilation cache."),"cache failure diagnostic");
        require(events(result,"model").size()==1&&events(result,"pipeline").empty(),"cache failure stops compilation");
    }else if(name=="prepare_order") {
        const auto result=observe(input);std::vector<std::string> kinds;
        for(const auto& event:result["events"])if(event["kind"]!="log")kinds.push_back(event["kind"]);
        require(kinds==std::vector<std::string>{"query","model","cache","pipeline"},"selection/model/cache/pipeline ordering");
        require(events(result,"log").at(5).at("message")=="Selected device: CPU","selected device diagnostic after successful initialization");
    }else throw std::runtime_error("unknown device case");
}
} // namespace
int main(int argc,char** argv) {
    try {
        if(argc==3&&std::string(argv[1])=="--inspect") {
            std::ifstream input(utf8_path(argv[2]));json request;input>>request;std::cout<<observe(request).dump(2)<<'\n';return 0;
        }
        if(argc!=3)return 2;
        const auto root=fs::absolute(utf8_path(argv[2]));fs::create_directories(root);run(argv[1],root);
        std::cout<<argv[1]<<": passed\n";return 0;
    }catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}
