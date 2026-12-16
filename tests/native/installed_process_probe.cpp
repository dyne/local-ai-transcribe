#include <nlohmann/json.hpp>
#include "ProcessEpoch.hpp"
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
#ifdef __APPLE__
#include <libproc.h>
#include <cerrno>
#include <limits>
#elif defined(__FreeBSD__)
#include <sys/param.h>
#include <sys/user.h>
#include <libutil.h>
#include <memory>
#include <cstdlib>
#include <cerrno>
#endif
#endif

namespace {
namespace fs = std::filesystem;
fs::path path(const std::string& value) { return fs::path(std::u8string(value.begin(), value.end())); }
std::string text(const fs::path& value) { const auto bytes=value.u8string();return {bytes.begin(),bytes.end()}; }
#ifdef _WIN32
std::wstring quote(const std::wstring& argument) {
    std::wstring out=L"\"";std::size_t slashes=0;
    for(auto byte:argument){if(byte==L'\\'){++slashes;continue;}out.append(byte==L'"'?slashes*2+1:slashes,L'\\');out+=byte;slashes=0;}
    out.append(slashes*2,L'\\');return out+L'"';
}
std::uint64_t ticks(FILETIME value) {
    return (static_cast<std::uint64_t>(value.dwHighDateTime) << 32) | value.dwLowDateTime;
}
#endif
int run(const std::vector<std::string>& args) {
    if(args.size()==2&&args[0]=="--test-idle") {
        std::this_thread::sleep_for(std::chrono::milliseconds(std::stoul(args[1])));return 0;
    }
    if(args.size()==1&&args[0]=="--test-child-epochs") {
        using process_observation::relation;using process_observation::Relation;
        if(relation(100,{},50,300)!=Relation::stale_parent_pid ||
           relation(100,200,250,300)!=Relation::stale_parent_pid ||
           relation(100,{},150,300)!=Relation::child ||
           relation(100,200,150,300)!=Relation::child ||
           relation(100,{},350,300)!=Relation::unknown ||
           relation(100,200,250,180)!=Relation::unknown ||
           relation(100,{},150,50)!=Relation::unknown ||
           relation(0,{},150,300)!=Relation::unknown ||
           relation(100,{},0,300)!=Relation::unknown ||
           relation(100,50,150,300)!=Relation::unknown)
            throw std::runtime_error("Process creation epoch predicate failed");
        return 0;
    }
    if(args.size()==2&&args[0]=="--test-spawn-child") {
#ifdef _WIN32
        STARTUPINFOW startup{};startup.cb=sizeof(startup);PROCESS_INFORMATION child{};
        auto command=quote(path(args[1]).native())+L" --test-idle 500";
        if(!CreateProcessW(path(args[1]).c_str(),command.data(),nullptr,nullptr,FALSE,0,nullptr,nullptr,&startup,&child))
            throw std::runtime_error("Cannot create regression child");
        CloseHandle(child.hThread);WaitForSingleObject(child.hProcess,INFINITE);CloseHandle(child.hProcess);
#else
        const auto child=fork();if(child<0)throw std::runtime_error("Cannot fork regression child");
        if(child==0){execl(args[1].c_str(),args[1].c_str(),"--test-idle","500",nullptr);_exit(127);}
        int status=0;if(waitpid(child,&status,0)<0)throw std::runtime_error("Cannot wait for regression child");
#endif
        return 0;
    }
    if(args.size()<5||args[3]!="--")throw std::runtime_error("probe RECORD STDOUT STDERR -- EXECUTABLE [ARGS]");
    std::set<std::string> modules,children;
    std::set<std::string> child_unknowns;
    nlohmann::json child_candidates=nlohmann::json::array();
    std::set<std::string> recorded_candidates;
    std::uint64_t parent_created=0;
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
    FILETIME creation{},exit_time{},kernel{},user{};
    if(GetProcessTimes(process.hProcess,&creation,&exit_time,&kernel,&user))parent_created=ticks(creation);
    else child_unknowns.insert("Cannot query monitored process creation time: "+std::to_string(GetLastError()));
    do {
        ++samples;
        PROCESS_MEMORY_COUNTERS memory{};memory.cb=sizeof(memory);
        if(GetProcessMemoryInfo(process.hProcess,&memory,sizeof(memory)))peak=std::max(peak,static_cast<std::uint64_t>(memory.PeakWorkingSetSize));
        HMODULE handles[2048];DWORD bytes=0;
        if(EnumProcessModulesEx(process.hProcess,handles,sizeof(handles),&bytes,LIST_MODULES_ALL))
            for(unsigned i=0;i<std::min<DWORD>(bytes/sizeof(HMODULE),2048);++i){wchar_t file[32768];if(GetModuleFileNameExW(process.hProcess,handles[i],file,32768))modules.insert(text(file));}
        FILETIME snapshot_time{};GetSystemTimePreciseAsFileTime(&snapshot_time);
        HANDLE snapshot=CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0);
        std::optional<std::uint64_t> parent_exited;
        if(WaitForSingleObject(process.hProcess,0)==WAIT_OBJECT_0) {
            if(GetProcessTimes(process.hProcess,&creation,&exit_time,&kernel,&user))parent_exited=ticks(exit_time);
            else child_unknowns.insert("Cannot query monitored process exit time: "+std::to_string(GetLastError()));
        }
        if(snapshot!=INVALID_HANDLE_VALUE){PROCESSENTRY32W entry{};entry.dwSize=sizeof(entry);
            if(Process32FirstW(snapshot,&entry))do{
                if(entry.th32ParentProcessID!=process.dwProcessId)continue;
                const auto label=std::to_string(entry.th32ProcessID)+":"+text(entry.szExeFile);
                HANDLE candidate=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,entry.th32ProcessID);
                FILETIME born{},ended{},candidate_kernel{},candidate_user{};
                std::uint64_t candidate_created=0;
                DWORD error=0;
                if(!candidate)error=GetLastError();
                else {if(GetProcessTimes(candidate,&born,&ended,&candidate_kernel,&candidate_user))candidate_created=ticks(born);
                    else error=GetLastError();CloseHandle(candidate);}
                const auto relation=process_observation::relation(parent_created,parent_exited,candidate_created,ticks(snapshot_time));
                const auto classification=relation==process_observation::Relation::child?"child":
                    relation==process_observation::Relation::stale_parent_pid?"stale_parent_pid":"unknown";
                const auto identity=label+":"+std::to_string(candidate_created)+":"+classification;
                if(recorded_candidates.insert(identity).second)child_candidates.push_back({
                    {"pid",entry.th32ProcessID},{"snapshotName",text(entry.szExeFile)},
                    {"createdFiletime",candidate_created},{"parentCreatedFiletime",parent_created},
                    {"parentExitedFiletime",parent_exited?nlohmann::json(*parent_exited):nlohmann::json(nullptr)},
                    {"snapshotStartedFiletime",ticks(snapshot_time)},{"classification",classification},{"queryError",error}});
                if(relation==process_observation::Relation::child)children.insert(label);
                if(relation==process_observation::Relation::unknown)child_unknowns.insert("Unresolved parent epoch: "+label+" error="+std::to_string(error));
            }while(Process32NextW(snapshot,&entry));
            else child_unknowns.insert("Cannot enumerate process snapshot: "+std::to_string(GetLastError()));
            if(GetLastError()!=ERROR_NO_MORE_FILES)child_unknowns.insert("Incomplete process snapshot: "+std::to_string(GetLastError()));
            CloseHandle(snapshot);
        }else child_unknowns.insert("Cannot create process snapshot: "+std::to_string(GetLastError()));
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
#ifdef __APPLE__
        // libproc observes our child without a privileged Mach task port.
        // A process can exit between any two calls; only ESRCH is an expected
        // disappearance. Permission and enumeration failures stay explicit.
        std::vector<pid_t> descendants(64);
        int bytes = 0;
        for (;;) {
            errno = 0;
            bytes = proc_listpids(PROC_PPID_ONLY, static_cast<std::uint32_t>(pid), descendants.data(), static_cast<int>(descendants.size()*sizeof(pid_t)));
            if (bytes < 0 || static_cast<std::size_t>(bytes) < descendants.size()*sizeof(pid_t)) break;
            if (descendants.size() >= 65536) throw std::runtime_error("Child process snapshot exceeds observation bound");
            descendants.resize(descendants.size()*2);
        }
        if (bytes <= 0 && errno && errno != ESRCH) child_unknowns.insert("Cannot enumerate macOS children: "+std::to_string(errno));
        for (int i=0; i<bytes/static_cast<int>(sizeof(pid_t)); ++i) {
            char executable[PROC_PIDPATHINFO_MAXSIZE]{};
            const auto child=descendants[static_cast<std::size_t>(i)];
            children.insert(proc_pidpath(child, executable, sizeof(executable))>0 ? executable : "unresolved child "+std::to_string(child));
        }
        proc_taskinfo task{};
        if (proc_pidinfo(pid, PROC_PIDTASKINFO, 0, &task, sizeof(task)) == sizeof(task))
            peak=std::max(peak,static_cast<std::uint64_t>(task.pti_resident_size));
        std::uint64_t address=0;
        for (;;) {
            proc_regionwithpathinfo region{};
            const auto count=proc_pidinfo(pid,PROC_PIDREGIONPATHINFO,address,&region,sizeof(region));
            if(count!=sizeof(region)) break;
            if(region.prp_vip.vip_path[0])modules.insert(region.prp_vip.vip_path);
            const auto begin=region.prp_prinfo.pri_address, size=region.prp_prinfo.pri_size;
            if(!size || begin>std::numeric_limits<std::uint64_t>::max()-size || begin+size<=address)break;
            address=begin+size;
        }
#elif defined(__FreeBSD__)
        int process_count=0;
        const std::unique_ptr<kinfo_proc,decltype(&std::free)> processes(kinfo_getallproc(&process_count),std::free);
        if(!processes)child_unknowns.insert("Cannot enumerate FreeBSD children: "+std::to_string(errno));
        else for(int i=0;i<process_count;++i) {
            const auto& child=processes.get()[i];
            if(child.ki_ppid==pid)children.insert(std::to_string(child.ki_pid)+":"+child.ki_comm);
        }
        int region_count=0;
        const std::unique_ptr<kinfo_vmentry,decltype(&std::free)> regions(kinfo_getvmmap(pid,&region_count),std::free);
        if(regions)for(int i=0;i<region_count;++i) {
            if(regions.get()[i].kve_path[0])modules.insert(regions.get()[i].kve_path);
        }
#else
        const auto root="/proc/"+std::to_string(pid);
        std::ifstream maps(root+"/maps");std::string line;
        while(std::getline(maps,line)){const auto slash=line.find('/');if(slash!=std::string::npos)modules.insert(line.substr(slash));}
        std::ifstream stat(root+"/status");
        while(std::getline(stat,line))if(line.starts_with("VmHWM:")){std::istringstream input(line.substr(6));std::uint64_t kib=0;input>>kib;peak=std::max(peak,kib*1024);}
        std::ifstream descendants(root+"/task/"+std::to_string(pid)+"/children");int child;
        while(descendants>>child){std::error_code error;const auto executable=fs::read_symlink("/proc/"+std::to_string(child)+"/exe",error);children.insert(error?"unresolved child "+std::to_string(child):text(executable));}
#endif
        const auto result=wait4(pid,&status,WNOHANG,&usage);
        if(result==pid){
#ifdef __APPLE__
            peak=std::max(peak,static_cast<std::uint64_t>(usage.ru_maxrss));
#else
            peak=std::max(peak,static_cast<std::uint64_t>(usage.ru_maxrss)*1024);
#endif
            break;
        }
        if(result<0)throw std::runtime_error("wait4 failed");
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    code=WIFEXITED(status)?WEXITSTATUS(status):128+WTERMSIG(status);
#endif
    nlohmann::json result{{"exit",code},{"peakResidentBytes",peak},{"samples",samples},{"sampleIntervalMs",10},
        {"elapsedSeconds",std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count()},
        {"loadedModules",modules},{"observedChildren",children},{"childObservationUnknowns",child_unknowns},
        {"childCandidates",child_candidates},{"parentCreatedFiletime",parent_created},
        {"coverage","10 ms sampled module/child observations; Windows parent PID relations require creation within the monitored parent epoch; unresolved queries fail observation. Not a kernel process-creation trace"}};
    std::ofstream record(path(args[0]),std::ios::binary);record<<result.dump(2)<<'\n';
    if(!record)throw std::runtime_error("Cannot write process evidence");
    for(const auto& module:modules){auto name=text(path(module).filename());std::transform(name.begin(),name.end(),name.begin(),[](unsigned char value){return static_cast<char>(std::tolower(value));});if(name.find("python")!=std::string::npos)throw std::runtime_error("Loaded Python module");}
    if(!children.empty())throw std::runtime_error("Unexpected child processes; inspect evidence");
    if(!child_unknowns.empty())throw std::runtime_error("Child process observation incomplete; inspect evidence");
    return code;
}
} // namespace
#ifdef _WIN32
int wmain(int argc,wchar_t** argv){std::vector<std::string> args;for(int i=1;i<argc;++i)args.push_back(text(argv[i]));try{return run(args);}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 125;}}
#else
int main(int argc,char** argv){try{return run({argv+1,argv+argc});}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 125;}}
#endif
