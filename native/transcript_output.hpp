#pragma once
#include <filesystem>
#include <functional>
#include <memory>
#include <ostream>
#include <string>
#include <string_view>

namespace transcribe {
// Exclusive creation and same-directory replacement preserve existing output
// until a successful commit is closed. Destruction removes uncommitted staging.
class TranscriptOutput {
public:
    // Verify same-directory creation, writing and cleanup without publishing.
    static void probe(const std::filesystem::path& path, bool appending = false);
    static std::unique_ptr<TranscriptOutput> open(const std::filesystem::path& path,
        bool assume_yes, bool recursive, const std::function<bool()>& confirm,
        const std::function<void(const std::string&)>& cleanup_error = {}, bool require_new = false);
    // Copy the verified prefix to a same-directory staging file under a source
    // lock. Failed appends/header patches leave the original bytes untouched.
    static std::unique_ptr<TranscriptOutput> append(const std::filesystem::path& path,
        const std::function<void()>& check_cancelled = {},
        const std::function<void()>& validate_prefix = {});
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
