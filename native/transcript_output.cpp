#include "transcript_output.hpp"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <climits>
#include <cstdio>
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
#endif

namespace transcribe {
namespace {
int exclusive(const std::filesystem::path& path) {
#ifdef _WIN32
    int fd = -1;
    const int flags = _O_CREAT | _O_EXCL | _O_WRONLY | _O_BINARY | _O_NOINHERIT;
    if (const auto error = _wsopen_s(&fd, path.c_str(), flags, _SH_DENYNO, _S_IREAD | _S_IWRITE)) {
        errno = error;
        return -1;
    }
    return fd;
#else
    return ::open(path.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0666);
#endif
}
int close_fd(int fd) {
#ifdef _WIN32
    return _close(fd);
#else
    return ::close(fd);
#endif
}
class FileBuffer : public std::streambuf {
public:
    explicit FileBuffer(int descriptor) : fd(descriptor) {}
    ~FileBuffer() override { close(); }
    int close() { const int old = fd; fd = -1; return old < 0 ? 0 : close_fd(old); }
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
std::unique_ptr<TranscriptOutput> TranscriptOutput::open(const std::filesystem::path& path,
    bool assume_yes, bool recursive, const std::function<bool()>& confirm,
    const std::function<void(const std::string&)>& cleanup_error) {
    auto working = path;
    int fd = exclusive(path);
    if (fd < 0) {
        const int error = errno;
        if (error != EEXIST || !std::filesystem::is_regular_file(path))
            throw std::system_error(error, std::generic_category(), "Cannot create output");
        if (std::filesystem::file_size(path) > 0 && (recursive || (!assume_yes && !confirm()))) return {};
        static std::atomic<unsigned long long> serial{0};
#ifdef _WIN32
        const auto pid = GetCurrentProcessId();
#else
        const auto pid = getpid();
#endif
        do {
            working = path.parent_path() / (".transcribe-" + std::to_string(pid) + "-" + std::to_string(++serial) + ".tmp");
            fd = exclusive(working);
        } while (fd < 0 && errno == EEXIST);
        if (fd < 0) throw std::system_error(errno, std::generic_category(), "Cannot create temporary output");
    }
    try { return std::unique_ptr<TranscriptOutput>(new TranscriptOutput(std::make_unique<Impl>(path, working, fd, cleanup_error))); }
    catch (...) { close_fd(fd); std::error_code ignored; std::filesystem::remove(working, ignored); throw; }
}
void TranscriptOutput::commit() {
    impl_->output.flush();
    if (!impl_->output) throw std::runtime_error("Output write failed.");
    if (impl_->buffer.close() != 0) throw std::system_error(errno, std::generic_category(), "Cannot close output");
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
