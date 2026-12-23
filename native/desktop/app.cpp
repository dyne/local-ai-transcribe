#include "app.hpp"
#include "brand.hpp"
#include "workspace.hpp"
#include "cli.hpp"
#include "native_job.hpp"

#include <SDL3/SDL.h>
#define SDL_MAIN_HANDLED
#include <SDL3/SDL_main.h>
#include <backends/imgui_impl_sdl3.h>
#include <backends/imgui_impl_sdlrenderer3.h>

#include <algorithm>
#include <fstream>
#include <iostream>
#ifdef _WIN32
#include "windows_picker.hpp"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#endif

namespace transcribe::desktop {
namespace {
namespace fs = std::filesystem;
#ifdef TRANSCRIBE_DESKTOP_TESTING
DesktopTestHooks* test_hooks = nullptr;
#endif

struct DialogResult {
    std::string path, error;
};

class NativePicker {
public:
    bool pending() const { return pending_; }

    void show(SDL_Window* window, bool folder, const fs::path& selection, bool selection_is_folder) {
        location_ = selection.empty() ? "" : path_text(selection_is_folder ? selection : selection.parent_path());
        if (!location_.empty() && !location_.ends_with('/') && !location_.ends_with('\\')) location_ += '/';
        pending_ = true;
        const auto* location = location_.empty() ? nullptr : location_.c_str();
        if (folder) SDL_ShowOpenFolderDialog(&receive, this, window, location, false);
        else {
            static const SDL_DialogFileFilter filter{"Audio and video files", media_extensions.data()};
            SDL_ShowOpenFileDialog(&receive, this, window, &filter, 1, location, false);
        }
    }

    std::optional<DialogResult> poll() {
        std::lock_guard lock(mutex_);
        if (!received_) return std::nullopt;
        received_ = false;
        pending_ = false;
        if (callback_failed_) {
            callback_failed_ = false;
            return DialogResult{{}, "The file picker could not return a path."};
        }
        return DialogResult{std::move(path_), std::move(error_)};
    }

private:
    static void SDLCALL receive(void* userdata, const char* const* paths, int) noexcept {
        auto& self = *static_cast<NativePicker*>(userdata);
        std::lock_guard lock(self.mutex_);
        try {
            self.path_ = paths && paths[0] ? paths[0] : "";
            self.error_ = paths ? "" : SDL_GetError();
            if (!paths && self.error_.empty()) self.error_ = "The file picker could not open.";
        } catch (...) {
            self.callback_failed_ = true;
        }
        self.received_ = true;
    }

