#define CLAY_IMPLEMENTATION
#include "workspace.hpp"
#include "brand.hpp"
#include "cli.hpp"
#include "native_job.hpp"

#include <algorithm>
#include <cmath>
#include <complex>
#include <numbers>
#include <cstdio>

namespace transcribe::desktop {
namespace {
constexpr std::size_t fft_size = spectrum_samples;
constexpr auto sample_rate = spectral_speech_gate::target_sample_rate;
using Bin = std::complex<float>;

// Each display frame is a Hann-windowed FFT of real post-gate PCM. Limit the
// number of sampled frames so plotting work and storage stay bounded per window.
std::array<float, 36> measure(std::span<const float> audio) {
    std::array<Bin, fft_size> bins{};
    const auto count = std::min(fft_size, audio.size());
    for (std::size_t i = 0; i < count; ++i) {
        const float angle = 2 * std::numbers::pi_v<float> * i / static_cast<float>(fft_size - 1);
        bins[i] = audio[i] * (.5f - .5f * std::cos(angle));
    }
    for (std::size_t i = 1, bit_reversed = 0; i < fft_size; ++i) {
        std::size_t bit = fft_size >> 1;
        for (; (bit_reversed & bit) != 0; bit >>= 1) bit_reversed ^= bit;
        bit_reversed ^= bit;
        if (i < bit_reversed) std::swap(bins[i], bins[bit_reversed]);
    }
    for (std::size_t size = 2; size <= fft_size; size *= 2) {
        const Bin step = std::polar(1.f, -2 * std::numbers::pi_v<float> / static_cast<float>(size));
        for (std::size_t block = 0; block < fft_size; block += size) {
            Bin twiddle(1, 0);
            for (std::size_t i = block; i < block + size / 2; ++i, twiddle *= step) {
                const auto even = bins[i], odd = twiddle * bins[i + size / 2];
                bins[i] = even + odd;
                bins[i + size / 2] = even - odd;
            }
        }
    }
    std::array<float, 36> bands{};
    const auto edge = [](std::size_t index) {
        constexpr float lowest_frequency = 62.5f, highest_frequency = 8000.f;
        const float frequency = lowest_frequency *
            std::pow(highest_frequency / lowest_frequency, static_cast<float>(index) / 36);
        return static_cast<std::size_t>(std::ceil(frequency * fft_size / sample_rate));
    };
    for (std::size_t band = 0; band < bands.size(); ++band) {
        float peak = 0;
        const auto first = std::min(edge(band), fft_size / 2);
        const auto end = std::min(std::max(first + 1, edge(band + 1)), fft_size / 2 + 1);
        for (std::size_t bin = first; bin < end; ++bin) peak = std::max(peak, std::abs(bins[bin]));
        const float db = 20 * std::log10(std::max(peak * 4 / fft_size, 1e-6f));
        bands[band] = std::clamp((db + 66) / 66, 0.f, 1.f);
    }
    return bands;
}

constexpr ImVec4 ink{.91f, .95f, .99f, 1};
constexpr ImVec4 muted{.60f, .68f, .76f, 1};
constexpr ImVec4 mint{mark_mint[0] / 255.f, mark_mint[1] / 255.f, mark_mint[2] / 255.f, 1};
constexpr ImVec4 amber{.98f, .75f, .43f, 1};
constexpr ImVec4 red{1, .52f, .55f, 1};
constexpr ImU32 grid = IM_COL32(33, 54, 72, 255);

std::string time_label(double seconds) {
    const auto value = static_cast<unsigned long long>(std::max(0., seconds));
    char time[32];
    std::snprintf(time, sizeof(time), "%02llu:%02llu", value / 60, value % 60);
    return time;
}

const char* status_text(const JobSnapshot& job, bool stopping) {
    if (stopping && job.state == RunState::running) return "Stopping…";
    switch (job.state) {
        case RunState::idle: return "Ready";
        case RunState::stopped: return "Stopped";
        case RunState::finished: return "Complete";
        case RunState::failed: return (job.saved || job.previewed) ? "Complete with errors" : "Needs attention";
        case RunState::running: break;
    }
    if (job.stage == "scan") return "Scanning for media";
    if (job.stage == "validate") return "Checking media and output locations";
    if (job.stage == "model") return "Resolving Whisper model";
    if (job.stage == "compile") return "Preparing Whisper";
    return job.device.empty() ? "Analyzing audio" : "Transcribing";
}

void text_clipped(const std::string& value, ImVec4 color, const std::string& detail = {}) {
    const auto pos = ImGui::GetCursorScreenPos();
    const float width = std::max(1.f, ImGui::GetContentRegionAvail().x);
    const float height = ImGui::GetTextLineHeight();
    const auto* begin = value.data();
    const auto line_end = value.find('\n');
    const auto* end = begin + std::min(line_end, value.size());
    ImGui::Dummy({width, height});
    auto* draw = ImGui::GetWindowDrawList();
    draw->PushClipRect(pos, {pos.x + width, pos.y + height}, true);
    draw->AddText(pos, ImGui::GetColorU32(color), begin, end);
    draw->PopClipRect();
    if ((!detail.empty() || line_end != std::string::npos || ImGui::CalcTextSize(begin, end, false).x > width) &&
        ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("%s", detail.empty() ? value.c_str() : detail.c_str());
}
} // namespace

void Workspace::TextViewport::draw(const std::string& value, ImVec2 pos, float width, ImVec4 color, bool motion) {
    if (width <= 0) return;
    const auto* begin = value.data();
    const auto* end = begin + std::min(value.size(), value.find('\n'));
    const float extra = std::max(0.f, ImGui::CalcTextSize(begin, end).x - width);
    const double now = ImGui::GetTime();
    if (text != value || overflow != extra) {
        text = value;
        overflow = extra;
        started = now;
    }
    float offset = 0;
    if (motion && extra > 0) {
        constexpr double pause = 1.5;
        const double speed = 1.7 * ImGui::GetFontSize();
        // Keep long paths readable at the same speed as short ones. Ease only
        // the first and last fraction of a second of each pass.
        const double ramp = std::min(.35, extra / speed);
        const double travel = extra / speed + ramp;
        const double half = pause + travel;
        const double phase = std::fmod(now - started, 2 * half);
        const double t = std::clamp(phase < half ? phase - pause : 2 * half - phase, 0., travel);
        if (t < ramp) offset = static_cast<float>(speed * t * t / (2 * ramp));
        else if (t > travel - ramp) {
            const double remaining = travel - t;
            offset = extra - static_cast<float>(speed * remaining * remaining / (2 * ramp));
        } else offset = static_cast<float>(speed * (t - ramp / 2));
    }
    auto* draw = ImGui::GetWindowDrawList();
    draw->PushClipRect(pos, {pos.x + width, pos.y + ImGui::GetTextLineHeight()}, true);
    draw->AddText({pos.x - offset, pos.y}, ImGui::GetColorU32(color), begin, end);
    draw->PopClipRect();
}

Workspace::Workspace(const std::filesystem::path& base_dir, bool preview)
    : clay_memory_((Clay_MinMemorySize() + sizeof(std::max_align_t) - 1) / sizeof(std::max_align_t)),
      clay_(Clay_Initialize(Clay_CreateArenaWithCapacityAndMemory(
          clay_memory_.size() * sizeof(std::max_align_t), clay_memory_.data()), {1, 1}, {})),
      theme_(imkit::MakeTheme(imkit::ThemePreset::Midnight)),preview_(preview) {
    auto& io = ImGui::GetIO();
    const auto regular = base_dir / "fonts" / "Inter-Regular.ttf";
    const auto bold = base_dir / "fonts" / "Inter-SemiBold.ttf";
    if (std::filesystem::is_regular_file(regular)) theme_.fonts.regular = io.Fonts->AddFontFromFileTTF(path_text(regular).c_str());
    if (std::filesystem::is_regular_file(bold)) theme_.fonts.display = io.Fonts->AddFontFromFileTTF(path_text(bold).c_str());
    io.FontDefault = theme_.fonts.regular;
    auto& colors = theme_.semantic;
    colors.canvas = {.036f, .061f, .097f, 1};
    colors.surface = {.062f, .098f, .147f, 1};
    colors.surfaceRaised = {.11f, .17f, .23f, 1};
    colors.text = ink;
    colors.textSecondary = muted;
    colors.textDisabled = {.44f, .52f, .61f, 1};
    colors.border = {.14f, .22f, .30f, 1};
    colors.accent = mint;
    colors.onAccent = {.025f, .08f, .10f, 1};
    colors.control.rest = colors.surfaceRaised;
    colors.control.hover = {.15f, .24f, .30f, 1};
    colors.success = mint;
    colors.warning = amber;
    colors.error = red;
    theme_.radius = {5, 8, 15};
    theme_.typography.body = 15;
    theme_.layout.controlHeight = 38;
    theme_.layout.horizontalPadding = 14;
    theme_.layout.windowPaddingX = 21;
    theme_.layout.windowPaddingY = 18;
    theme_.layout.spacingY = 9;
    imkit::ResolveTheme(theme_);
    format_theme_ = theme_;
    format_theme_.colors.raised = {.055f, .41f, .37f, 1};
    format_theme_.motion.controlSeconds = .22f;
    format_theme_.motion.easing = imkit::Easing::EaseInOut;
}

Command Workspace::model_dialog(const ModelOffer& offer) {
    const auto* viewport = ImGui::GetMainViewport();
    constexpr auto title = "Whisper model";
    if (!ImGui::IsPopupOpen(title) && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
        ImGui::OpenPopup(title);
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Always, {.5f, .5f});
    ImGui::SetNextWindowSize({std::min(unit(440), viewport->Size.x - unit(16)), 0});
    ImGui::SetNextWindowSizeConstraints({0, 0}, {viewport->Size.x, viewport->Size.y - unit(16)});
    Command result = Command::none;
    if (ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
        const bool cached = !offer.cached.empty();
        const auto width = ImGui::GetContentRegionAvail().x;
        const bool compact = width < unit(260);
        const auto name = offer.recommended == "large-v3-turbo" ? "Large v3 Turbo" : offer.recommended;
        const auto local = offer.cached == "tiny" ? "Tiny" : offer.cached;
        if (compact) ImGui::PushFont(theme_.fonts.regular, 14);
        if (cached) ImGui::TextWrapped("Whisper %s is already on this device.",local.c_str());
        else ImGui::TextWrapped("This loader needs whisper.cpp weights. Your OpenVINO files will stay untouched.");
        ImGui::PushStyleColor(ImGuiCol_Text, mint);
        if (!offer.device.empty()) ImGui::TextWrapped("%s for %s", name.c_str(),offer.device.c_str());
        else ImGui::TextWrapped("Whisper %s · %s", name.c_str(), transfer_size(offer.bytes).c_str());
        ImGui::PopStyleColor();
        if (compact) ImGui::PopFont();
        const auto button = [&](const char* label, Command action, imkit::ActionVariant variant) {
            if (imkit::ActionButton(label, variant, {ImGui::GetContentRegionAvail().x, 0}, {.theme=&theme_})) result = action;
            observe_control(label);
        };
        if (cached) button(compact && local.size()>8 ? "Use cached" : ("Use " + local).c_str(), Command::use_cached, imkit::ActionVariant::Primary);
        button(!compact && offer.recommended=="large-v3-turbo" ? "Download Turbo" : "Download",
               Command::download, cached ? imkit::ActionVariant::Secondary : imkit::ActionVariant::Primary);
        button("Cancel", Command::stop, imkit::ActionVariant::Secondary);
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) result = Command::stop;
        if (result != Command::none) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    return result;
}

void Workspace::draw_download(const DownloadProgress& progress, float height) {
    const auto now = DownloadProgress::Clock::now();
    const auto average = progress.average(now);
    const auto remaining = progress.remaining(now);
    const bool stalled = progress.stalled(now);
    const auto speed = stalled ? 0. : progress.history.back().speed;
    const double fraction = progress.total ? std::min(1., double(progress.received) / progress.total) : 0.;
    const auto percent = progress.total ? std::to_string(int(fraction * 100)) + "%" : "";
    auto volume = transfer_size(progress.received);
    if (progress.total) volume += " / " + transfer_size(progress.total);
    auto eta = stalled ? std::string("Stalled") : std::string("Estimating…");
    if (remaining) {
        const auto seconds = static_cast<unsigned long long>(*remaining);
        eta = seconds >= 3600 ? std::to_string(seconds / 3600) + "h " + std::to_string(seconds / 60 % 60) + "m" :
              seconds >= 60 ? std::to_string(seconds / 60) + "m " + std::to_string(seconds % 60) + "s" :
              std::to_string(seconds) + "s";
    }
    const auto origin = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const bool small = width < unit(320), wide = width >= unit(690);
    auto* draw = ImGui::GetWindowDrawList();
    const auto label = [&](float x, float y, const std::string& value, ImVec4 color, bool right=false) {
        if (right) x -= ImGui::CalcTextSize(value.c_str()).x;
        draw->AddText({origin.x + x, origin.y + y}, ImGui::GetColorU32(color), value.c_str());
    };
    ImGui::PushFont(theme_.fonts.display, small ? 13 : 17);
    label(0, 0, small ? "Download" : "Downloading Whisper", ink);
    label(width, 0, percent, mint, true);
    ImGui::PopFont();
    ImGui::PushFont(theme_.fonts.regular, small ? 11 : 14);
    if (wide) label(width - unit(70), unit(2), volume, muted, true);
    else label(0, unit(21), volume, muted);
    const float bar = unit(wide ? 29 : 44);
    const auto track = [&](float length, ImU32 color) {
        draw->AddRectFilled({origin.x,origin.y+bar}, {origin.x+length,origin.y+bar+unit(6)}, color, unit(3));
    };
    track(width, grid);
    if (fraction > 0) track(width * static_cast<float>(fraction), ImGui::GetColorU32(mint));
    const float top = origin.y + bar + unit(17);
    const float bottom = origin.y + height - unit(small ? 58 : 49);
    const float left = origin.x, right = left + width;
    draw->PushClipRect({left, top}, {right, bottom}, true);
    draw->AddRectFilled({left,top}, {right,bottom}, IM_COL32(8,19,33,255));
    // Plot real sample times, including gaps, against a rolling 30-second scale.
    const auto age = [&](auto time) { return std::chrono::duration<float>(now - time).count(); };
    const float span = std::clamp(age(progress.started), 5.f, 30.f);
    double peak = std::max(1., average);
    for (const auto& point : progress.history) if (age(point.time) <= span) peak = std::max(peak, point.speed);
    const auto y = [&](double rate) { return bottom - unit(2) - (bottom-top-unit(21)) * static_cast<float>(std::min(rate/peak,1.)); };
    ImVec2 last{};
    bool first = true;
    const auto plot = [&](float x, double rate) {
        const ImVec2 next{x,y(rate)};
        if (!first && next.x > last.x) {
            draw->AddQuadFilled(last,next,{next.x,bottom},{last.x,bottom},IM_COL32(87,235,196,40));
            draw->AddLine(last,next,ImGui::GetColorU32(mint),unit(2));
        }
        first = false;
        last = next;
    };
    for (const auto& point : progress.history) {
        if (!first && right - width * age(point.time) / span - last.x > width * 2 / span)
            plot(last.x + width * 2 / span, 0);
        plot(right - width * age(point.time) / span, point.speed);
    }
    if (stalled && age(progress.history.back().time)>2) plot(last.x + width * 2 / span, 0);
    plot(right, speed);
    for (int i=1; i<4; ++i) {
        const float line = std::lerp(top, bottom, i / 4.f);
        draw->AddLine({left,line}, {right,line}, IM_COL32(97,137,156,50));
    }
    for (int i=1; i<6; ++i) {
        const float x = std::lerp(left, right, i / 6.f);
        draw->AddLine({x,top}, {x,bottom}, IM_COL32(97,137,156,50));
    }
    if (average > 0) draw->AddLine({left,y(average)}, {right,y(average)}, ImGui::GetColorU32(muted), unit(1));
    ImGui::PushFont(theme_.fonts.regular, 12);
    label(unit(6),top-origin.y+unit(2),std::to_string(int(span))+"s ago",muted);
    label(width-unit(6),top-origin.y+unit(2),"Now",muted,true);
    ImGui::PopFont();
    draw->PopClipRect();
    const auto rate = [](double bytes) { return transfer_size(bytes) + "/s"; };
    const float row = bottom - origin.y + unit(8);
    if (small) {
        label(0,row,"Now",muted); label(width,row,rate(speed),mint,true);
        label(0,row+unit(16),"Avg",muted); label(width,row+unit(16),rate(average),ink,true);
        label(0,row+unit(32),"Left",muted); label(width,row+unit(32),eta,ink,true);
    } else {
        const auto metric = [&](float x, const char* title, const std::string& value, ImVec4 color) {
            label(x,row,title,muted);
            ImGui::PushFont(theme_.fonts.display, wide ? 18 : 15);
            label(x,row+unit(17),value,color);
            ImGui::PopFont();
        };
        metric(0, "Current speed", rate(speed), mint);
        metric(width/3, "Average speed", rate(average), ink);
        metric(width*2/3, "Time left", eta, stalled ? amber : ink);
    }
    ImGui::PopFont();
    ImGui::Dummy({width,height});
    observe_control("Model download");
}

void Workspace::draw_spectrum(const JobSnapshot& job) {
    if (spectrum_source_ != job.spectrum) {
        spectrum_source_ = job.spectrum;
        spectrum_frame_.reset();
        if (!spectrum_source_) displayed_bands_.fill(0);
    }
    const bool active = job.state == RunState::running && spectrum_source_ && !spectrum_source_->frames.empty();
    float fraction = 0;
    if (active) {
        const auto& frames = spectrum_source_->frames;
        const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - spectrum_source_->started).count();
        const double phase = std::clamp(elapsed / spectrum_source_->playback_seconds, 0., 1.) * (frames.size() - 1);
        const auto index = static_cast<std::size_t>(phase);
        fraction = static_cast<float>(phase - index);
        if (spectrum_frame_ != index) {
            left_bands_ = spectrum_frame_ && *spectrum_frame_ + 1 == index ? right_bands_ : measure(frames[index]);
            right_bands_ = index + 1 < frames.size() ? measure(frames[index + 1]) : left_bands_;
            spectrum_frame_ = index;
        }
    }
    const auto a = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x, height = unit(22);
    auto* draw = ImGui::GetWindowDrawList();
    const float blend = 1.f - std::exp(-ImGui::GetIO().DeltaTime / .07f);
    for (std::size_t i = 0; i < displayed_bands_.size(); ++i) {
        const float target = active ? std::lerp(left_bands_[i], right_bands_[i], fraction) : 0;
        const float level = displayed_bands_[i] = std::lerp(displayed_bands_[i], target, blend);
        const float x = a.x + width * i / 36;
        draw->AddRectFilled({x, a.y + height - std::max(unit(1),height * level)},
                            {x + width / 36 * .83f, a.y + height}, level < .01f ? grid : ImGui::GetColorU32(mint));
    }
    ImGui::Dummy({width,height});
    observe_control("Audio spectrum");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Audio spectrum of the current window, 63 Hz to 8 kHz");
}

void Workspace::draw_waveform(const JobSnapshot& job, const Waveform* wave, ImVec2 size) {
    const auto a = ImGui::GetCursorScreenPos();
    const ImVec2 b{a.x + size.x, a.y + size.y};
    auto* draw = ImGui::GetWindowDrawList();
    const float left = a.x + unit(14), right = b.x - unit(14);
    const float top = a.y + unit(12), bottom = b.y - unit(30);
    const float center = (top + bottom) * .5f;
    const double duration = std::max(job.duration.value_or(0.), wave ? wave->duration : 0.);
    const auto position = [&](double seconds) {
        return std::lerp(left, right, duration > 0 ? float(std::clamp(seconds / duration, 0., 1.)) : 0.f);
    };
    if (waveform_run_ != job.started || waveform_file_ != job.waveform_file) {
        waveform_run_ = job.started;
        waveform_file_ = job.waveform_file;
        waveform_motion_ = {};
    }
    // A resumed file opens on its saved position even if several worker updates
    // arrive before the first frame. Keep motion in media seconds across resizes.
    waveform_motion_.cursor = std::max(waveform_motion_.cursor, job.first_position.value_or(0.));
    waveform_motion_.advance(job.seconds, job.active_end, ImGui::GetIO().DeltaTime,
                             theme_.motion.enabled && !theme_.motion.reducedMotion);
    const float cursor = position(waveform_motion_.cursor);
    draw->AddRectFilled(a, b, IM_COL32(8, 19, 33, 255), unit(10));
    draw->AddRectFilled({left, top}, {cursor, bottom}, IM_COL32(16, 44, 49, 255));
    const int section_alpha = static_cast<int>(std::lround(255 * waveform_motion_.opacity));
    if (section_alpha > 0 && waveform_motion_.section_end > waveform_motion_.cursor)
        draw->AddRectFilled({cursor, top}, {position(waveform_motion_.section_end), bottom},
                            IM_COL32(45, 59, 81, section_alpha));
    draw->AddLine({left, center}, {right, center}, grid);
    if (wave && duration > 0) {
        const float amplitude = (bottom - top) * .48f;
        for (std::size_t i = 0; i < wave->peaks.size() && i * wave->bin_seconds < duration; ++i) {
            const auto peak = wave->peaks[i];
            const float x = position((i + .5) * wave->bin_seconds);
            const float width = std::max(1.f, position((i + 1) * wave->bin_seconds) - position(i * wave->bin_seconds));
            draw->AddLine({x, center - peak.high * amplitude}, {x, center - peak.low * amplitude + 1},
                          x <= cursor ? ImGui::GetColorU32(mint) : IM_COL32(104, 151, 185, 255), width);
        }
    }
    if (!job.waveform_file.empty()) draw->AddLine({cursor, top}, {cursor, bottom}, ImGui::GetColorU32(mint), unit(2));
    draw->AddText({left, bottom + unit(4)}, ImGui::GetColorU32(muted), "00:00");
    if (duration > 0) {
        const auto label = time_label(duration);
        draw->AddText({right - ImGui::CalcTextSize(label.c_str()).x, bottom + unit(4)}, ImGui::GetColorU32(muted), label.c_str());
    }
    ImGui::Dummy(size);
    observe_control("Waveform plot");
}

Workspace::~Workspace() {
    // Clay keeps a borrowed global context. Clear it before its arena dies;
    // the next workspace's MinMemorySize must not inspect released memory.
    if(Clay_GetCurrentContext()==clay_)Clay_SetCurrentContext(nullptr);
}

void Workspace::observe_control(std::string_view label) {
#ifdef TRANSCRIBE_DESKTOP_TESTING
    const auto min=ImGui::GetItemRectMin(),max=ImGui::GetItemRectMax();
    const auto clip_min=ImGui::GetWindowDrawList()->GetClipRectMin(),clip_max=ImGui::GetWindowDrawList()->GetClipRectMax();
    if(control_observer)control_observer(label,min,max,
        ImGui::IsItemVisible() && min.x>=clip_min.x && min.y>=clip_min.y && max.x<=clip_max.x && max.y<=clip_max.y,
        (ImGui::GetItemFlags() & ImGuiItemFlags_Disabled)==0);
#else
    (void)label;
#endif
}

void Workspace::draw_status(const JobSnapshot& job, const Job& run, bool stopping, float height) {
    const auto* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos({viewport->Pos.x, viewport->Pos.y + viewport->Size.y - height});
    ImGui::SetNextWindowSize({viewport->Size.x, height});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {unit(24), unit(5)});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, theme_.semantic.surface);
    ImGui::Begin("##StatusLine", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
    std::string message = status_text(job, stopping);
    if (job.state == RunState::running && !stopping && !job.activity.empty()) message = job.activity;
    ImVec4 message_color = ink;
    if (!job.warning.empty()) {
        message = "Warning: " + job.warning;
        message_color = amber;
    }
    if (!job.error.empty()) {
        message = "Error: " + job.error.substr(0, job.error.find('\n'));
        message_color = red;
    }
    std::string clock;
    if (job.state != RunState::idle) {
        const auto now = job.state == RunState::running ? std::chrono::steady_clock::now() : job.ended;
        const auto elapsed = std::chrono::duration<double>(now - job.started).count();
        clock = time_label(elapsed);
    }
    const auto size = ImVec2(ImGui::GetContentRegionAvail().x, ImGui::GetContentRegionAvail().y);
    if (ImGui::Selectable("###OpenRunLog", false, 0, size)) ImGui::OpenPopup("Read logs");
    observe_control("Read logs");
    const auto pos = ImGui::GetItemRectMin();
    auto* draw = ImGui::GetWindowDrawList();
    const bool stacked_status=height>unit(50);
    const float y = pos.y + (stacked_status ? unit(4) : (size.y - ImGui::GetTextLineHeight()) * .5f);
    const float log_x = pos.x + size.x - ImGui::CalcTextSize("Read logs").x;
    float message_x = pos.x;
    if (!clock.empty()) {
        draw->AddText({pos.x, y}, ImGui::GetColorU32(muted), clock.c_str());
        message_x += ImGui::CalcTextSize(clock.c_str()).x + unit(12);
    }
    if(stacked_status)message_x=pos.x;
    status_message_.draw(message, {message_x, stacked_status ? y+ImGui::GetTextLineHeightWithSpacing() : y},
                         stacked_status ? size.x : log_x - unit(14) - message_x, message_color,
                         theme_.motion.enabled && !theme_.motion.reducedMotion);
    draw->AddText({log_x, y}, ImGui::GetColorU32(mint), "Read logs");
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("%s", message.c_str());
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Always, {.5f, .5f});
    ImGui::SetNextWindowSize({std::min(unit(720), viewport->Size.x - unit(32)),
                             std::min(unit(440), viewport->Size.y - unit(32))});
    if (ImGui::BeginPopupModal("Read logs", nullptr, ImGuiWindowFlags_NoSavedSettings |
                               ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove)) {
        const auto log = run.log();
        const float close_width = std::ceil(ImGui::CalcTextSize("Close").x + 2 * ImGui::GetStyle().FramePadding.x);
        const float copy_width = std::ceil(ImGui::CalcTextSize("Copy log").x + 2 * ImGui::GetStyle().FramePadding.x);
        const bool stacked_actions=copy_width+close_width+ImGui::GetStyle().ItemSpacing.x>ImGui::GetContentRegionAvail().x;
        const float actions = (stacked_actions ? 2 : 1)*(std::max(unit(theme_.metrics.controlHeight), ImGui::GetFrameHeight()) + ImGui::GetStyle().ItemSpacing.y);
        if (ImGui::BeginChild("Entries", {0, -actions}, ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding)) {
            const bool at_bottom = ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - unit(4);
            if (log.entries.empty()) ImGui::TextColored(muted, "%s", "Start a transcription to see its activity.");
            if (log.omitted) ImGui::TextColored(muted, "%zu earlier entries omitted", log.omitted);
            if(ImGui::GetContentRegionAvail().x<unit(440)) {
                for(const auto& entry:log.entries) {
                    ImGui::TextColored(muted,"%s",time_label(entry.elapsed).c_str());
                    ImGui::TextWrapped("%s",entry.text.c_str());
                }
            }else if (ImGui::BeginTable("Activity", 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoSavedSettings)) {
                ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthFixed);
                ImGui::TableSetupColumn("Message", ImGuiTableColumnFlags_WidthStretch);
                for (const auto& entry : log.entries) {
                    ImGui::TableNextColumn();
                    ImGui::TextColored(muted, "%s", time_label(entry.elapsed).c_str());
                    ImGui::TableNextColumn();
                    ImGui::PushTextWrapPos(0);
                    ImGui::TextUnformatted(entry.text.c_str());
                    ImGui::PopTextWrapPos();
                }
                ImGui::EndTable();
            }
            if (at_bottom) ImGui::SetScrollHereY(1);
        }
        ImGui::EndChild();
        ImGui::BeginDisabled(log.entries.empty());
        if (imkit::ActionButton("Copy log", imkit::ActionVariant::Secondary)) {
            std::string copy;
            if (log.omitted) copy = std::to_string(log.omitted) + " earlier entries omitted\n";
            for (const auto& entry : log.entries)
                copy += time_label(entry.elapsed) + "  " + entry.text + '\n';
            ImGui::SetClipboardText(copy.c_str());
        }
        observe_control("Copy log");
        ImGui::EndDisabled();
        if(!stacked_actions)ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.f, ImGui::GetContentRegionAvail().x - close_width));
        if (imkit::ActionButton("Close", imkit::ActionVariant::Secondary, {close_width, 0}) ||
            ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        observe_control("Close log");
        ImGui::EndPopup();
    }
    ImGui::End();
}

