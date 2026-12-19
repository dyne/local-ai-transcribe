#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif
#include "hub_download.hpp"
#include "model_digest.hpp"

#include <curl/curl.h>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <exception>
#include <fstream>
#include <limits>
#include <memory>
#include <set>
#include <sstream>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace transcribe {
namespace {
namespace fs = std::filesystem;
using json = nlohmann::json;

fs::path path_utf8(std::string_view text) { return fs::path(std::u8string(text.begin(), text.end())); }
std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char ch) {
        return static_cast<char>(ch >= 'A' && ch <= 'Z' ? ch + ('a' - 'A') : ch);
    });
    return text;
}
bool hex_string(std::string_view value, std::size_t length) {
    return value.size() == length && std::all_of(value.begin(), value.end(), [](unsigned char ch) {
        return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
    });
}
bool reserved_windows_component(const std::string& value) {
    auto stem = lower(value.substr(0, value.find('.')));
    while (!stem.empty() && stem.back() == ' ') stem.pop_back();
    if (stem == "con" || stem == "prn" || stem == "aux" || stem == "nul" ||
        stem == "clock$" || stem == "conin$" || stem == "conout$") return true;
    if (stem.starts_with("com") || stem.starts_with("lpt")) {
        const auto digit = stem.substr(3);
        if ((digit.size() == 1 && digit[0] >= '1' && digit[0] <= '9') ||
            digit == "\xc2\xb9" || digit == "\xc2\xb2" || digit == "\xc2\xb3") return true;
    }
    return false;
}
bool repo_component(const std::string& value) {
    if (value.empty() || value == "." || value == ".." || value.back() == '.') return false;
    if (!std::all_of(value.begin(), value.end(), [](unsigned char ch) {
        return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
               (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' || ch == '.';
    })) return false;
    return !reserved_windows_component(value);
}
bool export_component(const std::string& value) {
    // JSON parsing has already validated UTF-8. Export filenames may contain
    // Unicode and interior spaces; repo IDs intentionally keep stricter rules.
    if (value.empty() || value == "." || value == ".." || value.back() == '.' || value.back() == ' ' ||
        value.find_first_of("<>:\"/\\|?*") != std::string::npos) return false;
    if (std::any_of(value.begin(), value.end(), [](unsigned char ch) { return ch < 32 || ch == 127; })) return false;
    for (std::size_t i = 1; i < value.size(); ++i) {
        const auto previous = static_cast<unsigned char>(value[i - 1]);
        const auto ch = static_cast<unsigned char>(value[i]);
        if (previous == 0xc2 && ch >= 0x80 && ch <= 0x9f) return false; // Unicode C1 controls
    }
    const auto path = path_utf8(value);
    return !path.has_root_path() && !path.has_parent_path() && path.filename() == path &&
           !reserved_windows_component(value);
}
fs::path export_path(const std::string& text) {
    std::istringstream input(text);
    fs::path path;
    if (text.empty() || text.back() == '/') throw ModelSetupError("Unsafe file path in Hub manifest.");
    for (std::string component; std::getline(input, component, '/');) {
        if (!export_component(component)) throw ModelSetupError("Unsafe file path in Hub manifest.");
        path /= path_utf8(component);
    }
    return path;
}
void real_directory(const fs::path& path) {
    std::error_code error;
    const auto status = fs::symlink_status(path, error);
    if (!error && fs::exists(status) && (!fs::is_directory(status) || fs::is_symlink(status)))
        throw ModelSetupError("Hub cache directory is not a real directory.");
    fs::create_directories(path);
}
std::string nonce() {
    static std::atomic<unsigned long long> counter{};
#ifdef _WIN32
    const auto pid = GetCurrentProcessId();
#else
    const auto pid = getpid();
#endif
    return std::to_string(pid) + "-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
           "-" + std::to_string(counter.fetch_add(1));
}
class CacheLock {
#ifdef _WIN32
    HANDLE handle_ = INVALID_HANDLE_VALUE;
    OVERLAPPED range_{};
#else
    int handle_ = -1;
#endif
public:
    explicit CacheLock(const fs::path& file, const HubDownloadOptions& options) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(options.transfer_timeout_seconds);
#ifdef _WIN32
        handle_ = CreateFileW(file.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              nullptr, OPEN_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (handle_ == INVALID_HANDLE_VALUE) throw ModelSetupError("Cannot open Hub cache lock.");
        BY_HANDLE_FILE_INFORMATION info{};
        if (!GetFileInformationByHandle(handle_, &info) || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
            CloseHandle(handle_); throw ModelSetupError("Unsafe Hub cache lock.");
        }
#else
        handle_ = open(file.c_str(), O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
        if (handle_ < 0) throw ModelSetupError("Cannot open Hub cache lock.");
#endif
        try {
            for (;;) {
                if (options.check_cancelled) options.check_cancelled();
#ifdef _WIN32
                if (LockFileEx(handle_, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY,
                              0, MAXDWORD, MAXDWORD, &range_)) break;
                if (GetLastError() != ERROR_LOCK_VIOLATION) throw ModelSetupError("Cannot acquire Hub cache lock.");
#else
                if (flock(handle_, LOCK_EX | LOCK_NB) == 0) break;
                if (errno != EWOULDBLOCK && errno != EAGAIN && errno != EINTR)
                    throw ModelSetupError("Cannot acquire Hub cache lock.");
#endif
                if (std::chrono::steady_clock::now() >= deadline) throw ModelSetupError("Hub cache lock wait timed out.");
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
        } catch (...) {
#ifdef _WIN32
            CloseHandle(handle_);
#else
            close(handle_);
#endif
            throw;
        }
    }
    CacheLock(const CacheLock&) = delete;
    CacheLock& operator=(const CacheLock&) = delete;
    ~CacheLock() {
#ifdef _WIN32
        UnlockFileEx(handle_, 0, MAXDWORD, MAXDWORD, &range_); CloseHandle(handle_);
#else
        flock(handle_, LOCK_UN); close(handle_);
#endif
    }
};
class Staging {
public:
    fs::path path;
    explicit Staging(const fs::path& repo) : path(repo / (".native-staging-" + nonce())) {
        if (!fs::create_directory(path)) throw ModelSetupError("Cannot create private download staging directory.");
#ifndef _WIN32
        fs::permissions(path, fs::perms::owner_all);
#endif
    }
    Staging(const Staging&) = delete;
    Staging& operator=(const Staging&) = delete;
    ~Staging() { std::error_code error; fs::remove_all(path, error); }
};
void sync_file(const fs::path& file) {
#ifdef _WIN32
    const auto handle = CreateFileW(file.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (handle == INVALID_HANDLE_VALUE) throw ModelSetupError("Cannot flush completed model file.");
    const bool success = FlushFileBuffers(handle); CloseHandle(handle);
#else
    const auto handle = open(file.c_str(), O_RDONLY | O_CLOEXEC);
    if (handle < 0) throw ModelSetupError("Cannot flush completed model file.");
    const bool success = fsync(handle) == 0; close(handle);
#endif
    if (!success) throw ModelSetupError("Cannot flush completed model file.");
}
void replace_file(const fs::path& source, const fs::path& destination) {
#ifdef _WIN32
    if (!MoveFileExW(source.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        throw ModelSetupError("Cannot atomically publish Hub cache file.");
#else
    fs::rename(source, destination);
#endif
}
struct CurlRuntime {
    CurlRuntime() { if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) throw ModelSetupError("Cannot initialize HTTPS."); }
    ~CurlRuntime() { curl_global_cleanup(); }
};
using Easy = std::unique_ptr<CURL, decltype(&curl_easy_cleanup)>;
using Url = std::unique_ptr<CURLU, decltype(&curl_url_cleanup)>;
template<class Value> void option(CURL* handle, CURLoption key, Value value) {
    if (curl_easy_setopt(handle, key, value) != CURLE_OK) throw ModelSetupError("Cannot configure HTTPS request.");
}
std::string url_part(CURLU* url, CURLUPart part, unsigned flags = 0) {
    char* value{};
    if (curl_url_get(url, part, &value, flags) != CURLUE_OK) return {};
    std::string result(value); curl_free(value); return result;
}
struct Address { std::string origin; std::string url; };
Address address(const std::string& value, const HubDownloadOptions& options, const std::string& base = {}) {
    Url url(curl_url(), curl_url_cleanup);
    if (!url || (!base.empty() && curl_url_set(url.get(), CURLUPART_URL, base.c_str(), 0) != CURLUE_OK) ||
        curl_url_set(url.get(), CURLUPART_URL, value.c_str(), 0) != CURLUE_OK)
        throw ModelSetupError("Invalid Hub or redirect URL.");
    const auto scheme = lower(url_part(url.get(), CURLUPART_SCHEME));
    const auto host = lower(url_part(url.get(), CURLUPART_HOST));
    if (!url_part(url.get(), CURLUPART_USER).empty() || !url_part(url.get(), CURLUPART_PASSWORD).empty())
        throw ModelSetupError("URL credentials are forbidden for model transfers.");
    const bool loopback = host == "127.0.0.1" || host == "[::1]";
#if defined(_WIN32) || defined(TRANSCRIBE_HUB_PRODUCTION_TLS)
    if (scheme != "https" && !(scheme == "http" && options.allow_loopback_http &&
                               (loopback || host == "localhost")))
        throw ModelSetupError("Model transfers require HTTPS.");
#else
    // This target is test-only on Linux. Apply the same restriction to redirects.
    if (scheme != "http" || !options.allow_loopback_http || !loopback)
        throw ModelSetupError("The Linux transfer fixture requires a loopback HTTP endpoint.");
#endif
    const auto port = url_part(url.get(), CURLUPART_PORT, CURLU_DEFAULT_PORT);
    curl_url_set(url.get(), CURLUPART_FRAGMENT, nullptr, 0);
    return {scheme + "://" + host + ":" + port, url_part(url.get(), CURLUPART_URL)};
}
std::string escaped(const std::string& value) {
    char* bytes = curl_easy_escape(nullptr, value.data(), static_cast<int>(value.size()));
    if (!bytes) throw ModelSetupError("Cannot encode Hub URL.");
    std::string result(bytes); curl_free(bytes); return result;
}
std::string escaped_path(const std::string& value) {
    std::istringstream parts(value); std::string result;
    for (std::string part; std::getline(parts, part, '/');) {
        if (!result.empty()) result += '/';
        result += escaped(part);
    }
    return result;
}
// Only digest-bound files may survive a process restart. The caller holds
// the repository lock until verification and atomic publication are complete.
fs::path partial_file(const fs::path& cache, const std::string& revision,
                      const std::string& name, std::string_view digest) {
    const auto directory = cache / ".native-downloads";
    if (!fs::exists(fs::symlink_status(directory))) {
        fs::create_directory(directory);
#ifndef _WIN32
        fs::permissions(directory, fs::perms::owner_all);
#endif
    } else {
        real_directory(directory);
    }
    const auto key = model_bytes_digest(revision + "/" + name + "/" + std::string(digest), false);
    return directory / (key + ".part");
}
std::uint64_t saved_size(const fs::path& path, std::uint64_t total) {
    const auto status = fs::symlink_status(path);
    if (!fs::exists(status)) return 0;
    if (!fs::is_regular_file(status) || fs::hard_link_count(path) != 1)
        throw ModelSetupError("Unsafe partial model download.");
    const auto size = fs::file_size(path);
    if (size <= total) return size;
    fs::remove(path);
    return 0;
}

using OpenStream = std::function<std::unique_ptr<std::ostream>(bool append)>;
struct Sink {
    CURL* handle;
    const OpenStream& open;
    std::uint64_t limit, offset;
    std::unique_ptr<std::ostream> output{};
    std::uint64_t bytes{};
    bool range_seen{}, valid_range{};
    std::exception_ptr error{};

    void start(long status) {
        if (output) return;
        if (status == 200) offset = 0; // Range ignored. Replace, never append.
        output = open(offset != 0);
        if (!*output) throw ModelSetupError("Cannot open temporary model download.");
    }
};
size_t receive_header(char* data, size_t size, size_t count, void* context) noexcept {
    auto& sink = *static_cast<Sink*>(context);
    const std::string_view line(data, size * count);
    try {
        if (line.starts_with("HTTP/")) sink.range_seen = sink.valid_range = false;
        if (sink.offset && lower(std::string(line.substr(0,14))) == "content-range:") {
            const auto first = line.find_first_not_of(" \t",14);
            const auto last = line.find_last_not_of(" \t\r\n");
            const auto expected = "bytes " + std::to_string(sink.offset) + "-" +
                std::to_string(sink.limit-1) + "/" + std::to_string(sink.limit);
            sink.valid_range = !sink.range_seen && first <= last && line.substr(first,last-first+1) == expected;
            sink.range_seen = true;
        }
    } catch (...) { sink.error = std::current_exception(); return 0; }
    return line.size();
}
struct TransferProgress {
    const HubDownloadOptions& options;
    std::string_view file;
    std::uint64_t total;
    std::chrono::steady_clock::time_point next;
    std::exception_ptr error;
    std::uint64_t initial;
    Sink* sink = nullptr;
};
int transfer_progress(void* context, curl_off_t, curl_off_t downloaded, curl_off_t, curl_off_t) noexcept {
    auto& progress = *static_cast<TransferProgress*>(context);
    const auto now = std::chrono::steady_clock::now();
    try { if (progress.options.check_cancelled) progress.options.check_cancelled(); }
    catch (...) { progress.error = std::current_exception(); return 1; }
    if ((progress.options.on_transfer || progress.options.observe_progress) &&
        !progress.file.empty() && downloaded > 0 && now >= progress.next) {
        if (!progress.sink->output) return 0;
        progress.next = now + (progress.options.on_transfer ? std::chrono::milliseconds(250) : std::chrono::seconds(1));
        try {
            const auto bytes = progress.sink->offset + progress.sink->bytes;
            if (progress.initial && !progress.sink->offset) {
                progress.initial = 0;
                if (progress.options.on_transfer)
                    progress.options.on_transfer(TransferSample{progress.file, 0, progress.total, now, true});
            }
            if (progress.options.on_transfer) progress.options.on_transfer(TransferSample{progress.file, bytes, progress.total, now});
            if (progress.options.observe_progress) progress.options.observe_progress(progress.file, bytes, progress.total);
        }
        catch (...) { progress.error = std::current_exception(); return 1; }
    }
    return 0;
}
size_t receive(char* data, size_t size, size_t count, void* context) noexcept {
    auto& sink = *static_cast<Sink*>(context);
    if (size && count > std::numeric_limits<size_t>::max() / size) return 0;
    const auto length = size * count;
    long status{};
    if (curl_easy_getinfo(sink.handle, CURLINFO_RESPONSE_CODE, &status) != CURLE_OK) return 0;
    // Redirects, HTTP errors and unconfirmed ranges must never touch a prefix.
    if (status == 206 && !sink.valid_range) return 0;
    if (status != 200 && status != 206) return length;
    try {
        sink.start(status);
        if (length > sink.limit - sink.offset - sink.bytes ||
            length > static_cast<std::size_t>(std::numeric_limits<std::streamsize>::max())) return 0;
        sink.output->write(data, static_cast<std::streamsize>(length));
    } catch (...) { sink.error = std::current_exception(); return 0; }
    if (!*sink.output) return 0;
    sink.bytes += length; return length;
}
// Every hop owns a fresh handle/header list. Bearer credentials are applied
// only to the exact Hub origin, including its scheme and effective port.
void transfer(const std::string& initial, const std::string& hub_origin,
    const std::optional<std::string>& token, const HubDownloadOptions& options,
    std::uint64_t limit, const OpenStream& open, std::string_view file = {}, const fs::path& partial = {}) {
    bool restart = false;
    for (unsigned attempt = 0; attempt < options.attempts; ++attempt) {
        if (options.check_cancelled) options.check_cancelled();
        auto current = address(initial, options);
        const auto saved = partial.empty() ? 0 : saved_size(partial,limit);
        if (saved && saved == limit) {
            if (attempt && options.on_transfer) options.on_transfer(std::nullopt);
            return; // Verify a completed but unpublished file.
        }
        const auto offset = restart ? 0 : saved;
        restart = false;
        const auto range = std::to_string(offset) + "-";
        if (offset && options.observe_activity)
            options.observe_activity("Resuming " + std::string(file) + " at " + transfer_size(offset));
        TransferProgress progress{options, file, limit, std::chrono::steady_clock::now(), {}, offset};
        if (options.on_transfer && !file.empty()) options.on_transfer(TransferSample{file, offset, limit, progress.next, true});
        bool retry = false;
        for (unsigned hop = 0; hop <= 8; ++hop) {
            Easy handle(curl_easy_init(), curl_easy_cleanup);
            if (!handle) throw ModelSetupError("Cannot initialize model request.");
            const OpenStream checked_open = [&](bool append) {
                if (!partial.empty() && saved_size(partial,limit) != saved)
                    throw ModelSetupError("Partial model changed during download.");
                return open(append);
            };
            Sink sink{handle.get(), checked_open, limit, offset};
            if (offset) {
                option(handle.get(), CURLOPT_RANGE, range.c_str());
                option(handle.get(), CURLOPT_HEADERFUNCTION, &receive_header);
                option(handle.get(), CURLOPT_HEADERDATA, &sink);
            }
            curl_slist* raw_headers{};
            const auto authorization = current.origin == hub_origin && token ? "Authorization: Bearer " + *token : "";
            if (!authorization.empty()) raw_headers = curl_slist_append(nullptr, authorization.c_str());
            std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> headers(raw_headers, curl_slist_free_all);
            if (!authorization.empty() && !headers) throw ModelSetupError("Cannot configure model authentication.");
            option(handle.get(), CURLOPT_URL, current.url.c_str());
            option(handle.get(), CURLOPT_HTTPHEADER, headers.get());
            option(handle.get(), CURLOPT_FOLLOWLOCATION, 0L);
            option(handle.get(), CURLOPT_NETRC, static_cast<long>(CURL_NETRC_IGNORED));
            option(handle.get(), CURLOPT_PROTOCOLS_STR, options.allow_loopback_http ? "https,http" : "https");
            option(handle.get(), CURLOPT_NOSIGNAL, 1L);
            option(handle.get(), CURLOPT_NOPROXY, "127.0.0.1,localhost,::1");
            option(handle.get(), CURLOPT_CONNECTTIMEOUT, options.connect_timeout_seconds);
            option(handle.get(), CURLOPT_TIMEOUT, options.transfer_timeout_seconds);
            option(handle.get(), CURLOPT_WRITEFUNCTION, &receive);
            option(handle.get(), CURLOPT_WRITEDATA, &sink);
            option(handle.get(), CURLOPT_USERAGENT, "local-ai-transcribe/native");
            if (options.check_cancelled || (!file.empty() && (options.observe_progress || options.on_transfer))) {
                progress.sink = &sink;
                option(handle.get(), CURLOPT_NOPROGRESS, 0L);
                option(handle.get(), CURLOPT_XFERINFOFUNCTION, &transfer_progress);
                option(handle.get(), CURLOPT_XFERINFODATA, &progress);
            }
            const auto result = curl_easy_perform(handle.get());
            if (sink.error) std::rethrow_exception(sink.error);
            if (progress.error) std::rethrow_exception(progress.error);
            long status{}; curl_easy_getinfo(handle.get(), CURLINFO_RESPONSE_CODE, &status);
            if (options.observe_response) options.observe_response({current.origin, status, sink.bytes, static_cast<int>(result)});
            char* redirect{}; curl_easy_getinfo(handle.get(), CURLINFO_REDIRECT_URL, &redirect);
            if (sink.output) {
                sink.output->flush();
                if (!*sink.output) throw ModelSetupError("Cannot write model download.");
            }
            if (result == CURLE_OK && status >= 300 && status < 400 && redirect) {
                if (hop == 8) throw ModelSetupError("Too many model download redirects.");
                current = address(redirect, options, current.url); continue;
            }
            if (result == CURLE_OK && (status == 200 || (status == 206 && sink.valid_range))) {
                sink.start(status); // Also create empty manifest entries.
                if (options.on_transfer && !file.empty()) options.on_transfer(std::nullopt);
                return;
            }
            restart = offset && (status == 416 || (status == 206 && !sink.valid_range));
            retry = restart || result == CURLE_PARTIAL_FILE || result == CURLE_RECV_ERROR || result == CURLE_SEND_ERROR ||
                result == CURLE_COULDNT_CONNECT || result == CURLE_OPERATION_TIMEDOUT || result == CURLE_GOT_NOTHING ||
                status == 408 || status == 429 || status >= 500;
            if (!retry || attempt + 1 == options.attempts)
                throw ModelSetupError("Model transfer failed (HTTP " + std::to_string(status) +
                                      ", curl " + std::to_string(result) + ").");
            if (options.observe_activity) options.observe_activity("Model connection interrupted. Retrying…");
            break;
        }
        if (retry) {
            const auto deadline=std::chrono::steady_clock::now()+options.retry_delay*(attempt+1);
            while (std::chrono::steady_clock::now()<deadline) {
                if (options.check_cancelled) options.check_cancelled();
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
        }
    }
    throw ModelSetupError("Model transfer attempts exhausted.");
}
void transfer_file(const std::string& url, const std::string& origin,
                   const std::optional<std::string>& token, const HubDownloadOptions& options,
                   const fs::path& path, const std::string& name, std::uint64_t size, bool resumable) {
    transfer(url, origin, token, options, size, [&](bool append) {
        return std::make_unique<std::ofstream>(path, std::ios::binary | (append ? std::ios::app : std::ios::trunc));
    }, name, resumable ? path : fs::path{});
}
struct File {
    std::string name;
    fs::path relative;
    std::uint64_t size;
    std::string digest;
    bool git_blob;
};
std::vector<File> files_in(const json& metadata) {
    if (!metadata.contains("siblings") || !metadata["siblings"].is_array() ||
        metadata["siblings"].empty() || metadata["siblings"].size() > 10000)
        throw ModelSetupError("Invalid Hub file manifest.");
    std::set<std::string> names;
    std::vector<File> files;
    for (const auto& entry : metadata["siblings"]) {
        const auto name = entry.at("rfilename").get<std::string>();
        const auto path = export_path(name);
        if (!names.insert(lower(name)).second) throw ModelSetupError("Duplicate file in Hub manifest.");
        if (!entry.at("size").is_number_unsigned() &&
            !(entry.at("size").is_number_integer() && entry.at("size").get<std::int64_t>() >= 0))
            throw ModelSetupError("Invalid Hub file length.");
        const auto size = entry.at("size").get<std::uint64_t>();
        if (size > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
            throw ModelSetupError("Hub file length exceeds transfer limits.");
        const bool lfs = entry.contains("lfs") && entry["lfs"].is_object();
        auto digest = lfs ? entry["lfs"].value("sha256", std::string{}) : entry.value("blobId", std::string{});
        if (!digest.empty() && !hex_string(digest, lfs ? 64 : 40)) throw ModelSetupError("Invalid Hub file digest.");
        if (lfs && entry["lfs"].contains("size") && entry["lfs"]["size"].get<std::uint64_t>() != size)
            throw ModelSetupError("Conflicting Hub file lengths.");
        files.push_back({name, path, size, std::move(digest), !lfs});
    }
    for (const auto required : required_whisper_files)
        if (!names.contains(std::string(required))) throw ModelSetupError("Hub export is missing required file: " + std::string(required));
    for (const auto& file : files) {
        for (auto parent = file.relative.parent_path(); !parent.empty(); parent = parent.parent_path()) {
            const auto text = parent.generic_u8string();
            if (names.contains(lower(std::string(text.begin(), text.end()))))
                throw ModelSetupError("Conflicting file paths in Hub manifest.");
        }
    }
    return files;
}
} // namespace

ModelArtifact download_hub_export(const std::string& repo, const fs::path& root,
    const std::optional<std::string>& token, const HubDownloadOptions& options) {
#ifndef _WIN32
    (void)address(options.endpoint, options);
#endif
    static CurlRuntime runtime;
    (void)runtime;
    if (!options.attempts || options.attempts > 10 || options.retry_delay.count() < 0 ||
        options.connect_timeout_seconds <= 0 || options.transfer_timeout_seconds <= 0)
        throw ModelSetupError("Invalid Hub transfer limits.");
    if (token && std::any_of(token->begin(), token->end(), [](unsigned char ch) { return ch < 32 || ch == 127; }))
        throw ModelSetupError("Invalid Hub token.");
    const auto slash = repo.find('/');
    if (slash == std::string::npos || repo.find('/', slash + 1) != std::string::npos ||
        !repo_component(repo.substr(0, slash)) || !repo_component(repo.substr(slash + 1)))
        throw ModelSetupError("Invalid Hugging Face repo id.");
    if (const auto cached = cached_whisper_export(repo, root)) return {*cached, "hf-cache", repo};
    auto repo_name = "models--" + repo; repo_name.replace(repo_name.find('/'), 1, "--");
    fs::create_directories(root);
    const auto cache = root / path_utf8(repo_name);
    real_directory(cache);
    if (options.observe_activity) options.observe_activity("Waiting for the shared model cache");
    CacheLock lock(cache / ".native-download.lock", options);
    if (const auto cached = cached_whisper_export(repo, root)) return {*cached, "hf-cache", repo};
    real_directory(cache / "snapshots"); real_directory(cache / "refs"); real_directory(cache / "blobs");
    const auto endpoint = address(options.endpoint, options);
    if (endpoint.url.find('?') != std::string::npos || endpoint.url.find('#') != std::string::npos)
        throw ModelSetupError("Hub endpoint cannot contain query or fragment.");
    auto endpoint_url = endpoint.url;
    while (endpoint_url.ends_with('/')) endpoint_url.pop_back();
    std::string manifest;
    if (options.observe_activity) options.observe_activity("Fetching the Whisper model manifest");
    transfer(endpoint_url + "/api/models/" + escaped_path(repo) + "/revision/main?blobs=true",
        endpoint.origin, token, options, 16 * 1024 * 1024, [&manifest](bool) {
            manifest.clear();
            struct ResultStream : std::ostringstream {
                std::string& result;
                explicit ResultStream(std::string& target) : result(target) {}
                ~ResultStream() { result = str(); }
            };
            return std::make_unique<ResultStream>(manifest);
        });
    json metadata;
    std::vector<File> files;
    std::string revision;
    try {
        metadata = json::parse(manifest);
        revision = metadata.at("sha").get<std::string>();
        if (!hex_string(revision, 40)) throw ModelSetupError("Hub did not return an immutable revision.");
        files = files_in(metadata);
    } catch (const json::exception&) { throw ModelSetupError("Invalid Hub model metadata."); }
    Staging staging(cache);
    const auto snapshot = staging.path / "snapshot";
    fs::create_directory(snapshot);
    std::vector<std::pair<fs::path,fs::path>> verified_files;
    std::size_t downloaded_files = 0;
    for (const auto& file : files) {
        const auto destination = snapshot / file.relative;
        fs::create_directories(destination.parent_path());
        // Check the actual namespace too: e.g. Unicode case aliases on a
        // Windows volume must fail before a later file can overwrite one that
        // was already verified in this private staging directory.
        if (fs::exists(fs::symlink_status(destination)))
            throw ModelSetupError("Colliding file paths in Hub manifest.");
        if (options.observe_activity) options.observe_activity("Downloading model file "
            + std::to_string(downloaded_files + 1) + "/" + std::to_string(files.size()) + " · " + file.name);
        const auto local = file.digest.empty() ? destination : partial_file(cache,revision,file.name,file.digest);
        if (!file.digest.empty()) {
            // Reserve the name now to detect filesystem aliases. Keep completed
            // siblings resumable until the whole export has been verified.
            if (!std::ofstream(destination, std::ios::binary)) throw ModelSetupError("Cannot stage export file.");
            verified_files.emplace_back(local,destination);
        }
        transfer_file(endpoint_url + "/" + escaped_path(repo) + "/resolve/" + revision + "/" + escaped_path(file.name),
            endpoint.origin, token, options, local, file.name, file.size, !file.digest.empty());
        if (fs::file_size(local) != file.size) throw ModelSetupError("Downloaded model file length mismatch: " + file.name);
        if (!file.digest.empty() && model_file_digest(local, file.git_blob, options.check_cancelled) != file.digest) {
            fs::remove(local);
            throw ModelSetupError("Downloaded model file digest mismatch: " + file.name);
        }
        sync_file(local);
        ++downloaded_files;
    }
    if (options.observe_activity) options.observe_activity("Saving the verified model to the shared cache");
    if (options.check_cancelled) options.check_cancelled();
    for (const auto& [local,destination] : verified_files) replace_file(local,destination);
    if (!is_whisper_export(snapshot)) throw ModelSetupError("Downloaded snapshot is not a complete OpenVINO export.");
    const auto published = cache / "snapshots" / revision;
    if (!is_whisper_export(published)) {
#ifndef _WIN32
        for (const auto& file : files) {
            const auto local = snapshot / file.relative;
            const auto digest = file.digest.empty() ? model_file_digest(local, false) : file.digest;
            const auto blob = cache / "blobs" / digest;
            std::error_code error;
            const bool valid_blob = fs::is_regular_file(fs::symlink_status(blob, error)) &&
                fs::file_size(blob) == file.size && model_file_digest(blob, file.git_blob && !file.digest.empty()) == digest;
            if (valid_blob) fs::remove(local);
            else replace_file(local, blob);
            fs::create_symlink(blob.lexically_relative((published / file.relative).parent_path()), local);
        }
#endif
        if (fs::exists(fs::symlink_status(published))) {
            if (fs::is_symlink(fs::symlink_status(published))) throw ModelSetupError("Snapshot destination is a symlink.");
            fs::rename(published, cache / (".native-partial-backup-" + nonce()));
        }
        fs::rename(snapshot, published);
    }
    const auto ref_temp = staging.path / "main";
    { std::ofstream output(ref_temp, std::ios::binary); output << revision; output.flush();
      if (!output) throw ModelSetupError("Cannot write Hub revision reference."); }
    sync_file(ref_temp);
    replace_file(ref_temp, cache / "refs" / "main");
    return {published, "hf-cache", repo};
}

GgmlModelArtifact download_hub_ggml(const GgmlModelIdentity& identity, const fs::path& root,
    const std::optional<std::string>& token, const HubDownloadOptions& options) {
    if (options.check_cancelled) options.check_cancelled();
    static CurlRuntime runtime;
    (void)runtime;
    if (!options.attempts || options.attempts>10 || options.retry_delay.count()<0 ||
        options.connect_timeout_seconds<=0 || options.transfer_timeout_seconds<=0)
        throw ModelSetupError("Invalid Hub transfer limits.");
    if (token && std::any_of(token->begin(),token->end(),[](unsigned char c){return c<32 || c==127;}))
        throw ModelSetupError("Invalid Hub token.");
    const std::string repo(identity.repo), revision(identity.revision), filename(identity.filename);
    const auto slash=repo.find('/');
    if (slash==std::string::npos || repo.find('/',slash+1)!=std::string::npos ||
        !repo_component(repo.substr(0,slash)) || !repo_component(repo.substr(slash+1)) ||
        !hex_string(revision,40) || !hex_string(identity.sha256,64) ||
        !export_component(filename) || !identity.bytes ||
        identity.bytes>static_cast<std::uintmax_t>(std::numeric_limits<std::int64_t>::max()))
        throw ModelSetupError("Invalid pinned GGML download identity.");
    auto directory="models--"+repo; directory.replace(directory.find('/'),1,"--");
    const auto cache=root/path_utf8(directory);
    const auto published=cache/"snapshots"/path_utf8(revision)/path_utf8(filename);
    const auto root_utf8=root.u8string();
    const ModelEnvironment env=[&](auto key){return key=="HF_HUB_CACHE" ? std::string(root_utf8.begin(),root_utf8.end()) : std::string{};};
    GgmlResolutionOptions verification;
    verification.check_cancelled=options.check_cancelled;
    verification.observe_activity=options.observe_activity;
    const auto cached=[&]() -> std::optional<GgmlModelArtifact> {
        std::error_code ec;
        if (!fs::exists(fs::symlink_status(published,ec))) return {};
        return resolve_ggml_model({ggml_model_selector(identity),"CPU",{},true},env,
                                 std::span(&identity,1),verification);
    };
    if (const auto ready=cached()) return *ready;
    // Validate the network boundary before creating any cache state.
    const auto endpoint=address(options.endpoint,options);
    if (endpoint.url.find('?')!=std::string::npos || options.endpoint.find('#')!=std::string::npos)
        throw ModelSetupError("Hub endpoint cannot contain query or fragment.");
    fs::create_directories(root); real_directory(cache);
    if (options.observe_activity) options.observe_activity("Model discovery: waiting for shared weights cache");
    CacheLock lock(cache/".native-download.lock",options);
    if (const auto ready=cached()) return *ready;
    const auto temporary=partial_file(cache,revision,filename,identity.sha256);
    auto base=endpoint.url; while (base.ends_with('/')) base.pop_back();
    try {
        if (options.observe_activity) options.observe_activity("Model fetching: "+std::string(identity.name));
        transfer_file(base+"/"+escaped_path(repo)+"/resolve/"+revision+"/"+escaped(filename),
            endpoint.origin,token,options,temporary,filename,identity.bytes,true);
        if (fs::file_size(temporary)!=identity.bytes)
            throw ModelSetupError("Downloaded GGML model has an unexpected size for "+std::string(identity.name)+".");
        // Verify the exact pinned file, including its type, before publication.
        auto staged_verification=verification;
        staged_verification.observe_activity=[&](std::string_view message) {
            if (options.observe_activity && message.starts_with("Model verification")) options.observe_activity(message);
        };
        const auto temporary_utf8=temporary.u8string();
        GgmlModelArtifact verified;
        try {
            verified=resolve_ggml_model({std::string(temporary_utf8.begin(),temporary_utf8.end()),"CPU",{},true},
                env,std::span(&identity,1),staged_verification);
        } catch (const ModelSetupError&) {
            if (options.check_cancelled) options.check_cancelled();
            fs::remove(temporary);
            throw;
        }
        sync_file(temporary);
        if (options.check_cancelled) options.check_cancelled();
        real_directory(cache/"snapshots"); real_directory(published.parent_path());
        replace_file(temporary,published);
        if (options.observe_progress) options.observe_progress(filename,identity.bytes,identity.bytes);
        verified.path=fs::canonical(published); verified.source="hf-cache";
        if (options.observe_activity) options.observe_activity("Model ready: "+std::string(identity.name));
        return verified;
    } catch (...) {
        if (options.observe_activity) options.observe_activity("Model failure: transfer or verification did not complete");
        throw;
    }
}
} // namespace transcribe
