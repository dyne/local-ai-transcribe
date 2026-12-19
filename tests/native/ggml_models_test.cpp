#include "ggml_models.hpp"
#include "model_digest.hpp"
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace {
namespace fs=std::filesystem;
using namespace transcribe;
void require(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
void write(const fs::path& path, std::string_view bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path,std::ios::binary); out.write(bytes.data(),static_cast<std::streamsize>(bytes.size()));
    require(bool(out),"fixture write failed");
}
std::string text(const fs::path& p) { auto s=p.u8string(); return {s.begin(),s.end()}; }
void run(std::string_view name, const fs::path& root) {
    const std::string large="lmggsynthetic-large", tiny="lmggtiny";
    const auto large_hash=model_bytes_digest(large,false), tiny_hash=model_bytes_digest(tiny,false);
    const std::array manifest{
        GgmlModelIdentity{"large-v3-turbo","fixture/models","0123456789012345678901234567890123456789",
            "ggml-large-v3-turbo.bin","F16",large_hash,large.size(),"MIT",3000},
        GgmlModelIdentity{"tiny","fixture/models","0123456789012345678901234567890123456789",
            "ggml-tiny.bin","F16",tiny_hash,tiny.size(),"MIT",273}};
    ModelRequest request{std::nullopt,"CPU",root/"bundled",true};
    const ModelEnvironment env=[&](std::string_view key) {return key=="HF_HUB_CACHE" ? text(root/"hub") : std::string{};};
    const auto snapshot=root/"hub/models--fixture--models/snapshots"/manifest[0].revision;
    const auto cached=snapshot/manifest[0].filename;
    const auto resolve=[&] {return resolve_ggml_model(request,env,manifest);};
    const auto fails=[&](std::string_view expected) {
        try { (void)resolve(); } catch (const ModelSetupError& error) {
            require(std::string_view(error.what()).find(expected)!=std::string_view::npos,error.what());
            return std::string(error.what());
        }
        throw std::runtime_error("expected ModelSetupError");
    };
    if (name=="manifest") {
        const auto actual=ggml_model_manifest();
        require(actual.size()==2,"manifest tiers");
        require(actual[0].name=="large-v3-turbo" && actual[1].name=="tiny","multilingual tiers");
        for (const auto& m:actual) {
            require(m.revision.size()==40 && m.sha256.size()==64 && m.bytes>0,"immutable identities");
            require(m.license=="MIT" && m.quantization=="F16" && m.estimated_memory_mib>0,"license/resources");
        }
        require(actual[0].sha256=="1fc70f774d38eb169993ac391eea357ef47c88757ef72ee5943879b7e8e2bc69" &&
            actual[1].sha256=="be07e048e1e599ad46341c8d2a135645097a538221678b7acdd1b1919c6e1b21","verified upstream LFS digests");
        request.selected_device="GPU";
        request.offline=false;
        GgmlResolutionOptions limited;
        limited.free_gpu_bytes=512*1024*1024;
        limited.download=[&](const auto& model) {
            require(model.name=="tiny","limited GPU should fetch Tiny on cold start");
            const auto path=snapshot/model.filename;
            write(path,tiny);
            return GgmlModelArtifact{path,"tiny",ggml_model_selector(model),tiny_hash,"fixture"};
        };
        require(resolve_ggml_model(request,env,manifest,limited).name=="tiny","fit cold GPU");
        write(cached,large);
        request.model_arg=ggml_model_selector(manifest.front());
        require(resolve_ggml_model(request,env,manifest,limited).name=="large-v3-turbo","explicit GPU selection preserved");
    } else if (name=="local_unicode" || name=="renamed_local") {
        const auto local=root/fs::path(u8"音声 modèle")/(name=="renamed_local" ? "renamed.bin" : "ggml-large-v3-turbo.bin");
        write(local,large); request.model_arg=text(local);
        const auto a=resolve();
        require(a.path==fs::canonical(local) && a.name=="large-v3-turbo" && a.sha256==large_hash,"explicit identity/path");
        const auto display=ggml_model_description(a);
        require(display.find("Selected model: large-v3-turbo")!=std::string::npos &&
            display.find(text(fs::canonical(local)))!=std::string::npos,"shared CLI/GUI display contract");
    } else if (name=="multiple_siblings" || name=="explicit_tiny") {
        write(cached,large); write(snapshot/manifest[1].filename,tiny);
        // A misleading refs/main and unrelated sibling must never choose different weights.
        write(snapshot.parent_path().parent_path()/"refs/main","other");
        write(snapshot/"ggml-tiny.en.bin","unrelated");
        if (name=="explicit_tiny") request.model_arg=ggml_model_selector(manifest[1]);
        const auto a=resolve();
        require(a.name==(name=="explicit_tiny" ? "tiny" : "large-v3-turbo"),"no sibling substitution");
        require(a.path==fs::canonical(snapshot/(name=="explicit_tiny" ? manifest[1].filename : manifest[0].filename)),"exact snapshot file");
        if (name=="multiple_siblings") {
            request.model_arg="fixture/models"; fails("ambiguous");
        }
    } else if (name=="bundled_priority" || name=="corrupt_bundled") {
        write(request.base_dir/manifest[0].filename,name=="corrupt_bundled" ? "not-ggml" : large);
        write(cached,large);
        if(name=="corrupt_bundled") fails("header");
        else for(const auto device:{"CPU","GPU","NPU"}) {
            request.selected_device=device;
            require(resolve().source=="bundled" && resolve().name=="large-v3-turbo","device-independent bundled default");
        }
    } else if (name=="directory_ambiguous") {
        write(cached,large); write(snapshot/manifest[1].filename,tiny);
        request.model_arg=text(snapshot); fails("explicit GGML file");
    } else if (name=="corrupt_header" || name=="invalid_checksum" || name=="wrong_size") {
        auto bytes=large;
        if(name=="corrupt_header") bytes[0]='X';
        if(name=="invalid_checksum") bytes.back()='X';
        if(name=="wrong_size") bytes+='x';
        write(cached,bytes);
        // A valid bundled alternative cannot rescue the selected corrupt cache.
        write(snapshot/manifest[1].filename,tiny);
        fails(name=="corrupt_header" ? "header" : name=="invalid_checksum" ? "SHA-256" : "size");
    } else if (name=="missing_file") {
        request.model_arg=text(root/"absent.bin"); fails("not found");
    } else if (name=="legacy_ir") {
        const auto ir=root/"old-ir";
        write(ir/"openvino_encoder_model.xml","synthetic IR"); request.model_arg=text(ir);
        const auto error=fails("legacy OpenVINO IR");
        require(fs::exists(ir/"openvino_encoder_model.xml"),"legacy cache preserved");
        require(error.find(ggml_model_selector(manifest[0]))!=std::string::npos,"precise migration choice");
        request.model_arg=text(ir/"openvino_encoder_model.xml"); fails("legacy OpenVINO IR");
        request.model_arg.reset();
        request.offline=false;
        const auto old=root/"hub/models--OpenVINO--whisper-tiny-fp16-ov/snapshots/old";
        for(const auto file:required_whisper_files)write(old/file,"synthetic");
        bool offered=false;
        GgmlResolutionOptions options;
        options.choose_model=[&](const ModelOffer& offer)->ModelChoice {
            offered=offer.cached.empty() && offer.recommended=="large-v3-turbo" && offer.bytes==large.size();
            throw std::runtime_error("cancelled");
        };
        options.download=[](const auto&)->GgmlModelArtifact {throw std::runtime_error("unexpected network");};
        try { (void)resolve_ggml_model(request,env,manifest,options);throw std::runtime_error("missing prompt"); }
        catch(const std::runtime_error& e) {require(offered && std::string_view(e.what())=="cancelled","legacy offer before download");}
        require(is_whisper_export(old),"legacy cache changed");
    } else if (name=="legacy_id") {
        request.model_arg="OpenVINO/whisper-tiny-fp16-ov"; fails("legacy OpenVINO IR");
        request.model_arg="OpenVINO\\whisper-tiny-fp16-ov"; fails("legacy OpenVINO IR");
    } else if (name=="offline_miss") {
        // Arbitrary folders and unrelated files are not previous Hub revisions.
        write(snapshot.parent_path()/"other"/manifest[0].filename,large);
        fails("Offline GGML cache miss");
        request.offline=false;
        const ModelEnvironment offline_env=[&](auto key) {return key=="HF_HUB_OFFLINE" ? std::string("1") : env(key);};
        try { (void)resolve_ggml_model(request,offline_env,manifest); throw std::runtime_error("offline env ignored"); }
        catch(const ModelSetupError& e) {require(std::string_view(e.what()).find("Offline")!=std::string_view::npos,"environment offline");}
        const auto previous=snapshot.parent_path()/std::string(40,'a');
        const auto previous_large=previous/manifest[0].filename;
        request.offline=true;
        write(previous_large,large);
        require(resolve().path==fs::canonical(previous_large),"verified older snapshot missed");
        request.model_arg=ggml_model_selector(manifest[0]);
        fails("Offline GGML cache miss");
        request.model_arg.reset();
        write(previous_large,"lmggsynthetic-LARGE");
        fails("Offline GGML cache miss");
        const auto blob=snapshot.parent_path().parent_path()/"blobs"/tiny_hash;
        write(blob,tiny);
        unsigned offers=0,downloads=0;
        ModelChoice answer=ModelChoice::use_cached;
        GgmlResolutionOptions options;
        options.choose_model=[&](const ModelOffer& offer) {
            require(offer.cached=="tiny" && offer.recommended=="large-v3-turbo" && offer.bytes==large.size(),"wrong model offer");
            ++offers;return answer;
        };
        options.download=[&](const auto& selected) {
            require(selected.name=="large-v3-turbo","only recommended download allowed");
            ++downloads;write(cached,large);
            return GgmlModelArtifact{cached,"large-v3-turbo",ggml_model_selector(selected),large_hash,"fixture"};
        };
        const auto desktop=[&] {return resolve_ggml_model(request,env,manifest,options);};
        require(desktop().path==fs::canonical(blob) && !offers && !downloads,"offline verified fallback");
        request.offline=false;
        require(desktop().name=="tiny" && offers==1 && !downloads,"reuse declined download");
        answer=ModelChoice::download;
        require(desktop().name=="large-v3-turbo" && offers==2 && downloads==1,"approved model download");
        require(desktop().name=="large-v3-turbo" && offers==2 && downloads==1,"warm default prompted again");
    } else if (name=="unsafe_selector") {
        for(const auto arg:{"fixture/models@../../other/ggml-tiny.bin","fixture/models@main/ggml-tiny.bin","fixture/models@0123456789012345678901234567890123456789/ggml-tiny.en.bin"}) {
            request.model_arg=arg; fails("unsupported/ambiguous");
        }
    } else if (name=="credential_safe") {
        for(const auto arg:{"https://user:secret@example.invalid/model?token=secret","fixture/models?token=secret"}) {
            request.model_arg=arg;
            const auto error=fails(arg[0]=='h' ? "URLs" : "unsupported/ambiguous");
            require(error.find("secret")==std::string::npos && error.find("example.invalid")==std::string::npos,"credential-safe diagnostic");
        }
    } else if (name=="broken_link" || name=="blob_link" || name=="escaped_link") {
        fs::create_directories(snapshot);
        const auto target=name=="escaped_link" ? root/"external.bin" : snapshot.parent_path().parent_path()/"blobs"/"fixture";
        if(name!="broken_link") write(target,large);
        fs::create_symlink(fs::relative(target,snapshot),cached);
        if(name=="blob_link") require(resolve().path==fs::canonical(target),"Hub blob symlink");
        else fails(name=="broken_link" ? "absent" : "escapes");
    } else throw std::runtime_error("unknown case");
}
} // namespace
int main(int argc,char** argv) {
    try { if(argc!=3) throw std::runtime_error("case and work required"); run(argv[1],fs::path(argv[2])); }
    catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
    return 0;
}