    std::mutex mutex_;
    bool pending_ = false, received_ = false, callback_failed_ = false;
    std::string location_, path_, error_;
};

void set_window_icon(SDL_Window* window) {
    constexpr int size = 64;
    const std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)>
        icon(SDL_CreateSurface(size, size, SDL_PIXELFORMAT_RGBA32), SDL_DestroySurface);
    if (!icon || !SDL_LockSurface(icon.get())) return;
    for (int y = 0; y < size; ++y) {
        auto* row = static_cast<std::uint8_t*>(icon->pixels) + static_cast<std::size_t>(y) * icon->pitch;
        for (int x = 0; x < size; ++x) {
            const auto pixel = mark_pixel(x, y, size);
            std::copy(pixel.begin(), pixel.end(), row + x * 4);
        }
    }
    SDL_UnlockSurface(icon.get());
    SDL_SetWindowIcon(window, icon.get());
}

void open_transcript(const fs::path& output) {
    const auto path = fs::absolute(output);
    if ((path.extension() != ".srt" && path.extension() != ".txt") ||
        !fs::is_regular_file(fs::symlink_status(path))) throw std::runtime_error("Transcript is unavailable.");
#ifdef _WIN32
    if (GetFileAttributesW(path.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT)
        throw std::runtime_error("Cannot open a linked transcript.");
#ifdef TRANSCRIBE_DESKTOP_TESTING
    if(test_hooks && test_hooks->open) { test_hooks->open(path,path_text(path));return; }
#endif
    if (reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
        throw std::runtime_error("Could not open the transcript in its associated application.");
#else
    std::string url = "file://";
    constexpr char hex[] = "0123456789ABCDEF";
    for (const unsigned char c : path_text(path)) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '/' || c == '.' || c == '-' || c == '_') url += static_cast<char>(c);
        else { url += '%'; url += hex[c >> 4]; url += hex[c & 15]; }
    }
#ifdef TRANSCRIBE_DESKTOP_TESTING
    if(test_hooks && test_hooks->open) { test_hooks->open(path,url);return; }
#endif
    if (!SDL_OpenURL(url.c_str())) throw std::runtime_error(SDL_GetError());
#endif
}

fs::path preferences_path() {
    const std::unique_ptr<char, decltype(&SDL_free)> path(SDL_GetPrefPath("local-ai", "transcribe"), SDL_free);
    return path ? path_from_utf8(path.get()) / "format" : fs::path{};
}

int run(SDL_Window* window, SDL_Renderer* renderer) {
    const auto* path = SDL_GetBasePath();
    if (!path) throw std::runtime_error(SDL_GetError());
    const auto base_dir = path_from_utf8(path);
    fs::path preferences;
#ifdef TRANSCRIBE_DESKTOP_TESTING
    if(test_hooks)preferences=test_hooks->preferences;else
#endif
    preferences=preferences_path();
    int format = 0;
    AudioSettings settings;
    if (!preferences.empty()) {
        std::ifstream saved(preferences);
        std::string value;
        if (saved >> value && value == "txt") format = 1;
        AudioSettings loaded;
        if (saved >> loaded.chunk_seconds >> loaded.silence_detect &&
            loaded.chunk_seconds >= 1 && loaded.chunk_seconds <= 30) settings = loaded;
    }

    bool preview=native_media_preview;
#ifdef TRANSCRIBE_DESKTOP_TESTING
    if(test_hooks && (test_hooks->runtime || test_hooks->runtime_provider))preview=false;
#endif
    Workspace workspace(base_dir,preview);
#ifdef TRANSCRIBE_DESKTOP_TESTING
    std::vector<DesktopControl> controls;
    workspace.control_observer=[&](auto label,auto min,auto max,bool visible,bool enabled) {
        controls.push_back({std::string(label),min.x,min.y,max.x-min.x,max.y-min.y,visible,enabled});
    };
#endif
    Job job;
    WaveformLoader waveform;
    fs::path waveform_path;
    bool show_run = false;
    NativePicker picker;
    fs::path selection;
    std::string dialog_error;
    bool folder = false, closing = false, stopping = false;
    std::optional<ExistingSubtitles> subtitles;
    const auto refresh_subtitles = [&] {
        subtitles.reset();
        if (folder || selection.empty()) return;
        auto srt = selection;
        srt.replace_extension(".srt");
        std::error_code error;
        if (!fs::is_regular_file(srt, error)) return;
        auto& existing = subtitles.emplace();
        existing.bytes = fs::file_size(srt, error);
        if (error) existing.bytes = 0;
        auto txt = selection;
        txt.replace_extension(".txt");
        existing.txt_missing = fs::symlink_status(txt, error).type() == fs::file_type::not_found;
        try {
            std::ifstream input(srt, std::ios::binary);
            if (input) existing.summary = summarize_srt(input);
        } catch (const std::exception&) {
            // Keep the existing file visible even when its contents cannot be parsed.
        }
    };
    auto previous_run_state = RunState::idle;
    const auto select = [&](const fs::path& path) {
        std::error_code error;
        const auto status = fs::status(path, error);
        if (error || (!fs::is_regular_file(status) && !fs::is_directory(status))) {
            dialog_error = "Choose an existing media file or folder.";
            return;
        }
        show_run = false;
        selection = path;
        folder = fs::is_directory(status);
        refresh_subtitles();
    };
    const bool vsync = SDL_SetRenderVSync(renderer, 1);
    float last_scale = 0;
    while (true) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            ImGui_ImplSDL3_ProcessEvent(&event);
            if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
                closing = true;
                stopping = true;
                job.stop();
            }
        }
        if (auto result = picker.poll()) {
            dialog_error = std::move(result->error);
            if (!result->path.empty()) select(path_from_utf8(result->path));
        }
        const auto snapshot = show_run ? job.snapshot() : JobSnapshot{};
        if (previous_run_state == RunState::running && snapshot.state != RunState::running) refresh_subtitles();
        previous_run_state = snapshot.state;
        const auto desired = folder ? path_from_utf8(snapshot.waveform_file) : selection;
        if (desired != waveform_path) {
            waveform_path = desired;
            waveform.select(desired);
        }
        const auto wave = waveform.snapshot();
        if (closing && !picker.pending() && snapshot.state != RunState::running) break;
        if (snapshot.state != RunState::running) stopping = false;

        float scale = std::clamp(SDL_GetWindowDisplayScale(window), .75f, 3.f) /
            std::max(1.f, SDL_GetWindowPixelDensity(window));
