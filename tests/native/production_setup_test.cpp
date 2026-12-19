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
void hardware_contract(const fs::path& root) {
    const auto hub = root/"hub";
    const ModelEnvironment env = [&](auto name) {
        return name=="HF_HUB_CACHE" ? path_text(hub) : std::string{};
    };
    using Names = std::vector<std::string>;
    Names devices{"CPU","GPU.0","NPU.0"}, calls, models;
    bool gpu = false, discrete = false, discovery_error = false;
    std::size_t free_bytes = 0;
    enum class Failure { none, npu, all, model, interrupt } failure = Failure::none;
    HardwareLoaders loaders;
    loaders.openvino_devices = [&] {
        if (discovery_error) throw ModelSetupError("no driver");
        return devices;
    };
    loaders.openvino = [&](const CliOptions& o, const auto&, const auto&) {
        const auto device = o.runtime.device_preference;
        calls.push_back("IR "+device);
        models.push_back(o.runtime.model_arg.value());
        if (failure==Failure::interrupt) throw Interrupted();
        if (failure==Failure::model) throw ModelSetupError("bad cache");
        if (failure==Failure::all || (failure==Failure::npu && device=="NPU"))
            throw PipelineInitializationError("unsupported operation");
        return CliRuntime{device,{},{}};
    };
    loaders.cpu = [&](const CliOptions& o, const auto&, const auto&) {
        calls.push_back("GGML CPU");
        models.push_back(o.runtime.model_arg.value_or("auto"));
        return CliRuntime{"CPU",{},{}};
    };
    loaders.gpu = [&]() -> HardwareLoaders::Gpu {
        if (!gpu) return {};
        return {production_setup_factory("fixture",{},env,[&](const ModelRequest& r) {
            require(r.selected_device=="GPU","GGML GPU resolution");
            calls.push_back("GGML GPU");
            models.push_back(r.model_arg.value_or("auto"));
            return GgmlModelArtifact{root/"verified.bin","tiny",{},{},{}};
        },{},ggml_model_manifest(),[&](const auto&,const auto&,const auto&,const auto&) {
            if (failure==Failure::all) throw RuntimeCreationError("GPU memory");
            return CliRuntime{"GPU",{},{}};
        },"synthetic GPU",free_bytes),discrete};
    };
    CliOptions options;
    auto& request = options.runtime;
    request.base_dir = root;
    auto setup = [&] {
        calls.clear();
        models.clear();
        return hardware_setup_factory(loaders,{},env)(options,{},{}).device;
    };
    request.device_preference = "list";
    try {
        hardware_setup_factory(loaders,{},[](auto)->std::string { throw std::runtime_error("list read environment"); })(options,{},{});
        throw std::runtime_error("list started execution");
    } catch (const DeviceListRequested& listed) {
        require(listed.devices==Names{"NPU","GPU","CPU"} && calls.empty(),"list normalizes enumerated devices");
    }
    {
        auto metal = loaders;
        metal.openvino_devices = {};
        int registrations = 0;
        metal.gpu = [&]() -> HardwareLoaders::Gpu { ++registrations; return {}; };
        for (const bool visible : {true,false}) {
            metal.gpu_visible = [visible] { return visible; };
            try {
                hardware_setup_factory(metal,{},env)(options,{},{});
                throw std::runtime_error("device listing started execution");
            } catch (const DeviceListRequested& listed) {
                require(registrations==0,"device listing registered a shader backend");
                require(listed.devices==(visible ? Names{"GPU","CPU"} : Names{"CPU"}),"native GPU visibility");
            }
        }
    }
    request.device_preference = default_device_preference;
    const std::string turbo = "OpenVINO/whisper-large-v3-turbo-int8-ov";
    require(setup()=="NPU" && models==Names{turbo},"prefer NPU with Turbo");
    failure = Failure::npu;
    require(setup()=="GPU" && calls==Names{"IR NPU","IR GPU"} && models==Names{turbo,turbo},"retry Turbo on GPU");
    failure = Failure::all;
    require(setup()=="CPU" && calls==Names{"IR NPU","IR GPU","IR CPU","GGML CPU"},"portable CPU fallback");
    request.device_preference = "GPU,GPU";
    try { setup(); throw std::runtime_error("unrequested CPU fallback"); }
    catch (const RuntimeCreationError&) { require(calls==Names{"IR GPU"},"deduplicate attempts"); }
    request.device_preference = default_device_preference;
    failure = Failure::model;
    try { setup(); throw std::runtime_error("model error swallowed"); }
    catch (const ModelSetupError&) { require(calls==Names{"IR NPU"},"never retry model errors"); }
    failure = Failure::interrupt;
    try { setup(); throw std::runtime_error("interruption swallowed"); }
    catch (const Interrupted&) { require(calls==Names{"IR NPU"},"never retry interruption"); }
    failure = Failure::none;
    discovery_error = true;
    require(setup()=="CPU" && calls==Names{"GGML CPU"},"CPU when driver discovery fails");
    discovery_error = false;
    devices = {"CPU","GPU.1"};
    require(setup()=="GPU" && models==Names{turbo},"prefer Turbo on Intel GPU without NPU");
    request.offline = true;
    require(setup()=="CPU" && calls==Names{"GGML CPU"},"no offline IR acquisition");
    gpu = true;
    discrete = true;
    request.offline = false;
    require(setup()=="GPU" && calls==Names{"GGML GPU"},"dedicated Vulkan GPU before cold integrated Intel GPU");
    free_bytes = 128*1024*1024;
    require(setup()=="CPU" && calls==Names{"GGML CPU"},"skip acquisition on exhausted GPU");
    free_bytes = 0;
    failure = Failure::all;
    require(setup()=="CPU" && models==Names{"auto",path_text(root/"verified.bin")},"no second acquisition after GPU failure");
    failure = Failure::none;
    discrete = false;
    request.offline = true;
    request.model_arg = "explicit.bin";
    require(setup()=="GPU" && calls==Names{"GGML GPU"},"explicit GGML selects native GPU");
    failure = Failure::all;
    require(setup()=="CPU" && models==Names{"explicit.bin","explicit.bin"},"keep GGML on fallback");
    request.model_arg = "OpenVINO/custom";
    try { setup(); throw std::runtime_error("explicit IR replaced"); }
    catch (const RuntimeCreationError&) { require(calls==Names{"IR GPU","IR CPU"},"explicit IR loader only"); }
    failure = Failure::none;
    request.model_arg.reset();
    const auto seed = [&](const std::string& name) {
        const auto dir = hub/("models--OpenVINO--"+name)/"snapshots"/"old";
        fs::create_directories(dir);
        for (auto file : required_whisper_files) std::ofstream(dir/file) << "fixture";
        return path_text(fs::absolute(dir));
    };
    const auto tiny = seed("whisper-tiny-fp16-ov");
    int offers = 0;
    ModelChoice choice = ModelChoice::use_cached;
    request.choose_model = [&](const ModelOffer& offer) {
        ++offers;
        require(offer.cached=="tiny" && offer.device=="GPU","offer identifies cached model and device");
        return choice;
    };
    require(setup()=="GPU" && models==Names{tiny} && !offers,"offline reuse without prompting");
    request.offline = false;
    require(setup()=="GPU" && models==Names{tiny} && offers==1,"keep cached Tiny");
    choice = ModelChoice::download;
    require(setup()=="GPU" && models==Names{turbo} && offers==2,"accept upgrade");
    const auto cached = seed("whisper-large-v3-turbo-int8-ov");
    require(setup()=="GPU" && models==Names{cached} && offers==2,"prefer cached Turbo");
    request.device_preference = "CPU";
    require(setup()=="CPU" && calls==Names{"IR CPU"} && models==Names{cached},"reuse compatible export on CPU");
    request.model_arg = tiny;
    require(setup()=="CPU" && models==Names{tiny},"explicit local IR wins");
}
void run(std::string_view test, const fs::path& root) {
    fs::create_directories(root);
    if(test=="devices") {
        hardware_contract(root/"hardware");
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
        require(resolutions==3 && builds==3 && messages.find("Backend: whisper.cpp synthetic-version / CPU")!=std::string::npos &&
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
