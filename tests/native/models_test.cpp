#include "models.hpp"
#include "FilesystemFixtures.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <string>

namespace {
namespace fs = std::filesystem;
using namespace transcribe;

fs::path utf8_path(std::string_view text) {
    return fs::path(std::u8string(text.begin(), text.end()));
}

std::string utf8_text(const fs::path& path) {
    const auto text = path.u8string();
    return std::string(text.begin(), text.end());
}

std::string diagnostic_text(std::string value) {
#ifdef _WIN32
    // Both separators name the same Windows path; keep mixed-separator input
    // coverage and compare diagnostic content independently of its spelling.
    std::replace(value.begin(),value.end(),'\\','/');
#endif
    return value;
}

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

void write(const fs::path& path, const std::string& bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary);
    output << bytes;
    if (!output) throw std::runtime_error("write fixture " + utf8_text(path));
}

fs::path make_export(const fs::path& path) {
    fs::create_directories(path);
    for (const auto name : required_whisper_files) write(path / name, "oracle fixture");
    return path;
}

struct Fixture {
    fs::path root;
    std::map<std::string, std::string> values;
    ModelRequest request;
    int downloads = 0;
    std::string downloaded_repo;
    std::optional<std::string> downloaded_token;
    ModelEnvironment environment = [this](std::string_view key) {
        const auto found = values.find(std::string(key));
        return found == values.end() ? std::string{} : found->second;
    };
    ModelDownload download = [this](const std::string& repo, const std::optional<std::string>& token) {
        ++downloads;
        downloaded_repo = repo;
        downloaded_token = token;
        return ModelArtifact{make_export(root / "downloaded"), "download", repo};
    };

    explicit Fixture(fs::path directory) : root(std::move(directory)) {
        fs::create_directories(root);
        values["HF_HUB_CACHE"] = utf8_text(root / "hub");
        values["HOME"] = values["USERPROFILE"] = utf8_text(root / "home");
        request = {std::nullopt, "CPU", root / "bin", false};
    }

    fs::path cache(const std::string& repo, const std::string& revision, bool complete = true) {
        auto name = "models--" + repo;
        name.replace(name.find('/'), 1, "--");
        auto path = hf_cache_root(environment) / name / "snapshots" / revision;
        if (complete) return make_export(path);
        fs::create_directories(path);
        write(path / "config.json", "partial");
        return path;
    }

    ModelArtifact resolve() { return resolve_model_artifact(request, environment, download); }

    void expect(const fs::path& path, const std::string& source, std::optional<std::string> repo) {
        const auto artifact = resolve();
        require(artifact.path == path && artifact.source == source && artifact.repo_id == repo,
                "model selection identity/path/source");
    }

    std::string failure(const std::string& message) {
        try { (void)resolve(); }
        catch (const ModelSetupError& error) {
            require(diagnostic_text(error.what()).find(diagnostic_text(message)) != std::string::npos,
                    "expected diagnostic: " + message + "; got: " + error.what());
            return error.what();
        }
        throw std::runtime_error("expected ModelSetupError: " + message);
    }
};

const std::string cpu_repo = "OpenVINO/whisper-tiny-fp16-ov";
const std::string npu_repo = "OpenVINO/whisper-large-v3-turbo-int8-ov";

