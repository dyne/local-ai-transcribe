#include "ggml_models.hpp"
#include "model_digest.hpp"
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
    const auto canonical=fs::canonical(file,ec);
    if (ec || !fs::is_regular_file(canonical,ec) || ec)
        throw ModelSetupError("Selected GGML model is absent or not a readable regular file.");
    if (!cache.empty()) {
        const auto boundary=fs::canonical(cache,ec);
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

fs::path repository(const fs::path& hub, const GgmlModelIdentity& model) {
    auto repo="models--"+std::string(model.repo);
    repo.replace(repo.find('/'),1,"--");
    return hub/utf8(repo);
}

// Older snapshots are candidates only. Their revision is never trusted as
// evidence of compatibility, even for an LFS blob named after its digest.
std::optional<GgmlModelArtifact> previous_copy(const fs::path& root, const GgmlModelIdentity& model,
                                                const GgmlResolutionOptions& options) {
    const auto candidate = [&](const fs::path& file) -> std::optional<GgmlModelArtifact> {
        std::error_code ec;
        if (!fs::is_regular_file(file,ec) || fs::file_size(file,ec)!=model.bytes || ec) return {};
        try {
            return verify(file,model,"hf-cache",root,options);
        } catch (const ModelSetupError&) {
            if (options.check_cancelled) options.check_cancelled();
            return {};
        }
    };
    if (auto match=candidate(root/"blobs"/utf8(model.sha256))) return match;
    std::error_code ec;
    for (fs::directory_iterator it(root/"snapshots",ec), end; !ec && it!=end; it.increment(ec)) {
        if (options.check_cancelled) options.check_cancelled();
        const auto revision=text(it->path().filename());
        if (revision.size()!=40 || revision.find_first_not_of("0123456789abcdef")!=std::string::npos ||
            revision==model.revision) continue;
        if (auto match=candidate(it->path()/utf8(model.filename))) return match;
    }
    return {};
}

bool has_legacy_export(const fs::path& base, const fs::path& hub) {
    for (const auto* device : {"NPU","CPU"}) {
        const auto name=default_whisper_model_name(device);
        if (is_whisper_export(base/name) || cached_whisper_export("OpenVINO/"+name,hub)) return true;
    }
    return false;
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
    const GgmlModelIdentity* selected=&manifest.front();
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
        if (fs::exists(fs::symlink_status(bundled,ec))) return verify(bundled,*selected,"bundled",{},options);
    }
    const auto hub=hf_cache_root(env);
    const auto root=repository(hub,*selected);
    const auto file=root/"snapshots"/utf8(selected->revision)/utf8(selected->filename);
    std::error_code ec;
    if (fs::exists(fs::symlink_status(file,ec))) return verify(file,*selected,"hf-cache",root,options);
    const bool offline=request.offline || hub_offline(env);
    if (!request.model_arg) {
        if (auto match=previous_copy(root,*selected,options)) return *match;
        // Prefer reusing a verified Turbo. On a cold GPU, avoid acquiring a
        // larger tier than the driver's reported free memory can accommodate.
        const auto budget = options.free_gpu_bytes / (1024 * 1024);
        const bool constrained = request.selected_device=="GPU" && options.free_gpu_bytes &&
            budget < selected->estimated_memory_mib;
        if (options.choose_model || constrained) {
            std::optional<GgmlModelArtifact> cached;
            for (const auto& alternative : manifest.subspan(1)) {
                const auto bundled=request.base_dir/utf8(alternative.filename);
                const auto cache=repository(hub,alternative);
                const auto pinned=cache/"snapshots"/utf8(alternative.revision)/utf8(alternative.filename);
                if (fs::exists(fs::symlink_status(bundled,ec))) cached=verify(bundled,alternative,"bundled",{},options);
                else if (fs::exists(fs::symlink_status(pinned,ec))) cached=verify(pinned,alternative,"hf-cache",cache,options);
                else cached=previous_copy(cache,alternative,options);
                if (constrained && alternative.estimated_memory_mib <= budget) {
                    if (cached) return *cached;
                    selected=&alternative;
                    break;
                }
                if (cached) break;
            }
            if (offline || !options.download) {
                if (cached) return *cached;
            } else if (options.choose_model && (cached || has_legacy_export(request.base_dir,hub))) {
                const ModelOffer offer{cached ? cached->name : "",std::string(selected->name),selected->bytes};
                if (options.choose_model(offer)==ModelChoice::use_cached) {
                    if (!cached) throw ModelSetupError("No compatible Whisper model is cached.");
                    return *cached;
                }
            }
        }
    }
    if (!offline && options.download) {
        const auto downloaded=options.download(*selected);
        // Never trust a downloader's identity assertion: verify its actual bytes.
        if (downloaded.selector != ggml_model_selector(*selected))
            throw ModelSetupError("Downloaded GGML identity does not match the requested model.");
        return verify(downloaded.path,*selected,"hf-cache",root,options);
    }
    throw GgmlCacheMiss(std::string(offline ? "Offline GGML cache miss. " : "GGML acquisition required. ")+
        "Required exact identity: " + ggml_model_selector(*selected) +
        "\nPlace the verified file in the pinned Hub snapshot or pass its local filename. No model was substituted or downloaded.");
}
} // namespace transcribe