#ifdef TRANSCRIBE_DESKTOP_TESTING
        if(test_hooks) { scale=test_hooks->font_scale;controls.clear(); }
#endif
        if (last_scale != scale) {
#ifdef TRANSCRIBE_DESKTOP_TESTING
            if(test_hooks)SDL_SetWindowMinimumSize(window,460,510);else
#endif
            SDL_SetWindowMinimumSize(window, static_cast<int>(460 * scale), static_cast<int>(510 * scale));
            last_scale = scale;
        }
        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();
        const auto previous_settings = settings;
        const int previous_format = format;
        const auto command = workspace.draw(snapshot, job, selection, folder, subtitles, format, settings, wave.get(), picker.pending(), stopping, dialog_error, scale);
        if ((format != previous_format || settings != previous_settings) && !preferences.empty()) {
            std::ofstream saved(preferences, std::ios::trunc);
            saved << (format == 0 ? "srt\n" : "txt\n") << settings.chunk_seconds << ' ' << settings.silence_detect << '\n';
        }
        if (!closing) {
            switch (command) {
                case Command::choose:
#ifdef TRANSCRIBE_DESKTOP_TESTING
                    if(test_hooks && test_hooks->choose) { const auto selected=test_hooks->choose(false);if(!selected.empty())select(selected);break; }
#endif
#ifdef _WIN32
                    dialog_error.clear();
                    try {
                        const auto directory = folder ? selection : selection.parent_path();
                        const auto path = choose_windows_media(window, directory);
                        if (!path.empty()) select(path);
                    } catch (const std::exception& error) { dialog_error = error.what(); }
#endif
                    break;
                case Command::file:
                case Command::folder:
                    dialog_error.clear();
#ifdef TRANSCRIBE_DESKTOP_TESTING
                    if(test_hooks && test_hooks->choose) { const auto selected=test_hooks->choose(command==Command::folder);if(!selected.empty())select(selected);break; }
#endif
                    picker.show(window, command == Command::folder, selection, folder);
                    break;
                case Command::convert_subtitles: {
                    auto srt = selection;
                    srt.replace_extension(".srt");
                    dialog_error.clear();
                    try { convert_adjacent_srt(srt); }
                    catch (const std::exception& e) { dialog_error = e.what(); }
                    refresh_subtitles();
                    break;
                }
                case Command::start:
                    refresh_subtitles();
                    if (subtitles) break;
                    show_run = true;
                    previous_run_state = RunState::running;
                    job.start(selection, base_dir, folder, format == 0 ? TranscriptFormat::srt : TranscriptFormat::txt, settings
#ifdef TRANSCRIBE_DESKTOP_TESTING
                        ,test_hooks ? test_hooks->runtime : CliRuntimeFactory{},test_hooks ? test_hooks->runtime_provider : Job::RuntimeProvider{}
#endif
                    );
                    break;
                case Command::stop: stopping = true; job.stop(); break;
                case Command::use_cached: job.choose_model(ModelChoice::use_cached); break;
                case Command::download: job.choose_model(ModelChoice::download); break;
                case Command::open_output:
                    try { open_transcript(path_from_utf8(snapshot.output_path)); }
                    catch (const std::exception& e) { dialog_error = e.what(); }
                    break;
                case Command::none: break;
            }
        }

        ImGui::Render();
        const auto& io = ImGui::GetIO();
        SDL_SetRenderScale(renderer, io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y);
        SDL_SetRenderDrawColor(renderer, 9, 15, 25, 255);
        SDL_RenderClear(renderer);
        ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer);