void run(const std::string& name, Fixture& f) {
    if (name == "required_files") {
        const auto path = make_export(f.root / "model");
        require(is_whisper_export(path), "complete export");
        for (const auto file : required_whisper_files) {
            fs::remove(path / file);
            require(missing_whisper_files(path) == std::vector<std::string>{std::string(file)},
                    "exact required filename diagnostic");
            write(path / file, "restored");
        }
    } else if (name.starts_with("bundled_")) {
        f.request.selected_device = name.substr(8);
        const auto repo = f.request.selected_device == "NPU" ? npu_repo : cpu_repo;
        const auto path = make_export(f.request.base_dir / repo.substr(repo.find('/') + 1));
        f.cache(repo, "cache");
        f.expect(path, "bundled", repo);
        f.request.offline = true;
        f.expect(path, "bundled", repo);
    } else if (name == "local_valid" || name == "local_repo_collision") {
        const auto path = make_export(f.root / "org" / "model");
        f.request.model_arg = utf8_text(path);
        if (name == "local_repo_collision") {
            fs::current_path(f.root);
            f.request.model_arg = "org/model";
        }
        make_export(f.request.base_dir / "whisper-tiny-fp16-ov");
        f.cache(cpu_repo, "cache");
        f.expect(utf8_path(*f.request.model_arg), "local", std::nullopt);
        f.request.offline = true;
        f.expect(utf8_path(*f.request.model_arg), "local", std::nullopt);
    } else if (name == "empty_local") {
        fs::current_path(f.root);
        f.request.model_arg = "";
        f.failure("Model directory is not an OpenVINO Whisper export: .");
    } else if (name == "unicode_paths") {
        const auto path = make_export(f.root / utf8_path("mod\xc3\xa8le \xe6\x97\xa5\xe6\x9c\xac"));
        f.request.model_arg = utf8_text(path);
        f.expect(path, "local", std::nullopt);
        fs::remove(path / "config.json");
        f.failure("Model directory is not an OpenVINO Whisper export: " + utf8_text(path));
        write(path / "config.json", "restored");
        f.request.model_arg = std::nullopt;
        f.values["HF_HUB_CACHE"] = utf8_text(f.root / utf8_path("cache-\xc3\xa8"));
        const auto cached = f.cache(cpu_repo, "cache");
        f.expect(cached, "hf-cache", cpu_repo);
    } else if (name == "local_incomplete" || name == "local_file") {
        const auto path = f.root / "org" / "model";
        if (name == "local_file") write(path, "not a directory");
        else write(path / "config.json", "partial");
        f.request.model_arg = utf8_text(path);
        f.cache(cpu_repo, "valid");
        const auto error = f.failure("Model directory is not an OpenVINO Whisper export: " + utf8_text(path));
        require(error.find("Missing required files: openvino_encoder_model.xml, openvino_encoder_model.bin") != std::string::npos,
                "ordered missing-file diagnostic");
        if (name == "local_incomplete") require(error.find(", config.json") == std::string::npos, "present config excluded");
    } else if (name == "default_cache" || name == "npu_cache" || name == "explicit_cache") {
        const auto repo = name == "npu_cache" ? npu_repo : name == "explicit_cache" ? "custom/export" : cpu_repo;
        if (name == "npu_cache") f.request.selected_device = "NPU";
        if (name == "explicit_cache") {
            f.request.model_arg = repo;
            make_export(f.request.base_dir / "whisper-tiny-fp16-ov");
            f.cache(cpu_repo, "other");
        }
        const auto path = f.cache(repo, "warm");
        f.expect(path, "hf-cache", repo);
        f.request.offline = true;
        f.expect(path, "hf-cache", repo);
    } else if (name == "offline_default_miss" || name == "npu_no_old_fallback" || name == "offline_repo_miss") {
        f.request.offline = true;
        if (name == "offline_repo_miss") {
            f.request.model_arg = "custom/missing";
            f.cache(cpu_repo, "other");
            f.failure("Requested repo: custom/missing");
        } else {
            if (name == "npu_no_old_fallback") {
                f.request.selected_device = "NPU";
                make_export(f.request.base_dir / "whisper-base.en-int8-ov");
                f.cache(cpu_repo, "other");
            }
            const auto error = f.failure("offline mode is enabled");
            require(error.find(f.request.selected_device == "NPU" ? npu_repo : cpu_repo) != std::string::npos,
                    "offline error identifies default repo");
        }
    } else if (name == "online_default_miss" || name == "online_npu_miss" || name == "online_explicit_miss") {
        auto repo = cpu_repo;
        if (name == "online_npu_miss") { repo = npu_repo; f.request.selected_device = "NPU"; }
        if (name == "online_explicit_miss") {
            repo = "custom/only-this-model";
            f.request.model_arg = repo;
            f.cache(cpu_repo, "other");
            make_export(f.request.base_dir / "whisper-tiny-fp16-ov");
        }
        f.expect(f.root / "downloaded", "download", repo);
        require(f.downloads == 1 && f.downloaded_repo == repo, "one request with selected identity");
        return;
    } else if (name == "download_wrong_identity") {
        f.request.model_arg = "custom/selected";
        f.download = [&f](const auto&, const auto&) {
            ++f.downloads;
            return ModelArtifact{make_export(f.root / "downloaded"), "download", "wrong/identity"};
        };
        f.failure("Downloaded model identity does not match requested repo: custom/selected");
        require(f.downloads == 1, "one transfer; no model fallback");
        return;
    } else if (name == "download_invalid") {
        f.download = [&f](const auto&, const auto&) {
            ++f.downloads;
            return ModelArtifact{f.root / "partial", "download", "wrong/identity"};
        };
        f.failure("Downloaded model is not an OpenVINO Whisper export: " + cpu_repo);
        require(f.downloads == 1, "one invalid transfer");
        return;
    } else if (name == "no_downloader") {
        f.download = {};
        f.failure("Model download is unavailable.");
    } else if (name == "cache_roots") {
        f.values["HUGGINGFACE_HUB_CACHE"] = utf8_text(f.root / "legacy");
        f.values["HF_HOME"] = utf8_text(f.root / "hf-home");
        const std::array<fs::path, 4> expected{f.root / "hub", f.root / "legacy", f.root / "hf-home" / "hub",
            f.root / "home" / ".cache" / "huggingface" / "hub"};
        const std::array<std::string, 4> remove{"HF_HUB_CACHE", "HUGGINGFACE_HUB_CACHE", "HF_HOME", "unused"};
        for (std::size_t i = 0; i < expected.size(); ++i) {
            require(hf_cache_root(f.environment) == expected[i], "cache root priority");
            const auto path = f.cache(cpu_repo, "root-test");
            f.expect(path, "hf-cache", cpu_repo);
            f.values[remove[i]] = "";
        }
#ifdef _WIN32
        f.values["USERPROFILE"] = "";
        f.values["HOMEDRIVE"] = "Z:";
        f.values["HOMEPATH"] = "\\profile";
        require(hf_cache_root(f.environment) == fs::path("Z:\\profile") / ".cache" / "huggingface" / "hub",
                "Windows drive/home fallback");
#endif
    } else if (name == "tokens") {
        for (const auto& pair : {std::pair{"primary-synthetic", "legacy-synthetic"},
                                 std::pair{"", "legacy-synthetic"}, std::pair{"", ""}}) {
            f.values["HF_TOKEN"] = pair.first;
            f.values["HUGGINGFACE_HUB_TOKEN"] = pair.second;
            f.resolve();
            const std::string expected = *pair.first ? pair.first : pair.second;
            require(f.downloaded_token == (expected.empty() ? std::nullopt : std::optional(expected)),
                    "token priority passed only to transfer boundary");
        }
        require(f.downloads == 3, "three controlled token transfers");
        return;
    } else if (name == "offline_environment") {
        for (const auto* key : {"HF_HUB_OFFLINE", "TRANSFORMERS_OFFLINE"}) {
            for (const auto* value : {"1", "on", "YES", "tRuE"}) {
                f.values.clear();
                f.values["HF_HUB_CACHE"] = utf8_text(f.root / "hub");
                f.values[key] = value;
                f.failure("offline mode is enabled");
            }
        }
        f.values["HF_HUB_OFFLINE"] = "0";
        f.values["TRANSFORMERS_OFFLINE"] = "1";
        require(!hub_offline(f.environment), "first nonempty Hub variable wins even when false");
        f.values["HF_HUB_OFFLINE"] = "";
        require(hub_offline(f.environment), "empty Hub variable allows legacy offline value");
        const auto path = f.cache(cpu_repo, "offline-hit");
        f.expect(path, "hf-cache", cpu_repo);
    } else if (name == "refs_main" || name == "stale_ref" || name == "partial_ref" ||
               name == "newest_partial" || name == "unsafe_ref") {
        const auto old = f.cache(cpu_repo, "older");
        const auto newer = f.cache(cpu_repo, "newer");
        filesystem_fixture::modified(old, std::chrono::system_clock::now() - std::chrono::hours(2));
        filesystem_fixture::modified(newer, std::chrono::system_clock::now() - std::chrono::hours(1));
        const auto refs = old.parent_path().parent_path() / "refs" / "main";
        if (name == "refs_main") write(refs, "older");
        if (name == "stale_ref") write(refs, "not-present");
        if (name == "partial_ref" || name == "newest_partial") {
            const auto partial = f.cache(cpu_repo, "partial", false);
            filesystem_fixture::modified(partial, std::chrono::system_clock::now());
            if (name == "partial_ref") write(refs, "partial");
        }
        if (name == "unsafe_ref") {
            make_export(old.parent_path().parent_path() / "outside");
            const std::vector<std::string> malformed{
                "../outside", "/outside", "Z:invalid-shape", "Z:\\outside",
                "\\outside", "\\\\server\\share", "bad*name", "has space",
                "trailing.", "AUX", "nul.txt", "COM1", "LPT9.txt", ".", "..", "",
                std::string("older\0tail", 10)};
#ifndef _WIN32
            // These names can exist on POSIX but cannot be portable Hub
            // snapshot components. Make one valid but older than the fallback
            // so trusting refs/main is observably wrong on this host too.
            const auto malformed_snapshot = f.cache(cpu_repo, "Z:invalid-shape");
            filesystem_fixture::modified(malformed_snapshot, std::chrono::system_clock::now() - std::chrono::hours(3));
#endif
            for (const auto& revision : malformed) {
                write(refs, revision);
                f.expect(newer, "hf-cache", cpu_repo);
            }
        }
        f.expect(name == "refs_main" ? old : newer, "hf-cache", cpu_repo);
    } else if (name == "blob_links" || name == "broken_blob_links" || name == "snapshot_copies") {
        const auto path = f.cache(cpu_repo, "cache");
        const auto blobs = path.parent_path().parent_path() / "blobs";
        for (const auto file : required_whisper_files) {
            const auto blob = blobs / file;
            fs::create_directories(blobs);
            fs::rename(path / file, blob);
            if (name == "snapshot_copies") fs::copy_file(blob, path / file);
            else filesystem_fixture::symlink(fs::path("..") / ".." / "blobs" / file, path / file);
        }
        if (name == "broken_blob_links") {
            fs::remove(blobs / required_whisper_files[0]);
            f.request.offline = true;
            f.failure("offline mode is enabled");
        } else f.expect(path, "hf-cache", cpu_repo);
    } else if (name == "missing_local" || name == "invalid_repos") {
        // Resolve relative inputs against this owned fixture, never whichever
        // directory the test runner happened to use on the host platform.
        fs::current_path(f.root);
        const std::vector<std::string> paths = name == "missing_local"
            ? std::vector<std::string>{utf8_text(f.root / "missing")}
            : std::vector<std::string>{"./org/repo", "../org/repo", utf8_text(f.root / "absent"),
                "org", "a/b/c", "org/name with spaces"};
        for (const auto& path : paths) {
            f.request.model_arg = path;
            f.failure("Model directory not found:");
        }
        if (name == "invalid_repos") {
            // An existing local path wins even when it contains '..' and is
            // unsuitable as a repo id. Seed its parent explicitly: POSIX and
            // Windows differ when resolving a missing 'org/..' component.
            fs::create_directories(f.root / "org");
            f.request.model_arg = "org/..";
            f.failure("Model directory is not an OpenVINO Whisper export:");
            make_export(f.root);
            f.expect(fs::path("org") / "..", "local", std::nullopt);
        }
    } else if (name == "normalized_repos") {
        const auto path = f.cache("org/repo", "valid");
        for (const auto* repo : {"org/repo", " org/repo ", "org//repo/", "org/./repo", "org\\repo"}) {
            f.request.model_arg = repo;
            f.expect(path, "hf-cache", "org/repo");
        }
    } else throw std::runtime_error("unknown case " + name);
    require(f.downloads == 0, "local/cache/offline selection must issue zero transfer requests");
}
} // namespace

