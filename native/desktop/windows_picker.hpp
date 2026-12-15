#pragma once
#include <filesystem>

struct SDL_Window;

namespace transcribe::desktop {
std::filesystem::path choose_windows_media(SDL_Window* window, const std::filesystem::path& directory);
}
