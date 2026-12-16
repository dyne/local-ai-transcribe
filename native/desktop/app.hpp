#pragma once
#ifdef TRANSCRIBE_DESKTOP_TESTING
#include "job.hpp"
#include <functional>
struct SDL_Window;
struct SDL_Renderer;
#endif

namespace transcribe::desktop {
int run_desktop();
#ifdef TRANSCRIBE_DESKTOP_TESTING
struct DesktopControl { std::string label; float x,y,width,height; bool visible,enabled; };
struct DesktopFrame {
    SDL_Window* window;
    SDL_Renderer* renderer;
    const JobSnapshot& job;
    const std::filesystem::path& selection;
    const AudioSettings& settings;
    int format;
    const std::vector<DesktopControl>& controls;
    std::string_view source_description;
    std::array<double,2> signal;
};
// Test executable only. No environment/CLI switch can inject output into the
// shipped preview application. Input still traverses the actual drawing code.
struct DesktopTestHooks {
    int width=1120,height=740;
    float font_scale=1;
    bool fit_native_viewport=false;
    std::filesystem::path preferences;
    CliRuntimeFactory runtime;
    Job::RuntimeProvider runtime_provider;
    std::function<std::filesystem::path(bool folder)> choose;
    std::function<void(const std::filesystem::path&,std::string_view dispatch)> open;
    std::function<void(const DesktopFrame&)> frame;
};
int run_desktop_test(DesktopTestHooks& hooks);
#endif
}
