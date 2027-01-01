// Loads TvToggleMenu.dll the way Windows does and asks it what Explorer would ask. Doesn't run it.
//   menu_check <path to TvToggleMenu.dll>
#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <cstdio>

using Microsoft::WRL::ComPtr;
static const CLSID kCommand = {0xB5A3C1F2, 0x6D0E, 0x4C57, {0x9F, 0x0B, 0x2E, 0x7B, 0x1D, 0x84, 0xA6, 0xC9}};

static ComPtr<IShellItemArray> Folder(const KNOWNFOLDERID& id) {
    ComPtr<IShellItem> item;
    ComPtr<IShellItemArray> items;
    SHGetKnownFolderItem(id, KF_FLAG_DEFAULT, nullptr, IID_PPV_ARGS(&item));
    if (item) SHCreateShellItemArrayFromShellItem(item.Get(), IID_PPV_ARGS(&items));
    return items;
}

int wmain(int, wchar_t** argv) {
    (void)CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    HMODULE dll = LoadLibraryW(argv[1]);
    if (!dll) return printf("FAIL  can't load the DLL (%lu)\n", GetLastError()), 1;
    auto get = (HRESULT(WINAPI*)(REFCLSID, REFIID, void**))(void*)GetProcAddress(dll, "DllGetClassObject");
    ComPtr<IClassFactory> factory;
    ComPtr<IExplorerCommand> command;
    if (!get || FAILED(get(kCommand, IID_PPV_ARGS(&factory))) || FAILED(factory->CreateInstance(nullptr, IID_PPV_ARGS(&command))))
        return printf("FAIL  can't create the command\n"), 1;

    LARGE_INTEGER f, a, b;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&a);
    PWSTR title = nullptr, icon = nullptr;
    command->GetTitle(nullptr, &title);
    QueryPerformanceCounter(&b);
    command->GetIcon(nullptr, &icon);
    printf("title  \"%ls\"  (%.1f ms)\nicon   %ls\n", title, (b.QuadPart - a.QuadPart) * 1000.0 / f.QuadPart, icon);

    EXPCMDSTATE none = 99, desktop = 99, documents = 99;
    command->GetState(nullptr, TRUE, &none);
    command->GetState(Folder(FOLDERID_Desktop).Get(), TRUE, &desktop);
    command->GetState(Folder(FOLDERID_Documents).Get(), TRUE, &documents);
    bool ok = none == ECS_ENABLED && desktop == ECS_ENABLED && documents == ECS_HIDDEN;
    printf("state  desktop %s, inside a folder %s, unknown %s\n%s\n", desktop == ECS_ENABLED ? "shown" : "hidden",
           documents == ECS_HIDDEN ? "hidden" : "shown", none == ECS_ENABLED ? "shown" : "hidden", ok ? "PASS" : "FAIL");
    return !ok;
}
