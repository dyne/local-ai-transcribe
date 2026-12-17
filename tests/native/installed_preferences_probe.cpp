// CI-only observer. Query the same OS base API as pinned SDL3; create no app
// preference directory and link no application, inference or SDL dependency.
#include <iostream>
#include <string>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>
int main() {
    wchar_t path[MAX_PATH]{};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_APPDATA | CSIDL_FLAG_CREATE, nullptr, 0, path))) return 2;
    const int size = WideCharToMultiByte(CP_UTF8, 0, path, -1, nullptr, 0, nullptr, nullptr);
    if (size <= 1) return 3;
    std::string utf8(static_cast<std::size_t>(size), '\0');
    if (WideCharToMultiByte(CP_UTF8, 0, path, -1, utf8.data(), size, nullptr, nullptr) != size) return 4;
    utf8.pop_back();
    std::cout << utf8 << '\n';
}
#elif defined(__APPLE__)
#import <Foundation/Foundation.h>
int main() {
    @autoreleasepool {
        NSArray* paths = NSSearchPathForDirectoriesInDomains(NSApplicationSupportDirectory, NSUserDomainMask, YES);
        if ([paths count] == 0) return 2;
        const char* path = [[paths objectAtIndex:0] fileSystemRepresentation];
        if (!path || !*path) return 3;
        std::cout << path << '\n';
    }
}
#else
#error This observer is for Windows and macOS native CI only.
#endif
