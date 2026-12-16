#include "production_setup.hpp"
#include "model_digest.hpp"
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>

namespace {
namespace fs = std::filesystem;
using namespace transcribe;
void require(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
void run(std::string_view test, const fs::path& root) {
    fs::create_directories(root);
    if(test=="devices") {
        std::size_t resolutions=0, builds=0;
        bool fail=false;
        std::string messages;
        auto factory=production_setup_factory("synthetic-version",{},
            [](auto) -> std::string { throw std::runtime_error("list touched environment"); },
            [&](const ModelRequest& request) {
                ++resolutions;
                require(request.selected_device=="CPU","CPU only usable capability");
                return GgmlModelArtifact{};
            },{},ggml_model_manifest(),
            [&](const auto&,const auto&,const auto&,const auto&) {
                ++builds;
                if(fail)throw RuntimeCreationError("synthetic CPU initialization failure");
                return CliRuntime{"CPU",{}, {}};
            });
        CliOptions options;
        RuntimeLogger log=[&](const auto& line){messages+=line+'\n';};
        for(const auto* raw:{"list"," LIST ","LiSt"}) {
            options.runtime.device_preference=raw;
            try { (void)factory(options,log,{});throw std::runtime_error("list did not terminate"); }
            catch(const DeviceListRequested& listed) { require(listed.devices==std::vector<std::string>{"CPU"},"list usable build capabilities only"); }
        }
        for(const auto* raw:{"GPU","NPU","GPU,NPU"}) {
            options.runtime.device_preference=raw;
            try { (void)factory(options,log,{});throw std::runtime_error("explicit unsupported device accepted"); }
            catch(const ModelSetupError& e) { require(std::string(e.what()).find("CPU only")!=std::string::npos,"unsupported explicit device diagnostic"); }
        }
        require(resolutions==0 && builds==0 && messages.empty(),"list and unavailable request precede all model setup");
        for(const auto* raw:{"NPU,GPU,CPU"," CPU,GPU ","GPU,CPU,GPU"}) {
            options.runtime.device_preference=raw;
            require(factory(options,log,{}).device=="CPU","preference selects only supported CPU");
        }
        require(resolutions==3 && builds==3 && messages.find("GPU/NPU offload unavailable")!=std::string::npos &&
            messages.find("Acceleration: CPU encoder and decoder; GPU/NPU offload disabled")!=std::string::npos,"CPU build limitation and placement reported");
        fail=true;messages.clear();options.runtime.device_preference="GPU,CPU";
        try { (void)factory(options,log,{});throw std::runtime_error("initialization failure accepted"); }
        catch(const RuntimeCreationError&) {}
        require(resolutions==4 && builds==4 && messages.find("Device initialization failed: CPU: synthetic CPU initialization failure")!=std::string::npos &&
            messages.find("Acceleration:")==std::string::npos,"failed initialization has no successful acceleration report or hidden fallback");
        return;
    }
    const auto model_path = root/fs::path(u8"音声 ggml-tiny.bin");
    const std::string bytes = "lmggsynthetic-setup-only";
    std::ofstream(model_path, std::ios::binary) << bytes;
    const auto digest = model_bytes_digest(bytes, false);
    const std::array manifest{GgmlModelIdentity{"tiny", "fixture/models",
        "0123456789012345678901234567890123456789", "ggml-tiny.bin", "F16",
        digest, bytes.size(), "MIT", 273}};
    const ModelEnvironment env = [&](auto name) {
        return name=="HF_HUB_CACHE" ? path_text(root/"empty-cache") : std::string{};
    };
    std::size_t resolutions = 0;
    GgmlModelResolver resolver;
    if(test=="cli" || test=="desktop") {
        resolver = [&](const ModelRequest& request) {
            ++resolutions;
            require(request.selected_device=="CPU" && request.base_dir==root && request.offline,
                    "factory must forward setup options");
            return resolve_ggml_model(request, env, manifest);
        };
    }
    // Missing/legacy cases exercise the factory's ordinary compiled resolver.
    const auto factory = production_setup_factory("synthetic-version", {}, env, std::move(resolver));
    std::string selected_device, selected_name, activity;
    std::size_t preparations = 0;
    CliOptions options; options.runtime.base_dir=root; options.runtime.offline=true;
    options.runtime.model_arg=path_text(model_path);
    options.runtime.on_model_selected = [&](auto device, auto name) {
        selected_device=device; selected_name=name;
    };
    RuntimeLogger logger = [&](const auto& message) {activity += message+'\n';};
    if(test=="legacy") {
        const auto ir=root/"legacy-ir"; fs::create_directories(ir);
        std::ofstream(ir/"openvino_encoder_model.xml") << "synthetic IR";
        options.runtime.model_arg=path_text(ir);
    }
    if(test=="missing") options.runtime.model_arg=path_text(root/"missing.bin");
    if(test=="cli") {
        const auto media=root/"synthetic.wav"; std::ofstream(media) << "synthetic setup input";
        std::istringstream input; std::ostringstream output, errors;
        BatchObserver observer;
        observer.runtime_message=logger;
        const auto status=run_cli({path_text(media),"--offline","--model",path_text(model_path)}, root,
            factory,input,output,errors,false,false,false,observer);
        require(status==3,"pending setup refusal exit");
        require(errors.str().find("Selected model: tiny")!=std::string::npos &&
                errors.str().find(path_text(fs::canonical(model_path)))!=std::string::npos &&
                errors.str().find("runtime migration is pending; no model was loaded")!=std::string::npos,
                "ordinary CLI diagnostic must report identity/path before pending refusal");
        require(!fs::exists(root/"synthetic.srt") && output.str().empty(),"setup must not create transcript");
    } else {
        try { (void)factory(options,logger,[&](const auto&) {++preparations;});
              throw std::runtime_error("factory should refuse engine creation"); }
        catch(const ModelSetupError& e) {
            const std::string error=e.what();
            if(test=="desktop") {
                require(error.find("runtime migration is pending; no model was loaded")!=std::string::npos,"pending refusal");
                require(selected_device=="CPU" && selected_name=="tiny","desktop selected-model callback");
                require(activity.find("Selected model: tiny")!=std::string::npos &&
                        activity.find(path_text(fs::canonical(model_path)))!=std::string::npos,"desktop log identity/path");
            } else {
                require(test=="legacy" || test=="missing","unknown case");
                require(error.find(test=="legacy" ? "legacy OpenVINO IR" : "Model file was not found")!=std::string::npos,"actionable resolution error");
                require(error.find("migration is pending")==std::string::npos && selected_name.empty(),"resolution error precedes pending refusal");
            }
        }
    }
    require(resolutions==((test=="cli" || test=="desktop") ? 1u : 0u) && preparations==0,
            "resolve once through chosen seam and never prepare an engine");
}
} // namespace
int main(int argc,char** argv) {
    try {if(argc!=3) throw std::runtime_error("case and work required"); run(argv[1],fs::path(argv[2]));}
    catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
    return 0;
}
