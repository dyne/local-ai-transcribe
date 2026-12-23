#include "transcript_output.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <climits>
#include <cstdio>
#include <fstream>
#include <optional>
#include <streambuf>
#include <system_error>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <share.h>
#include <sys/stat.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#include <sys/file.h>
#include <sys/stat.h>
#endif

namespace transcribe {
namespace {
auto output_stamp(const std::filesystem::path& path) {
    return std::pair(std::filesystem::file_size(path),std::filesystem::last_write_time(path));
}
int exclusive(const std::filesystem::path& path) {
#ifdef _WIN32
    int fd = -1;
    const int flags = _O_CREAT | _O_EXCL | _O_WRONLY | _O_BINARY | _O_NOINHERIT;
    if (const auto error = _wsopen_s(&fd, path.c_str(), flags, _SH_DENYWR, _S_IREAD | _S_IWRITE)) {
        errno = error;
        return -1;
    }
    return fd;
#else
    const int fd = ::open(path.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0666);
    if (fd >= 0 && flock(fd, LOCK_EX | LOCK_NB)) {
        const auto error = errno;
        ::close(fd);
        ::unlink(path.c_str());
        errno = error;
        return -1;
    }
    return fd;
#endif
}
int close_fd(int fd) {
#ifdef _WIN32
    return _close(fd);
#else
    return ::close(fd);
#endif
}
void position_fd(int fd, std::int64_t offset, int origin) {
#ifdef _WIN32
    const auto position = _lseeki64(fd, offset, origin);
#else
    const auto position = ::lseek(fd, offset, origin);
#endif
    if (position < 0) throw std::system_error(errno, std::generic_category(), "Cannot position transcript");
}
std::pair<std::filesystem::path, int> create_temporary(const std::filesystem::path& directory) {
    static std::atomic<unsigned long long> serial{0};
#ifdef _WIN32
    const auto pid = GetCurrentProcessId();
#else
    const auto pid = getpid();
#endif
    int fd;
    std::filesystem::path working;
    do {
        working = directory / (".transcribe-" + std::to_string(pid) + "-" + std::to_string(++serial) + ".tmp");
        fd = exclusive(working);
    } while (fd < 0 && errno == EEXIST);
    if (fd < 0) throw std::system_error(errno, std::generic_category(), "Cannot create a temporary file beside the transcript");
    return {std::move(working), fd};
}
class FileBuffer : public std::streambuf {
public:
    explicit FileBuffer(int descriptor) : fd(descriptor) {}
    ~FileBuffer() override { close(); }
    int close() { const int old = fd; fd = -1; return old < 0 ? 0 : close_fd(old); }
    void patch(std::size_t offset, std::string_view bytes) {
        position_fd(fd, static_cast<std::int64_t>(offset), SEEK_SET);
        const auto written = xsputn(bytes.data(),static_cast<std::streamsize>(bytes.size()));
        position_fd(fd, 0, SEEK_END);
        if (written != static_cast<std::streamsize>(bytes.size())) throw std::runtime_error("Cannot update TXT header.");
    }
    void adopt(int descriptor) { fd = descriptor; }
protected:
    std::streamsize xsputn(const char* data, std::streamsize length) override {
        std::streamsize written = 0;
        while (written < length) {
            const auto part = static_cast<unsigned>(std::min<std::streamsize>(length - written, INT_MAX));
#ifdef _WIN32
            const auto count = _write(fd, data + written, part);
#else
            const auto count = ::write(fd, data + written, part);
#endif
            if (count < 0 && errno == EINTR) continue;
            if (count <= 0) break;
            written += count;
        }
        return written;
    }
    int_type overflow(int_type value) override {
        if (traits_type::eq_int_type(value, traits_type::eof())) return traits_type::not_eof(value);
        const char byte = traits_type::to_char_type(value);
        return xsputn(&byte, 1) == 1 ? value : traits_type::eof();
    }
private:
    int fd;
};
} // namespace
struct TranscriptOutput::Impl {
    std::filesystem::path target, working;
    FileBuffer buffer;
    std::ostream output;
    std::unique_ptr<FileBuffer> prefix_lock;
    std::optional<decltype(output_stamp(std::filesystem::path{}))> prefix_stamp;
    std::function<void()> validate_prefix;
    bool completed = false;
    std::function<void(const std::string&)> cleanup_error;
    Impl(std::filesystem::path destination, std::filesystem::path temporary, int fd,
         const std::function<void(const std::string&)>& report)
        : target(std::move(destination)), working(std::move(temporary)), buffer(-1), output(&buffer), cleanup_error(report) { buffer.adopt(fd); }
    ~Impl() {
        buffer.close();
        if (!completed) {
            std::error_code error; std::filesystem::remove(working, error);
            if (error && cleanup_error) { try { cleanup_error(error.message()); } catch (...) {} }
        }
    }
};
TranscriptOutput::TranscriptOutput(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
TranscriptOutput::~TranscriptOutput() = default;
std::ostream& TranscriptOutput::stream() { return impl_->output; }
bool TranscriptOutput::replacing() const { return impl_->working != impl_->target && !impl_->prefix_stamp; }
void TranscriptOutput::probe(const std::filesystem::path& path, [[maybe_unused]] bool appending) {
    const auto status = std::filesystem::symlink_status(path);
    if (std::filesystem::exists(status)) {
        if (!std::filesystem::is_regular_file(status))
            throw std::runtime_error("The destination is occupied by a folder, link, or special file.");
#ifdef _WIN32
        const auto attributes = GetFileAttributesW(path.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES)
            throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "Cannot inspect existing transcript");
        if ((attributes & FILE_ATTRIBUTE_READONLY) != 0)
            throw std::runtime_error("The existing transcript is read-only.");
        const auto handle = CreateFileW(path.c_str(), appending ? FILE_APPEND_DATA : DELETE,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (handle == INVALID_HANDLE_VALUE)
            throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "Cannot update existing transcript");
        CloseHandle(handle);
#endif
    }
    const auto [temporary, fd] = create_temporary(path.parent_path());
    FileBuffer buffer(fd);
    std::ostream output(&buffer);
    output.put(' ');
    const int write_error = output ? 0 : errno;
    const int result = buffer.close();
    const int close_error = result == 0 ? 0 : errno;
    std::error_code cleanup_error;
    std::filesystem::remove(temporary, cleanup_error);
    if (!output) throw std::system_error(write_error ? write_error : EIO, std::generic_category(), "Cannot write beside the transcript");
    if (result != 0) throw std::system_error(close_error, std::generic_category(), "Cannot close the test file");
    if (cleanup_error) throw std::system_error(cleanup_error, "Cannot remove the test file");
}
std::unique_ptr<TranscriptOutput> TranscriptOutput::open(const std::filesystem::path& path,
    bool assume_yes, bool recursive, const std::function<bool()>& confirm,
    const std::function<void(const std::string&)>& cleanup_error, bool require_new) {
    auto working = path;
    int fd = exclusive(path);
    if (fd < 0) {
        const int error = errno;
        if (error == EEXIST && require_new) return {};
        if (error != EEXIST || !std::filesystem::is_regular_file(path))
            throw std::system_error(error, std::generic_category(), "Cannot create output");
        if (std::filesystem::file_size(path) > 0 && (recursive || (!assume_yes && !confirm()))) return {};
        auto temporary = create_temporary(path.parent_path());
        working = std::move(temporary.first);
        fd = temporary.second;
    }
    try { return std::unique_ptr<TranscriptOutput>(new TranscriptOutput(std::make_unique<Impl>(path, working, fd, cleanup_error))); }
    catch (...) { close_fd(fd); std::error_code ignored; std::filesystem::remove(working, ignored); throw; }
}
std::unique_ptr<TranscriptOutput> TranscriptOutput::append(const std::filesystem::path& path,
    const std::function<void()>& check_cancelled, const std::function<void()>& validate_prefix) {
#ifdef _WIN32
    HANDLE handle = CreateFileW(path.c_str(), FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        throw std::system_error(GetLastError(), std::system_category(), "Cannot resume transcript");
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(handle, &info) || info.nNumberOfLinks != 1 ||
        GetFileType(handle) != FILE_TYPE_DISK || (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) {
        CloseHandle(handle);
        throw std::runtime_error("Resume requires an ordinary, unlinked transcript.");
    }
    const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(handle), _O_BINARY | _O_WRONLY);
    if (fd < 0) CloseHandle(handle);
#else
    const int fd = ::open(path.c_str(), O_WRONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd >= 0) {
        struct stat info{};
        if (fstat(fd, &info) || !S_ISREG(info.st_mode) || info.st_nlink != 1 || flock(fd, LOCK_EX | LOCK_NB)) {
            close_fd(fd);
            throw std::runtime_error("Transcript is linked, busy or not a regular file.");
        }
    }
#endif
    if (fd < 0) throw std::system_error(errno, std::generic_category(), "Cannot append transcript");
    std::unique_ptr<FileBuffer> lock;
    try { lock = std::make_unique<FileBuffer>(fd); }
    catch (...) { close_fd(fd); throw; }
    if (check_cancelled) check_cancelled();
    const auto original = output_stamp(path);
    const auto [temporary, temporary_fd] = create_temporary(path.parent_path());
    std::unique_ptr<Impl> impl;
    try { impl = std::make_unique<Impl>(path,temporary,temporary_fd,nullptr); }
    catch (...) { close_fd(temporary_fd); std::error_code ignored; std::filesystem::remove(temporary,ignored); throw; }
    impl->prefix_lock = std::move(lock);
    impl->prefix_stamp = original;
    impl->validate_prefix = validate_prefix;
    std::ifstream input(path,std::ios::binary);
    if (!input) throw std::runtime_error("Cannot read the verified transcript prefix.");
    std::array<char,65536> bytes;
    while (input) {
        if (check_cancelled) check_cancelled();
        input.read(bytes.data(),static_cast<std::streamsize>(bytes.size()));
        impl->output.write(bytes.data(),input.gcount());
        if (!impl->output) throw std::runtime_error("Cannot stage the verified transcript prefix.");
    }
    if (!input.eof() || input.bad() || output_stamp(path) != original)
        throw std::runtime_error("Transcript changed while preparing resume.");
    if (validate_prefix) validate_prefix();
    return std::unique_ptr<TranscriptOutput>(new TranscriptOutput(std::move(impl)));
}
void TranscriptOutput::patch_header(std::size_t offset, std::string_view bytes) { impl_->buffer.patch(offset,bytes); }
void TranscriptOutput::commit() {
    impl_->output.flush();
    if (!impl_->output) throw std::runtime_error("Output write failed.");
    if (impl_->buffer.close() != 0) throw std::system_error(errno, std::generic_category(), "Cannot close output");
#ifdef _WIN32
    // Legacy Windows replacement cannot replace a target with our writable
    // prefix handle still open, even when that handle permits delete sharing.
    // Keep it locked throughout staging, then close and revalidate the target
    // immediately before the atomic replacement.
    if (impl_->prefix_lock) {
        if (impl_->prefix_lock->close() != 0)
            throw std::system_error(errno, std::generic_category(), "Cannot close transcript prefix");
        impl_->prefix_lock.reset();
    }
#endif
    if (impl_->prefix_stamp && output_stamp(impl_->target) != *impl_->prefix_stamp)
        throw std::runtime_error("Transcript changed during resume. Original kept.");
    if (impl_->validate_prefix) impl_->validate_prefix();
    if (impl_->working != impl_->target) {
#ifdef _WIN32
        if (!MoveFileExW(impl_->working.c_str(), impl_->target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "Cannot replace output");
#else
        std::filesystem::rename(impl_->working, impl_->target);
#endif
    }
    impl_->completed = true;
}
} // namespace transcribe
