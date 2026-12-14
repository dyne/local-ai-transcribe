#include <nlohmann/json.hpp>
#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>
#else
#include <fcntl.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {
namespace fs = std::filesystem;
fs::path path(const std::string& value) { return fs::path(std::u8string(value.begin(), value.end())); }
std::string text(const fs::path& value) { const auto bytes=value.u8string();return {bytes.begin(),bytes.end()}; }
void silence(const fs::path& destination, unsigned seconds) {
    const std::uint32_t size=seconds*16000U*2U;
    std::ofstream out(destination,std::ios::binary);
    const auto number=[&](std::uint32_t value,unsigned bytes){for(unsigned i=0;i<bytes;++i)out.put(static_cast<char>(value>>(i*8)));};
    out.write("RIFF",4);number(size+36,4);out.write("WAVEfmt ",8);number(16,4);number(1,2);number(1,2);
    number(16000,4);number(32000,4);number(2,2);number(16,2);out.write("data",4);number(size,4);
    out.seekp(static_cast<std::streamoff>(size)+43);out.put(0);
    if(!out)throw std::runtime_error("Cannot create long silence fixture");
}
void repeat_speech(const fs::path& source,const fs::path& destination,unsigned repetitions) {
    std::ifstream input(source,std::ios::binary);
    const std::string clip{std::istreambuf_iterator<char>(input),{}};
    if(!input.eof()&&input.fail())throw std::runtime_error("Cannot read frozen float32 speech");
    if(clip.empty()||clip.size()%4||!repetitions||clip.size()>((UINT32_MAX-36U)/repetitions))throw std::runtime_error("Invalid repeated speech size");
    const auto size=static_cast<std::uint32_t>(clip.size()*repetitions);
    std::ofstream out(destination,std::ios::binary);
    const auto number=[&](std::uint32_t value,unsigned bytes){for(unsigned i=0;i<bytes;++i)out.put(static_cast<char>(value>>(i*8)));};
    out.write("RIFF",4);number(size+36,4);out.write("WAVEfmt ",8);number(16,4);number(3,2);number(1,2);
    number(16000,4);number(64000,4);number(4,2);number(32,2);out.write("data",4);number(size,4);
    for(unsigned i=0;i<repetitions;++i)out.write(clip.data(),static_cast<std::streamsize>(clip.size()));
    if(!out)throw std::runtime_error("Cannot create repeated speech fixture");
}
#ifdef _WIN32
std::wstring quote(const std::wstring& argument) {
    std::wstring out=L"\"";std::size_t slashes=0;
    for(auto byte:argument){if(byte==L'\\'){++slashes;continue;}out.append(byte==L'"'?slashes*2+1:slashes,L'\\');out+=byte;slashes=0;}
    out.append(slashes*2,L'\\');return out+L'"';
}
#endif
int run(const std::vector<std::string>& args) {
    if(args.size()==3&&args[0]=="--silence"){silence(path(args[1]),static_cast<unsigned>(std::stoul(args[2])));return 0;}
    if(args.size()==4&&args[0]=="--repeat-speech"){repeat_speech(path(args[1]),path(args[2]),static_cast<unsigned>(std::stoul(args[3])));return 0;}
    if(args.size()<5||args[3]!="--")throw std::runtime_error("probe RECORD STDOUT STDERR -- EXECUTABLE [ARGS]");
    std::set<std::string> modules,children;
    std::uint64_t peak=0;unsigned samples=0;int code=2;
    const auto started=std::chrono::steady_clock::now();
#ifdef _WIN32
    SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES),nullptr,TRUE};
    HANDLE out=CreateFileW(path(args[1]).c_str(),GENERIC_WRITE,FILE_SHARE_READ,&security,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    HANDLE err=CreateFileW(path(args[2]).c_str(),GENERIC_WRITE,FILE_SHARE_READ,&security,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(out==INVALID_HANDLE_VALUE||err==INVALID_HANDLE_VALUE)throw std::runtime_error("Cannot create child logs");
    STARTUPINFOW startup{};startup.cb=sizeof(startup);startup.dwFlags=STARTF_USESTDHANDLES;
    startup.hStdOutput=out;startup.hStdError=err;startup.hStdInput=GetStdHandle(STD_INPUT_HANDLE);
    std::wstring command;
    for(std::size_t i=4;i<args.size();++i){if(!command.empty())command+=L' ';command+=quote(path(args[i]).native());}
    PROCESS_INFORMATION process{};
    const auto launched=CreateProcessW(path(args[4]).c_str(),command.data(),nullptr,nullptr,TRUE,0,nullptr,nullptr,&startup,&process);
    CloseHandle(out);CloseHandle(err);
    if(!launched)throw std::runtime_error("CreateProcess failed: "+std::to_string(GetLastError()));
    CloseHandle(process.hThread);
    do {
        ++samples;
        PROCESS_MEMORY_COUNTERS memory{};memory.cb=sizeof(memory);
        if(GetProcessMemoryInfo(process.hProcess,&memory,sizeof(memory)))peak=std::max(peak,static_cast<std::uint64_t>(memory.PeakWorkingSetSize));
        HMODULE handles[2048];DWORD bytes=0;
        if(EnumProcessModulesEx(process.hProcess,handles,sizeof(handles),&bytes,LIST_MODULES_ALL))
            for(unsigned i=0;i<std::min<DWORD>(bytes/sizeof(HMODULE),2048);++i){wchar_t file[32768];if(GetModuleFileNameExW(process.hProcess,handles[i],file,32768))modules.insert(text(file));}
        HANDLE snapshot=CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0);
        if(snapshot!=INVALID_HANDLE_VALUE){PROCESSENTRY32W entry{};entry.dwSize=sizeof(entry);
            if(Process32FirstW(snapshot,&entry))do{if(entry.th32ParentProcessID==process.dwProcessId)children.insert(text(entry.szExeFile));}while(Process32NextW(snapshot,&entry));CloseHandle(snapshot);}
    } while(WaitForSingleObject(process.hProcess,10)==WAIT_TIMEOUT);
    DWORD status=2;GetExitCodeProcess(process.hProcess,&status);code=static_cast<int>(status);CloseHandle(process.hProcess);
#else
    const auto pid=fork();
    if(pid<0)throw std::runtime_error("fork failed");
    if(pid==0){const int out=open(args[1].c_str(),O_WRONLY|O_CREAT|O_TRUNC,0666),err=open(args[2].c_str(),O_WRONLY|O_CREAT|O_TRUNC,0666);
        if(out<0||err<0)_exit(126);dup2(out,STDOUT_FILENO);dup2(err,STDERR_FILENO);close(out);close(err);
        std::vector<char*> command;for(std::size_t i=4;i<args.size();++i)command.push_back(const_cast<char*>(args[i].c_str()));command.push_back(nullptr);
        execv(command[0],command.data());_exit(127);}
    int status=0;struct rusage usage{};
    for(;;){
        ++samples;
        const auto root="/proc/"+std::to_string(pid);
        std::ifstream maps(root+"/maps");std::string line;
        while(std::getline(maps,line)){const auto slash=line.find('/');if(slash!=std::string::npos)modules.insert(line.substr(slash));}
        std::ifstream stat(root+"/status");
        while(std::getline(stat,line))if(line.starts_with("VmHWM:")){std::istringstream input(line.substr(6));std::uint64_t kib=0;input>>kib;peak=std::max(peak,kib*1024);}
        std::ifstream descendants(root+"/task/"+std::to_string(pid)+"/children");int child;
        while(descendants>>child){std::error_code error;const auto executable=fs::read_symlink("/proc/"+std::to_string(child)+"/exe",error);children.insert(error?"unresolved child "+std::to_string(child):text(executable));}
        const auto result=wait4(pid,&status,WNOHANG,&usage);
        if(result==pid){peak=std::max(peak,static_cast<std::uint64_t>(usage.ru_maxrss)*1024);break;}
        if(result<0)throw std::runtime_error("wait4 failed");
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    code=WIFEXITED(status)?WEXITSTATUS(status):128+WTERMSIG(status);
#endif
    nlohmann::json result{{"exit",code},{"peakResidentBytes",peak},{"samples",samples},{"sampleIntervalMs",10},
        {"elapsedSeconds",std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count()},
        {"loadedModules",modules},{"observedChildren",children},{"coverage","10 ms sampled module/child observations; not a kernel process-creation trace"}};
    std::ofstream record(path(args[0]),std::ios::binary);record<<result.dump(2)<<'\n';
    if(!record)throw std::runtime_error("Cannot write process evidence");
    for(const auto& module:modules){auto name=text(path(module).filename());std::transform(name.begin(),name.end(),name.begin(),[](unsigned char value){return static_cast<char>(std::tolower(value));});if(name.find("python")!=std::string::npos)throw std::runtime_error("Loaded Python module");}
    if(!children.empty())throw std::runtime_error("Unexpected child processes; inspect evidence");
    return code;
}
} // namespace
#ifdef _WIN32
int wmain(int argc,wchar_t** argv){std::vector<std::string> args;for(int i=1;i<argc;++i)args.push_back(text(argv[i]));try{return run(args);}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 125;}}
#else
int main(int argc,char** argv){try{return run({argv+1,argv+argc});}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 125;}}
#endif
