#include "cli.hpp"
#include "native_job.hpp"

#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <sys/ptrace.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {
using namespace transcribe;
namespace fs = std::filesystem;
void require(bool ok, const std::string& message) { if (!ok) throw std::runtime_error(message); }
std::string read(const fs::path& path) {
    std::ifstream input(path,std::ios::binary);
    return {std::istreambuf_iterator<char>(input), {}};
}
void write(const fs::path& path, std::string_view bytes) {
    std::ofstream file(path,std::ios::binary);
    file << bytes;
    require(bool(file), "Cannot write synthetic fixture");
}
void media(const fs::path& path) {
    constexpr std::array<unsigned char,44> header{
        'R','I','F','F',164,2,0,0,'W','A','V','E','f','m','t',' ',16,0,0,0,
        1,0,1,0,128,62,0,0,0,125,0,0,2,0,16,0,'d','a','t','a',128,2,0,0
    };
    std::ofstream file(path,std::ios::binary);
    file.write(reinterpret_cast<const char*>(header.data()),header.size());
    std::array<char,640> silence{};
    file.write(silence.data(),silence.size());
    require(bool(file), "Cannot write synthetic silence");
}
struct Child {
    pid_t pid = -1;
    ~Child() { if (pid > 0) { kill(pid,SIGKILL); while(waitpid(pid,nullptr,0)<0 && errno==EINTR) {} } }
};
struct Audit { int exit = -1; unsigned network = 0, cache_opens = 0; };
std::string child_string(pid_t child, std::uint64_t address) {
    std::string text;
    for (std::size_t offset=0; offset<4096; offset+=sizeof(long)) {
        errno=0;
        const long word=ptrace(PTRACE_PEEKDATA,child,address+offset,nullptr);
        require(word!=-1 || errno==0, "Cannot inspect child syscall path");
        const auto* bytes=reinterpret_cast<const char*>(&word);
        for (std::size_t i=0; i<sizeof(word); ++i) {
            if (!bytes[i]) return text;
            text.push_back(bytes[i]);
        }
    }
    throw std::runtime_error("Unbounded child pathname");
}
Audit run(const std::vector<std::string>& command, const fs::path& root, std::string_view name,
          bool default_home_cache = false) {
    const auto stdout_path=root/(std::string(name)+".stdout");
    const auto stderr_path=root/(std::string(name)+".stderr");
    Child child;
    child.pid=fork();
    require(child.pid>=0,"fork failed");
    if (child.pid==0) {
        const int output=open(stdout_path.c_str(),O_WRONLY|O_CREAT|O_TRUNC,0600);
        const int errors=open(stderr_path.c_str(),O_WRONLY|O_CREAT|O_TRUNC,0600);
        const int input=open("/dev/null",O_RDONLY);
        if (output<0 || errors<0 || input<0 || dup2(output,1)<0 || dup2(errors,2)<0 || dup2(input,0)<0) _exit(125);
        close(output); close(errors); close(input);
        const auto home=(root/"isolated-home").string();
        const auto cache=(root/"isolated-home/fake-cache").string();
        setenv("HOME",home.c_str(),1);
        setenv("XDG_CACHE_HOME",home.c_str(),1);
        setenv("HF_HOME",cache.c_str(),1);
        setenv("HF_HUB_CACHE",cache.c_str(),1);
        setenv("HUGGINGFACE_HUB_CACHE",cache.c_str(),1);
        if(default_home_cache) {
            for(const auto* key:{"HF_HOME","HF_HUB_CACHE","HUGGINGFACE_HUB_CACHE",
                    "XDG_CACHE_HOME","XDG_CONFIG_HOME","XDG_DATA_HOME","XDG_STATE_HOME"})
                unsetenv(key);
        }
        setenv("USERPROFILE",home.c_str(),1);
        setenv("LOCALAPPDATA",home.c_str(),1);
        setenv("HF_TOKEN","synthetic-not-a-credential",1);
        setenv("HUGGINGFACE_HUB_TOKEN","synthetic-not-a-credential",1);
        setenv("HF_HUB_OFFLINE","0",1);
        setenv("TRANSFORMERS_OFFLINE","0",1);
        // Environment strings must not override the compiled profile.
        setenv("TRANSCRIBE_PROFILE","production",1);
        setenv("TRANSCRIBE_LOCAL_PREVIEW","0",1);
        if(ptrace(PTRACE_TRACEME,0,nullptr,nullptr)<0) _exit(125);
        raise(SIGSTOP);
        std::vector<char*> arguments;
        for(const auto& arg:command) arguments.push_back(const_cast<char*>(arg.c_str()));
        arguments.push_back(nullptr);
        execv(arguments[0],arguments.data());
        _exit(126);
    }
    int status=0;
    require(waitpid(child.pid,&status,0)==child.pid && WIFSTOPPED(status),"Trace bootstrap unavailable");
    // Audit this initial task across exec only. Seccomp denial is inherited by
    // all its descendants, but these counters do not observe their syscalls.
    require(ptrace(PTRACE_SETOPTIONS,child.pid,nullptr,PTRACE_O_TRACESYSGOOD|PTRACE_O_EXITKILL)==0,
            "Cannot configure syscall audit");
    Audit audit;
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
    int deliver=0;
    while(true) {
        require(ptrace(PTRACE_SYSCALL,child.pid,nullptr,deliver)==0,"Cannot resume audited child");
        deliver=0;
        pid_t waited=0;
        while((waited=waitpid(child.pid,&status,WNOHANG))==0 && std::chrono::steady_clock::now()<deadline)
            usleep(100);
        require(waited==child.pid,"Audited child did not settle");
        if(WIFEXITED(status)) { child.pid=-1; audit.exit=WEXITSTATUS(status); return audit; }
        if(WIFSIGNALED(status)) { child.pid=-1; throw std::runtime_error("Audited child terminated by signal"); }
        require(WIFSTOPPED(status),"Audited child terminated by signal");
        const int signal=WSTOPSIG(status);
        if(signal==(SIGTRAP|0x80)) {
            __ptrace_syscall_info info{};
            require(ptrace(PTRACE_GET_SYSCALL_INFO,child.pid,sizeof(info),&info)>0,"Syscall audit unavailable");
            if(info.op==PTRACE_SYSCALL_INFO_ENTRY) {
                const auto nr=info.entry.nr;
                if((nr==SYS_socket && (info.entry.args[0]==AF_INET || info.entry.args[0]==AF_INET6)) ||
                   nr==SYS_connect || nr==SYS_sendto || nr==SYS_sendmsg || nr==SYS_sendmmsg) ++audit.network;
                std::uint64_t pathname=0;
#ifdef SYS_open
                if(nr==SYS_open) pathname=info.entry.args[0];
#endif
                if(nr==SYS_openat) pathname=info.entry.args[1];
                if(pathname) {
                    const auto path=child_string(child.pid,pathname);
                    if(path.find((root/"isolated-home").string())!=std::string::npos)
                        ++audit.cache_opens;
                }
            }
        } else if(signal!=SIGTRAP) deliver=signal;
    }
}
void clean(const fs::path& root, const fs::path& sentinel, const std::string& expected) {
    require(read(sentinel)==expected,"Fake model sentinel changed");
    require(read(root/"media/existing.txt")=="original transcript\n","Existing output changed");
    require(read(root/"media/existing.srt")=="original subtitles\n" &&
            read(root/"media/existing.txt.local-ai-state")=="original checkpoint\n","Existing subtitle/checkpoint changed");
    for(const auto& entry:fs::recursive_directory_iterator(root/"media")) {
        const auto name=entry.path().filename().string();
        require(!name.starts_with(".transcribe-") &&
                (!name.ends_with(".local-ai-state") || name=="existing.txt.local-ai-state"),"Preview left probe/checkpoint data");
        if(entry.path().extension()==".srt")require(name=="existing.srt","Preview emitted SRT");
        if(entry.path().extension()==".txt") require(name=="existing.txt","Preview emitted TXT");
    }
}
void service_contract(const fs::path& root) {
    CliOptions options;
    options.inputs={root/"media/fresh.wav",root/"media/existing.wav"};
    options.format=TranscriptFormat::txt;
    options.preview=true;
    std::stop_source stop;
    unsigned windows=0, factories=0, cues=0, preparing=0;
    const auto native=native_runtime_factory([&](const auto&) { ++windows; stop.request_stop(); },stop.get_token());
    const CliRuntimeFactory factory=[&](const auto& opts,const auto& log,const auto& prepare) {
        ++factories;
        return native(opts,log,[&](const auto&){++preparing; prepare("unexpected");});
    };
    BatchObserver observer;
    observer.probe_input=probe_native_media;
    observer.cue_written=[&]{++cues;};
    std::istringstream input;
    std::ostringstream errors;
    require(run_batch(options,factory,input,errors,false,false,observer,stop.get_token())==130 &&
            factories==1 && windows==1 && cues==0 && preparing==0,"Native preview stop boundary failed");
    unsigned restarted=0, completed=0, failures=0;
    const auto restart=native_runtime_factory([&](const auto&){++restarted;});
    observer.file_finished=[&](auto result,const auto&) {
        if(result==BatchFileResult::previewed)++completed;
        if(result==BatchFileResult::failed)++failures;
    };
    require(run_batch(options,restart,input,errors,false,false,observer)==0 &&
            restarted==2 && completed==2,"Native preview restart failed");
    options.inputs={root/"media/invalid.wav",root/"media/fresh.wav"};
    require(run_batch(options,restart,input,errors,false,false,observer)!=0 && failures==1 &&
            completed==3,"Preview did not continue after preflight error");
    factories=0;
    const CliRuntimeFactory forbidden=[&](const auto&,const auto&,const auto&)->CliRuntime {
        ++factories; throw std::runtime_error("Unexpected preview model setup");
    };
    options.inputs={root/"media/fresh.wav"};
    for(const auto* mode:{"model","offline","language","device"}) {
        auto rejected=options;
        if(std::strcmp(mode,"model")==0)rejected.runtime.model_arg="OpenVINO/whisper-tiny-fp16-ov";
        if(std::strcmp(mode,"offline")==0)rejected.runtime.offline=true;
        if(std::strcmp(mode,"language")==0)rejected.language="en";
        if(std::strcmp(mode,"device")==0)rejected.runtime.device_preference="CPU";
        require(run_batch(rejected,forbidden,input,errors,false,false,observer)==2,"Preview setup flag accepted");
    }
    options.runtime.device_preference="list";
    require(run_batch(options,forbidden,input,errors,false,false,observer)==0 && factories==0,
            "Preview listing/setup rejection requested a runtime");
    options.preview=false;
    bool rejected=false;
    try { native_runtime_factory()(options,[](const auto&){},[](const auto&){}); }
    catch(const std::invalid_argument&) { rejected=true; }
    require(rejected,"Preview runtime accepted an inference-mode request");
}
} // namespace
int main(int argc,char** argv) {
    try {
        if(argc==3 && std::string_view(argv[1])=="--probe-fallback") {
            const auto* home=std::getenv("HOME");
            require(home && hf_cache_root(model_process_environment)==fs::path(home)/".cache/huggingface/hub",
                    "Isolated default HOME cache was not selected");
            for(const auto* key:{"HF_HOME","HF_HUB_CACHE","HUGGINGFACE_HUB_CACHE",
                    "XDG_CACHE_HOME","XDG_CONFIG_HOME","XDG_DATA_HOME","XDG_STATE_HOME"})
                require(std::getenv(key)==nullptr,"Fallback control retained an explicit cache hint");
            const int fd=open(argv[2],O_RDONLY);
            require(fd>=0,"Audit positive-control sentinel unavailable"); close(fd);
            errno=0;
            const int network=socket(AF_INET,SOCK_STREAM,0);
            if(network>=0)close(network);
            require(network<0 && errno==EPERM,"Kernel outbound denial is inactive");
            return 0;
        }
        require(argc==4,"Expected actual preview CLI, denial launcher, and fixture directory");
        const fs::path root=fs::absolute(argv[3]);
        fs::remove_all(root);
        fs::create_directories(root/"media/nested");
        const auto fake=root/"isolated-home/fake-cache/models--OpenVINO--whisper-tiny-fp16-ov/snapshots/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
        fs::create_directories(fake);
        const auto sentinel=fake/"guard-model-sentinel.bin";
        const std::string bytes="Synthetic cache sentinel, never model weights.\n";
        write(sentinel,bytes);
        for(const auto name:required_whisper_files) write(fake/name,"synthetic-not-a-model");
        require(is_whisper_export(fake),"Synthetic cache layout is incomplete");
        fs::create_directories(fake.parent_path().parent_path()/"refs");
        write(fake.parent_path().parent_path()/"refs/main",fake.filename().string());
        write(root/"isolated-home/fake-cache/ggml-tiny.bin",bytes);
        const auto fallback=root/"isolated-home/.cache/huggingface/hub/models--OpenVINO--whisper-tiny-fp16-ov/snapshots/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
        fs::create_directories(fallback);
        for(const auto name:required_whisper_files) write(fallback/name,"synthetic-not-a-model");
        const auto fallback_sentinel=fallback/"guard-model-sentinel.bin";
        write(fallback_sentinel,bytes);
        fs::create_directories(fallback.parent_path().parent_path()/"refs");
        write(fallback.parent_path().parent_path()/"refs/main",fallback.filename().string());
        require(is_whisper_export(fallback),"Synthetic default-home cache is incomplete");
        media(root/"media/fresh.wav"); media(root/"media/existing.wav"); media(root/"media/nested/another.wav");
        write(root/"media/invalid.wav","invalid media");
        write(root/"media/existing.txt","original transcript\n");
        write(root/"media/existing.srt","original subtitles\n");
        write(root/"media/existing.txt.local-ai-state","original checkpoint\n");
        const std::vector<std::string> probe{argv[2],fs::canonical("/proc/self/exe").string(),"--probe-fallback",fallback_sentinel.string()};
        const auto control=run(probe,root,"audit-control",true);
        require(control.exit==0 && control.network==1 && control.cache_opens==1,"Syscall audit positive control failed");
        struct Case { const char* name; int exit; std::vector<std::string> arguments; bool default_home_cache=false; };
        const auto fresh=(root/"media/fresh.wav").string(), existing=(root/"media/existing.wav").string();
        const std::vector<Case> cases{
            {"help",0,{"--help"}}, {"list",0,{"--device","list"}},
            {"file",0,{fresh,"--format","txt"}}, {"existing",0,{existing,"--format","txt","--yes"}},
            {"existing-srt",0,{existing,"--yes"}},
            {"folder-valid",0,{"-R",(root/"media/nested").string(),"--format","txt"}},
            {"folder",2,{"-R",(root/"media").string(),"--format","txt"}},
            {"missing",2,{(root/"media/missing.wav").string()}},
            {"invalid",2,{(root/"media/invalid.wav").string()}},
            {"destination",2,{fresh,"--output-dir",(root/"missing-output").string()}},
            {"offline",2,{fresh,"--offline"}}, {"model-path",2,{fresh,"--model",sentinel.string()}},
            {"model-export",2,{fresh,"--model",fake.string()}},
            {"model-id",2,{fresh,"--model","OpenVINO/whisper-tiny-fp16-ov"}},
            {"device",2,{fresh,"--device","CPU"}}, {"language",2,{fresh,"--language","en"}},
            {"fallback-file",0,{fresh,"--format","txt"},true},
            {"fallback-list",0,{"--device","list"},true},
            {"fallback-offline",2,{fresh,"--offline"},true},
            {"fallback-model",2,{fresh,"--model",fallback_sentinel.string()},true}
        };
        std::ofstream audit(root/"audit.tsv");
        audit<<"case\texit\tinitial_task_network_syscalls\tinitial_task_cache_opens\n";
        audit<<"audit-control\t"<<control.exit<<'\t'<<control.network<<'\t'<<control.cache_opens<<'\n';
        for(const auto& item:cases) {
            std::vector<std::string> command{argv[2],argv[1]};
            command.insert(command.end(),item.arguments.begin(),item.arguments.end());
            const auto result=run(command,root,item.name,item.default_home_cache);
            audit<<item.name<<'\t'<<result.exit<<'\t'<<result.network<<'\t'<<result.cache_opens<<'\n';
            require(result.exit==item.exit && result.network==0 && result.cache_opens==0,
                    std::string(item.name)+": unexpected exit, network request or model-cache open; inspect "+root.string());
            if(std::string_view(item.name)!="help")require(read(root/(std::string(item.name)+".stdout")).empty(),"Preview emitted transcript stdout");
            const auto errors=read(root/(std::string(item.name)+".stderr"));
            if(std::string_view(item.name).starts_with("folder"))
                require(errors.find("Previewed: "+(root/"media/nested/another.wav").string())!=std::string::npos,
                        "Recursive preview missed valid nested media");
            if(std::string_view(item.name)=="list")
                require(errors.find("no inference devices")!=std::string::npos,"Device listing impersonated production");
            clean(root,sentinel,bytes);
            require(read(fallback_sentinel)==bytes,"Default-home cache sentinel changed");
        }
        service_contract(root);
        clean(root,sentinel,bytes);
        std::cout<<"PASS "<<cases.size()<<" actual preview CLI cases; initial-task syscall audit; inherited seccomp denial; isolated HOME fallback control; native stop/restart/preflight/setup counters; no output\n";
    } catch(const std::exception& error) { std::cerr<<error.what()<<'\n'; return 1; }
}