int main(int argc, char** argv) {
    // Machine-readable test-only driver for comparing an oracle-seeded cache.
    if (argc >= 2 && std::string(argv[1]) == "--resolve") {
        if (argc != 7) return 2;
        int requests = 0;
        try {
            ModelRequest request{std::nullopt, argv[3], utf8_path(argv[2]), std::string(argv[4]) == "1"};
            if (std::string(argv[5]) != "-") request.model_arg = argv[5];
            const ModelEnvironment env = model_process_environment;
            const ModelDownload transfer = [&](const std::string& repo, const std::optional<std::string>&) {
                ++requests;
                return ModelArtifact{utf8_path(argv[6]), "download", repo};
            };
            const auto artifact = resolve_model_artifact(request, env, transfer);
            const auto path_text = artifact.path.generic_u8string();
            std::cout << std::string(path_text.begin(), path_text.end()) << '\n' << artifact.source << '\n'
                      << artifact.repo_id.value_or("") << '\n' << requests << '\n';
            return 0;
        } catch (const std::exception& error) {
            std::cout << requests << '\n';
            std::cerr << error.what() << '\n';
            return 1;
        }
    }
    if (argc != 3) return 2;
    try {
        Fixture fixture(fs::absolute(utf8_path(argv[2])));
        run(argv[1], fixture);
        std::cout << argv[1] << ": passed; transfers=" << fixture.downloads << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << argv[1] << ": " << error.what() << '\n';
        return 1;
    }
}
