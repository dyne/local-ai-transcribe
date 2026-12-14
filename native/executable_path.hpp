#pragma once
#include <filesystem>

namespace transcribe {
// Resolve this process's executable using the host OS, never argv[0] or cwd.
// Failure is explicit: a guessed directory could select/download a wrong model.
std::filesystem::path executable_path();
} // namespace transcribe
