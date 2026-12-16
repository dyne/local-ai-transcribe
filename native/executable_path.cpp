#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif
#include "executable_path.hpp"
#include <stdexcept>
#include <system_error>
#include <cstdint>
#include <vector>
#ifdef _WIN32
#include <string>
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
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
    if(size == 0)throw std::runtime_error("Cannot determine macOS executable path length");
    std::vector<char> buffer(size);
    if(_NSGetExecutablePath(buffer.data(), &size) != 0)
        throw std::runtime_error("Cannot determine macOS executable location");
    loaded = buffer.data();
#else
    throw std::runtime_error("Executable location is unavailable on this platform.");
#endif
    // Resolve executable symlinks too, matching Path(sys.executable).resolve().
    std::error_code error;
    auto resolved = std::filesystem::canonical(loaded, error);
    if (error || !resolved.is_absolute())
        throw std::system_error(error ? error : std::make_error_code(std::errc::invalid_argument), "Cannot resolve executable location");
    return resolved;
}
} // namespace transcribe
