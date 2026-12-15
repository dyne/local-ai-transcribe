#include "models.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <sstream>
#include <utility>
#ifndef _WIN32
#include <pwd.h>
#include <unistd.h>
#endif

namespace transcribe {
namespace {
namespace fs = std::filesystem;

fs::path utf8_path(std::string_view text) {
    return fs::path(std::u8string(text.begin(), text.end()));
}

fs::path local_path(std::string_view text) {
    // pathlib removes empty and '.' components without resolving '..' through
    // symlinks. In particular an explicit empty argument denotes '.'.
    fs::path result;
    for (const auto& part : utf8_path(text)) {
        if (!part.empty() && part != ".") result /= part;
    }
    return result.empty() ? fs::path(".") : result;
}

std::string path_text(const fs::path& path) {
    const auto text = path.u8string();
    return std::string(text.begin(), text.end());
}

std::string first_value(const ModelEnvironment& env, std::string_view a, std::string_view b) {
    auto value = env(a);
    return value.empty() ? env(b) : value;
}

std::string trim(std::string value) {
    const auto whitespace = [](unsigned char ch) { return std::isspace(ch) != 0; };
    value.erase(value.begin(), std::find_if_not(value.begin(), value.end(), whitespace));
    value.erase(std::find_if_not(value.rbegin(), value.rend(), whitespace).base(), value.end());
    return value;
}

std::optional<std::string> parse_repo(std::string text) {
    text = trim(std::move(text));
    if (text.empty() || text.front() == '.' || text.front() == '/' || text.front() == '\\')
        return std::nullopt;
    const bool windows = text.find('\\') != std::string::npos;
    if (windows) {
        // A Windows drive is a separate PureWindowsPath part, including C:foo.
        if (text.size() >= 2 && text[1] == ':') return std::nullopt;
        std::replace(text.begin(), text.end(), '\\', '/');
    }
    std::vector<std::string> parts;
    std::istringstream input(text);
    for (std::string part; std::getline(input, part, '/');) {
        if (part.empty() || part == ".") continue;
        if (part == ".." || part.find(' ') != std::string::npos) return std::nullopt;
        parts.push_back(std::move(part));
    }
    if (parts.size() != 2) return std::nullopt;
    return parts[0] + "/" + parts[1];
}

fs::path repo_cache(const std::string& repo, const fs::path& root) {
    const auto parsed = parse_repo(repo);
    if (!parsed || *parsed != repo) throw ModelSetupError("Invalid Hugging Face repo id: " + repo);
    auto directory = "models--" + repo;
    directory.replace(directory.find('/'), 1, "--");
    return root / utf8_path(directory);
}

bool path_exists(const fs::path& path) {
    std::error_code error;
    return fs::exists(path, error);
}

bool portable_snapshot_name(const std::string& value) {
    // Validate before path composition: a drive-qualified right-hand side can
    // replace the cache prefix on Windows, even without slash characters.
    if (value.empty() || value == "." || value == ".." || value.back() == '.') return false;
    if (!std::all_of(value.begin(), value.end(), [](unsigned char ch) {
        return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
               (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' || ch == '.';
    })) return false;
    const auto component = utf8_path(value);
    if (component.has_root_path() || component.has_parent_path() || component.filename() != component)
        return false;
    auto stem = value.substr(0, value.find('.'));
    std::transform(stem.begin(), stem.end(), stem.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::toupper(ch)); });
    if (stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL") return false;
    if (stem.size() == 4 && (stem.starts_with("COM") || stem.starts_with("LPT")) &&
        stem[3] >= '1' && stem[3] <= '9') return false;
    return true;
}

std::string missing_diagnostic(const fs::path& path) {
    std::string message = "Missing required files: ";
    bool first = true;
    for (const auto& file : missing_whisper_files(path)) {
        if (!first) message += ", ";
        message += file;
        first = false;
    }
    return message;
}
} // namespace

std::string model_process_environment(std::string_view name) {
#ifdef _WIN32
    const std::wstring key(name.begin(), name.end());
    wchar_t* buffer = nullptr;
    if (_wdupenv_s(&buffer, nullptr, key.c_str()) != 0) return {};
    const std::unique_ptr<wchar_t, decltype(&std::free)> value(buffer, &std::free);
    return value ? path_text(fs::path(value.get())) : "";
#else
    const std::string key(name);
    const auto* value = std::getenv(key.c_str());
    return value ? value : "";
#endif
}

std::vector<std::string> missing_whisper_files(const fs::path& path) {
    std::vector<std::string> missing;
    for (const auto file : required_whisper_files) {
        if (!path_exists(path / file)) missing.emplace_back(file);
    }
    return missing;
}

bool is_whisper_export(const fs::path& path) {
    return missing_whisper_files(path).empty();
}

fs::path hf_cache_root(const ModelEnvironment& env) {
    auto explicit_root = first_value(env, "HF_HUB_CACHE", "HUGGINGFACE_HUB_CACHE");
    if (!explicit_root.empty()) return utf8_path(explicit_root);
    const auto hf_home = env("HF_HOME");
    if (!hf_home.empty()) return utf8_path(hf_home) / "hub";
#ifdef _WIN32
    auto home = env("USERPROFILE");
    if (home.empty()) home = env("HOMEDRIVE") + env("HOMEPATH");
#else
    auto home = env("HOME");
    if (home.empty()) {
        if (const auto* account = getpwuid(getuid())) home = account->pw_dir;
    }
#endif
    if (home.empty()) throw ModelSetupError("Cannot determine home directory for Hugging Face cache.");
    return utf8_path(home) / ".cache" / "huggingface" / "hub";
}

std::optional<std::string> huggingface_token(const ModelEnvironment& env) {
    auto token = first_value(env, "HF_TOKEN", "HUGGINGFACE_HUB_TOKEN");
    if (token.empty()) return std::nullopt;
    return token;
}

bool hub_offline(const ModelEnvironment& env) {
    auto value = first_value(env, "HF_HUB_OFFLINE", "TRANSFORMERS_OFFLINE");
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return value == "1" || value == "ON" || value == "YES" || value == "TRUE";
}

std::optional<fs::path> cached_whisper_export(const std::string& repo_id, const fs::path& root) {
    const auto cache = repo_cache(repo_id, root);
    const auto snapshots = cache / "snapshots";
    // Hub local-only resolution selects refs/main first. A stale/partial ref
    // then falls through to the application's newest-valid-snapshot search.
    std::ifstream ref(cache / "refs" / "main", std::ios::binary);
    std::string revision;
    if (ref) {
        std::ostringstream bytes;
        bytes << ref.rdbuf();
        revision = bytes.str();
        // Accept only portable, unqualified names in refs/main. Invalid refs
        // retain the same newest-valid-snapshot fallback as stale/partial refs.
        if (portable_snapshot_name(revision)) {
            const auto selected = snapshots / utf8_path(revision);
            if (is_whisper_export(selected)) return selected;
        }
    }
    std::error_code error;
    fs::directory_iterator entries(snapshots, error);
    if (error) return std::nullopt;
    std::vector<std::pair<fs::file_time_type, fs::path>> candidates;
    for (const auto& entry : entries) {
        if (!entry.is_directory(error) || error) { error.clear(); continue; }
        const auto modified = entry.last_write_time(error);
        if (!error) candidates.emplace_back(modified, entry.path());
        error.clear();
    }
    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const auto& a, const auto& b) { return a.first > b.first; });
    for (const auto& [modified, path] : candidates) {
        (void)modified;
        if (is_whisper_export(path)) return path;
    }
    return std::nullopt;
}

