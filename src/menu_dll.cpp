// TvToggleMenu.dll: the "Switch to TV" entry in the Windows 11 desktop right-click menu.
// Windows loads this into a separate host process, never into Explorer itself.
#include <windows.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <wrl/implements.h>
#include <wrl/module.h>

#include "app.h"
#include "config.h"

using namespace Microsoft::WRL;

// Also listed in package/AppxManifest.xml.
class __declspec(uuid("B5A3C1F2-6D0E-4C57-9F0B-2E7B1D84A6C9")) ToggleCommand
    : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IExplorerCommand, IObjectWithSite> {
public:
    IFACEMETHODIMP GetTitle(IShellItemArray*, LPWSTR* title) override {
        const wchar_t* text = IsOnDesktop(LoadTvId()) ? L"Switch back from TV"
                              : IsWaitingForTv()      ? L"Cancel switching to TV"
                                                      : L"Switch to TV";
        return SHStrDupW(text, title);
    }
    IFACEMETHODIMP GetIcon(IShellItemArray*, LPWSTR* icon) override {
        return SHStrDupW((ProgramFolder() + L"\\TvToggle.exe,-" + std::to_wstring(IDI_APP)).c_str(), icon);
    }
    IFACEMETHODIMP GetToolTip(IShellItemArray*, LPWSTR* tip) override {
        *tip = nullptr;
        return E_NOTIMPL;
    }
    IFACEMETHODIMP GetCanonicalName(GUID* name) override {
        *name = __uuidof(ToggleCommand);
        return S_OK;
    }
    IFACEMETHODIMP GetState(IShellItemArray* items, BOOL, EXPCMDSTATE* state) override {
        *state = IsInsideFolder(items) ? ECS_HIDDEN : ECS_ENABLED;
        return S_OK;
    }
    IFACEMETHODIMP GetFlags(EXPCMDFLAGS* flags) override {
        *flags = ECF_DEFAULT;
        return S_OK;
    }
    IFACEMETHODIMP EnumSubCommands(IEnumExplorerCommand** commands) override {
        *commands = nullptr;
        return E_NOTIMPL;
    }
    IFACEMETHODIMP Invoke(IShellItemArray*, IBindCtx*) override {
        std::wstring exe = ProgramFolder() + L"\\TvToggle.exe", command = L"\"" + exe + L"\" --toggle";

        // Start it as an ordinary program rather than as part of the menu's package, so that it sees
        // the same registry and files as when it is started by double-click.
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        std::vector<BYTE> buffer(size);
        auto* attributes = (LPPROC_THREAD_ATTRIBUTE_LIST)buffer.data();
        if (!InitializeProcThreadAttributeList(attributes, 1, 0, &size)) return HRESULT_FROM_WIN32(GetLastError());
        DWORD policy = PROCESS_CREATION_DESKTOP_APP_BREAKAWAY_ENABLE_PROCESS_TREE;
        UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_DESKTOP_APP_POLICY, &policy, sizeof(policy), nullptr, nullptr);

        STARTUPINFOEXW si{};
        si.StartupInfo.cb = sizeof(si);
        si.lpAttributeList = attributes;
        PROCESS_INFORMATION pi{};
        BOOL ok = CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, EXTENDED_STARTUPINFO_PRESENT, nullptr,
                                 ProgramFolder().c_str(), &si.StartupInfo, &pi);
        HRESULT hr = ok ? S_OK : HRESULT_FROM_WIN32(GetLastError());
        DeleteProcThreadAttributeList(attributes);
        if (ok) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
        return hr;
    }

    IFACEMETHODIMP SetSite(IUnknown* site) override {
        site_ = site;
        return S_OK;
    }
    IFACEMETHODIMP GetSite(REFIID iid, void** out) override {
        *out = nullptr;
        return site_ ? site_.CopyTo(iid, out) : E_FAIL;
    }

private:
    // The popup alone proves nothing: it also stays open to show that a switch failed.
    static bool IsWaitingForTv() {
        HWND popup = FindWindowW(kPopupClass, nullptr);
        if (!popup || !IsWindowVisible(popup)) return false;
        HANDLE m = OpenMutexW(SYNCHRONIZE, FALSE, kSwitchMutex);
        if (m) CloseHandle(m);
        return m != nullptr;
    }

    static bool IsDesktop(PCWSTR path) {
        bool same = false;
        for (auto& id : {FOLDERID_Desktop, FOLDERID_PublicDesktop}) {
            PWSTR desktop = nullptr;
            if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &desktop)) && !_wcsicmp(path, desktop)) same = true;
            CoTaskMemFree(desktop);
        }
        return same;
    }

    // The registration covers the empty space of every folder, the desktop included. This keeps the
    // entry to the desktop. When in doubt it stays visible.
    bool IsInsideFolder(IShellItemArray* items) {
        ComPtr<IShellItem> folder;
        if (items) items->GetItemAt(0, &folder);
        if (!folder && site_) {
            ComPtr<IServiceProvider> services;
            ComPtr<IFolderView> view;
            if (SUCCEEDED(site_.As(&services)) && SUCCEEDED(services->QueryService(SID_SFolderView, IID_PPV_ARGS(&view))))
                view->GetFolder(IID_PPV_ARGS(&folder));
        }
        if (!folder) return false;
        PWSTR path = nullptr;
        if (FAILED(folder->GetDisplayName(SIGDN_FILESYSPATH, &path))) return false;
        bool inside = !IsDesktop(path);
        CoTaskMemFree(path);
        return inside;
    }

    ComPtr<IUnknown> site_;
};

CoCreatableClass(ToggleCommand);
CoCreatableClassWrlCreatorMapInclude(ToggleCommand);

STDAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void** out) {
    return Module<InProc>::GetModule().GetClassObject(clsid, iid, out);
}
STDAPI DllCanUnloadNow() { return Module<InProc>::GetModule().Terminate() ? S_OK : S_FALSE; }

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) DisableThreadLibraryCalls(module);
    return TRUE;
}
