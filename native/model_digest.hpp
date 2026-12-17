#pragma once
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

namespace transcribe {
// Git blob IDs hash "blob <length>\0" before the file bytes; LFS uses SHA256.
std::string model_file_digest(const std::filesystem::path& file, bool git_blob,
    const std::function<void()>& check_cancelled = {});
std::string model_bytes_digest(std::string_view bytes, bool git_blob);
} // namespace transcribe
