// Runs the real "switch to the TV" code against a fake TV, with made-up monitors: where the app would
// change the displays, this only prints a line. Started by switch_check.py, once per case.
//   switch_check <TV address> <HDMI port> <always | on-input>     when Windows can see the TV
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

// Keeps away from a real TV Toggle that may be running: no shared lock, no messages to its helper.
static HWND NoWindow(const wchar_t*, const wchar_t*) { return nullptr; }
static HANDLE PrivateMutex(SECURITY_ATTRIBUTES*, BOOL owned, const wchar_t*) {
    SetLastError(0);
    return CreateMutexW(nullptr, owned, nullptr);
}
#include "../src/app.h"
#define kPopupClass L"TvToggle.SwitchCheck"  // the right-click menu looks for the real name
#define FindWindowW NoWindow
#define CreateMutexW PrivateMutex
#include "../src/switcher.cpp"
#undef FindWindowW
#undef CreateMutexW

static Config settings;
static bool onlyOnInput, onTv;

std::vector<Monitor> ListMonitors() {
    std::vector<Monitor> all(1);
    all[0].id = settings.main;
    all[0].active = true;
    all[0].primary = !onTv;
    if (!onlyOnInput || IsTvOnInput(settings.address, settings.key, 3)) {
        all.resize(2);
        all[1].id = settings.tv;
        all[1].active = all[1].primary = onTv;
    }
    return all;
}
const Monitor* FindMonitor(const std::vector<Monitor>& monitors, const MonitorId& id) {
    for (auto& m : monitors)
        if (m.id.path == id.path) return &m;
    return nullptr;
}
LONG SwitchToTv(const Monitor&, const Monitor*, const std::optional<TvMode>&) {
    printf("switched\n");
    fflush(stdout);
    onTv = true;
    return ERROR_SUCCESS;
}
LONG SwitchToMain(const Monitor&, const Monitor*) { return ERROR_SUCCESS; }
bool IsOnDesktop(const MonitorId&) { return onTv; }
LONG ReadLayout(DisplayLayout&, UINT32) { return ERROR_NOT_SUPPORTED; }
std::optional<TvMode> CaptureTvMode(const DisplayLayout&, const Monitor&, const Monitor*) { return std::nullopt; }
bool Launch(const wchar_t*) { return true; }

int main(int argc, char** argv) {
    if (argc != 4) return 2;
    settings.tv = {L"tv", L"Fake TV"};
    settings.main = {L"main", L"Fake monitor"};
    settings.address.assign(argv[1], argv[1] + strlen(argv[1]));
    settings.key = L"test-key-0000";
    settings.hdmiPort = atoi(argv[2]);
    settings.backWhenOff = false;
    onlyOnInput = !strcmp(argv[3], "on-input");
    if (!SaveConfig(settings)) return 2;
    return RunSwitch(Direction::ToTv);
}