Command Workspace::draw(const JobSnapshot& job, const Job& run, const std::filesystem::path& selection, bool folder,
                        const std::optional<ExistingSubtitles>& subtitles, int& format, AudioSettings& settings, const Waveform* wave, bool choosing, bool stopping, std::string_view dialog_error, float scale) {
    if (scale_ != scale) {
        scale_ = scale;
        imkit::ApplyTheme(theme_, scale_);
    }
    const bool running = job.state == RunState::running;
    const bool show_subtitles = subtitles.has_value() && !running;
    Command command = Command::none;
    const auto* viewport = ImGui::GetMainViewport();
    const float footer_height = unit(scale_>1.25f && viewport->Size.x<unit(500) ? 72 : 38);
    ImGui::SetNextWindowPos(viewport->Pos);
    ImGui::SetNextWindowSize({viewport->Size.x, viewport->Size.y - footer_height});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {unit(24), unit(20)});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGui::Begin("##TranscribeWorkspace", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImGui::PopStyleVar(2);
    const auto origin = ImGui::GetCursorScreenPos();
    const auto area = ImGui::GetContentRegionAvail();
    const bool wide = area.x >= unit(780);
    const bool stacked_header = !wide;
    const bool compact_header = scale_ > 1.25f && area.x < unit(440);
    const bool focused = job.download && (!wide || area.y < unit(662));
    const bool hide_header = focused && area.y < unit(480);
    const float header_height = hide_header ? 0 : compact_header ? unit(140) : unit(68) + (stacked_header ? 2 * ImGui::GetTextLineHeightWithSpacing() : 0);
    const float controls_height = unit(compact_header ? 352 : 316) +
        (show_subtitles ? unit(compact_header ? 110 : 52) : 0) +
        (choosing || !dialog_error.empty() ? ImGui::GetTextLineHeightWithSpacing() : 0);
    const float signal_height = unit(compact_header ? 580 : 366);
    const float summary_height = job.download ? (focused ? std::max(unit(246),area.y-header_height-(hide_header ? 0 : unit(15))) : unit(198)) :
        unit(compact_header ? 219 : 119) + (job.output_path.empty() ? 0 : ImGui::GetFrameHeightWithSpacing())
        + (job.error.empty() ? 0 : ImGui::GetTextLineHeightWithSpacing());
    const auto gap = static_cast<uint16_t>(std::round(unit(15)));
    const float min_height = focused ? header_height + summary_height + (hide_header ? 0 : gap) :
        header_height + summary_height + (wide ? std::max(signal_height, controls_height) : controls_height + signal_height)
        + (wide ? 2 : 3) * gap;
    const float canvas_width = std::max(1.f, area.x);
    Clay_SetCurrentContext(clay_);
    Clay_SetLayoutDimensions({canvas_width, std::max(min_height, area.y)});
    const auto grow = CLAY_SIZING_GROW(0);
    Clay_BeginLayout();
    CLAY({.id = CLAY_ID("Desktop"), .layout = {.sizing = {grow, grow}, .childGap = gap, .layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
        if (!hide_header) { CLAY({.id = CLAY_ID("Header"), .layout = {.sizing = {grow, CLAY_SIZING_FIXED(header_height)}}}) {} }
        if (!focused) {
            CLAY({.id = CLAY_ID("Workspace"), .layout = {.sizing = {grow, grow}, .childGap = gap,
                .layoutDirection = wide ? CLAY_LEFT_TO_RIGHT : CLAY_TOP_TO_BOTTOM}}) {
                CLAY({.id = CLAY_ID("Source"), .layout = {.sizing = {
                    wide ? CLAY_SIZING_FIXED(unit(296)) : grow, wide ? grow : CLAY_SIZING_FIXED(controls_height)}}}) {}
                CLAY({.id = CLAY_ID("Timeline"), .layout = {.sizing = {grow, wide ? grow : CLAY_SIZING_FIXED(signal_height)}}}) {}
            }
        }
        CLAY({.id = CLAY_ID("Batch"), .layout = {.sizing = {grow, CLAY_SIZING_FIXED(summary_height)}}}) {}
    }
    Clay_EndLayout();
    const auto pane = [&](const char* name, Clay_ElementId id, bool card, auto content) {
        const auto box = Clay_GetElementData(id).boundingBox;
        ImGui::SetCursorScreenPos({origin.x + std::floor(box.x), origin.y + std::floor(box.y)});
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, unit(14));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, card ? ImVec2(unit(19), unit(16)) : ImVec2(0, 0));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, card ? theme_.semantic.surface : ImVec4{});
        const auto flags = ImGuiChildFlags_AlwaysUseWindowPadding | (card ? ImGuiChildFlags_Borders : 0);
        if (ImGui::BeginChild(name, {std::floor(box.width), std::floor(box.height)}, flags)) content();
        ImGui::EndChild();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar(2);
    };
    const auto heading = [&](const char* label, float size = 20) {
        ImGui::PushFont(theme_.fonts.display, size);
        ImGui::TextUnformatted(label);
        ImGui::PopFont();
    };
    const auto info = [](const char* label) { ImGui::TextColored(muted, "%s", label); };
    const auto spacer = [&](float height) { ImGui::Dummy({0, unit(height)}); };
    const imkit::ComponentOptions button_style{.theme = &theme_};

    if (!hide_header) pane("Heading", CLAY_ID("Header"), false, [&] {
        const auto p = ImGui::GetCursorScreenPos();
        const float right = p.x + ImGui::GetContentRegionAvail().x;
        auto* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(p, {p.x + unit(mark_background.right), p.y + unit(mark_background.bottom)},
                            IM_COL32(mark_dark[0], mark_dark[1], mark_dark[2], 255), unit(mark_background.radius));
        for (std::size_t i = 0; i < mark_heights.size(); ++i) {
            const auto bar = mark_bar(i);
            draw->AddRectFilled({p.x + unit(bar.left), p.y + unit(bar.top)},
                                {p.x + unit(bar.right), p.y + unit(bar.bottom)},
                                ImGui::GetColorU32(mint), unit(bar.radius));
        }
        ImGui::SetCursorScreenPos({p.x + unit(69), p.y - unit(1)});
        constexpr auto foundation_url = "https://plan-b.foundation";
        if(compact_header) {
            ImGui::PushFont(theme_.fonts.display,24);
            ImGui::PushTextWrapPos(right);
            ImGui::TextWrapped("Local AI Transcribe");
            ImGui::PopTextWrapPos();ImGui::PopFont();
            ImGui::SetCursorScreenPos({p.x + unit(69),p.y + unit(66)});
            ImGui::PushFont(theme_.fonts.regular,12);
            ImGui::TextWrapped("%s",preview_ ? "Model-free media preview" : "Audio and video transcription");
            ImGui::PopFont();
            ImGui::SetCursorScreenPos({p.x,p.y + unit(116)});
            ImGui::PushFont(theme_.fonts.regular,10);
            ImGui::TextLinkOpenURL("Plan-B.foundation", foundation_url);
            ImGui::SameLine();
            ImGui::TextUnformatted(TRANSCRIBE_APP_VERSION);
            ImGui::PopFont();
        }else {
            heading("Local AI Transcribe", 34);
            ImGui::SetCursorScreenPos({p.x + unit(71), p.y + unit(39)});
            info(preview_ ? "Model-free media preview" : "Audio and video transcription");

            constexpr auto copyright = "Copyright (C) 2026-2027 Denis Roio, Plan-B foundation";
            constexpr auto version = "Free and Open Source software " TRANSCRIBE_APP_VERSION;
            ImGui::PushFont(theme_.fonts.regular, 13);
            const float y = p.y + unit(stacked_header ? 64 : 8);
            ImGui::SetCursorScreenPos({right - ImGui::CalcTextSize(copyright).x, y});
            ImGui::TextLinkOpenURL(copyright, foundation_url);
            ImGui::SetCursorScreenPos({right - ImGui::CalcTextSize(version).x, y + ImGui::GetTextLineHeightWithSpacing()});
            info(version);
            ImGui::PopFont();
        }
    });

    if (!focused) pane("Source", CLAY_ID("Source"), true, [&] {
        heading("Source");
        const auto path = selection.empty() ? std::string{} : path_text(selection);
        if (!path.empty()) {
            const char* type = compact_header ? (folder ? "Folder" : "Media file") : folder ? "Folder (recursive)" : "Single media file";
            if(ImGui::GetContentRegionAvail().x >= ImGui::CalcTextSize(type).x + unit(90))ImGui::SameLine();
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.f, ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(type).x));
            info(type);
        }
        const auto name = path_text(selection.filename());
        const auto pos = ImGui::GetCursorScreenPos();
        const float width = ImGui::GetContentRegionAvail().x;
        ImGui::Dummy({width, ImGui::GetTextLineHeight()});
        source_text_.draw(path.empty() ? "Choose audio, video, or a folder." : (name.empty() ? path : name),
                          pos, width, path.empty() ? muted : ink, theme_.motion.enabled && !theme_.motion.reducedMotion);
        if (!path.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("%s", path.c_str());
        ImGui::BeginDisabled(running || choosing);
        if (imkit::ActionButton("Choose media", imkit::ActionVariant::Secondary,
                                {ImGui::GetContentRegionAvail().x, 0}, button_style)) {
#ifdef _WIN32
            command = Command::choose;
#else
            ImGui::OpenPopup("##SourceType");
#endif
        }
        observe_control("Choose media");
#ifndef _WIN32
        if (ImGui::BeginPopup("##SourceType")) {
            if (ImGui::Selectable("Media file")) command = Command::file;
            observe_control("Media file");
            if (ImGui::Selectable("Folder")) command = Command::folder;
            observe_control("Folder");
            ImGui::EndPopup();
        }
#endif
        ImGui::EndDisabled();
        if (choosing) info("Waiting for the file picker…");
        else if (!dialog_error.empty()) text_clipped(std::string(dialog_error), red);
        spacer(5);
        ImGui::Separator();
        if (show_subtitles) {
            heading("Already transcribed", 17);
            observe_control("Already transcribed");
            auto details = "SRT · " + transfer_size(subtitles->bytes) + " · ";
            if (subtitles->summary) {
                const auto lines = subtitles->summary->text_lines;
                details += std::to_string(lines) + (lines == 1 ? " subtitle line" : " subtitle lines");
            } else {
                details += "line count unavailable";
            }
            ImGui::TextWrapped("%s", details.c_str());
            if (!subtitles->summary) {
                ImGui::TextWrapped("SRT could not be read or contains invalid cues.");
            } else if (const auto last = subtitles->summary->last_end_seconds; !last) {
                ImGui::TextWrapped("SRT contains no timed cues.");
            } else {
                const double duration = wave ? wave->media_duration.value_or(wave->complete ? wave->duration : 0.) : 0.;
                if (duration <= 0.) {
                    ImGui::TextWrapped("Last cue ends at %.1f s. Media duration unavailable.", *last);
                } else {
                    const double gap = duration - *last;
                    ImGui::TextWrapped("Last cue %.1f s / media %.1f s.", *last, duration);
                    if (gap > 1.) ImGui::TextWrapped("%.1f s after last cue. Check for trailing silence or missing subtitles.", gap);
                    else if (gap < -1.) ImGui::TextWrapped("Last cue extends beyond the media.");
                    else ImGui::TextWrapped("Subtitles reach the media end.");
                }
            }
            if (subtitles->txt_missing) {
                spacer(3);
                ImGui::BeginDisabled(choosing);
                constexpr char label[] = "Convert subtitles";
                const float width = ImGui::GetContentRegionAvail().x;
                const bool compact = width < ImGui::CalcTextSize(label).x + 2 * ImGui::GetStyle().FramePadding.x;
                if (compact) ImGui::PushFont(theme_.fonts.regular, 13);
                if (imkit::ActionButton(label, imkit::ActionVariant::Primary,
                        {width, std::max(unit(43), ImGui::GetFrameHeight())}, button_style))
                    command = Command::convert_subtitles;
                observe_control(label);
                if (compact) ImGui::PopFont();
                ImGui::EndDisabled();
            }
            return;
        }
        heading("Output format", 17);
        const float format_label_y = (ImGui::GetItemRectMin().y + ImGui::GetItemRectMax().y) * .5f;
        ImGui::SameLine(0, unit(4));
        const float hit = ImGui::GetTextLineHeight() + unit(9);
        if (ImGui::InvisibleButton("Output format information", {hit, hit}, ImGuiButtonFlags_EnableNav))
            ImGui::OpenPopup("Format help");
        observe_control("Format help");
        const ImVec2 mid{ImGui::GetItemRectMin().x + hit / 2, format_label_y};
        const auto tint = ImGui::GetColorU32(ImGui::IsItemHovered() || ImGui::IsItemFocused() ? mint : muted);
        auto* draw = ImGui::GetWindowDrawList();
        draw->AddCircle(mid, unit(7), tint, 0, unit(1.3f));
        draw->AddCircleFilled({mid.x, mid.y - unit(3)}, unit(1), tint);
        draw->AddLine({mid.x, mid.y - unit(.5f)}, {mid.x, mid.y + unit(4)}, tint, unit(1.5f));
        const char* help = preview_ ? "Checks the transcript destination.\nPreview leaves transcripts untouched." :
                                                  "Saves beside each source file.\nResumes verified transcripts.";
        ImGui::SetNextWindowSize({std::min(unit(365),viewport->Size.x-unit(32)),0},ImGuiCond_Appearing);
        if (ImGui::BeginPopup("Format help")) {
            ImGui::TextWrapped("%s",help);
            ImGui::EndPopup();
        } else if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
            ImGui::SetTooltip("%s", help);
        }
        ImGui::BeginDisabled(running || choosing);
        const bool compact_formats=ImGui::GetContentRegionAvail().x < ImGui::CalcTextSize("SRT subtitlesTXT text").x + 4*ImGui::GetStyle().FramePadding.x;
        const std::array formats{compact_formats ? "SRT###SrtFormat" : "SRT subtitles###SrtFormat", compact_formats ? "TXT###TxtFormat" : "TXT text###TxtFormat"};
        imkit::Segmented("Output file type", &format, formats, {.theme = &format_theme_, .animation = &control_motion_});
        observe_control("Output type");
        ImGui::EndDisabled();
        spacer(3);
        const auto variant = running ? imkit::ActionVariant::Secondary : imkit::ActionVariant::Primary;
        ImGui::BeginDisabled(choosing || (running ? stopping : selection.empty()));
        const bool compact_action=ImGui::GetContentRegionAvail().x < ImGui::CalcTextSize("Start transcription").x + 2*ImGui::GetStyle().FramePadding.x;
        const auto start_label = compact_action ? "Start###RunAction" : preview_ ? "Start preview###RunAction" : "Start transcription###RunAction";
        const auto stop_label = compact_action ? "Stop###RunAction" : preview_ ? "Stop preview###RunAction" : "Stop transcription###RunAction";
        if (imkit::ActionButton(running ? (stopping ? "Stopping…###RunAction" : stop_label) : start_label,
                                variant, {ImGui::GetContentRegionAvail().x, std::max(unit(43), ImGui::GetFrameHeight())}, button_style))
            command = running ? Command::stop : Command::start;
        observe_control(running ? "Stop" : "Start");
        ImGui::EndDisabled();
    });

    if (!focused) pane("Signal", CLAY_ID("Timeline"), true, [&] {
        heading(ImGui::GetContentRegionAvail().x < unit(300) ? "Waveform" : "Source Audio waveform");
        constexpr char settings_label[] = "Audio settings";
        const float button_width = std::ceil(ImGui::CalcTextSize(settings_label).x + 2 * ImGui::GetStyle().FramePadding.x);
        const float heading_right = ImGui::GetItemRectMax().x;
        const float panel_right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
        if (heading_right + ImGui::GetStyle().ItemSpacing.x + button_width <= panel_right) {
            ImGui::SameLine();
            ImGui::SetCursorScreenPos({panel_right - button_width, ImGui::GetCursorScreenPos().y});
        }
        ImGui::BeginDisabled(running || choosing);
        if (imkit::ActionButton(settings_label, imkit::ActionVariant::Secondary,
                                {button_width, 0}, button_style)) ImGui::OpenPopup(settings_label);
        observe_control("Audio settings");
        ImGui::EndDisabled();
        ImGui::SetNextWindowSize({std::min(unit(365), viewport->Size.x - unit(32)), 0});
        if (ImGui::BeginPopupModal("Audio settings", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            const bool compact_toggle=ImGui::GetContentRegionAvail().x < ImGui::CalcTextSize("Silence detection").x + 2*ImGui::GetFrameHeight();
            imkit::Toggle(compact_toggle ? "Skip silence###SilenceDetection" : "Silence detection###SilenceDetection", &settings.silence_detect, button_style);
            observe_control("Silence detection");
            ImGui::TextWrapped("Denoises audio and skips windows without detected speech.");
            spacer(3);
            ImGui::Separator();
            heading("Maximum chunk length", 17);
            ImGui::SetNextItemWidth(-1);
            ImGui::SliderInt("##ChunkSeconds", &settings.chunk_seconds, 1, 30, "%d seconds", ImGuiSliderFlags_AlwaysClamp);
            ImGui::TextWrapped("Shorter chunks update progress more often. Longer chunks give Whisper more context.");
            if (imkit::ActionButton("Done", imkit::ActionVariant::Primary, {-1, 0}, button_style) || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
            observe_control("Done settings");
            ImGui::EndPopup();
        }

        if (wave && !wave->source_description.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, muted);
            ImGui::TextWrapped("%s", wave->source_description.c_str());
            ImGui::PopStyleColor();
        } else if (!wave || wave->error.empty()) {
            info(selection.empty() ? "Choose media to view its waveform" : "Reading audio details…");
        }
        if (wave && !wave->error.empty()) text_clipped("Waveform unavailable", amber, wave->error);
        const auto avail = ImGui::GetContentRegionAvail();
        const auto now = running ? std::chrono::steady_clock::now() : job.ended;
        const double wall = std::chrono::duration<double>(now - job.started).count();
        char speed[48] = "—";
        if (wall > 0 && job.completed_seconds > 0)
            std::snprintf(speed, sizeof(speed), "%.1fx", job.completed_seconds / wall);
        const std::string speech = job.vad_frames
            ? std::to_string(std::lround(100. * job.speech_frames / job.vad_frames)) + "%" : "—";
        const std::string windows = std::to_string(job.quiet) + " / " + std::to_string(job.windows);
        const auto engine = job.model.empty() ? job.device : job.device + "  ·  " + job.model;

        struct Metric { const char* value; const char* label; bool same_line = false; bool wrap_label=false; };
        std::array metrics{Metric{speed, "Overall speed"}, Metric{speech.c_str(), "Speech frames"},
                           Metric{windows.c_str(), "Silent windows"}};
        const float gap = ImGui::GetStyle().ItemSpacing.y;
        float reserved = gap;
        float row_width = 0;
        for (auto& metric : metrics) {
            ImGui::PushFont(theme_.fonts.display, 20);
            const float value_width = ImGui::CalcTextSize(metric.value).x;
            const float height = ImGui::GetTextLineHeight();
            ImGui::PopFont();
            const float width = value_width + unit(5) + ImGui::CalcTextSize(metric.label).x;
            metric.wrap_label=width>avail.x;
            metric.same_line = row_width > 0 && row_width + unit(18) + width <= avail.x;
            if (!metric.same_line) reserved += height + gap;
            if(metric.wrap_label)reserved+=ImGui::GetTextLineHeightWithSpacing();
            row_width = (metric.same_line ? row_width + unit(18) : 0) + width;
        }
        if (!job.current_file.empty()) reserved += (compact_header ? 2 : 1)*ImGui::GetTextLineHeightWithSpacing();
        if (!engine.empty()) reserved += ImGui::CalcTextSize(engine.c_str(), nullptr, false, avail.x).y + gap;

        draw_waveform(job, wave, {avail.x, std::max(unit(115), avail.y - reserved)});
        for (const auto& metric : metrics) {
            if (metric.same_line) ImGui::SameLine(0, unit(18));
            heading(metric.value, 20);
            if(!metric.wrap_label)ImGui::SameLine(0, unit(5));
            info(metric.label);
            if (&metric == &metrics.front() && ImGui::IsItemHovered())
                ImGui::SetTooltip("Completed audio seconds per elapsed second, including setup.");
        }
        if (!job.current_file.empty()) {
            const auto time = time_label(job.seconds) +
                (job.duration ? " / " + time_label(std::max(*job.duration, job.seconds)) : "");
            if(compact_header){ImGui::TextColored(muted,"%s",time.c_str());info("Current file");}
            else ImGui::TextColored(muted, "%s  Current file", time.c_str());
        }
        if (!engine.empty()) ImGui::TextWrapped("%s", engine.c_str());
    });

    pane("Batch", CLAY_ID("Batch"), true, [&] {
        if (job.download) {
            const auto stop_height = std::max(unit(38), ImGui::GetFrameHeight());
            draw_download(*job.download, ImGui::GetContentRegionAvail().y -
                (focused ? stop_height + ImGui::GetStyle().ItemSpacing.y : 0));
            if (focused) {
                ImGui::BeginDisabled(stopping);
                if (imkit::ActionButton(stopping ? "Stopping…" : "Stop", imkit::ActionVariant::Secondary,
                                        {ImGui::GetContentRegionAvail().x,stop_height}, button_style)) command = Command::stop;
                observe_control("Stop");
                ImGui::EndDisabled();
            }
            return;
        }
        const auto done = job.saved + job.previewed + job.skipped + job.failed;
        const ImVec4 status_color = job.state == RunState::failed ? red : job.state == RunState::stopped ? amber : mint;
        ImGui::TextColored(status_color, "%s", status_text(job, stopping));
        if(!compact_header)ImGui::SameLine();
        char count[80];
        std::snprintf(count, sizeof(count), "%zu / %zu files", done, job.found);
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.f, ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(count).x));
        info(count);
        draw_spectrum(job);
        bool first_count=true;
        const auto count_label = [&](const char* label, std::size_t value) {
            const auto text=std::to_string(value)+"  "+label;
            if(!first_count && ImGui::GetItemRectMax().x+unit(12)+ImGui::CalcTextSize(text.c_str()).x < ImGui::GetWindowPos().x+ImGui::GetWindowSize().x-unit(19))ImGui::SameLine(0,unit(12));
            ImGui::TextColored(muted, "%zu  %s", value, label);
            first_count=false;
        };
        count_label(preview_ ? "Previewed" : "Saved", preview_ ? job.previewed : job.saved);
        count_label("Skipped", job.skipped);
        count_label("Errors", job.failed);
        if (!preview_) {
            count_label(job.format == TranscriptFormat::txt ? "Segments" : "Cues", job.cues + job.pending_cues);
        }
        if (!job.output_path.empty()) {
            auto label = path_text(path_from_utf8(job.output_path).filename());
            ImGui::TextColored(muted, "%s", running ? "Output" : "Transcript");
            ImGui::SameLine();
            ImGui::PushID("OpenTranscript");
            const float available = ImGui::GetContentRegionAvail().x - 2 * ImGui::GetStyle().FramePadding.x;
            if (ImGui::CalcTextSize(label.c_str()).x > available) {
                const char* end = nullptr;
                ImGui::GetFont()->CalcTextSizeA(ImGui::GetFontSize(),
                    std::max(1.f, available - ImGui::CalcTextSize("…").x), 0, label.c_str(), nullptr, &end);
                label.resize(static_cast<std::size_t>(end - label.c_str()));
                label += "…";
            }
            if (ImGui::SmallButton((label + "###open").c_str())) command = Command::open_output;
            observe_control("Open output");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", job.output_path.c_str());
            ImGui::PopID();
        }
        if (!job.error.empty()) text_clipped(job.error, red);
    });
    if (job.offer && !stopping && command==Command::none) command = model_dialog(*job.offer);
    ImGui::End();
    draw_status(job, run, stopping, footer_height);
    return command;
}
} // namespace transcribe::desktop
