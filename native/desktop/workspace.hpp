#pragma once
#include "job.hpp"
#include "srt2txt.hpp"
#include "waveform.hpp"

#include <clay.h>
#include <imkit/components.h>
#include <cstddef>

namespace transcribe::desktop {
enum class Command { none, choose, file, folder, start, convert_subtitles, stop, open_output, use_cached, download };

struct ExistingSubtitles {
    std::uintmax_t bytes = 0;
    std::optional<SrtSummary> summary;
    bool txt_missing = false;
};

class Workspace {

public:
#ifdef TRANSCRIBE_DESKTOP_TESTING
    std::function<void(std::string_view, ImVec2, ImVec2, bool, bool)> control_observer;
    std::array<double,2> signal_observation() const {
        double level=0;for(float band:displayed_bands_)level+=band;
        return {waveform_motion_.cursor,level};
    }
#endif
    explicit Workspace(const std::filesystem::path& base_dir, bool preview);
    ~Workspace();
    Command draw(const JobSnapshot& job, const Job& run, const std::filesystem::path& selection, bool folder,
                 const std::optional<ExistingSubtitles>& subtitles, int& format, AudioSettings& settings, const Waveform* wave, bool choosing, bool stopping, std::string_view dialog_error, float scale);

private:
    void observe_control(std::string_view label);
    void draw_waveform(const JobSnapshot& job, const Waveform* wave, ImVec2 size);
    WaveformMotion waveform_motion_;
    std::string waveform_file_;
    std::chrono::steady_clock::time_point waveform_run_{};
    void draw_spectrum(const JobSnapshot& job);
    void draw_download(const DownloadProgress& progress, float height);
    Command model_dialog(const ModelOffer& offer);
    std::shared_ptr<const SpectrumSlices> spectrum_source_;
    std::optional<std::size_t> spectrum_frame_;
    std::array<float, 36> left_bands_{}, right_bands_{}, displayed_bands_{};
    struct TextViewport {
        std::string text;
        float overflow = 0;
        double started = 0;
        void draw(const std::string& value, ImVec2 pos, float width, ImVec4 color, bool motion);
    };
    TextViewport source_text_, status_message_;
    void draw_status(const JobSnapshot& job, const Job& run, bool stopping, float height);
    float unit(float value) const { return value * scale_; }

    std::vector<std::max_align_t> clay_memory_;
    Clay_Context* clay_;
    imkit::Theme theme_;
    imkit::Theme format_theme_;
    imkit::AnimationState control_motion_;
    float scale_ = 0;
    bool preview_ = true;

};
} // namespace transcribe::desktop
