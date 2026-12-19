#include "production_setup.hpp"
#include <algorithm>

namespace transcribe {
namespace {
bool supports(const std::vector<std::string>& devices, const std::string& kind) {
    return std::any_of(devices.begin(), devices.end(), [&](const auto& device) {
        return device == kind || device.starts_with(kind + ".");
    });
}

bool explicit_ir(const std::string& arg) {
    if (arg.find("://") != std::string::npos) return false;
    std::error_code ec;
    const auto path = path_from_utf8(arg);
    if (std::filesystem::exists(path, ec)) return is_whisper_export(path);
    return arg.starts_with("OpenVINO/") && arg.find('@') == std::string::npos;
}

std::optional<std::string> cached_ir(const RuntimeRequest& request, const ModelEnvironment& env,
                                     const std::string& name) {
    const auto bundled = request.base_dir / name;
    if (is_whisper_export(bundled)) return path_text(std::filesystem::absolute(bundled));
    if (auto path = cached_whisper_export("OpenVINO/" + name, hf_cache_root(env)))
        return path_text(std::filesystem::absolute(*path));
    return {};
}

struct ModelSelection {
    std::optional<std::string> ir;
    std::optional<std::string> ggml;
};

// Make the download decision once, before the first OpenVINO attempt. A
// fallback within OpenVINO reuses the same export and never asks again.
ModelSelection select_model(const RuntimeRequest& request, const std::string& kind,
                            const ModelEnvironment& env, const RuntimeLogger& log,
                            const std::function<void()>& check, bool can_use_ggml, bool discrete_gpu) {
    const auto turbo = default_whisper_model_name("NPU");
    if (auto path = cached_ir(request,env,turbo)) return {path,{}};
    const auto tiny = cached_ir(request,env,default_whisper_model_name("CPU"));
    if (kind=="CPU" || request.offline || hub_offline(env)) return {tiny,{}};
    if (tiny) {
        if (!request.choose_model || request.choose_model({"tiny","OpenVINO Turbo INT8",0,kind})==ModelChoice::use_cached)
            return {tiny,{}};
    } else {
        if (kind=="GPU" && discrete_gpu) return {};
        if (can_use_ggml) {
            GgmlResolutionOptions lookup;
            lookup.check_cancelled = check;
            lookup.observe_activity = [&](auto message) { if (log) log(std::string(message)); };
            lookup.choose_model = [](const ModelOffer&) { return ModelChoice::use_cached; };
            try {
                const auto local = resolve_ggml_model({{}, "CPU",request.base_dir,true},env,ggml_model_manifest(),lookup);
                if (!request.choose_model ||
                    request.choose_model({local.name,"OpenVINO Turbo INT8",0,kind})==ModelChoice::use_cached)
                    return {{},path_text(local.path)};
            } catch (const GgmlCacheMiss&) {}
        }
    }
    return {"OpenVINO/" + turbo,{}};
}
} // namespace

CliRuntimeFactory hardware_setup_factory(HardwareLoaders loaders, std::stop_token stop, const ModelEnvironment& env) {
    return [loaders=std::move(loaders),stop,env](const CliOptions& options, const RuntimeLogger& log,
                                               const PreparationStarted& preparing) -> CliRuntime {
        const auto check = [&] {
            check_interrupted();
            if (stop.stop_requested()) throw Interrupted();
        };
        check();
        const auto& request = options.runtime;
        const auto requested = parse_device_preference(request.device_preference);
        const bool list = requested.front()=="LIST";
        const bool ir = !list && loaders.openvino && request.model_arg && explicit_ir(*request.model_arg);
        const bool ggml = !list && request.model_arg && !ir;
        std::vector<std::string> devices;
        HardwareLoaders::Gpu gpu;
        if (!ggml && loaders.openvino_devices && loaders.openvino) {
            try { devices = loaders.openvino_devices(); }
            catch (const Interrupted&) { throw; }
            catch (const std::exception& e) {
                if (log) log("Device discovery failed for OpenVINO: " + std::string(e.what()));
            }
        }
        check();
        bool gpu_visible = false;
        if (!ir && loaders.gpu && (list || supports(requested,"GPU"))) {
            try {
                if (list && loaders.gpu_visible) gpu_visible = loaders.gpu_visible();
                else gpu = loaders.gpu();
            }
            catch (const Interrupted&) { throw; }
            catch (const std::exception& e) {
                if (log) log("Device discovery failed for whisper.cpp GPU: " + std::string(e.what()));
            }
        }
        check();
        std::vector<std::string> available;
        if (supports(devices,"NPU")) available.push_back("NPU");
        if (gpu_visible || gpu.create || supports(devices,"GPU")) available.push_back("GPU");
        if (!ir || supports(devices,"CPU")) available.push_back("CPU");
        if (list) throw DeviceListRequested(available);
        if (log) {
            std::string names;
            for (const auto& name : available) names += (names.empty() ? "" : ", ") + name;
            log("Requested device order: " + request.device_preference);
            log("Available devices: " + names);
        }
        ModelSelection selection;
        if (ir) selection.ir = request.model_arg;
        if (ggml) selection.ggml = request.model_arg;
        bool decided = request.model_arg.has_value();
        const bool can_use_ggml = supports(requested,"CPU") || (gpu.create && supports(requested,"GPU"));
        std::string failed, reason;
        std::vector<std::string> tried;
        for (const auto& kind : requested) {
            check();
            if (!supports(available,kind) || supports(tried,kind)) continue;
            tried.push_back(kind);
            auto attempt = [&](const CliRuntimeFactory& factory, const std::string& engine,
                               const std::optional<std::string>& model) -> std::optional<CliRuntime> {
                check();
                auto input = options;
                input.runtime.device_preference = kind;
                input.runtime.model_arg = model;
                const auto label = engine + " " + kind;
                if (log && !failed.empty()) log("Device fallback: " + failed + " -> " + label);
                try {
                    auto runtime = factory(input,log,preparing);
                    check();
                    if (runtime.device != kind) throw RuntimeCreationError("Loader returned an unexpected device");
                    return runtime;
                } catch (const GgmlInitializationError& e) {
                    // Reuse even a low-memory tier on CPU without fetching Turbo.
                    if (!request.model_arg && !e.verified_model.empty())
                        selection.ggml = path_text(e.verified_model);
                    reason = e.what();
                } catch (const PipelineInitializationError& e) { reason = e.what(); }
                  catch (const RuntimeCreationError& e) { reason = e.what(); }
                check();
                failed = label;
                if (log) log("Device initialization failed: " + label + ": " + reason);
                return {};
            };
            if (!selection.ggml && supports(devices,kind)) {
                if (!decided) {
                    selection = select_model(request,kind,env,log,check,can_use_ggml,gpu.discrete);
                    decided = selection.ir || selection.ggml || kind!="CPU";
                }
                if (selection.ir) {
                    if (auto result=attempt(loaders.openvino,"OpenVINO",selection.ir)) return *result;
                }
            }
            if (ir) continue;
            if (kind=="GPU" && gpu.create) {
                if (auto result=attempt(gpu.create,"whisper.cpp",selection.ggml)) return *result;
            }
            if (kind=="CPU") {
                if (auto result=attempt(loaders.cpu,"whisper.cpp",selection.ggml)) return *result;
            }
        }
        if (!failed.empty()) throw RuntimeCreationError(failed + ": " + reason);
        throw ModelSetupError("No requested device has a compatible runtime and model. Check --device list and offline caches.");
    };
}
} // namespace transcribe
