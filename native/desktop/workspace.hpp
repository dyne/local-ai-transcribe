#pragma once
#include "job.hpp"

#include <clay.h>
#include <imkit/components.h>
#include <cstddef>

namespace transcribe::desktop {
enum class Command { none, choose, file, folder, start, stop };

class Workspace {
public:
    explicit Workspace(const std::filesystem::path& base_dir);
    Command draw(const JobSnapshot& job, const Job& run, const std::filesystem::path& selection, bool folder,
                 int& format, bool choosing, bool stopping, std::string_view dialog_error, float scale);

private:
    void draw_spectrum(const JobSnapshot& job, ImVec2 size);
    void draw_progress(float percent, bool indeterminate);
    void draw_status(const JobSnapshot& job, const Job& run, bool stopping, float height);
    float unit(float value) const { return value * scale_; }

    std::vector<std::max_align_t> clay_memory_;
    Clay_Context* clay_;
    imkit::Theme theme_;
    imkit::AnimationState control_motion_;
    float scale_ = 0;
    std::shared_ptr<const Spectrum> displayed_;
    double spectrum_started_ = 0;
    Bands levels_{}, peaks_{};
};
} // namespace transcribe::desktop
