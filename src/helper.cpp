// The background helper. It has two jobs:
//   - switch back to the main monitor when the TV is turned off
//   - switch to the TV, or back, when a Steam Controller button is held
// It never changes the displays itself; it starts the same "TvToggle --on / --off" as the menu does.
//
// When turned on in the settings it starts at sign-in and stays. Otherwise a temporary one runs only
// while the TV is in use, so that turning the TV off still works.
#include "app.h"
#include "config.h"
#include "controller.h"
#include "tv.h"

#include <dbt.h>
#include <hidsdi.h>

#include <atomic>
#include <thread>

namespace {

constexpr DWORD kPollMs = 3000;
constexpr DWORD kSilentMs = 45'000;   // a TV that stops answering may just be a network hiccup
constexpr DWORD kBlipMs = 15'000;     // a shorter loss of signal is not "turned off"
constexpr DWORD kArrivalMs = 6'000;   // joining the desktop this soon after appearing was Windows' doing

HANDLE stopEvent, wakeEvent;
std::atomic<bool> wanted;       // the current session was started by us
std::atomic<bool> reload{true};
HWND window;

bool IsSwitching() {
    HANDLE m = OpenMutexW(SYNCHRONIZE, FALSE, kSwitchMutex);
    if (m) CloseHandle(m);
    return m != nullptr;
}

void Watch(bool signIn) {
    Config c;
    ControllerListener controller;
    bool installed = false;
    bool first = true, wasOnDesktop = false, wasVisible = false;
    bool seenOn = signIn;  // after a restart the TV may already be off while still on the desktop
    int standby = 0;
    ULONGLONG silentSince = 0, lostAt = 0, appearedAt = 0, backOffUntil = 0;
    DWORD timeout = 0;

    while (true) {
        HANDLE events[] = {stopEvent, wakeEvent};
        DWORD r = WaitForMultipleObjects(2, events, FALSE, timeout);
        if (r == WAIT_OBJECT_0) return;
        if (r == WAIT_OBJECT_0 + 1 && WaitForSingleObject(stopEvent, 500) == WAIT_OBJECT_0) return;  // let it settle

        if (reload.exchange(false)) {
            c = LoadConfig();
            installed = IsHelperInstalled();
            controller.Stop();
            if (installed && c.controllerButton)
                controller.Start(c.controllerButton, [tv = c.tv] {
                    // Not --toggle: while waiting for the TV that means "cancel", and the message saying
                    // so is on a monitor that someone holding a controller may not be looking at.
                    Launch(IsOnDesktop(tv) ? L"--off" : L"--on");
                });
        }
        if (r == WAIT_OBJECT_0 + 1) controller.Rescan();
        if (IsSwitching()) {  // decide once it has finished
            timeout = 1000;
            continue;
        }

        auto monitors = ListMonitors();
        const Monitor* tv = FindMonitor(monitors, c.tv);
        bool visible = tv != nullptr, onDesktop = tv && tv->active;
        ULONGLONG now = GetTickCount64();
        if (visible && !wasVisible) appearedAt = now;

        if (onDesktop && !wasOnDesktop && !first) {
            standby = 0;
            silentSince = 0;
            seenOn = false;
            bool blip = lostAt && now - lostAt < kBlipMs;
            bool byWindows = now - appearedAt < kArrivalMs;
            // Windows remembers that the TV was in use and brings it back as soon as it is turned on.
            // Only extend when asked to, so undo that.
            if (byWindows && !blip && !wanted) Launch(L"--off");
        }
        if (!onDesktop && wasOnDesktop) {
            if (!visible) {  // signal lost: make sure the main monitor took over
                lostAt = now;
                if (c.backWhenOff) Launch(L"--off");
            }
            wanted = false;
        }
        first = false;
        wasOnDesktop = onDesktop;
        wasVisible = visible;

        if (onDesktop && c.backWhenOff && !c.address.empty() && now >= backOffUntil) {
            bool off = false;
            switch (QueryTvPower(c.address)) {
            case TvPower::On:
                seenOn = true;
                standby = 0;
                silentSince = 0;
                break;
            case TvPower::Standby:
                silentSince = 0;
                off = ++standby >= 2;
                break;
            case TvPower::NoAnswer:
                if (!silentSince) silentSince = now;
                off = now - silentSince > kSilentMs && IsOnSameNetwork(c.address);
                break;
            }
            // If it never said "on", someone chose "Switch anyway"; don't argue with them.
            if (off && seenOn) {
                Launch(L"--off");
                backOffUntil = now + 20'000;
            }
        }

        // A temporary helper is finished once the TV has left the desktop. If the signal is gone
        // altogether it stays, because Windows would otherwise extend to the TV next time it is on.
        if (!installed && (c.tv.empty() || (!onDesktop && visible))) {
            PostMessageW(window, WM_CLOSE, 0, 0);
            return;
        }
        timeout = onDesktop ? kPollMs : INFINITE;
    }
}

LRESULT CALLBACK HelperProc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_DEVICECHANGE:
        if (wp == DBT_DEVICEARRIVAL || wp == DBT_DEVNODES_CHANGED) SetEvent(wakeEvent);
        return TRUE;
    case WM_DISPLAYCHANGE:
        SetEvent(wakeEvent);
        return 0;
    case kMsgWanted:
        wanted = true;
        SetEvent(wakeEvent);
        return 0;
    case kMsgReload:
        reload = true;
        SetEvent(wakeEvent);
        return 0;
    case kMsgQuit:
        DestroyWindow(w);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

}  // namespace

int RunHelper(bool signIn) {
    HANDLE mutex = CreateMutexW(nullptr, TRUE, kHelperMutex);
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(mutex);
        return 0;
    }
    stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    wakeEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);

    WNDCLASSW wc{};
    wc.lpfnWndProc = HelperProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kHelperClass;
    RegisterClassW(&wc);
    // A real (never shown) window: message-only windows don't hear about display changes.
    window = CreateWindowExW(0, kHelperClass, kAppName, WS_OVERLAPPED, 0, 0, 0, 0, nullptr, nullptr, wc.hInstance, nullptr);

    DEV_BROADCAST_DEVICEINTERFACE_W filter{};
    filter.dbcc_size = sizeof(filter);
    filter.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
    HidD_GetHidGuid(&filter.dbcc_classguid);
    HDEVNOTIFY notify = RegisterDeviceNotificationW(window, &filter, DEVICE_NOTIFY_WINDOW_HANDLE);

    std::thread watcher(Watch, signIn);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) DispatchMessageW(&msg);
    SetEvent(stopEvent);
    watcher.join();
    if (notify) UnregisterDeviceNotification(notify);
    CloseHandle(mutex);
    return 0;
}
