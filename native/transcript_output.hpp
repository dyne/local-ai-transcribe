#pragma once
#include <filesystem>
#include <functional>
#include <memory>
#include <ostream>
#include <string>
#include <string_view>

namespace transcribe {
// Exclusive creation and same-directory replacement preserve existing output
// until a complete successful transcript is closed. Destruction removes partials.
class TranscriptOutput {
public:
    // Verify same-directory creation, writing and cleanup without publishing.
    static void probe(const std::filesystem::path& path, bool appending = false);
    static std::unique_ptr<TranscriptOutput> open(const std::filesystem::path& path,
        bool assume_yes, bool recursive, const std::function<bool()>& confirm,
        const std::function<void(const std::string&)>& cleanup_error = {});
    static std::unique_ptr<TranscriptOutput> append(const std::filesystem::path& path);
    ~TranscriptOutput();
    std::ostream& stream();
    void patch_header(std::size_t offset, std::string_view bytes);
    bool replacing() const;
    void commit();
private:
    struct Impl;
    explicit TranscriptOutput(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};
} // namespace transcribe