#ifdef TRANSCRIBE_DESKTOP_TESTING
        if(test_hooks && test_hooks->frame)test_hooks->frame({window,renderer,snapshot,selection,settings,format,controls,
            wave ? std::string_view(wave->source_description) : std::string_view{},workspace.signal_observation()});
#endif
        SDL_RenderPresent(renderer);
        if (!vsync || (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED)) SDL_Delay(16);
    }
    return 0;
}
} // namespace

int run_desktop() {
#ifdef _WIN32
    // Explorer may allocate a console for the CLI subsystem. Leave a console
    // shared with a caller like PowerShell attached.
    DWORD processes[2]{};
    if (GetConsoleProcessList(processes, 2) == 1) FreeConsole();
#endif
    SDL_SetMainReady();
    if (!SDL_Init(SDL_INIT_VIDEO)) {
#ifdef TRANSCRIBE_DESKTOP_TESTING
        if(test_hooks)std::cerr<<SDL_GetError()<<'\n';else
#endif
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Local AI Transcribe", SDL_GetError(), nullptr);
        return 1;
    }
    const auto display = SDL_GetPrimaryDisplay();
    const auto* mode = SDL_GetDesktopDisplayMode(display);
    const float scale = mode ? std::max(.75f, SDL_GetDisplayContentScale(display) / mode->pixel_density) : 1.f;
    SDL_Rect bounds{};
    SDL_GetDisplayUsableBounds(display, &bounds);
    const int width = bounds.w > 0 ? std::min(static_cast<int>(1120 * scale), bounds.w - 24) : 1120;
    const int height = bounds.h > 0 ? std::min(static_cast<int>(740 * scale), bounds.h - 32) : 740;
    int initial_width=std::max(width,460),initial_height=std::max(height,510);
#ifdef TRANSCRIBE_DESKTOP_TESTING
    if(test_hooks) {
        initial_width=test_hooks->width;initial_height=test_hooks->height;
        if(test_hooks->fit_native_viewport && bounds.w>0 && bounds.h>0) {
            // Native CI desktops may expose a small usable Cocoa viewport.
            // Fit only this test host; the dummy capture matrix stays exact.
            initial_width=std::min(initial_width,bounds.w-24);
            initial_height=std::min(initial_height,bounds.h-32);
        }
    }
#endif
    SDL_Window* window = SDL_CreateWindow("Local AI Transcribe", initial_width, initial_height,
        SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (window) set_window_icon(window);
#ifdef TRANSCRIBE_MUSL_STATIC_DESKTOP
    SDL_Renderer* renderer = window ? SDL_CreateRenderer(window, "software") : nullptr;
#else
    SDL_Renderer* renderer = window ? SDL_CreateRenderer(window, nullptr) : nullptr;
#endif
    if (!renderer) {
#ifdef TRANSCRIBE_DESKTOP_TESTING
        if(test_hooks)std::cerr<<SDL_GetError()<<'\n';else
#endif
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Local AI Transcribe", SDL_GetError(), window);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    const bool platform_ready = ImGui_ImplSDL3_InitForSDLRenderer(window, renderer);
    const bool renderer_ready = platform_ready && ImGui_ImplSDLRenderer3_Init(renderer);
    int result = 1;
    try {
        if (!renderer_ready) throw std::runtime_error("Could not initialize the SDL3 ImGui backends.");
        result = run(window, renderer);
    } catch (const std::exception& error) {
#ifdef TRANSCRIBE_DESKTOP_TESTING
        if(test_hooks)std::cerr<<error.what()<<'\n';else
#endif
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Local AI Transcribe", error.what(), window);
    }
    if (renderer_ready) ImGui_ImplSDLRenderer3_Shutdown();
    if (platform_ready) ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return result;
}
#ifdef TRANSCRIBE_DESKTOP_TESTING
int run_desktop_test(DesktopTestHooks& hooks) {
    test_hooks=&hooks;
    const int result=run_desktop();
    test_hooks=nullptr;
    return result;
}
#endif
} // namespace transcribe::desktop
