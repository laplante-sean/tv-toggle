// Runs the real background helper, but prints the command it would start instead of starting it.
// Started by helper_check.py, once per case.
//   helper_check <TV address> <seconds> <on-desktop | not-connected> [--signin] [--keep] [--hold]
// The "TV" is either one of this PC's monitors other than the main one, or one that doesn't exist.
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "../src/app.h"

// Keeps away from a real helper that may be running: its own window class and lock.
static HANDLE PrivateMutex(SECURITY_ATTRIBUTES*, BOOL owned, const wchar_t*) {
    SetLastError(0);
    return CreateMutexW(nullptr, owned, nullptr);
}
#define kHelperClass L"TvToggle.HelperCheck"
#define CreateMutexW PrivateMutex
#include "../src/helper.cpp"
#undef CreateMutexW

static std::function<void()> held;
void ControllerListener::Start(uint32_t, std::function<void()> onHeld) { held = std::move(onHeld); }
void ControllerListener::Stop() {}
void ControllerListener::Rescan() {}

bool Launch(const wchar_t* arguments) {
    printf("%ls\n", arguments);
    fflush(stdout);
    return true;
}
bool IsHelperInstalled() { return true; }

int main(int argc, char** argv) {
    if (argc < 4) return 2;
    bool signIn = false, hold = false;
    Config c;
    c.backWhenOff = true;
    for (int i = 4; i < argc; ++i) {
        if (!strcmp(argv[i], "--signin")) signIn = true;
        if (!strcmp(argv[i], "--keep")) c.backWhenOff = false;
        if (!strcmp(argv[i], "--hold")) hold = true;
    }
    c.address.assign(argv[1], argv[1] + strlen(argv[1]));
    c.tv = {L"\\\\?\\DISPLAY#XXX0000#0&0&0&UID999#{0}", L"Made-up TV"};
    auto monitors = ListMonitors();
    for (auto& m : monitors) {
        if (m.primary) c.main = m.id;
        else if (m.active && !strcmp(argv[3], "on-desktop")) c.tv = m.id;
    }
    if (!SaveConfig(c)) return 2;

    std::thread([hold, ms = atoi(argv[2]) * 1000] {
        Sleep(1500);
        if (hold && held) held();
        Sleep(ms - 1500);
        PostMessageW(window, kMsgQuit, 0, 0);
    }).detach();
    return RunHelper(signIn);
}
