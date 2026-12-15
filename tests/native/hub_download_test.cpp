#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif
#include "hub_download.hpp"
#include "model_digest.hpp"
#include <nlohmann/json.hpp>
#include <array>
#include <atomic>
#include <fstream>
#include <future>
#include <iostream>
#include <map>
#include <mutex>
#include <sstream>
#include <thread>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
using Socket = SOCKET;
constexpr Socket invalid_socket = INVALID_SOCKET;
void close_socket(Socket socket) { closesocket(socket); }
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <spawn.h>
#include <unistd.h>
using Socket = int;
constexpr Socket invalid_socket = -1;
void close_socket(Socket socket) { close(socket); }
extern char** environ;
#endif

namespace {
namespace fs = std::filesystem;
using namespace transcribe;
using json = nlohmann::json;
const std::string repo = "test/model";
const std::string revision(40, 'a');
const std::string synthetic = "synthetic-test-token";
void require(bool value, const std::string& message) { if (!value) throw std::runtime_error(message); }
std::string utf8(const fs::path& path) { auto s=path.u8string(); return {s.begin(),s.end()}; }
fs::path path_utf8(const std::string& text) { return fs::path(std::u8string(text.begin(),text.end())); }
std::string unescape_path(const std::string& text) {
    auto hex=[](char ch) {
        if(ch>='0'&&ch<='9')return ch-'0';
        if(ch>='A'&&ch<='F')return ch-'A'+10;
        if(ch>='a'&&ch<='f')return ch-'a'+10;
        throw std::runtime_error("invalid fixture URL escape");
    };
    std::string result;
    for(std::size_t i=0;i<text.size();++i) {
        if(text[i]=='%') {
            require(i+2<text.size(),"complete fixture URL escape");
            result+=static_cast<char>(hex(text[i+1])*16+hex(text[i+2]));i+=2;
        }else result+=text[i];
    }
    return result;
}
struct Network {
    Network() {
#ifdef _WIN32
        WSADATA data{}; require(WSAStartup(MAKEWORD(2,2), &data)==0,"Winsock startup");
#endif
    }
    ~Network() {
#ifdef _WIN32
        WSACleanup();
#endif
    }
};
struct Request { std::string path; std::string auth; };
struct Reply { int status=200; std::string body; std::string location; bool partial=false; };
using Handler = std::function<Reply(const Request&)>;
class Server {
    Socket listener_=invalid_socket;
    std::thread thread_;
    std::exception_ptr failure_;
    std::mutex failure_mutex_;
    unsigned short port_{};
    Handler handler_;
    static void send_bytes(Socket client, const std::string& data) {
        std::size_t offset{};
        while (offset<data.size()) {
            const auto sent=send(client,data.data()+offset,static_cast<int>(data.size()-offset),0);
            if (sent<=0) return;
            offset+=static_cast<std::size_t>(sent);
        }
    }
    void serve() noexcept {
        try {
            for (;;) {
                const auto client=accept(listener_,nullptr,nullptr);
                require(client!=invalid_socket,"accept fixture request");
                struct Close { Socket s; ~Close(){close_socket(s);} } close{client};
                std::string header;
                std::array<char,4096> bytes{};
                while (header.find("\r\n\r\n")==std::string::npos && header.size()<65536) {
                    const auto count=recv(client,bytes.data(),static_cast<int>(bytes.size()),0);
                    if(count<=0)break;
                    header.append(bytes.data(),static_cast<std::size_t>(count));
                }
                std::istringstream input(header);
                std::string method, protocol; Request request;
                input>>method>>request.path>>protocol;
                if(request.path=="/__stop")break;
                require(method=="GET","fixture only accepts GET");
                std::string line; std::getline(input,line);
                while(std::getline(input,line)) {
                    if(line.starts_with("Authorization: ")) request.auth=line.substr(15,line.size()-16);
                }
                const auto reply=handler_(request);
                std::string response="HTTP/1.1 "+std::to_string(reply.status)+" fixture\r\nContent-Length: "+
                    std::to_string(reply.body.size())+"\r\nConnection: close\r\n";
                if(!reply.location.empty()) response+="Location: "+reply.location+"\r\n";
                response+="\r\n";
                send_bytes(client,response);
                send_bytes(client,reply.partial?reply.body.substr(0,reply.body.size()/2):reply.body);
            }
        } catch(...) { std::lock_guard guard(failure_mutex_); failure_=std::current_exception(); }
    }
public:
    explicit Server(Handler handler):handler_(std::move(handler)) {
        listener_=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP); require(listener_!=invalid_socket,"fixture socket");
        sockaddr_in address{}; address.sin_family=AF_INET; address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        require(bind(listener_,reinterpret_cast<sockaddr*>(&address),sizeof(address))==0,"fixture bind");
#ifdef _WIN32
        int length=sizeof(address);
#else
        socklen_t length=sizeof(address);
#endif
        require(getsockname(listener_,reinterpret_cast<sockaddr*>(&address),&length)==0,"fixture port");
        port_=ntohs(address.sin_port);
        require(listen(listener_,16)==0,"fixture listen");
        thread_=std::thread([this]{serve();});
    }
    Server(const Server&)=delete;
    Server& operator=(const Server&)=delete;
    ~Server() {
        const auto wake=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
        sockaddr_in address{}; address.sin_family=AF_INET; address.sin_addr.s_addr=htonl(INADDR_LOOPBACK); address.sin_port=htons(port_);
        if(connect(wake,reinterpret_cast<sockaddr*>(&address),sizeof(address))==0)
            send_bytes(wake,"GET /__stop HTTP/1.1\r\nHost: localhost\r\n\r\n");
        close_socket(wake);
        if(thread_.joinable())thread_.join();
        close_socket(listener_);
    }
    std::string endpoint()const {return "http://127.0.0.1:"+std::to_string(port_);}
    void check() {std::lock_guard guard(failure_mutex_); if(failure_)std::rethrow_exception(failure_);}
};
void write(const fs::path& path,const std::string& bytes) {
    fs::create_directories(path.parent_path());std::ofstream out(path,std::ios::binary);out<<bytes;
    require(static_cast<bool>(out),"write fixture export");
}
HubDownloadOptions options(const std::string& endpoint) {
    HubDownloadOptions result;result.endpoint=endpoint;result.allow_loopback_http=true;
    result.retry_delay=std::chrono::milliseconds(1);result.connect_timeout_seconds=2;result.transfer_timeout_seconds=5;
    return result;
}
int child(const fs::path& executable,const std::string& endpoint,const fs::path& cache) {
#ifdef _WIN32
    const auto endpoint_path=path_utf8(endpoint);
    auto command=L"\""+executable.wstring()+L"\" --client \""+endpoint_path.wstring()+L"\" \""+cache.wstring()+L"\"";
    STARTUPINFOW startup{};startup.cb=sizeof(startup);PROCESS_INFORMATION process{};
    require(CreateProcessW(nullptr,command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&startup,&process),"spawn native client");
    const auto waited=WaitForSingleObject(process.hProcess,30000);
    if(waited!=WAIT_OBJECT_0) { TerminateProcess(process.hProcess,1); WaitForSingleObject(process.hProcess,5000); }
    DWORD result{};GetExitCodeProcess(process.hProcess,&result);
    CloseHandle(process.hThread);CloseHandle(process.hProcess);require(waited==WAIT_OBJECT_0,"client completed within bound");return static_cast<int>(result);
#else
    const auto exe=executable.string(),root=cache.string();
    std::array<char*,5> args{const_cast<char*>(exe.c_str()),const_cast<char*>("--client"),const_cast<char*>(endpoint.c_str()),const_cast<char*>(root.c_str()),nullptr};
    pid_t pid{};require(posix_spawn(&pid,exe.c_str(),nullptr,nullptr,args.data(),environ)==0,"spawn native client");
    int status{};require(waitpid(pid,&status,0)==pid,"wait native client");return WIFEXITED(status)?WEXITSTATUS(status):1;
#endif
}
void run(const std::string& scenario,const fs::path& root,const fs::path& executable) {
    std::map<std::string,std::string> content;
    for(const auto name:required_whisper_files)content[std::string(name)]="fixture:"+std::string(name);
    content["openvino_encoder_model.bin"]=std::string(131072,'w');
    content["tokenizer_config.json"]="auxiliary config";content["docs/note.txt"]="nested auxiliary";content["empty.txt"]="";
    std::string auxiliary,encoded_auxiliary;
    if(scenario=="aux_spaces") {auxiliary="docs/Release notes.txt";encoded_auxiliary="docs/Release%20notes.txt";}
    if(scenario=="aux_utf8") {auxiliary="docs/\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e.txt";encoded_auxiliary="docs/%E6%97%A5%E6%9C%AC%E8%AA%9E.txt";}
    if(scenario=="aux_combined") {auxiliary="docs/Release notes \xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e.txt";encoded_auxiliary="docs/Release%20notes%20%E6%97%A5%E6%9C%AC%E8%AA%9E.txt";}
    if(!auxiliary.empty()) {content.erase("docs/note.txt");content[auxiliary]="portable UTF-8 auxiliary bytes";}
    bool unicode_aliases=false;
    if(scenario=="unicode_case_collision") {
        write(root/"alias-probe"/path_utf8("\xc3\x89.txt"),"upper");
        unicode_aliases=fs::exists(root/"alias-probe"/path_utf8("\xc3\xa9.txt"));
        content["docs/\xc3\x89.txt"]="upper auxiliary";content["docs/\xc3\xa9.txt"]="lower auxiliary";
    }
    const std::vector<std::string> unsafe_auxiliary{
        "/absolute.txt","C:drive.txt","docs/../parent.txt","docs/./dot.txt","docs//empty.txt","docs/trailing/",
        "docs\\backslash.txt",std::string("docs/bad")+std::string(1,'\0')+"name.txt","docs/bad\nname.txt",
        "docs/bad\x7fname.txt","docs/bad\xc2\x85name.txt","docs/colon:name.txt","docs/question?.txt",
        "docs/wild*.txt","docs/quote\".txt","docs/pipe|name.txt","docs/left<name.txt","docs/right>name.txt",
        "docs/trailing.","docs/trailing ","docs/CON.txt","docs/AUX .txt","docs/LPT\xc2\xb9.txt",
        "docs/COM\xc2\xb2.txt","docs/COM\xc2\xb3.txt","docs/CONIN$.txt","docs/CLOCK$.txt"};
    std::atomic<std::size_t> unsafe_index{};
    json metadata={{"sha",revision},{"siblings",json::array()}};
    for(const auto&[name,bytes]:content) {
        json entry={{"rfilename",name},{"size",bytes.size()}};
        if(name=="openvino_encoder_model.bin")entry["lfs"]={{"sha256",model_bytes_digest(bytes,false)},{"size",bytes.size()}};
        else entry["blobId"]=model_bytes_digest(bytes,true);
        if(name==auxiliary)entry["blobId"]="45fe2bafe11e1cad33265f48de41725f72687977"; // independent Git blob vector
        metadata["siblings"].push_back(entry);
    }
    if(scenario=="unsafe_path")metadata["siblings"][0]["rfilename"]="../escape";
    if(scenario=="windows_path")metadata["siblings"][0]["rfilename"]="C:escape";
    if(scenario=="reserved_path")metadata["siblings"][0]["rfilename"]="aux.txt";
    if(scenario=="duplicate")metadata["siblings"].push_back(metadata["siblings"][0]);
    if(scenario=="case_collision") {auto copy=metadata["siblings"][0];copy["rfilename"]="CONFIG.JSON";metadata["siblings"].push_back(copy);}
    if(scenario=="mutable_revision")metadata["sha"]="main";
    if(scenario=="missing_required")metadata["siblings"].erase(metadata["siblings"].begin());
    if(scenario=="no_digests"||scenario=="aux_combined")for(auto& file:metadata["siblings"]){file.erase("blobId");file.erase("lfs");}
    if(scenario=="bad_digest")for(auto& file:metadata["siblings"])if(file.contains("lfs"))file["lfs"]["sha256"]=std::string(64,'0');
    if(scenario=="bad_length")metadata["siblings"][0]["size"]=1000;
    const auto cache=scenario=="unicode_cache"?root/path_utf8("cache-\xc3\xa8 \xe6\x97\xa5\xe6\x9c\xac"):root/"hub";
    const auto repo_cache=cache/"models--test--model";
    if(scenario=="partial_snapshot")write(repo_cache/"snapshots"/revision/"config.json","original partial file");
    if(scenario=="corrupt_blob")write(repo_cache/"blobs"/model_bytes_digest(content["openvino_encoder_model.bin"],false),"corrupt");
    std::mutex mutex;std::vector<std::string> traces;std::map<std::string,unsigned> counts;
    auto trace=[&](const std::string& origin,const Request& request) {
        std::lock_guard guard(mutex);traces.push_back(origin+" "+request.path+" Authorization="+request.auth);return ++counts[origin+request.path];
    };
    bool old_published=false;
    Server cdn([&](const Request& request){
        const auto count=trace("cdn",request);require(request.auth.empty(),"cross-origin redirect leaked bearer");
        require(request.path=="/weights?signature=synthetic","signed redirect query retained");
        const bool partial=(scenario=="retry_partial"&&count==1)||scenario=="partial_failure";
        return Reply{200,content["openvino_encoder_model.bin"],{},partial};
    });
    Server hub([&](const Request& request){
        const auto count=trace("hub",request);
        if(scenario=="unauthorized") {
            require(request.auth=="Bearer synthetic-rejected-token","controlled rejected token");
            return Reply{401,"authentication rejected",{},false};
        }
        require(request.auth=="Bearer "+synthetic,"Hub bearer retained");
        if(request.path=="/api/models/test/model/revision/main?blobs=true") {
            if(scenario=="invalid_auxiliary")metadata["siblings"][1]["rfilename"]=unsafe_auxiliary.at(unsafe_index.load());
            if((scenario=="partial_failure"||scenario=="ref_replacement")&&!old_published) {
                for(const auto file:required_whisper_files)write(repo_cache/"snapshots"/"old"/file,"preserved");
                write(repo_cache/"refs"/"main","old");old_published=true;
            }
            return Reply{200,metadata.dump(),{},false};
        }
        const auto prefix="/test/model/resolve/"+revision+"/";
        require(request.path.starts_with(prefix),"all file requests use immutable revision");
        auto name=request.path.substr(prefix.size());
        if(!auxiliary.empty()&&name.starts_with("docs/")) {
            require(name==encoded_auxiliary,"auxiliary UTF-8/space URL bytes escaped exactly");
        }
        name=unescape_path(name);
        require(content.contains(name),"full manifest file request");
        if(scenario=="retry_status"&&name=="config.json"&&count==1)return Reply{503,"retry",{},false};
        if(name=="openvino_encoder_model.bin")return Reply{302,"redirect",cdn.endpoint()+"/weights?signature=synthetic",false};
        return Reply{200,content[name],{},false};
    });
    auto settings=options(hub.endpoint());
    bool saw_weight_progress = false;
    if (scenario == "cold") {
        settings.observe_progress = [&](std::string_view file, std::uint64_t received, std::uint64_t total) {
            if (file != "openvino_encoder_model.bin") return;
            require(total == content.at(std::string(file)).size(), "progress uses the manifest size");
            require(received <= total, "downloaded bytes stay within the file size");
            saw_weight_progress |= received > 8; // Larger than the redirect response body.
        };
    }
    const bool fail=scenario=="unsafe_path"||scenario=="windows_path"||scenario=="reserved_path"||scenario=="duplicate"||
        scenario=="mutable_revision"||scenario=="missing_required"||scenario=="bad_digest"||scenario=="bad_length"||scenario=="partial_failure"||scenario=="unauthorized"||
        scenario=="case_collision"||scenario=="invalid_auxiliary"||scenario=="strict_repo_ids"||(scenario=="unicode_case_collision"&&unicode_aliases);
    if(scenario=="https_required")settings.allow_loopback_http=false;
    auto token=std::optional(synthetic);if(scenario=="token_injection")token="synthetic\r\nInjected: yes";
    if(scenario=="unauthorized")token="synthetic-rejected-token";
    std::optional<ModelArtifact> result;bool failed=false;std::string failure;
    try {
        if(scenario=="invalid_auxiliary") {
            for(std::size_t i=0;i<unsafe_auxiliary.size();++i) {
                unsafe_index.store(i);bool rejected=false;
                try {download_hub_export(repo,cache,token,settings);}
                catch(const ModelSetupError& error) {rejected=true;require(std::string(error.what()).find("Unsafe file path")!=std::string::npos,"unsafe auxiliary rejected as path");}
                require(rejected,"all unsafe auxiliary components rejected");
            }
            failed=true;
        } else if(scenario=="strict_repo_ids") {
            for(const auto* id:{"test/Release notes","test/\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e"}) {
                bool rejected=false;
                try {download_hub_export(id,cache,token,settings);}
                catch(const ModelSetupError& error) {rejected=true;require(std::string(error.what()).find("Invalid Hugging Face repo id")!=std::string::npos,"strict repo validation retained");}
                require(rejected,"repo ID syntax remains strict");
            }
            failed=true;
        } else if(scenario=="concurrent") {
            auto a=std::async(std::launch::async,[&]{return child(executable,hub.endpoint(),cache);});
            auto c=std::async(std::launch::async,[&]{return child(executable,hub.endpoint(),cache);});
            const auto ar=a.get(),cr=c.get();require(ar==0&&cr==0,"both native processes completed");
            result=ModelArtifact{repo_cache/"snapshots"/revision,"hf-cache",repo};
        } else result=download_hub_export(repo,cache,token,settings);
    } catch(const ModelSetupError& error){failed=true;failure=error.what();}
    require(failed==(fail||scenario=="https_required"||scenario=="token_injection"),"expected transfer outcome");
    hub.check();cdn.check();
    if(scenario=="case_collision")require(failure.find("Duplicate file")!=std::string::npos,"ASCII case collision rejected before transfer");
    if(scenario=="unicode_case_collision"&&unicode_aliases)require(failure.find("Colliding file paths")!=std::string::npos,"actual Unicode namespace collision rejected before overwrite");
    if(result) {
        if (scenario == "cold") require(saw_weight_progress, "progress reported bytes from the model download");
        require(result->path==repo_cache/"snapshots"/revision&&result->repo_id==repo,"published identity");
        for(const auto&[name,bytes]:content) {
            std::ifstream input(result->path/path_utf8(name),std::ios::binary);std::ostringstream actual;actual<<input.rdbuf();
            require(actual.str()==bytes,"complete auxiliary/weight bytes");
            require(model_file_digest(result->path/path_utf8(name),name!="openvino_encoder_model.bin")==
                model_bytes_digest(bytes,name!="openvino_encoder_model.bin"),"matching downloaded content digests");
#ifdef _WIN32
            require(!fs::is_symlink(result->path/path_utf8(name)),"Windows copied snapshots");
#else
            require(fs::is_symlink(result->path/path_utf8(name)),"POSIX blob snapshots");
#endif
        }
        const auto before=traces.size();const auto warm=download_hub_export(repo,cache,token,settings);
        require(warm.path==result->path&&traces.size()==before,"warm reuse sends no requests");
        require(counts["hub/api/models/test/model/revision/main?blobs=true"]==1,"one revision request including concurrent clients");
        require(counts["cdn/weights?signature=synthetic"]==(scenario=="retry_partial"?2u:1u),"exact cross-origin attempt count");
        require(counts["hub/test/model/resolve/"+revision+"/config.json"]==(scenario=="retry_status"?2u:1u),"exact status retry count");
        if(scenario=="ref_replacement")require(is_whisper_export(repo_cache/"snapshots/old"),"prior valid snapshot retained after ref replacement");
        if(scenario=="partial_snapshot") {
            bool preserved=false;
            for(const auto& entry:fs::directory_iterator(repo_cache))if(utf8(entry.path().filename()).starts_with(".native-partial-backup-")) {
                std::ifstream input(entry.path()/"config.json");std::string value;std::getline(input,value);preserved=value=="original partial file";
            }
            require(preserved,"prior partial data preserved outside published snapshots");
        }
    } else if(scenario=="partial_failure") {
        require(counts["cdn/weights?signature=synthetic"]==3,"bounded failed retries");
        std::ifstream ref(repo_cache/"refs/main");std::string previous;ref>>previous;
        require(previous=="old"&&is_whisper_export(repo_cache/"snapshots/old"),"old valid snapshot/ref preserved");
    } else if(scenario=="token_injection"||scenario=="https_required")require(traces.empty(),"invalid transport/auth sends no requests");
    else {
        require(!fs::exists(repo_cache/"refs/main")&&!fs::exists(repo_cache/"snapshots"/revision),"failed download never publishes");
        if(scenario=="unauthorized")require(traces.size()==1,"authentication rejection is not retried or replaced with another model");
        if(scenario=="strict_repo_ids")require(traces.empty(),"invalid repo IDs issue no requests");
        if(scenario=="invalid_auxiliary")require(traces.size()==unsafe_auxiliary.size(),"one manifest request and no file writes per unsafe auxiliary shape");
    }
    if(fs::exists(repo_cache))for(const auto& entry:fs::directory_iterator(repo_cache))
        require(!utf8(entry.path().filename()).starts_with(".native-staging-"),"failed/successful staging cleaned");
    for(const auto& line:traces)std::cout<<line<<'\n';
    if(scenario=="unicode_case_collision")std::cout<<"unicode_namespace_aliases="<<unicode_aliases<<'\n';
    if(scenario=="invalid_auxiliary")std::cout<<"unsafe_auxiliary_shapes="<<unsafe_auxiliary.size()<<'\n';
    std::cout<<scenario<<": passed; requests="<<traces.size()<<'\n';
}
} // namespace
int main(int argc,char** argv) {
    try {
        Network network;
        if(argc==4&&std::string(argv[1])=="--client") {
            download_hub_export(repo,path_utf8(argv[3]),synthetic,options(argv[2]));return 0;
        }
        if(argc!=3)return 2;
        const auto root=fs::absolute(path_utf8(argv[2]));fs::create_directories(root);
        require(model_bytes_digest("abc",false)=="ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad","SHA256 known vector");
        require(model_bytes_digest("abc",true)=="f2ba8f84ab5c1bce84a7b441cb1959cfc7093b7f","Git blob SHA1 known vector");
        run(argv[1],root,fs::absolute(path_utf8(argv[0])));return 0;
    }catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}
