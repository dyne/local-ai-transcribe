#include "hub_download.hpp"
#include <iostream>

int run(int argc, char** argv) {
    try {
        transcribe::ModelRequest request{std::nullopt, "CPU", std::filesystem::path("."), false};
        transcribe::HubDownloadOptions options;
        std::filesystem::path cache;
        for (int i = 1; i < argc; ++i) {
            const std::string flag(argv[i]);
            if (flag == "--offline") { request.offline = true; continue; }
            if (flag == "--trace") {
                options.observe_response = [](const transcribe::HubTransferEvent& event) {
                    std::cerr << "transfer origin=" << event.origin << " status=" << event.status
                              << " bytes=" << event.bytes << " curl=" << event.curl_code << '\n';
                };
                continue;
            }
            if (flag == "--help") { std::cout << "native-model-fetch --repo ORG/NAME --cache PATH [--offline] [--trace]\n"; return 0; }
            if (i + 1 == argc) throw std::runtime_error("Missing argument value.");
            const std::string value(argv[++i]);
            if (flag == "--repo") request.model_arg = value;
            else if (flag == "--cache") cache = std::filesystem::path(std::u8string(value.begin(), value.end()));
            else throw std::runtime_error("Unknown argument.");
        }
        if (!request.model_arg || cache.empty()) throw std::runtime_error("--repo and --cache are required.");
        const transcribe::ModelEnvironment environment = [&](std::string_view name) {
            if (name == "HF_HUB_CACHE") {
                const auto text = cache.u8string(); return std::string(text.begin(), text.end());
            }
            return transcribe::model_process_environment(name);
        };
        const auto artifact = transcribe::resolve_model_artifact(request, environment,
            [&](const std::string& repo, const std::optional<std::string>& token) {
                return transcribe::download_hub_export(repo, cache, token, options);
            });
        const auto text = artifact.path.u8string();
        std::cout << std::string(text.begin(), text.end()) << '\n' << artifact.source << '\n';
        return 0;
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    std::vector<std::string> arguments;
    for (int i = 0; i < argc; ++i) {
        const auto text = std::filesystem::path(argv[i]).u8string();
        arguments.emplace_back(text.begin(), text.end());
    }
    std::vector<char*> pointers;
    for (auto& argument : arguments) pointers.push_back(argument.data());
    return run(argc, pointers.data());
}
#else
int main(int argc, char** argv) { return run(argc, argv); }
#endif
