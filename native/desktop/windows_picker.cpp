#include "windows_picker.hpp"
#include "cli.hpp"

#include <SDL3/SDL.h>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shobjidl.h>
#include <atomic>

#include <sstream>
#include <system_error>

namespace transcribe::desktop {
namespace {
// Own COM references without depending on MSVC's WRL headers. All output
// parameters below are queried only into an empty pointer or after release.
template<class T> class ComPtr {
    T* value_ = nullptr;
public:
    ComPtr() = default;
    explicit ComPtr(T* value) : value_(value) {}
    ~ComPtr() { if(value_) value_->Release(); }
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;
    T* Get() const { return value_; }
    T* operator->() const { return value_; }
    T** GetAddressOf() { return &value_; }
    T** ReleaseAndGetAddressOf() { if(value_)value_->Release();value_=nullptr;return &value_; }
    template<class U> HRESULT As(ComPtr<U>* result) {
        return value_->QueryInterface(IID_PPV_ARGS(result->ReleaseAndGetAddressOf()));
    }
};
constexpr DWORD use_folder_button = 100;

void check(HRESULT result, const char* message) {
    if (FAILED(result)) throw std::system_error(static_cast<int>(result), std::system_category(), message);
}

HRESULT item_path(IShellItem* item, std::filesystem::path& path) {
    PWSTR raw = nullptr;
    const auto result = item->GetDisplayName(SIGDN_FILESYSPATH, &raw);
    std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> name(raw, CoTaskMemFree);
    if (SUCCEEDED(result)) path = name.get();
    return result;
}

class FolderButton final : public IFileDialogEvents, public IFileDialogControlEvents {
    std::atomic<ULONG> references_{1};
public:
    std::filesystem::path selected;

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** output) override {
        if(!output)return E_POINTER;
        *output=nullptr;
        if(IsEqualIID(id,IID_IUnknown) || IsEqualIID(id,IID_IFileDialogEvents))
            *output=static_cast<IFileDialogEvents*>(this);
        else if(IsEqualIID(id,IID_IFileDialogControlEvents))
            *output=static_cast<IFileDialogControlEvents*>(this);
        else return E_NOINTERFACE;
        AddRef();return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const auto remaining=--references_;
        if(!remaining)delete this;
        return remaining;
    }

    HRESULT STDMETHODCALLTYPE OnButtonClicked(IFileDialogCustomize* source, DWORD control) override {
        if (control != use_folder_button) return S_OK;
        try {
            ComPtr<IFileDialog> dialog;
            auto result = source->QueryInterface(IID_PPV_ARGS(dialog.GetAddressOf()));
            if (FAILED(result)) return result;
            ComPtr<IShellItem> item;
            SFGAOF attributes = 0;
            if (FAILED(dialog->GetCurrentSelection(item.GetAddressOf())) ||
                FAILED(item->GetAttributes(SFGAO_FOLDER | SFGAO_FILESYSTEM, &attributes)) ||
                attributes != (SFGAO_FOLDER | SFGAO_FILESYSTEM)) {
                result = dialog->GetFolder(item.ReleaseAndGetAddressOf());
                if (FAILED(result)) return result;
            }
            result = item_path(item.Get(), selected);
            return SUCCEEDED(result) ? dialog->Close(S_OK) : result;
        } catch (...) {
            return E_FAIL;
        }
    }

    HRESULT STDMETHODCALLTYPE OnFileOk(IFileDialog*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnFolderChanging(IFileDialog*, IShellItem*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnFolderChange(IFileDialog*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnSelectionChange(IFileDialog*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnShareViolation(IFileDialog*, IShellItem*, FDE_SHAREVIOLATION_RESPONSE* response) override {
        *response = FDESVR_DEFAULT;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnTypeChange(IFileDialog*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnOverwrite(IFileDialog*, IShellItem*, FDE_OVERWRITE_RESPONSE* response) override {
        *response = FDEOR_DEFAULT;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnItemSelected(IFileDialogCustomize*, DWORD, DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnCheckButtonToggled(IFileDialogCustomize*, DWORD, BOOL) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnControlActivating(IFileDialogCustomize*, DWORD) override { return S_OK; }
};
} // namespace

std::filesystem::path choose_windows_media(SDL_Window* window, const std::filesystem::path& directory) {
    struct ComApartment {
        ComApartment() { check(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED), "Initialize Windows file picker"); }
        ~ComApartment() { CoUninitialize(); }
    } apartment;
    ComPtr<IFileOpenDialog> dialog;
    check(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                           IID_PPV_ARGS(dialog.GetAddressOf())), "Open Windows file picker");
    FILEOPENDIALOGOPTIONS options{};
    check(dialog->GetOptions(&options), "Read file picker options");
    check(dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST),
          "Set file picker options");
    check(dialog->SetTitle(L"Choose a media file or folder"), "Set file picker title");
    std::wstring pattern;
    std::istringstream extensions{std::string(media_extensions)};
    for (std::string extension; std::getline(extensions, extension, ';');) {
        if (!pattern.empty()) pattern += L';';
        pattern += L"*.";
        pattern.append(extension.begin(), extension.end());
    }
    const COMDLG_FILTERSPEC filter{L"Audio and video files", pattern.c_str()};
    check(dialog->SetFileTypes(1, &filter), "Set media file filter");
    if (!directory.empty()) {
        ComPtr<IShellItem> folder;
        if (SUCCEEDED(SHCreateItemFromParsingName(directory.c_str(), nullptr, IID_PPV_ARGS(folder.GetAddressOf()))))
            dialog->SetFolder(folder.Get());
    }
    ComPtr<IFileDialogCustomize> controls;
    check(dialog.As(&controls), "Customize Windows file picker");
    check(controls->AddPushButton(use_folder_button, L"Use folder"), "Add folder selection");
    const ComPtr<FolderButton> events(new FolderButton());
    DWORD cookie{};
    check(dialog->Advise(events.Get(), &cookie), "Connect file picker events");
    const auto owner = static_cast<HWND>(SDL_GetPointerProperty(
        SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
    const auto result = dialog->Show(owner);
    dialog->Unadvise(cookie);
    if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return {};
    check(result, "Choose media");
    if (!events->selected.empty()) return std::move(events->selected);
    ComPtr<IShellItem> item;
    check(dialog->GetResult(item.GetAddressOf()), "Read selected file");
    std::filesystem::path path;
    check(item_path(item.Get(), path), "Read selected file path");
    return path;
}
} // namespace transcribe::desktop
