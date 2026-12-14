#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif
#include "native_profile.hpp"
#include "transcript_output.hpp"
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <ctime>
#include <iomanip>
#include <locale>
#include <map>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#ifdef _WIN32
#include <windows.h>
#endif

namespace transcribe {
namespace {
std::string utf8(const std::filesystem::path& path) { const auto text = path.u8string(); return {text.begin(), text.end()}; }
double cpu_seconds() {
#ifdef _WIN32
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) return 0;
    const auto ticks = [](FILETIME value) { return (static_cast<unsigned long long>(value.dwHighDateTime) << 32) | value.dwLowDateTime; };
    return static_cast<double>(ticks(kernel) + ticks(user)) / 10000000;
#else
    const auto now = std::clock();
    return now == static_cast<std::clock_t>(-1) ? 0 : static_cast<double>(now) / CLOCKS_PER_SEC;
#endif
}
} // namespace
struct NativeProfile::Impl {
    std::filesystem::path path;
    std::ostream& errors;
    std::atomic<const char*>& stage;
    std::mutex mutex;
    std::condition_variable changed;
    bool stopped = false;
    std::map<std::string, std::pair<std::size_t, double>> samples;
    std::thread worker;
    std::function<bool(const std::filesystem::path&)> output_allowed;
    Impl(std::filesystem::path output, std::ostream& stream, std::atomic<const char*>& current,
         const std::function<bool(const std::filesystem::path&)>& allowed)
        : path(std::move(output)), errors(stream), stage(current), output_allowed(allowed) {
        worker = std::thread([this] {
            auto previous = cpu_seconds();
            std::unique_lock lock(mutex);
            do {
                changed.wait_for(lock, std::chrono::milliseconds(10), [&] { return stopped; });
                const auto now = cpu_seconds();
                auto& [count, cpu] = samples[stage.load()];
                ++count;
                if (now >= previous) cpu += now - previous;
                previous = now;
            } while (!stopped);
        });
    }
    ~Impl() {
        { std::lock_guard lock(mutex); stopped = true; }
        changed.notify_one(); worker.join();
        try {
            if (!output_allowed(path)) return;
            // Recheck identity after the batch before opening the destination;
            // no empty profile is exposed during recording. Existing SVGs use
            // the same exclusive temporary file/rename path as transcripts.
            auto destination = TranscriptOutput::open(path, true, false, [] { return true; },
                [&](const std::string& message) { errors << "Warning: cannot remove incomplete profile: " << message << '\n'; });
            auto& out = destination->stream();
            out.imbue(std::locale::classic());
            out << "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"1000\" height=\"" << 80 + 45 * samples.size() << "\">\n"
                << "<title>local-ai-transcribe native sampling profile</title>\n"
                << "<text x=\"12\" y=\"24\">Native operation samples (100 Hz); process CPU seconds</text>\n";
            double maximum = 0;
            for (const auto& [name, value] : samples) maximum = std::max(maximum, value.second);
            int y = 55;
            for (const auto& [name, value] : samples) {
                out << "<rect x=\"12\" y=\"" << y - 15 << "\" width=\"" << (maximum > 0 ? 970 * value.second / maximum : 1)
                    << "\" height=\"24\" fill=\"#e9ad5b\"/>\n<text x=\"18\" y=\"" << y << "\">" << name
                    << ": " << value.first << " samples; " << std::fixed << std::setprecision(4) << value.second << " CPU s</text>\n";
                y += 45;
            }
            out << "</svg>\n";
            if (!out) throw std::runtime_error("Cannot write SVG");
            destination->commit();
            errors << "[profile] native sampling output saved to " << utf8(path) << '\n';
        } catch (const std::exception& error) { errors << "Warning: failed to save native sampling profile: " << error.what() << '\n'; }
    }
};
NativeProfile::NativeProfile(bool enabled, bool available, std::filesystem::path output, std::ostream& errors,
                            const std::function<bool(const std::filesystem::path&)>& output_allowed) {
    if (!enabled) return;
    if (!available) { errors << "Warning: --profile requested but native sampling profiler is not available in this build.\n"; return; }
    try {
        if (output.empty()) {
            const auto now = std::chrono::system_clock::now().time_since_epoch().count();
            output = std::filesystem::current_path() / "profiles" / ("local-ai-transcribe_" + std::to_string(now) + ".svg");
        }
        if (!output_allowed(output)) return;
        if (!output.parent_path().empty()) std::filesystem::create_directories(output.parent_path());
        impl_ = std::make_unique<Impl>(output, errors, stage_, output_allowed);
        errors << "[profile] native sampling recording to " << utf8(output) << '\n';
    } catch (const std::exception& error) { errors << "Warning: failed to start native sampling profiler: " << error.what() << '\n'; }
}
NativeProfile::~NativeProfile() = default;
} // namespace transcribe
