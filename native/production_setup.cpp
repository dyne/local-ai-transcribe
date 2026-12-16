#include "production_setup.hpp"
#include <algorithm>

namespace transcribe {
CliRuntimeFactory production_setup_factory(std::string engine_version, std::stop_token stop,
    const ModelEnvironment& environment, GgmlModelResolver resolver) {
    if (!resolver) resolver = [environment](const ModelRequest& request) {
        return resolve_ggml_model(request, environment);
    };
    return [engine_version = std::move(engine_version), stop, resolve = std::move(resolver)](
        const CliOptions& options, const RuntimeLogger& logger, const PreparationStarted&) -> CliRuntime {
        const auto check = [&] {
            check_interrupted();
            if (stop.stop_requested()) throw Interrupted();
        };
        check();
        if (options.runtime.device_preference == "list") throw DeviceListRequested({"CPU"});
        const auto requested = parse_device_preference(options.runtime.device_preference);
        if (std::find(requested.begin(), requested.end(), "CPU") == requested.end())
            throw ModelSetupError("Production GGML setup supports CPU only; use --device CPU.");
        if (logger) logger("whisper.cpp " + engine_version + "; discovering model identity");
        const auto model = resolve({options.runtime.model_arg, "CPU", options.runtime.base_dir, options.runtime.offline});
        check();
        if (options.runtime.on_model_selected) options.runtime.on_model_selected("CPU", model.name);
        const auto description = ggml_model_description(model);
        if (logger) logger(description);
        // Include identity/path in the ordinary CLI diagnostic even without
        // --verbose; the desktop receives both the selection callback and log.
        throw ModelSetupError(description +
            "\nProduction whisper.cpp runtime migration is pending; no model was loaded.");
    };
}
} // namespace transcribe
