#pragma once
#include <filesystem>
#include <string>
#include <system_error>
#if defined(_WIN32) && defined(__MINGW32__)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <vector>
#endif

namespace transcribe {
// MinGW libstdc++16 implements lstat as stat and cannot resolve Windows
// reparse points. Keep link boundaries and canonical identity in native APIs.
inline std::filesystem::file_status filesystem_symlink_status(
    const std::filesystem::path& path, std::error_code& error) noexcept {
#if defined(_WIN32) && defined(__MINGW32__)
    const auto attributes=GetFileAttributesW(path.c_str());
    if(attributes==INVALID_FILE_ATTRIBUTES) {
        const auto code=GetLastError();
        if(code==ERROR_FILE_NOT_FOUND || code==ERROR_PATH_NOT_FOUND) {
            error=std::make_error_code(std::errc::no_such_file_or_directory);
            return std::filesystem::file_status(std::filesystem::file_type::not_found);
        }
        error=std::error_code(static_cast<int>(code),std::system_category());return {};
    }
    bool link=false;
    if(attributes&FILE_ATTRIBUTE_REPARSE_POINT) {
        const auto handle=CreateFileW(path.c_str(),0,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
            nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_BACKUP_SEMANTICS,nullptr);
        if(handle==INVALID_HANDLE_VALUE){error=std::error_code(static_cast<int>(GetLastError()),std::system_category());return {};}
        FILE_ATTRIBUTE_TAG_INFO info{};
        const auto result=GetFileInformationByHandleEx(handle,FileAttributeTagInfo,&info,sizeof(info));
        const auto code=GetLastError();CloseHandle(handle);
        if(!result){error=std::error_code(static_cast<int>(code),std::system_category());return {};}
        // Name-surrogate tags include symbolic links and directory junctions.
        // Data-only reparse tags remain ordinary files/directories.
        link=IsReparseTagNameSurrogate(info.ReparseTag);
    }
    error.clear();
    const auto type=link?std::filesystem::file_type::symlink:(attributes&FILE_ATTRIBUTE_DIRECTORY)?
        std::filesystem::file_type::directory:std::filesystem::file_type::regular;
    return std::filesystem::file_status(type);
#else
    return std::filesystem::symlink_status(path,error);
#endif
}
inline std::filesystem::file_status filesystem_symlink_status(const std::filesystem::path& path) {
#if defined(_WIN32) && defined(__MINGW32__)
    std::error_code error;const auto status=filesystem_symlink_status(path,error);
    if(status.type()==std::filesystem::file_type::none)
        throw std::filesystem::filesystem_error("Cannot inspect link status",path,error);
    return status;
#else
    return std::filesystem::symlink_status(path);
#endif
}
inline bool filesystem_is_symlink(const std::filesystem::path& path) {
    return std::filesystem::is_symlink(filesystem_symlink_status(path));
}
inline std::filesystem::path filesystem_canonical(const std::filesystem::path& path,std::error_code& error) {
#if defined(_WIN32) && defined(__MINGW32__)
    const auto handle=CreateFileW(path.c_str(),0,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
        nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS,nullptr);
    if(handle==INVALID_HANDLE_VALUE){error=std::error_code(static_cast<int>(GetLastError()),std::system_category());return {};}
    struct Close { HANDLE value;~Close(){CloseHandle(value);} } close{handle};
    DWORD size=GetFinalPathNameByHandleW(handle,nullptr,0,FILE_NAME_NORMALIZED|VOLUME_NAME_DOS);
    for(int attempt=0;attempt<3 && size && size<=32768;++attempt) {
        std::vector<wchar_t> buffer(size+1);
        const auto length=GetFinalPathNameByHandleW(handle,buffer.data(),static_cast<DWORD>(buffer.size()),FILE_NAME_NORMALIZED|VOLUME_NAME_DOS);
        if(!length){error=std::error_code(static_cast<int>(GetLastError()),std::system_category());return {};}
        if(length>=buffer.size()){size=length;continue;}
        std::wstring name(buffer.data(),length);
        // Retain extended syntax for long paths; ordinary paths keep the
        // same public spelling as MSVC's canonical path and diagnostics.
        if(name.starts_with(L"\\\\?\\UNC\\") && name.size()-6<MAX_PATH)name=L"\\\\"+name.substr(8);
        else if(name.starts_with(L"\\\\?\\") && name.size()>6 && name[5]==L':' && name.size()-4<MAX_PATH)name.erase(0,4);
        error.clear();return std::filesystem::path(name);
    }
    error=size?std::make_error_code(std::errc::filename_too_long):std::error_code(static_cast<int>(GetLastError()),std::system_category());
    return {};
#else
    return std::filesystem::canonical(path,error);
#endif
}
inline std::filesystem::path filesystem_canonical(const std::filesystem::path& path) {
#if defined(_WIN32) && defined(__MINGW32__)
    std::error_code error;auto result=filesystem_canonical(path,error);
    if(error)throw std::filesystem::filesystem_error("Cannot resolve canonical path",path,error);
    return result;
#else
    return std::filesystem::canonical(path);
#endif
}
inline std::filesystem::path filesystem_weakly_canonical(const std::filesystem::path& path) {
#if defined(_WIN32) && defined(__MINGW32__)
    auto prefix=std::filesystem::absolute(path);
    std::vector<std::filesystem::path> tail;
    while(!std::filesystem::exists(prefix)) {
        const auto parent=prefix.parent_path();
        if(parent==prefix)throw std::filesystem::filesystem_error("Cannot resolve existing path prefix",path,std::make_error_code(std::errc::no_such_file_or_directory));
        tail.push_back(prefix.filename());prefix=parent;
    }
    auto result=filesystem_canonical(prefix);
    for(auto item=tail.rbegin();item!=tail.rend();++item)result/=*item;
    return result.lexically_normal();
#else
    return std::filesystem::weakly_canonical(path);
#endif
}
} // namespace transcribe
