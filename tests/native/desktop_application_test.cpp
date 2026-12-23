#include "desktop/app.hpp"
#include "native_job.hpp"
#include "resume.hpp"
#include <SDL3/SDL.h>
#define SDL_MAIN_HANDLED
#include <SDL3/SDL_main.h>
#include <imgui.h>
#include <nlohmann/json.hpp>
#include <fstream>
#include <iostream>
#include <cmath>
#include <numbers>
#include <atomic>
#include <sstream>

namespace {
using namespace transcribe;
using namespace transcribe::desktop;
using namespace std::chrono_literals;
namespace fs=std::filesystem;
using json=nlohmann::json;
#if defined(__aarch64__) || defined(_M_ARM64)
constexpr auto binary_architecture="arm64";
#elif defined(__x86_64__) || defined(_M_X64)
constexpr auto binary_architecture="x86_64";
#else
constexpr auto binary_architecture="unknown";
#endif
void require(bool ok,const std::string& message){if(!ok)throw std::runtime_error(message);}
void pcm(const fs::path& path,int seconds) {
    fs::create_directories(path.parent_path());std::ofstream out(path,std::ios::binary);
    const auto integer=[&](std::uint32_t value,int bytes){for(int i=0;i<bytes;++i)out.put(static_cast<char>(value>>(i*8)));};
    out<<"RIFF";integer(36+seconds*32000,4);out<<"WAVEfmt ";integer(16,4);integer(1,2);integer(1,2);
    integer(16000,4);integer(32000,4);integer(2,2);integer(16,2);out<<"data";integer(seconds*32000,4);
    for(int i=0;i<seconds*16000;++i)integer(static_cast<std::uint16_t>(static_cast<std::int16_t>(8000*std::sin(2*std::numbers::pi*440*i/16000))),2);
    require(bool(out),"write synthetic PCM");
}
struct FixtureGate {
    std::atomic<bool> downloaded=false;
    std::atomic<bool> entered=false,released=false;
    std::atomic<bool> advance_one=false,progressed=false,waiting_for_stop=false;
    std::atomic<int> preparations=0,inflight=0;
    std::int64_t window_start_ms=0; // accessed only on the synchronous job worker
};
class FabricatedBackend final:public WhisperBackend {
    std::shared_ptr<FixtureGate> gate_;
    bool hold_;
    int calls_=0;
public:
    FabricatedBackend(std::shared_ptr<FixtureGate> gate,bool hold):gate_(std::move(gate)),hold_(hold){}
    void begin_file() override {}
    void end_file() noexcept override {}
    std::vector<WhisperSegment> transcribe(std::span<const float>,const std::string&,const WhisperCancellation& cancelled) override {
        ++gate_->inflight;
        struct Settled { FixtureGate& gate;~Settled(){--gate.inflight;} } settled{*gate_};
        if(hold_ && ++calls_>=3) {
            gate_->entered=true;
            if(calls_>3)gate_->waiting_for_stop=true;
            const auto deadline=std::chrono::steady_clock::now()+40s;
            while(!cancelled() && !(calls_==3 && gate_->advance_one) && std::chrono::steady_clock::now()<deadline)std::this_thread::sleep_for(5ms);
            if(cancelled()){gate_->released=true;throw Interrupted();}
            if(calls_!=3 || !gate_->advance_one)throw std::runtime_error("controlled inference gate was never advanced/stopped");
            gate_->progressed=true;
        }
        for(int i=0;i<18;++i){if(cancelled())throw Interrupted();std::this_thread::sleep_for(5ms);}
        return {{0,20,"Injected window "+std::to_string(gate_->window_start_ms)}};
    }
};
struct Journey {
    fs::path directory,media,invalid,folder,opened;
    std::shared_ptr<FixtureGate> gate=std::make_shared<FixtureGate>();
    std::string stopped_body;
    std::string native_preferences,dispatch;
    int expected_width=0;
    int observed_width=0,observed_height=0;
    bool native_session=false;
    float expected_scale=1;
    int step=0,cooldown=12,dialogs=0;
    bool release=false;
    bool help_opened=false,help_closed=false,escape_release=false;
    int active_phase=0;
    bool late_frame_injected=false;
    double active_cursor=0,active_confirmed=0,motion_cursor=0;
    std::chrono::steady_clock::time_point deadline=std::chrono::steady_clock::now()+45s;
    json trace=json::array(),captures=json::array();
    void advance(){trace.push_back({{"step",step},{"utc_ms",std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count()}});++step;deadline=std::chrono::steady_clock::now()+45s;cooldown=5;}
    void capture(const DesktopFrame& f,const char* name) {
        for(const auto& item:captures)if(item.at("name")==name)return;
        if(native_preferences.empty()) {
            const std::unique_ptr<char,decltype(&SDL_free)> preferences(SDL_GetPrefPath("local-ai","transcribe"),SDL_free);
            require(bool(preferences),"native preference path unavailable");native_preferences=preferences.get();
            const auto directory=path_from_utf8(native_preferences);require(directory.is_absolute() && fs::is_directory(directory),"native preference path is not a directory");
            const auto probe=directory/("journey-probe-"+std::to_string(std::chrono::system_clock::now().time_since_epoch().count()));
            {std::ofstream out(probe);out<<"txt\n1 0\n";require(bool(out),"native preference write failed");}
            {std::ifstream input(probe);std::string format;int chunk=0;bool silence=true;input>>format>>chunk>>silence;require(format=="txt" && chunk==1 && !silence,"native preference read differs");}
            require(fs::remove(probe),"native preference probe cleanup failed");
        }
        const auto file=directory/(std::string(name)+".png");
        std::unique_ptr<SDL_Surface,decltype(&SDL_DestroySurface)> surface(SDL_RenderReadPixels(f.renderer,nullptr),SDL_DestroySurface);
        require(bool(surface),SDL_GetError());require(SDL_SavePNG(surface.get(),path_text(file).c_str()),SDL_GetError());
        int width=0,height=0;SDL_GetWindowSize(f.window,&width,&height);
        int x=0,y=0;SDL_GetWindowPosition(f.window,&x,&y);
        const auto display=SDL_GetDisplayForWindow(f.window);
        SDL_Rect bounds{},usable{};SDL_GetDisplayBounds(display,&bounds);SDL_GetDisplayUsableBounds(display,&usable);
        const auto* mode=SDL_GetCurrentDisplayMode(display);
        const auto* display_name=SDL_GetDisplayName(display);
        json controls=json::array();
        for(const auto& item:f.controls)controls.push_back({{"label",item.label},{"rect",{item.x,item.y,item.width,item.height}},{"visible",item.visible},{"enabled",item.enabled}});
        captures.push_back({{"name",name},{"file",path_text(file)},{"window",{width,height}},{"pixels",{surface->w,surface->h}},
            {"requestedWindow",{expected_width,740}},{"geometryPolicy",native_session?"native supported viewport":"exact deterministic capture"},
            {"displayBounds",{bounds.x,bounds.y,bounds.w,bounds.h}},{"displayUsableBounds",{usable.x,usable.y,usable.w,usable.h}},
            {"driver",SDL_GetCurrentVideoDriver()},{"renderer",SDL_GetRendererName(f.renderer)},{"density",SDL_GetWindowPixelDensity(f.window)},
            {"position",{x,y}},{"displayName",display_name?display_name:"unavailable"},
            {"displayMode",mode?json{{"width",mode->w},{"height",mode->h},{"refresh",mode->refresh_rate}}:json(nullptr)},
            {"displayScale",SDL_GetWindowDisplayScale(f.window)},
            {"font_scale",ImGui::GetStyle().FontScaleMain},{"windows",f.job.windows},{"seconds",f.job.completed_seconds},{"stage",f.job.stage},
            {"device",f.job.device},{"error",f.job.error},{"source",f.source_description},{"cursor",f.signal[0]},{"spectrumLevel",f.signal[1]},{"controls",controls}});
        // Record geometry even when validation fails, so a clamped native
        // window never masquerades as an exact-size capture.
        require(ImGui::GetStyle().FontScaleMain==expected_scale,"capture font scale differs from requested case");
        if(native_session) {
            const std::string_view driver=SDL_GetCurrentVideoDriver();
            require(driver=="x11" || driver=="windows" || driver=="cocoa","native session did not use a supported native video driver");
            require(width>=460 && height>=510 && width<=expected_width && height<=740 && width<=bounds.w && height<=bounds.h,"native viewport outside requested/display supported limits");
            if(!observed_width){observed_width=width;observed_height=height;}
            require(width==observed_width && height==observed_height,"native viewport changed during the journey");
        } else require(width==expected_width && height==740,"capture geometry differs from exact requested case");
    }
    bool click(const DesktopFrame& f,std::string_view label,int direction=1,bool activate=true,float wheel_step=1.f) {
        const float upper_edge = wheel_step < 1.f ? ImGui::GetIO().DisplaySize.y/2 : 0.f;
        for(const auto& item:f.controls)if(item.label==label && !item.visible)direction=item.y<upper_edge ? -1 : 1;
        for(const auto& item:f.controls)if(item.label==label && item.visible && (!activate || item.enabled) && item.x>=0 && item.x+item.width<=ImGui::GetIO().DisplaySize.x && item.y>=0 && item.y+item.height<=ImGui::GetIO().DisplaySize.y) {
            if(!activate)return true;
            SDL_WarpMouseInWindow(f.window,item.x+item.width/2,item.y+item.height/2);
            auto& io=ImGui::GetIO();io.AddMousePosEvent(item.x+item.width/2,item.y+item.height/2);io.AddMouseButtonEvent(0,true);
            release=true;return true;
        }
        auto& io=ImGui::GetIO();
        const bool modal=f.job.offer || std::any_of(f.controls.begin(),f.controls.end(),[](const auto& item){return item.label=="Done settings" || item.label=="Close log";});
        const float mouse_x=modal?io.DisplaySize.x/2:io.DisplaySize.x-6;
        SDL_WarpMouseInWindow(f.window,mouse_x,io.DisplaySize.y/2);io.AddMousePosEvent(mouse_x,io.DisplaySize.y/2);
        SDL_Event wheel{};wheel.type=SDL_EVENT_MOUSE_WHEEL;wheel.wheel.windowID=SDL_GetWindowID(f.window);
        // One notch keeps the jump smaller than a control's fully visible
        // interval even at 2x; coarse jumps can oscillate past the target.
        wheel.wheel.y=-direction*wheel_step;wheel.wheel.mouse_x=mouse_x;wheel.wheel.mouse_y=io.DisplaySize.y/2;
        SDL_PushEvent(&wheel);
        cooldown=4;return false;
    }
    void frame(const DesktopFrame& f) {
        if(release){ImGui::GetIO().AddMouseButtonEvent(0,false);release=false;return;}
        if(escape_release){ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape,false);escape_release=false;return;}
        if(cooldown-->0)return;
        if(std::chrono::steady_clock::now()>deadline) {
            capture(f,"failure");throw std::runtime_error("GUI journey timeout at step "+std::to_string(step));
        }
        switch(step) {
        case 0:capture(f,"idle");if(click(f,"Choose media"))advance();break;
        case 1:
#ifdef _WIN32
            if(!f.selection.empty())advance();
#else
            if(click(f,"Media file"))advance();
#endif
            break;
        case 2:if(!f.selection.empty() && click(f,"Audio settings",1))advance();break;
        case 3:capture(f,"settings");if(click(f,"Silence detection"))advance();break;
        case 4:require(!f.settings.silence_detect,"toggle did not commit");if(click(f,"Done settings"))advance();break;
        case 5:
            if(!help_opened){if(click(f,"Format help",-1)){help_opened=true;cooldown=5;}break;}
            if(!help_closed){require(ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId|ImGuiPopupFlags_AnyPopupLevel),"format help did not open");capture(f,"format-help");ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape,true);escape_release=true;help_closed=true;cooldown=5;break;}
            if(click(f,"Output type",-1))advance();break;
        case 6:require(f.format==1,"TXT selection did not commit");if(click(f,"Start",-1))advance();break;
        case 7:
            if(f.job.offer) {
                const auto button=std::any_of(f.controls.begin(),f.controls.end(),[](const auto& item){return item.label=="Download Turbo";}) ?
                    "Download Turbo" : "Download";
                if(!click(f,button,1,false))break;
                capture(f,"model-choice");
                if(click(f,button))cooldown=5;
                break;
            }
            if(f.job.download) {
                require(f.job.device.empty() && f.job.model.empty(),"download exposed confirmed engine");
                if(!click(f,"Model download",1,false))break;
                capture(f,"download");
                gate->downloaded=true;
                break;
            }
            if(f.job.state==RunState::running && f.job.windows>=2){
            require(f.source_description.find("16000 Hz")!=std::string_view::npos,"native source metadata missing");
            if(!gate->entered)break;
            // Deliberately arrive after the current confirmed boundary has
            // settled, reproducing a slow native frame instead of racing it.
            if(!late_frame_injected){if(!click(f,"Waveform plot",1,false))break;std::this_thread::sleep_for(900ms);late_frame_injected=true;break;}
            if(active_phase==0){
                if(!click(f,"Waveform plot",1,false) || std::abs(f.signal[0]-f.job.completed_seconds)>=.001)break;
                require(f.job.completed_seconds==2 && !gate->progressed,"late-frame baseline did not hold the expected confirmed boundary");
                capture(f,"active");active_cursor=f.signal[0];active_confirmed=f.job.completed_seconds;
                gate->advance_one=true;active_phase=1;break;
            }
            if(active_phase==1){
                if(!gate->progressed || f.job.completed_seconds<=active_confirmed || f.signal[0]<=active_cursor)break;
                if(!click(f,"Waveform plot",1,false))break;
                require(f.signal[0]<=f.job.completed_seconds,"waveform cursor exceeded confirmed work");
                capture(f,"active-motion");motion_cursor=f.signal[0];active_phase=2;
            }
            if(active_phase==2){if(!click(f,"Audio spectrum",1,false))break;require(f.signal[1]>0,"spectrum did not move");capture(f,"active-spectrum");active_phase=3;}
            if(gate->waiting_for_stop && click(f,"Stop",-1))advance();
        }break;
        case 8:if(f.job.state==RunState::stopped){capture(f,"stopped");require(f.job.device=="CPU" && gate->entered && gate->progressed && gate->waiting_for_stop && gate->released && gate->inflight==0,"controlled stopped runtime did not settle");
            std::ifstream input(path_from_utf8(f.job.output_path));const std::string text{std::istreambuf_iterator<char>(input),{}};
            const auto body=text.find("\n\n");require(body!=std::string::npos,"stopped TXT header missing");stopped_body=text.substr(body+2);require(!stopped_body.empty(),"stopped output prefix missing");if(click(f,"Read logs"))advance();}break;
        case 9:capture(f,"log");if(click(f,"Copy log"))advance();break;
        case 10:require(std::string(ImGui::GetClipboardText()).find("Run stopped")!=std::string::npos,"copied session log lacks stop");if(click(f,"Close log"))advance();break;
        case 11:if(click(f,"Start",-1))advance();break;
        case 12:if(f.job.state==RunState::finished){require(f.job.saved==1 && f.job.completed_seconds>0,"resume did not finish");
            std::ifstream input(path_from_utf8(f.job.output_path));const std::string text{std::istreambuf_iterator<char>(input),{}};
            const auto body=text.find("\n\n");require(body!=std::string::npos && text.substr(body+2).starts_with(stopped_body),"resume changed the verified speech prefix");
            std::istringstream lines(text.substr(body+2));std::int64_t previous=-1;std::string line;
            while(std::getline(lines,line))if(!line.empty()){require(line.starts_with("Injected window "),"unexpected fabricated text");const auto value=std::stoll(line.substr(16));require(value>previous,"duplicate or reordered resumed output");previous=value;}
            capture(f,"complete");if(click(f,"Open output",1))advance();}break;
        case 13:if(!opened.empty()){require(opened==fs::absolute(path_from_utf8(f.job.output_path)),"opened path differs from advertised output");if(click(f,"Choose media",-1))advance();}break;
        case 14:
#ifndef _WIN32
            if(dialogs==1){if(click(f,"Media file"))cooldown=5;break;}
#endif
            require(f.selection==media,"cancel changed media selection");if(click(f,"Choose media",-1))advance();break;
        case 15:
#ifndef _WIN32
            if(dialogs==2){if(click(f,"Media file"))cooldown=5;break;}
#endif
            if(f.selection==invalid && click(f,"Start",-1))advance();break;
        case 16:if(f.job.state==RunState::failed){require(!f.job.error.empty() && f.job.device.empty(),"preflight failure exposed initialized engine");capture(f,"error");if(click(f,"Choose media",-1))advance();}break;
        case 17:
#ifndef _WIN32
            if(dialogs==3){if(click(f,"Folder"))cooldown=5;break;}
#endif
            if(f.selection==folder && click(f,"Start",-1))advance();break;
        case 18:
            if(f.job.state==RunState::finished) {
                require(f.job.found==2 && f.job.saved==2,"recursive media filter/counts differ");
                if(click(f,"Choose media",-1))advance();
            }
            break;
        case 19:
#ifndef _WIN32
            if(dialogs==4){if(click(f,"Media file"))cooldown=5;break;}
#endif
            if(f.selection==directory/"existing.wav") {
                const auto has_control=[&](std::string_view label) {
                    return std::any_of(f.controls.begin(),f.controls.end(),[&](const auto& item){return item.label==label;});
                };
                require(f.job.state==RunState::idle && !has_control("Start"),
                        "existing SRT still offers transcription");
                if(has_control("Convert subtitles"))
                    require(has_control("Already transcribed"),"existing SRT status missing");
                if(click(f,"Convert subtitles",-1,true,.25f))advance();
            }
            break;
        case 20:
            require(f.job.state==RunState::idle,"subtitle conversion started a transcription job");
            require(std::none_of(f.controls.begin(),f.controls.end(),[](const auto& item) {
                return item.label=="Start" || item.label=="Convert subtitles";
            }),"existing SRT and TXT still offer an action");
            {
                std::ifstream output(directory/"existing.txt",std::ios::binary);
                const std::string converted{std::istreambuf_iterator<char>(output),{}};
                require(converted=="Already here.\n","in-process desktop conversion output differs");
            }
            capture(f,"already-transcribed");
            {SDL_Event event{};event.type=SDL_EVENT_QUIT;SDL_PushEvent(&event);}
            advance();
            break;
        }
    }
};
int run(const fs::path& root,int only_width=0,float only_scale=0,bool native_session=false) {
    json results=json::array();
    for(const int width:{1120,460})for(const float scale:{1.f,2.f}) {
        if(only_width && (width!=only_width || scale!=only_scale))continue;
        Journey journey;journey.directory=root/(std::to_string(width)+"-"+std::to_string(static_cast<int>(scale)));
        journey.expected_width=width;journey.expected_scale=scale;journey.native_session=native_session;
        fs::create_directories(journey.directory);
        journey.media=journey.directory/fs::path(u8"音声 longue source name for horizontal scrolling.wav");pcm(journey.media,32);
        journey.invalid=journey.directory/"corrupt.wav";std::ofstream(journey.invalid)<<"invalid synthetic audio";
        journey.folder=journey.directory/"batch";pcm(journey.folder/"first.WAV",2);pcm(journey.folder/"nested/second.wav",2);std::ofstream(journey.folder/"ignored.jpg")<<"ignored";
        pcm(journey.directory/"existing.wav",2);
        fs::remove(journey.directory/"existing.txt");
        std::ofstream(journey.directory/"existing.srt",std::ios::binary)
            << "1\n00:00:00,000 --> 00:00:01,900\n<i>Already here.</i>\n\n";
        DesktopTestHooks hooks;hooks.width=width;hooks.height=740;hooks.font_scale=scale;hooks.fit_native_viewport=native_session;hooks.preferences=journey.directory/"settings";
        std::ofstream(hooks.preferences)<<"srt\n1 1\n";
        hooks.choose=[&](bool folder){++journey.dialogs;if(journey.dialogs==2)return fs::path{};if(journey.dialogs==3)return journey.invalid;
            if(journey.dialogs==4){
#ifndef _WIN32
                require(folder,"folder dialog was not requested");
#endif
                return journey.folder;}if(journey.dialogs==5)return journey.directory/"existing.wav";return journey.media;};
        hooks.open=[&](const auto& file,std::string_view target){require(fs::is_regular_file(file),"open injection received absent output");
#ifdef _WIN32
            require(target==path_text(file),"ShellExecute target differs from validated path");
#else
            require(target.starts_with("file:///") && target.find(' ')==std::string_view::npos && target.find("%20")!=std::string_view::npos,"SDL opener URI did not encode local UTF-8 path");
#endif
            journey.dispatch=target;journey.opened=file;};
        hooks.runtime_provider=[gate=journey.gate](WindowInference observe,std::stop_token stop){
            WindowInference observed=[gate,observe=std::move(observe)](const PreparedWindow& window){gate->window_start_ms=static_cast<std::int64_t>(std::llround(window.start_seconds*1000));observe(window);};
            auto factory=production_setup_factory("fabricated-output",stop,model_process_environment,
            [](const auto&){return GgmlModelArtifact{{},"fabricated-output","synthetic",{},"fixture"};},{},ggml_model_manifest(),
            whisper_runtime_builder([gate](const auto&){return std::make_shared<FabricatedBackend>(gate,gate->preparations.fetch_add(1)==0);},std::move(observed),stop));
            return [gate,stop,factory](const CliOptions& options,const RuntimeLogger& log,const PreparationStarted& preparing) {
                if(!gate->downloaded) {
                    constexpr std::uint64_t total=1624555275;
                    require(options.runtime.choose_model({"tiny","large-v3-turbo",total})==ModelChoice::download,"download choice missing");
                    log("Model fetching: large-v3-turbo");
                    const auto now=std::chrono::steady_clock::now();
                    std::uint64_t bytes=0;
                    for(int i=0;i<=60;++i) {
                        if(i) bytes+=static_cast<std::uint64_t>(15000000 + 3500000*std::sin(.4*i) + 1800000*std::sin(1.7*i));
                        options.runtime.on_transfer(TransferSample{"ggml-large-v3-turbo.bin",bytes,total,now-(60-i)*500ms});
                    }
                    while(!gate->downloaded && !stop.stop_requested() && std::chrono::steady_clock::now()-now<40s)
                        std::this_thread::sleep_for(5ms);
                    if(stop.stop_requested()) throw Interrupted();
                    require(gate->downloaded,"download panel never visible");
                    options.runtime.on_transfer(std::nullopt);
                }
                return factory(options,log,preparing);
            };};
        hooks.frame=[&](const auto& frame){journey.frame(frame);};
        const int status=run_desktop_test(hooks);
        std::ofstream(journey.directory/"trace.json")<<json{{"trace",journey.trace},{"captures",journey.captures},{"step",journey.step},{"exit",status},
            {"lateFrameMilliseconds",journey.late_frame_injected?900:0},{"motionBaseline",journey.active_cursor},{"motionConfirmedBaseline",journey.active_confirmed},{"motionObserved",journey.motion_cursor}}.dump(2);
        require(status==0 && journey.step==21,"desktop application journey failed; inspect "+path_text(journey.directory));
        require(journey.late_frame_injected && journey.active_confirmed==2 && journey.motion_cursor>journey.active_cursor && journey.gate->progressed,"controlled late-frame motion regression did not execute");
        int restarted=0;hooks.frame=[&](const auto& frame){require(frame.format==1 && !frame.settings.silence_detect && frame.settings.chunk_seconds==1,"settings did not survive restart");++restarted;SDL_Event event{};event.type=SDL_EVENT_QUIT;SDL_PushEvent(&event);};
        require(run_desktop_test(hooks)==0 && restarted>0,"settings restart failed");
        require(journey.gate->inflight==0,"fabricated operation remains in flight");
        results.push_back({{"requestedWindow",{width,740}},{"actualWindow",{native_session?journey.observed_width:width,native_session?journey.observed_height:740}},{"geometryPolicy",native_session?"native supported viewport":"exact deterministic capture"},{"scale",scale},{"captures",journey.captures.size()},{"dialogs",journey.dialogs},{"settingsRestart",true},{"opened",path_text(journey.opened)},{"dispatch",journey.dispatch},{"nativePreferences",journey.native_preferences},
            {"gateEntered",journey.gate->entered.load()},{"gateReleased",journey.gate->released.load()},{"remainingInflight",journey.gate->inflight.load()},
            {"lateFrameMilliseconds",900},{"motionBaseline",journey.active_cursor},{"motionObserved",journey.motion_cursor},{"controlledProgress",journey.gate->progressed.load()}});
    }
    std::ofstream(root/"summary.json")<<json{{"platform",SDL_GetPlatform()},{"binaryArchitecture",binary_architecture},{"SDLVersion",SDL_GetVersion()},{"results",results},{"input","public ImGui pointer/button and SDL wheel event queues; actual widgets/framebuffer"},{"inference","none: fabricated backend output over generated PCM only"},{"nativeDialogs","injected; actual OS dialog interaction not claimed"},{"defaultOpener","validated artifact/dispatch target; associated external application not claimed"}}.dump(2);
    require(results.size()==(only_width?1u:4u),"unexpected GUI case inventory");return static_cast<int>(results.size());
}
int probe_display(const fs::path& destination) {
    SDL_SetMainReady();
    SDL_Window* window=nullptr;SDL_Renderer* renderer=nullptr;
    bool ok=SDL_Init(SDL_INIT_VIDEO);
    if(ok){window=SDL_CreateWindow("Owned display readiness probe",64,64,SDL_WINDOW_HIDDEN);ok=window!=nullptr;}
    if(ok){renderer=SDL_CreateRenderer(window,nullptr);ok=renderer!=nullptr;}
    const auto* driver=SDL_GetCurrentVideoDriver();
    ok=ok && driver && std::string_view(driver)=="x11";
    const json result={{"ready",ok},{"driver",driver?driver:"unavailable"},{"error",ok?"":SDL_GetError()},
        {"utc_ms",std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count()}};
    std::ofstream(destination)<<result.dump(2);
    SDL_DestroyRenderer(renderer);SDL_DestroyWindow(window);SDL_Quit();
    return ok?0:1;
}
}
int main(int argc,char** argv){try{
    if(argc==3 && std::string_view(argv[1])=="--probe-display")return probe_display(path_from_utf8(argv[2]));
    const bool native=argc==3 && std::string_view(argv[2])=="--native-session";
    require(argc==2||argc==4||native,"work directory and optional width/scale or --native-session required");
    const auto root=fs::absolute(path_from_utf8(argv[1]))/("run-"+std::to_string(std::chrono::system_clock::now().time_since_epoch().count()));fs::create_directories(root);
    const int cases=run(root,argc==4?std::stoi(argv[2]):0,argc==4?std::stof(argv[3]):0,native);
    std::cout<<"Desktop application:"<<cases<<" journeys,"<<cases*6<<" required states,settings restart,0failed;fabricated output only. Evidence:"<<path_text(root)<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
