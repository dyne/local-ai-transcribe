#include "ggml_models.hpp"
#include "model_digest.hpp"
#include "native_filesystem.hpp"
#include <algorithm>
#include <array>
#include <fstream>

namespace transcribe {
namespace {
namespace fs = std::filesystem;
constexpr std::array identities{
    GgmlModelIdentity{"large-v3-turbo", "ggerganov/whisper.cpp",
        "5359861c739e955e79d9a303bcbc70fb988958b1", "ggml-large-v3-turbo.bin", "F16",
        "1fc70f774d38eb169993ac391eea357ef47c88757ef72ee5943879b7e8e2bc69",
        1624555275, "MIT", 3000},
    GgmlModelIdentity{"tiny", "ggerganov/whisper.cpp",
        "5359861c739e955e79d9a303bcbc70fb988958b1", "ggml-tiny.bin", "F16",
        "be07e048e1e599ad46341c8d2a135645097a538221678b7acdd1b1919c6e1b21",
        77691713, "MIT", 273}};
fs::path utf8(std::string_view s) { return fs::path(std::u8string(s.begin(), s.end())); }
std::string text(const fs::path& p) { const auto s=p.u8string(); return {s.begin(),s.end()}; }
bool within(const fs::path& file, const fs::path& root) {
    auto a=file.begin();
    for (auto b=root.begin(); b!=root.end(); ++a,++b)
        if (a==file.end() || *a!=*b) return false;
    return true;
}
std::string choices(std::span<const GgmlModelIdentity> manifest) {
    std::string result;
    for (const auto& model:manifest) result += "\n  " + ggml_model_selector(model);
    return result;
}
[[noreturn]] void legacy(std::span<const GgmlModelIdentity> manifest) {
    throw ModelSetupError("Found legacy OpenVINO IR selection. It cannot be loaded by whisper.cpp."
        " The old cache was left intact. Select an explicit compatible GGML file or Hub identity:"
        + choices(manifest) + "\nNo conversion or replacement was performed.");
}
GgmlModelArtifact verify(const fs::path& file, const GgmlModelIdentity& model,
                        std::string source, const fs::path& cache,
                        const GgmlResolutionOptions& options) {
    if (options.check_cancelled) options.check_cancelled();
    if (options.observe_activity) options.observe_activity("Model verification: " + std::string(model.name));
    std::error_code ec;
    const auto canonical=filesystem_canonical(file,ec);
    if (ec || !fs::is_regular_file(canonical,ec) || ec)
        throw ModelSetupError("Selected GGML model is absent or not a readable regular file.");
    if (!cache.empty()) {
        const auto boundary=filesystem_canonical(cache,ec);
        if (ec || !within(canonical,boundary))
            throw ModelSetupError("Selected GGML cache file escapes its repository cache.");
    }
    std::ifstream input(canonical,std::ios::binary);
    std::array<char,4> magic{};
    if (!input.read(magic.data(),magic.size()) || magic!=std::array<char,4>{'l','m','g','g'})
        throw ModelSetupError("Selected model is not a whisper.cpp GGML weight file (invalid GGML header).");
    const auto bytes=fs::file_size(canonical,ec);
    if (ec || bytes!=model.bytes)
        throw ModelSetupError("Selected GGML model has an unexpected size for " + std::string(model.name) + ". Reacquire the exact pinned file.");
    if (model_file_digest(canonical,false,options.check_cancelled)!=model.sha256)
        throw ModelSetupError("Selected GGML model SHA-256 mismatch for " + std::string(model.name) + ". Reacquire the exact pinned file.");
    if (options.observe_activity) options.observe_activity("Model ready: " + std::string(model.name));
    return {canonical,std::string(model.name),ggml_model_selector(model),std::string(model.sha256),std::move(source)};
}
} // namespace
std::span<const GgmlModelIdentity> ggml_model_manifest() { return identities; }
std::string ggml_model_selector(const GgmlModelIdentity& m) {
    return std::string(m.repo)+"@"+std::string(m.revision)+"/"+std::string(m.filename);
}
std::string ggml_model_description(const GgmlModelArtifact& a) {
    return "Selected model: " + a.name + "\nModel file: " + text(a.path);
}
GgmlModelArtifact resolve_ggml_model(const ModelRequest& request, const ModelEnvironment& env,
                                  std::span<const GgmlModelIdentity> manifest,
                                  const GgmlResolutionOptions& options) {
    if (options.check_cancelled) options.check_cancelled();
    if (options.observe_activity) options.observe_activity("Model discovery");
    if (manifest.empty()) throw ModelSetupError("No supported GGML models are configured.");
    const GgmlModelIdentity* selected=&manifest.front(); // device-independent multilingual quality tier
    if (request.model_arg) {
        const auto& arg=*request.model_arg;
        // A URI is never a local path or a repo ID; do not echo credentials or query strings.
        if (arg.find("://")!=std::string::npos)
            throw ModelSetupError("Model URLs are unsupported. Use a local file or a pinned Hub identity." + choices(manifest));
        const auto local=utf8(arg);
        std::error_code ec;
        const auto status=fs::status(local,ec);
        if (!ec && fs::exists(status)) {
            if (text(local.filename()).starts_with("openvino_") &&
                (local.extension()==".xml" || local.extension()==".bin")) legacy(manifest);
            if (fs::is_directory(status)) {
                if (fs::exists(local/"openvino_encoder_model.xml") || is_whisper_export(local)) legacy(manifest);
                throw ModelSetupError("--model requires an explicit GGML file, not a directory. Choose its exact filename.");
            }
            // A renamed explicit file remains identifiable by its pinned size/hash.
            const auto bytes=fs::file_size(local,ec);
            const auto found=std::find_if(manifest.begin(),manifest.end(),[&](const auto& m) {
                return text(local.filename())==m.filename || (!ec && bytes==m.bytes);
            });
            if (found==manifest.end())
                throw ModelSetupError("Local file does not match a supported GGML identity." + choices(manifest));
            return verify(local,*found,"local",{},options);
        }
        if (arg.starts_with("OpenVINO/") || arg.starts_with("OpenVINO\\")) legacy(manifest);
        const auto found=std::find_if(manifest.begin(),manifest.end(),[&](const auto& m) {return arg==ggml_model_selector(m);});
        if (found==manifest.end())
            throw ModelSetupError("Model file was not found or Hub selection is unsupported/ambiguous."
                " Use an existing explicit local file or exact repo@revision/filename; no sibling was selected." + choices(manifest));
        selected=&*found;
    } else {
        const auto bundled=request.base_dir/utf8(selected->filename);
        std::error_code ec;
        if (fs::exists(filesystem_symlink_status(bundled,ec))) return verify(bundled,*selected,"bundled",{},options);
    }
    auto repo="models--"+std::string(selected->repo);
    repo.replace(repo.find('/'),1,"--");
    const auto root=hf_cache_root(env)/utf8(repo);
    const auto file=root/"snapshots"/utf8(selected->revision)/utf8(selected->filename);
    std::error_code ec;
    if (fs::exists(filesystem_symlink_status(file,ec))) return verify(file,*selected,"hf-cache",root,options);
    const bool offline=request.offline || hub_offline(env);
    if (!offline && options.download) {
        const auto downloaded=options.download(*selected);
        // Never trust a downloader's identity assertion: verify its actual bytes.
        if (downloaded.selector != ggml_model_selector(*selected))
            throw ModelSetupError("Downloaded GGML identity does not match the requested model.");
        return verify(downloaded.path,*selected,"hf-cache",root,options);
    }
    throw ModelSetupError(std::string(offline ? "Offline GGML cache miss. " : "GGML acquisition required. ")+
        "Required exact identity: " + ggml_model_selector(*selected) +
        "\nPlace the verified file in the pinned Hub snapshot or pass its local filename. No model was substituted or downloaded.");
}
} // namespace transcribe