std::string default_whisper_model_name(std::string_view device) {
    return device == "NPU" ? "whisper-large-v3-turbo-int8-ov" : "whisper-tiny-fp16-ov";
}

ModelArtifact resolve_model_artifact(const ModelRequest& request, const ModelEnvironment& env,
                                     const ModelDownload& download) {
    const auto& device = request.selected_device;
    if (device != "CPU" && device != "GPU" && device != "NPU")
        throw ModelSetupError("Unsupported model device: " + device);
    const auto name = default_whisper_model_name(device);
    const std::string default_repo = "OpenVINO/" + name;
    std::string repo = default_repo;
    const auto bundled = request.base_dir / name;
    if (!request.model_arg) {
        if (is_whisper_export(bundled)) return {bundled, "bundled", default_repo};
    } else {
        const auto local = local_path(*request.model_arg);
        if (path_exists(local)) {
            if (!is_whisper_export(local))
                throw ModelSetupError("Model directory is not an OpenVINO Whisper export: " + path_text(local) +
                                      "\n" + missing_diagnostic(local));
            return {local, "local", std::nullopt};
        }
        const auto parsed = parse_repo(*request.model_arg);
        if (!parsed)
            throw ModelSetupError("Model directory not found: " + path_text(local) +
                "\nIf this is a local path, verify it exists and contains openvino_encoder_model.xml."
                "\nIf this is a Hugging Face repo id, use the form org/name (for example OpenVINO/whisper-tiny-fp16-ov).");
        repo = *parsed;
    }
    if (const auto cached = cached_whisper_export(repo, hf_cache_root(env)))
        return {*cached, "hf-cache", repo};
    if (request.offline || hub_offline(env)) {
        std::string detail;
        if (request.model_arg) {
            detail = "Requested repo: " + repo +
                "\nThe requested repo was not found in the shared Hugging Face cache."
                "\nDisable --offline to download from Hugging Face.";
        } else {
            detail = "Selected device: " + device + "\nExpected local model: " + path_text(bundled) +
                "\nChecked Hugging Face cache for: " + repo +
                "\nDisable --offline to download default model: " + repo;
        }
        throw ModelSetupError("Model download required but offline mode is enabled.\n" + detail);
    }
    if (!download) throw ModelSetupError("Model download is unavailable.");
    auto artifact = download(repo, huggingface_token(env));
    if (!is_whisper_export(artifact.path))
        throw ModelSetupError("Downloaded model is not an OpenVINO Whisper export: " + repo +
                              "\nDownloaded path: " + path_text(artifact.path) + "\n" + missing_diagnostic(artifact.path));
    if (artifact.repo_id && *artifact.repo_id != repo)
        throw ModelSetupError("Downloaded model identity does not match requested repo: " + repo);
    artifact.repo_id = repo;
    return artifact;
}

} // namespace transcribe
