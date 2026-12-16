#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif
#include "executable_path.hpp"
#include "native_filesystem.hpp"
#include <stdexcept>
#include <cerrno>
#include <cstdint>
#include <system_error>
#include <vector>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#elif defined(__FreeBSD__)
#include <sys/types.h>
#include <sys/sysctl.h>
#endif
#ifdef _WIN32
#include <string>
#include <windows.h>
#endif

namespace transcribe {
std::filesystem::path executable_path() {
    std::filesystem::path loaded;
#ifdef _WIN32
    // GetModuleFileNameW reports truncation by returning the buffer size. Keep
    // growing within the Windows extended-path limit; retain UTF-16 throughout.
    for (std::size_t size = 256; size <= 32768; size *= 2) {
        std::vector<wchar_t> buffer(size);
        const auto length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(size));
        if (length == 0) throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "Cannot determine executable location");
        if (length < size) { loaded = std::wstring(buffer.data(), length); break; }
    }
    if (loaded.empty()) throw std::runtime_error("Executable location exceeds the supported Windows path length.");
#elif defined(__linux__)
    loaded = "/proc/self/exe";
#elif defined(__APPLE__)
    std::uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::vector<char> buffer(size);
    if (!size || _NSGetExecutablePath(buffer.data(), &size) != 0)
        throw std::runtime_error("Cannot determine executable location.");
    loaded = buffer.data();
#elif defined(__FreeBSD__)
    int mib[] = {CTL_KERN, KERN_PROC, KERN_PROC_PATHNAME, -1};
    std::size_t size = 0;
    if (sysctl(mib, 4, nullptr, &size, nullptr, 0) != 0)
        throw std::system_error(errno, std::generic_category(), "Cannot determine executable location");
    std::vector<char> buffer(size);
    if (!size || sysctl(mib, 4, buffer.data(), &size, nullptr, 0) != 0)
        throw std::system_error(errno, std::generic_category(), "Cannot determine executable location");
    loaded = buffer.data();
#else
    throw std::runtime_error("Executable location is unavailable on this platform.");
#endif
    // Resolve executable symlinks too, matching Path(sys.executable).resolve().
    std::error_code error;
    auto resolved = filesystem_canonical(loaded, error);
    if (error || !resolved.is_absolute())
        throw std::system_error(error ? error : std::make_error_code(std::errc::invalid_argument), "Cannot resolve executable location");
    return resolved;
}
} // namespace transcribe
