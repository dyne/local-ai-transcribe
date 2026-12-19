#include "production_setup.hpp"
#include "hub_download.hpp"
#include <algorithm>

namespace transcribe {
CliRuntimeFactory production_setup_factory(std::string engine_version, std::stop_token stop,
    const ModelEnvironment& environment, GgmlModelResolver resolver,
    const HubDownloadOptions& transfer_options, std::span<const GgmlModelIdentity> manifest,
    ProductionRuntimeBuilder build_runtime) {
    return [engine_version = std::move(engine_version), stop, environment, transfer_options, manifest,
            resolve = std::move(resolver), build_runtime = std::move(build_runtime)](
        const CliOptions& options, const RuntimeLogger& logger, const PreparationStarted& preparing) -> CliRuntime {
        const auto check = [&] {
            check_interrupted();
            if (stop.stop_requested()) throw Interrupted();
        };
        check();
        const auto requested = parse_device_preference(options.runtime.device_preference);
        // This artifact links the CPU adapter with GPU offload disabled. This
        // is usable build capability, not a claim about hardware in the host.
        if (requested == std::vector<std::string>{"LIST"}) throw DeviceListRequested({"CPU"});
        if (std::find(requested.begin(), requested.end(), "CPU") == requested.end())
            throw ModelSetupError("Production GGML setup supports CPU only; use --device CPU.");
        if (logger) {
            std::string order;
            for (const auto& device : requested) { if (!order.empty()) order += ", "; order += device; }
            logger("Requested device order: " + order);
            logger("Available devices: CPU (this production build; GPU/NPU offload unavailable)");
            logger("Backend: whisper.cpp " + engine_version);
        }
        if (logger) logger("whisper.cpp " + engine_version + "; discovering model identity");
        const ModelRequest request{options.runtime.model_arg, "CPU", options.runtime.base_dir, options.runtime.offline};
        const auto model = [&] {
            try {
                if (resolve) return resolve(request);
                auto transfer=transfer_options;
                if (options.runtime.on_transfer) transfer.on_transfer=options.runtime.on_transfer;
                transfer.check_cancelled=[&, fixture_check=transfer_options.check_cancelled] {
                    check(); if (fixture_check) fixture_check();
                };
                transfer.observe_activity=[&](std::string_view message) {
                    if (logger) logger(std::string(message));
                    if (transfer_options.observe_activity) transfer_options.observe_activity(message);
                };
                transfer.observe_progress=[&](std::string_view file, std::uint64_t received, std::uint64_t total) {
                    if (logger && (!transfer.on_transfer || received==total))
                        logger("Model fetching: "+std::string(file)+" "+transfer_size(received)+" / "+transfer_size(total));
                    if (transfer_options.observe_progress) transfer_options.observe_progress(file,received,total);
                };
                GgmlResolutionOptions resolution;
                resolution.choose_model=options.runtime.choose_model;
                resolution.check_cancelled=transfer.check_cancelled;
                resolution.observe_activity=transfer.observe_activity;
                resolution.download=[&](const GgmlModelIdentity& identity) {
                    return download_hub_ggml(identity,hf_cache_root(environment),huggingface_token(environment),transfer);
                };
                return resolve_ggml_model(request,environment,manifest,resolution);
            } catch (...) {
                if (logger) logger("Model failure: setup did not complete");
                throw;
            }
        }();
        check();
        if (options.runtime.on_model_selected) options.runtime.on_model_selected("CPU", model.name);
        const auto description = ggml_model_description(model);
        if (logger) logger(description);
        if (build_runtime) {
            try {
                auto runtime = build_runtime(options, model, logger, preparing);
                if (runtime.device != "CPU") throw RuntimeCreationError("CPU adapter returned a different device.");
                if (logger) {
                    logger("Selected device: CPU");
                    logger("Acceleration: CPU encoder and decoder; GPU/NPU offload disabled");
                }
                return runtime;
            } catch (const Interrupted&) { throw; }
            catch (const std::exception& error) {
                if (logger) logger("Device initialization failed: CPU: " + std::string(error.what()));
                throw;
            }
        }
        // Include identity/path in the ordinary CLI diagnostic even without
        // --verbose; the desktop receives both the selection callback and log.
        throw ModelSetupError(description +
            "\nProduction whisper.cpp runtime migration is pending; no model was loaded.");
    };
}
} // namespace transcribe
