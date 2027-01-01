// TvToggle.exe                 settings window
// TvToggle.exe --toggle        switch to the TV, or back; again while waiting = cancel
// TvToggle.exe --on | --off    switch one way only
// TvToggle.exe --background    helper that watches the TV and the controller
// TvToggle.exe --quit          close every running copy, so that the files can be replaced
// TvToggle.exe --uninstall     undo everything the settings window can turn on
// --trust / --untrust are used by the settings window, as administrator, for the right-click menu.
#include "app.h"
#include "config.h"
#include "menu_package.h"

#include <objbase.h>
#include <shellapi.h>

#include <vector>

static std::wstring ExePath() {
    std::wstring path(1024, 0);
    path.resize(GetModuleFileNameW(nullptr, path.data(), (DWORD)path.size()));
    return path;
}

bool Launch(const wchar_t* arguments) {
    std::wstring exe = ExePath(), command = L"\"" + exe + L"\" " + arguments;
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, ProgramFolder().c_str(), &si, &pi)) return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

static constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static std::wstring RunCommand() { return L"\"" + ExePath() + L"\" --background --signin"; }

bool IsHelperInstalled() {
    wchar_t value[1200];
    DWORD size = sizeof(value);
    return RegGetValueW(HKEY_CURRENT_USER, kRunKey, L"TvToggle", RRF_RT_REG_SZ, nullptr, value, &size) == ERROR_SUCCESS &&
           RunCommand() == value;
}

bool InstallHelper() {
    std::wstring command = RunCommand();
    if (RegSetKeyValueW(HKEY_CURRENT_USER, kRunKey, L"TvToggle", REG_SZ, command.c_str(),
                        (DWORD)((command.size() + 1) * sizeof(wchar_t))) != ERROR_SUCCESS)
        return false;
    if (HWND helper = FindWindowW(kHelperClass, nullptr)) return PostMessageW(helper, kMsgReload, 0, 0) != 0;
    return Launch(L"--background");
}

void RemoveHelper() {
    RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, L"TvToggle");
    // It stays for as long as the TV is in use, then exits by itself.
    if (HWND helper = FindWindowW(kHelperClass, nullptr)) PostMessageW(helper, kMsgReload, 0, 0);
}

bool IsHelperRunning() { return FindWindowW(kHelperClass, nullptr) != nullptr; }

// Asks all our windows to close and waits a few seconds for the programs behind them to end.
static void QuitAll() {
    std::vector<HANDLE> ending;
    for (const wchar_t* name : {kHelperClass, kSettingsClass, kPopupClass}) {
        HWND w = FindWindowW(name, nullptr);
        if (!w) continue;
        DWORD id = 0;
        GetWindowThreadProcessId(w, &id);
        if (HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, id)) ending.push_back(process);
        PostMessageW(w, name == kHelperClass ? kMsgQuit : name == kPopupClass ? kMsgCancel : WM_CLOSE, 0, 0);
    }
    if (!ending.empty()) WaitForMultipleObjects((DWORD)ending.size(), ending.data(), TRUE, 8000);
    for (HANDLE h : ending) CloseHandle(h);
}

// Run by the uninstaller. Leaves another copy's menu entry or helper alone.
static int Uninstall() {
    if (IsHelperInstalled()) RemoveHelper();
    QuitAll();
    (void)CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (GetMenuState() != MenuState::Present) return 0;
    std::wstring problem = RemoveMenu(nullptr);
    if (!problem.empty()) MessageBoxW(nullptr, (L"Desktop right-click menu: " + problem).c_str(), kAppName, MB_OK | MB_ICONWARNING);
    return problem.empty() ? 0 : 1;
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    int count = 0;
    PWSTR* args = CommandLineToArgvW(GetCommandLineW(), &count);
    auto has = [&](const wchar_t* name) {
        for (int i = 1; i < count; ++i)
            if (_wcsicmp(args[i], name) == 0) return true;
        return false;
    };
    if (has(L"--toggle")) return RunSwitch(Direction::Toggle);
    if (has(L"--on")) return RunSwitch(Direction::ToTv);
    if (has(L"--off")) return RunSwitch(Direction::ToMain);
    if (has(L"--background")) return RunHelper(has(L"--signin"));
    if (has(L"--trust")) return TrustCertificate(true);
    if (has(L"--untrust")) return TrustCertificate(false);
    if (has(L"--quit")) return QuitAll(), 0;
    if (has(L"--uninstall")) return Uninstall();
    return RunSettings();
}
