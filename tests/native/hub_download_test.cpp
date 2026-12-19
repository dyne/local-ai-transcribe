#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif
#include "hub_download.hpp"
#include "model_digest.hpp"
#include "production_setup.hpp"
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
#include <vector>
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
struct Request { std::string path, auth, range; };
struct Reply { int status=200; std::string body; std::string location; bool partial=false; std::string range{}; };
Reply remainder(const std::string& bytes) {
    const auto offset=bytes.size()/2;
    return {206,bytes.substr(offset),{},false,"bytes "+std::to_string(offset)+"-"+
        std::to_string(bytes.size()-1)+"/"+std::to_string(bytes.size())};
}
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
            const auto sent=send(client,data.data()+offset,static_cast<int>(data.size()-offset),
#ifdef MSG_NOSIGNAL
                MSG_NOSIGNAL
#else
                0
#endif
            );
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
                    if(line.starts_with("Range: ")) request.range=line.substr(7,line.size()-8);
                }
                const auto reply=handler_(request);
                std::string response="HTTP/1.1 "+std::to_string(reply.status)+" fixture\r\nContent-Length: "+
                    std::to_string(reply.body.size())+"\r\nConnection: close\r\n";
                if(!reply.location.empty()) response+="Location: "+reply.location+"\r\n";
                if(!reply.range.empty()) response+="Content-Range: "+reply.range+"\r\n";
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
int child(const fs::path& executable,const std::string& endpoint,const fs::path& cache, bool ggml=false) {
    static std::atomic<unsigned> sequence{};
    const auto diagnostic=cache.parent_path()/("ggml-child-"+std::to_string(sequence.fetch_add(1))+".log");
    const auto report=[&](int result) {
        if(ggml && result!=0) {
            std::ifstream input(diagnostic,std::ios::binary);
            std::string bytes(4096,'\0');input.read(bytes.data(),static_cast<std::streamsize>(bytes.size()));
            bytes.resize(static_cast<std::size_t>(input.gcount()));
            static std::mutex diagnostic_mutex;std::lock_guard guard(diagnostic_mutex);
            std::cerr<<"GGML child exit="<<result<<"; diagnostic="<<utf8(diagnostic)<<"\n"<<bytes<<'\n';
        }
        return result;
    };
#ifdef _WIN32
    const auto endpoint_path=path_utf8(endpoint);
    auto command=L"\""+executable.wstring()+(ggml ? L"\" --ggml-client \"" : L"\" --client \"")+endpoint_path.wstring()+L"\" \""+cache.wstring()+L"\"";
    if(ggml) command+=L" \""+diagnostic.wstring()+L"\"";
    STARTUPINFOW startup{};startup.cb=sizeof(startup);PROCESS_INFORMATION process{};
    require(CreateProcessW(nullptr,command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&startup,&process),"spawn native client");
    const auto waited=WaitForSingleObject(process.hProcess,30000);
    if(waited!=WAIT_OBJECT_0) { TerminateProcess(process.hProcess,1); WaitForSingleObject(process.hProcess,5000); }
    DWORD result{};GetExitCodeProcess(process.hProcess,&result);
    CloseHandle(process.hThread);CloseHandle(process.hProcess);require(waited==WAIT_OBJECT_0,"client completed within bound");return report(static_cast<int>(result));
#else
    const auto exe=executable.string(),root=cache.string(),diagnostic_arg=diagnostic.string();
    std::vector<char*> args{const_cast<char*>(exe.c_str()),const_cast<char*>(ggml ? "--ggml-client" : "--client"),const_cast<char*>(endpoint.c_str()),const_cast<char*>(root.c_str())};
    if(ggml) args.push_back(const_cast<char*>(diagnostic_arg.c_str()));
    args.push_back(nullptr);
    pid_t pid{};require(posix_spawn(&pid,exe.c_str(),nullptr,nullptr,args.data(),environ)==0,"spawn native client");
    int status{};require(waitpid(pid,&status,0)==pid,"wait native client");return report(WIFEXITED(status)?WEXITSTATUS(status):1);
#endif
}
const std::string ggml_bytes="lmgg"+std::string(262144,'g');
const GgmlModelIdentity& ggml_identity() {
    static const auto digest=model_bytes_digest(ggml_bytes,false);
    static const GgmlModelIdentity identity{"tiny","test/model",revision,"ggml-tiny.bin","F16",digest,ggml_bytes.size(),"MIT",273};
    return identity;
}
void restart_ggml(const fs::path& root,const fs::path& executable) {
    for (const std::string mode : {"resume","ignored","invalid","unsatisfiable","corrupt"}) {
        const auto cache=root/mode;
        std::atomic<unsigned> requests{};
        Server hub([&](const Request& request) {
            const auto count=++requests;
            if(count==1) return Reply{200,ggml_bytes,{},true};
            if(count==2) {
                require(request.range=="bytes="+std::to_string(ggml_bytes.size()/2)+"-","restart requested missing bytes");
                if(mode=="resume" || mode=="corrupt") return remainder(ggml_bytes);
                if(mode=="ignored") return Reply{200,ggml_bytes,{}};
                if(mode=="unsatisfiable") return Reply{416,"range rejected",{}};
                return Reply{206,ggml_bytes.substr(ggml_bytes.size()/2),{},false,"bytes 0-1/2"};
            }
            require(request.range.empty(),"bad range response must restart cleanly");
            return Reply{200,ggml_bytes,{}};
        });
        auto once=options(hub.endpoint());once.attempts=1;
        bool interrupted=false;
        try { (void)download_hub_ggml(ggml_identity(),cache,synthetic,once); }
        catch(const ModelSetupError&) {interrupted=true;}
        const auto file=cache/"models--test--model"/"snapshots"/revision/"ggml-tiny.bin";
        require(interrupted && requests==1 && !fs::exists(file),"interrupted file unavailable to inference");
        const auto directory=cache/"models--test--model"/".native-downloads";
        const auto part=fs::directory_iterator(directory)->path();
        require(fs::file_size(part)==ggml_bytes.size()/2,"saved partial length");
        if(mode=="corrupt") {
            std::fstream(part,std::ios::binary|std::ios::in|std::ios::out).put('x');
            bool rejected=false;
            try { (void)download_hub_ggml(ggml_identity(),cache,synthetic,once); }
            catch(const ModelSetupError&) {rejected=true;}
            require(rejected && !fs::exists(part) && !fs::exists(file),"corrupt prefix discarded before publication");
        }
        const auto result=child(executable,hub.endpoint(),cache,true);
        hub.check();
        require(result==0 && fs::is_empty(directory) && requests==((mode=="resume" || mode=="ignored")?2u:3u) &&
                model_file_digest(file,false)==ggml_identity().sha256,"fresh process published exact bytes");
    }
}
void run_ggml(const std::string& scenario,const fs::path& root,const fs::path& executable) {
    const auto& identity=ggml_identity();
    const auto cache=root/path_utf8("weights-\xc3\xa8-\xe6\x97\xa5\xe6\x9c\xac");
    const auto repository=cache/"models--test--model";
    const auto published=repository/"snapshots"/revision/"ggml-tiny.bin";
    std::atomic<unsigned> hub_requests{},cdn_requests{},hash_checks{};
    std::atomic<bool> recover{},cancelled{},verifying{};
    std::promise<void> entered,release; auto released=release.get_future().share();
    Server cdn([&](const Request& request) {
        const auto count=++cdn_requests;
        require(request.auth.empty(),"GGML cross-origin bearer removed");
        require(request.path=="/weights?signature=synthetic-secret","signed GGML URL retained");
        if((scenario=="ggml_lock_cancel" || scenario=="ggml_timeout") && count==1) {
            entered.set_value();
            require(released.wait_for(std::chrono::seconds(5))==std::future_status::ready,"held fixture released");
        }
        if(scenario=="ggml_network_failure" && !recover) return Reply{503,"retry",{},false};
        if(scenario=="ggml_cancel" && count==2) {
            require(!request.range.empty(),"stop kept the partially downloaded file");
            const auto offset=std::stoull(request.range.substr(6));
            return Reply{206,ggml_bytes.substr(offset),{},false,"bytes "+std::to_string(offset)+"-"+
                std::to_string(ggml_bytes.size()-1)+"/"+std::to_string(ggml_bytes.size())};
        }
        if(scenario=="ggml_retry" && count==2) {
            require(request.range=="bytes="+std::to_string(ggml_bytes.size()/2)+"-","range retained through redirect");
            return remainder(ggml_bytes);
        }
        auto bytes=ggml_bytes;
        if(scenario=="ggml_bad_hash" && !recover) bytes.back()='x';
        if(scenario=="ggml_bad_size" && !recover) bytes.resize(16);
        return Reply{200,bytes,{},(scenario=="ggml_retry" || scenario=="ggml_cancel") && count==1};
    });
    Server hub([&](const Request& request) {
        ++hub_requests;
        require(request.path=="/test/model/resolve/"+revision+"/ggml-tiny.bin","GGML exact pinned file; no API/sibling fetch");
        require(request.auth=="Bearer "+synthetic,"GGML Hub authentication");
        if(scenario=="ggml_auth_failure") return Reply{401,"rejected",{},false};
        return Reply{302,"redirect",scenario=="ggml_redirect" ? "http://example.invalid/?signature=synthetic-secret" : cdn.endpoint()+"/weights?signature=synthetic-secret",false};
    });
    auto settings=options(hub.endpoint());
    if(scenario=="ggml_timeout") {settings.transfer_timeout_seconds=1;settings.attempts=1;}
    std::string activity; bool progress=false;std::mutex events;
    unsigned starts=0,ends=0,samples=0;
    bool resumed=false;
    if(scenario=="ggml_cold" || scenario=="ggml_retry") settings.on_transfer=[&](std::optional<TransferSample> sample) {
        if(!sample){++ends;return;}
        require(sample->file=="ggml-tiny.bin" && sample->total==ggml_bytes.size(),"structured transfer identity");
        if(!sample->received)++starts;else ++samples;
        if(sample->begin && sample->received==ggml_bytes.size()/2) resumed=true;
    };
    settings.observe_activity=[&](std::string_view message) {
        std::lock_guard guard(events);
        activity+=std::string(message)+'\n';
        if(message.starts_with("Model verification")) verifying=true;
        if(message.starts_with("Model ready")) require(fs::is_regular_file(published),"ready follows atomic publication");
    };
    settings.observe_response=[&](const HubTransferEvent& e) {
        require(e.origin.find("signature")==std::string::npos && e.origin.find(synthetic)==std::string::npos,"safe response observer");
    };
    settings.observe_progress=[&](auto file,auto received,auto total) {
        require(file=="ggml-tiny.bin" && total==ggml_bytes.size(),"pinned GGML progress");
        progress|=received>0;
        if((scenario=="ggml_cancel" || scenario=="ggml_shared_cancel") && !recover && received>0) cancelled=true;
    };
    settings.check_cancelled=[&] {
        // Entry + first chunk pass; cancel before the second chunk is hashed.
        if(cancelled || (scenario=="ggml_hash_cancel" && verifying && !recover && ++hash_checks>=3))
            throw ModelSetupError("Synthetic GGML cancellation.");
    };
    const ModelEnvironment env=[&](auto key){return key=="HF_HUB_CACHE" ? utf8(cache) : std::string{};};
    GgmlResolutionOptions resolution;
    resolution.download=[&](const auto& model){return download_hub_ggml(model,cache,synthetic,settings);};
    const auto resolve=[&](bool offline=false) {
        return resolve_ggml_model({ggml_model_selector(identity),"CPU",root/"bundled",offline},env,std::span(&identity,1),resolution);
    };
    const auto clean=[&] {
        if(fs::exists(repository)) for(const auto& entry:fs::directory_iterator(repository))
            require(!utf8(entry.path().filename()).starts_with(".native-staging-"),"GGML private staging settled");
    };
    write(repository/"snapshots/old"/"sidecar.bin","old sidecar preserved");
    write(repository/"refs/main","old");
    if(scenario=="ggml_unsafe_cache") {
        fs::create_directory(root/"external");
        fs::create_directory_symlink(root/"external",repository/"snapshots"/revision);
    }
    if(scenario=="ggml_shared_setup" || scenario=="ggml_shared_cancel") {
        // Exercise the same default resolver/downloader composition as the
        // production native factory; only identity and loopback transport vary.
        const ModelEnvironment setup_env=[&](auto key){return key=="HF_TOKEN" ? synthetic : env(key);};
        const auto factory=production_setup_factory("synthetic",{},setup_env,{},settings,std::span(&identity,1));
        CliOptions request;request.runtime.base_dir=root/"bundled";
        request.runtime.model_arg=ggml_model_selector(identity);
        std::string selected,log;unsigned preparations=0;
        request.runtime.on_model_selected=[&](auto device,auto name){require(device=="CPU","shared CPU selection");selected=name;};
        bool failed=false;
        if(scenario=="ggml_shared_setup") {
            const auto media=root/"setup.wav";write(media,"synthetic setup input");
            std::istringstream input;std::ostringstream output,errors;
            const auto status=run_cli({utf8(media),"--model",ggml_model_selector(identity)},request.runtime.base_dir,
                factory,input,output,errors,false,false,false);
            failed=status==3;
            require(errors.str().find("Model fetching: ggml-tiny.bin")!=std::string::npos &&
                    errors.str().find("Model verification: tiny")!=std::string::npos &&
                    errors.str().find("Model ready: tiny")!=std::string::npos &&
                    errors.str().find(utf8(fs::canonical(published)))!=std::string::npos &&
                    errors.str().find("runtime migration is pending")!=std::string::npos,
                    "ordinary CLI exposes download lifecycle/progress and selected path before engine refusal");
            require(!fs::exists(root/"setup.srt") && output.str().empty(),"shared acquisition creates no transcript");
        } else try{(void)factory(request,[&](const auto& message){log+=message+'\n';},[&](const auto&){++preparations;});}
        catch(const ModelSetupError& e) {
            failed=true;
            if(scenario=="ggml_shared_setup") {
                require(std::string(e.what()).find("runtime migration is pending")!=std::string::npos && selected=="tiny","shared successful acquisition then engine refusal");
                require(log.find("Model fetching: ggml-tiny.bin")!=std::string::npos &&
                        log.find(utf8(fs::canonical(published)))!=std::string::npos,"shared logger receives streamed progress and selected path");
            } else require(cancelled && selected.empty() && std::string(e.what()).find("cancellation")!=std::string::npos && !fs::exists(published),"shared transfer cancellation precedes selection/refusal");
        }
        require(failed && preparations==0 && hub_requests==1 && cdn_requests==1,"shared setup never constructs an engine");
    } else if(scenario=="ggml_offline") {
        bool failed=false;try{(void)resolve(true);}catch(const ModelSetupError& e){failed=std::string(e.what()).find("Offline")!=std::string::npos;}
        require(failed && hub_requests==0 && cdn_requests==0,"offline miss never invokes network");
        write(published,ggml_bytes);
        require(resolve(true).path==fs::canonical(published) && hub_requests==0,"offline warm verified reuse");
        const auto local=root/"bundled/ggml-tiny.bin";write(local,ggml_bytes);
        require(resolve_ggml_model({std::nullopt,"CPU",local.parent_path(),true},env,std::span(&identity,1),resolution).source=="bundled","bundled precedes shared cache");
    } else if(scenario=="ggml_limits") {
        settings.transfer_timeout_seconds=0;
        bool failed=false;try{(void)resolve();}catch(const ModelSetupError& e){failed=std::string(e.what()).find("limits")!=std::string::npos;}
        require(failed && hub_requests==0,"finite positive transfer limits required before network");
    } else if(scenario=="ggml_wrong_identity") {
        resolution.download=[&](const auto&){return GgmlModelArtifact{root,"other","wrong","", "test"};};
        bool failed=false;try{(void)resolve();}catch(const ModelSetupError& e){failed=std::string(e.what()).find("identity does not match")!=std::string::npos;}
        require(failed && hub_requests==0,"wrong downloader identity cannot substitute weights");
    } else if(scenario=="ggml_unicode_child") {
        const auto result=child(executable,hub.endpoint(),cache,true);
        require(result==0,"Unicode native client exit="+std::to_string(result));
        require(resolve(true).path==fs::canonical(published) && model_file_digest(published,false)==identity.sha256,
                "child Unicode argument round-trip publishes the exact expected cache identity");
        require(hub_requests==1 && cdn_requests==1,"one fetch by Unicode native client");
        std::cout<<"unicode_child_exit="<<result<<"; verified_sha256="<<identity.sha256<<'\n';
    } else if(scenario=="ggml_concurrent") {
        auto a=std::async(std::launch::async,[&]{return child(executable,hub.endpoint(),cache,true);});
        auto b=std::async(std::launch::async,[&]{return child(executable,hub.endpoint(),cache,true);});
        const auto ar=a.get(),br=b.get();require(ar==0 && br==0,"both GGML processes settled: first="+std::to_string(ar)+", second="+std::to_string(br));
        require(hub_requests==1 && cdn_requests==1,"one fetch shared by concurrent GGML clients");
        require(resolve(true).path==fs::canonical(published) && model_file_digest(published,false)==identity.sha256,
                "both native clients share the verified published cache identity");
        std::cout<<"native_child_exits="<<ar<<','<<br<<"; verified_sha256="<<identity.sha256<<'\n';
    } else if(scenario=="ggml_lock_cancel") {
        auto first=std::async(std::launch::async,[&]{return download_hub_ggml(identity,cache,synthetic,settings);});
        try {
            require(entered.get_future().wait_for(std::chrono::seconds(2))==std::future_status::ready,"first transfer holds cache lock");
            auto waiting=settings;unsigned checks=0;
            waiting.check_cancelled=[&]{if(++checks>=3) throw ModelSetupError("Synthetic waiting cancellation.");};
            bool failed=false;try{(void)download_hub_ggml(identity,cache,synthetic,waiting);}
            catch(const ModelSetupError& e){failed=std::string(e.what()).find("waiting cancellation")!=std::string::npos;}
            require(failed && checks>=3,"cancelled while waiting for held cache lock");
        } catch(...) {release.set_value();(void)first.get();throw;}
        release.set_value();(void)first.get();
        require(hub_requests==1 && cdn_requests==1,"cancelled waiter sends no request");
    } else {
        const bool expected_failure=scenario!="ggml_cold" && scenario!="ggml_retry";
        bool failed=false;std::string failure;
        try{(void)resolve();}catch(const ModelSetupError& e){failed=true;failure=e.what();}
        require(failed==expected_failure,"GGML expected transfer outcome");
        require(failure.find(synthetic)==std::string::npos && failure.find("synthetic-secret")==std::string::npos,"GGML diagnostic redaction");
        if(failed) {
            require(!fs::exists(published),"failed/cancelled GGML bytes never published");clean();
            if(scenario=="ggml_bad_hash") require(failure.find("SHA-256 mismatch")!=std::string::npos,"observed hash mismatch");
            if(scenario=="ggml_bad_size") require(failure.find("unexpected size")!=std::string::npos,"observed length mismatch");
            if(scenario=="ggml_cancel") require(cancelled && failure.find("cancellation")!=std::string::npos,"injected active transfer cancellation observed");
            if(scenario=="ggml_hash_cancel") require(verifying && hash_checks>=3 && failure.find("cancellation")!=std::string::npos,"injected streaming-hash cancellation observed");
            if(scenario=="ggml_timeout") {
                release.set_value();
                require(failure.find("curl 28")!=std::string::npos && cdn_requests==1,"actual finite transfer timeout observed");
            }
            if(scenario=="ggml_unsafe_cache") require(failure.find("real directory")!=std::string::npos && fs::is_empty(root/"external"),"symlink publication destination rejected");
            if(scenario=="ggml_network_failure") require(cdn_requests==settings.attempts,"bounded GGML network retries");
            if(scenario=="ggml_auth_failure") require(hub_requests==1 && cdn_requests==0,"authentication failure is not retried");
            if(scenario!="ggml_auth_failure" && scenario!="ggml_redirect" && scenario!="ggml_unsafe_cache") {
                recover=true;cancelled=false;verifying=false;
                if(scenario=="ggml_cancel") {
                    bool missed=false;
                    try{(void)resolve(true);}catch(const ModelSetupError&){missed=true;}
                    require(missed && hub_requests==1,"offline mode ignored partial bytes without network");
                }
                (void)resolve();
                if(scenario=="ggml_hash_cancel") require(cdn_requests==1,"interrupted verification reused completed bytes");
            }
        } else {
            require(progress,"GGML byte progress executed");
            if(settings.on_transfer) require(starts==1 && samples && ends==1,"transfer lifecycle");
            if(scenario=="ggml_retry") {
                require(resumed && cdn_requests==2,"progress includes saved bytes");
                restart_ggml(root,executable);
            }
            require(activity.find("Model fetching")!=std::string::npos && activity.find("Model verification")!=std::string::npos && activity.find("Model ready")!=std::string::npos,"distinct GGML lifecycle activity");
            const auto before=hub_requests.load();settings.endpoint="http://127.0.0.1:1";
            (void)resolve(true);(void)resolve();require(hub_requests==before,"warm/offline reuse has no network");
        }
    }
    clean();hub.check();cdn.check();
    require(activity.find(synthetic)==std::string::npos && activity.find("synthetic-secret")==std::string::npos,"GGML lifecycle redaction");
    std::ifstream sidecar(repository/"snapshots/old/sidecar.bin");std::string preserved;std::getline(sidecar,preserved);
    require(preserved=="old sidecar preserved","old weights/sidecars remain intact");
    std::ifstream ref(repository/"refs/main");std::getline(ref,preserved);
    require(preserved=="old","pinned GGML acquisition preserves mutable legacy refs");
    std::cout<<scenario<<": passed; hub="<<hub_requests<<" cdn="<<cdn_requests<<'\n';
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
        if(scenario=="retry_partial" && count==2) {
            require(request.range=="bytes=65536-","OpenVINO resumed after restart");
            return remainder(content.at("openvino_encoder_model.bin"));
        }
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
        } else if(scenario=="retry_partial") {
            settings.attempts=1;
            bool interrupted=false;
            try { (void)download_hub_export(repo,cache,token,settings); }
            catch(const ModelSetupError&) {interrupted=true;}
            require(interrupted && !cached_whisper_export(repo,cache),"partial export never available");
            require(child(executable,hub.endpoint(),cache)==0,"OpenVINO restart in fresh process");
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
        require(counts["hub/api/models/test/model/revision/main?blobs=true"]==(scenario=="retry_partial"?2u:1u),
                "recheck revision on restart");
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
int entry(const std::vector<std::string>& argv) {
    std::ofstream child_log;
    try {
        Network network;
        if(argv.size()==5 && argv[1]=="--ggml-client") {
            child_log.open(path_utf8(argv[4]),std::ios::binary);
            require(bool(child_log),"open GGML child diagnostics");
            const auto cache=path_utf8(argv[3]);
            child_log<<"cache_utf8="<<utf8(cache)<<'\n'<<std::flush;
            const auto artifact=download_hub_ggml(ggml_identity(),cache,synthetic,options(argv[2]));
            child_log<<"verified_sha256="<<artifact.sha256<<'\n'<<std::flush;
            require(bool(child_log),"write GGML child diagnostics");return 0;
        }
        if(argv.size()==4 && argv[1]=="--client") {
            download_hub_export(repo,path_utf8(argv[3]),synthetic,options(argv[2]));return 0;
        }
        if(argv.size()!=3)return 2;
        const auto root=fs::absolute(path_utf8(argv[2]));fs::create_directories(root);
        require(model_bytes_digest("abc",false)=="ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad","SHA256 known vector");
        require(model_bytes_digest("abc",true)=="f2ba8f84ab5c1bce84a7b441cb1959cfc7093b7f","Git blob SHA1 known vector");
        if(std::string_view(argv[1]).starts_with("ggml_")) run_ggml(argv[1],root,fs::absolute(path_utf8(argv[0])));
        else run(argv[1],root,fs::absolute(path_utf8(argv[0])));
        return 0;
    }catch(const std::exception& error){if(child_log.is_open())child_log<<error.what()<<'\n';std::cerr<<error.what()<<'\n';return 1;}
}
} // namespace
#ifdef _WIN32
int wmain(int argc,wchar_t** argv) {
    std::vector<std::string> arguments;
    for(int i=0;i<argc;++i) arguments.push_back(utf8(fs::path(argv[i])));
    return entry(arguments);
}
#else
int main(int argc,char** argv) {return entry({argv,argv+argc});}
#endif
