#pragma once
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <system_error>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace filesystem_fixture {
inline void symlink(const std::filesystem::path& target,const std::filesystem::path& link,
                    bool directory,std::error_code& error) {
#ifdef _WIN32
    const auto native_link=std::filesystem::path(link).make_preferred();
    const auto native_target=std::filesystem::path(target).make_preferred();
    if(CreateSymbolicLinkW(native_link.c_str(),native_target.c_str(),(directory?SYMBOLIC_LINK_FLAG_DIRECTORY:0)|SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE))error.clear();
    else error=std::error_code(static_cast<int>(GetLastError()),std::system_category());
#else
    if(directory)std::filesystem::create_directory_symlink(target,link,error);
    else std::filesystem::create_symlink(target,link,error);
#endif
}
inline void symlink(const std::filesystem::path& target,const std::filesystem::path& link,bool directory=false) {
    std::error_code error;symlink(target,link,directory,error);
    if(error)throw std::filesystem::filesystem_error("Cannot create fixture symlink",target,link,error);
}
inline void modified(const std::filesystem::path& path,std::chrono::system_clock::time_point when) {
#ifdef _WIN32
    // CRT utime cannot open Windows directories. Set their real native mtime
    // rather than changing the cache-order fixture's observable contract.
    const auto handle=CreateFileW(path.c_str(),FILE_WRITE_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
        nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS,nullptr);
    if(handle==INVALID_HANDLE_VALUE)throw std::system_error(static_cast<int>(GetLastError()),std::system_category(),"Open fixture timestamp");
    const auto ticks=std::chrono::duration_cast<std::chrono::duration<std::int64_t,std::ratio<1,10000000>>>(when.time_since_epoch()).count()+116444736000000000LL;
    const FILETIME time{static_cast<DWORD>(ticks),static_cast<DWORD>(static_cast<std::uint64_t>(ticks)>>32)};
    const auto result=SetFileTime(handle,nullptr,nullptr,&time);const auto error=GetLastError();CloseHandle(handle);
    if(!result)throw std::system_error(static_cast<int>(error),std::system_category(),"Set fixture timestamp");
#else
    std::filesystem::last_write_time(path,std::filesystem::file_time_type::clock::from_sys(when));
#endif
}
} // namespace filesystem_fixture
