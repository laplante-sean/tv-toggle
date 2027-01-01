// Carries out one switch, then exits. If the TV is off, it tries to turn it on, and otherwise shows a
// small window and waits for someone to do so.
#include "app.h"
#include "config.h"
#include "tv.h"
#include "ui.h"

#include <dwmapi.h>

#include <atomic>
#include <memory>
#include <thread>

namespace {

constexpr UINT kMsgStatus = WM_APP + 20;  // lParam: Status*, owned by the receiver
constexpr UINT kMsgDone = WM_APP + 21;
constexpr int kForceButton = 10;
constexpr int kSettingsButton = 11;

constexpr DWORD kWakeMs = 30'000;          // how long to trust that our wake-up request worked
constexpr DWORD kInputMs = 4'000;          // how long to keep trying to change the TV's input...
constexpr DWORD kInputBootMs = 15'000;     // ...and when it has only just been turned on
constexpr DWORD kQuietMs = 2'500;          // a TV that is on is usually ready before a message is worth showing
constexpr DWORD kGiveUpMs = 10 * 60'000;   // don't take over the TV long after the person moved on

struct Status {
    std::wstring title, body;
    bool canForce = false, error = false;
};

struct Popup {
    HWND window = nullptr, close = nullptr, extra = nullptr;
    HFONT titleFont = nullptr, bodyFont = nullptr, iconFont = nullptr;
    Status status;
};

Popup popup;
HANDLE switching;  // kSwitchMutex
HANDLE cancelled;
std::atomic<bool> forced;

// ---- the work, on its own thread ----

bool Wait(DWORD ms) { return WaitForSingleObject(cancelled, ms) == WAIT_TIMEOUT; }
bool IsCancelled() { return WaitForSingleObject(cancelled, 0) == WAIT_OBJECT_0; }

void Show(Status s) { PostMessageW(popup.window, kMsgStatus, 0, (LPARAM) new Status(std::move(s))); }

void Fail(const wchar_t* title, std::wstring body) {
    Status s{title, std::move(body)};
    s.error = true;
    Show(std::move(s));
}

std::wstring Refused(LONG error) {
    return L"Windows didn't accept the new display layout (error " + std::to_wstring(error) + L").";
}

// The router may have given the TV a new address since it was set up.
bool FindAgain(Config& c) {
    if (c.mac.empty()) return false;
    for (auto& tv : FindTvs()) {
        if (ReadMac(tv.address) != c.mac) continue;
        c.address = tv.address;
        return true;
    }
    return false;
}

bool Wake(const Config& c, TvPower power) {
    bool asked = false;
    if (!c.key.empty() && power == TvPower::Standby) asked |= SetTvPower(c.address, c.key, true);
    if (!c.mac.empty()) asked |= WakeOnLan(c.mac, c.address);
    return asked;
}

// Returns once the TV is on, showing the PC's input and visible to Windows, or false if cancelled or
// given up. The input comes before visibility: some TVs hide the PC while they show something else.
bool WaitForTv(Config& c) {
    const ULONGLONG start = GetTickCount64();
    ULONGLONG lastWake = 0, lastSearch = 0;
    bool asked = false, wasOff = false;
    ULONGLONG onSince = 0;
    bool inputPending = c.hdmiPort && !c.key.empty() && !c.address.empty(), inputChanged = false;

    for (;;) {
        auto monitors = ListMonitors();
        const Monitor* tv = FindMonitor(monitors, c.tv);
        // Without a network address, being visible to Windows is the best evidence available.
        TvPower power = c.address.empty() ? (tv ? TvPower::On : TvPower::NoAnswer) : QueryTvPower(c.address);
        bool on = power == TvPower::On;
        ULONGLONG now = GetTickCount64(), waited = now - start;
        if (!on) onSince = 0;
        else if (!onSince) onSince = now;

        if (on && inputPending && !forced) {
            if (IsTvOnInput(c.address, c.key, c.hdmiPort)) inputPending = false;
            else if (now - onSince > (wasOff ? kInputBootMs : kInputMs)) inputPending = false;  // leave it to the remote
            else inputChanged |= SetTvInput(c.address, c.key, c.hdmiPort);
        }
        if (tv && ((on && !inputPending) || forced)) break;
        if (IsCancelled()) return false;
        if (waited > kGiveUpMs) {
            Fail(L"Stopped waiting for the TV", L"It didn't turn on within 10 minutes, so nothing was changed.");
            return false;
        }
        if (!on) {
            wasOff = true;
            if (waited < kWakeMs && now - lastWake > 8000) {
                asked |= Wake(c, power);
                lastWake = now;
            }
        }

        Status s;
        s.canForce = tv != nullptr;
        if (on && inputPending) {
            s.title = L"Switching the TV to HDMI " + std::to_wstring(c.hdmiPort);
            s.body = L"The PC will switch over as soon as it's ready.";
        } else if (on) {
            s.title = L"The TV is on, but Windows can't see it";
            s.body = L"Check the HDMI cable and anything between the PC and the TV. The PC will switch over when it appears.";
        } else if (asked && waited < kWakeMs) {
            s.title = L"Turning on the TV";
            s.body = L"The PC will switch over as soon as it's ready.";
        } else if (power == TvPower::NoAnswer && !c.address.empty()) {
            s.title = L"The TV isn't answering";
            s.body = L"It's probably off. Turn it on and the PC will switch over by itself.";
        } else {
            s.title = L"The TV is off";
            s.body = L"Turn it on and the PC will switch over by itself.";
        }
        if (!on || now - onSince > kQuietMs) Show(s);

        if (power == TvPower::NoAnswer && !c.address.empty() && (!lastSearch || now - lastSearch > 30'000)) {
            lastSearch = now;
            if (FindAgain(c)) continue;
        }
        if (!Wait(1000) && !forced) return false;
    }
    // A TV that is still starting up drops and re-opens its HDMI link a few times. Changing the input
    // can do the same once.
    return forced || Wait(wasOff ? 2500 : inputChanged ? 1000 : 0);
}

void ToTv(Config& c) {
    if (!WaitForTv(c)) return;

    LONG error = ERROR_NOT_FOUND;
    for (int attempt = 0; attempt < 4; ++attempt) {
        if (attempt && !Wait(2000)) return;
        auto monitors = ListMonitors();
        const Monitor* tv = FindMonitor(monitors, c.tv);
        if (!tv) continue;
        error = tv->primary ? ERROR_SUCCESS : SwitchToTv(*tv, FindMonitor(monitors, c.main), c.tvMode);
        if (error != ERROR_SUCCESS) continue;
        // Success only means that Windows accepted the request, so check that it also took effect.
        Sleep(300);
        monitors = ListMonitors();
        tv = FindMonitor(monitors, c.tv);
        if (tv && tv->primary) break;
        error = ERROR_RETRY;
    }
    if (error != ERROR_SUCCESS) {
        Fail(L"Couldn't switch to the TV", Refused(error));
        return;
    }
    if (!c.address.empty()) {
        if (c.mac.empty()) c.mac = ReadMac(c.address);
        SaveConfig(c);
    }
    // The helper notices when the TV is turned off. Tell it that this was asked for.
    if (HWND helper = FindWindowW(kHelperClass, nullptr)) PostMessageW(helper, kMsgWanted, 0, 0);
    else if (c.backWhenOff) Launch(L"--background");
}

void ToMain(Config& c) {
    auto monitors = ListMonitors();
    const Monitor* tv = FindMonitor(monitors, c.tv);
    const Monitor* main = FindMonitor(monitors, c.main);
    bool tvActive = tv && tv->active;
    if (!tvActive && main && main->primary) return;

    if (tvActive) {
        // Prefer the stored layout: right now a game may be running the TV at some other resolution.
        DisplayLayout layout;
        std::optional<TvMode> mode;
        if (ReadLayout(layout, QDC_DATABASE_CURRENT) == ERROR_SUCCESS) mode = CaptureTvMode(layout, *tv, main);
        if (!mode && ReadLayout(layout) == ERROR_SUCCESS) mode = CaptureTvMode(layout, *tv, main);
        if (mode) {
            c.tvMode = mode;
            SaveConfig(c);
        }
    }
    Monitor missing;
    missing.target = UINT32_MAX;
    LONG error = SwitchToMain(tv ? *tv : missing, main);
    if (error != ERROR_SUCCESS) {
        Fail(L"Couldn't switch back from the TV", Refused(error));
        return;
    }
    if (c.turnOffTv && !c.key.empty() && QueryTvPower(c.address) == TvPower::On) SetTvPower(c.address, c.key, false);
    if (!main) Fail(L"Couldn't find your main monitor", L"The TV was disconnected, but the monitor to go back to wasn't found. Choose it again in the settings.");
}

// ---- the small window ----

void Arrange() {
    UINT dpi = GetDpiForWindow(popup.window);
    auto d = [&](int v) { return Scale(v, dpi); };
    for (HFONT f : {popup.titleFont, popup.bodyFont, popup.iconFont})
        if (f) DeleteObject(f);
    popup.titleFont = MakeFont(dpi, 16, FW_SEMIBOLD);
    popup.bodyFont = MakeFont(dpi, 14);
    popup.iconFont = MakeFont(dpi, 28, FW_NORMAL, L"Segoe Fluent Icons");

    RECT work;
    SystemParametersInfoForDpi(SPI_GETWORKAREA, 0, &work, 0, dpi);
    int w = d(420), h = d(156);
    SetWindowPos(popup.window, HWND_TOPMOST, work.right - w - d(16), work.bottom - h - d(16), w, h, SWP_NOACTIVATE);
    int bw = d(124), bh = d(32), y = h - bh - d(16);
    MoveWindow(popup.close, w - bw - d(16), y, bw, bh, TRUE);
    MoveWindow(popup.extra, w - 2 * bw - d(24), y, bw, bh, TRUE);
}

void Update(const Status& s) {
    bool same = popup.status.title == s.title && popup.status.body == s.body && popup.status.canForce == s.canForce;
    if (same && IsWindowVisible(popup.window)) return;
    popup.status = s;
    SetWindowTextW(popup.window, s.title.c_str());
    SetWindowTextW(popup.close, s.error ? L"Close" : L"Cancel");
    SetWindowTextW(popup.extra, s.error ? L"Open settings" : L"Switch anyway");
    SetWindowLongPtrW(popup.extra, GWLP_ID, s.error ? kSettingsButton : kForceButton);
    ShowWindow(popup.extra, s.error || s.canForce ? SW_SHOWNA : SW_HIDE);
    Arrange();
    ShowWindow(popup.window, SW_SHOWNOACTIVATE);
    InvalidateRect(popup.window, nullptr, TRUE);
}

LRESULT CALLBACK PopupProc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case kMsgStatus:
        Update(*std::unique_ptr<Status>((Status*)lp));
        return 0;
    case kMsgDone:
        // An error message may stay open for hours. It mustn't keep the helper or the next switch waiting.
        CloseHandle(switching);
        switching = nullptr;
        if (!popup.status.error) DestroyWindow(w);
        return 0;
    case kMsgCancel:
        SetEvent(cancelled);
        if (popup.status.error) DestroyWindow(w);
        else ShowWindow(w, SW_HIDE);
        return 0;
    case WM_COMMAND:
        if (LOWORD(wp) == IDCANCEL) SendMessageW(w, kMsgCancel, 0, 0);
        if (LOWORD(wp) == kForceButton) forced = true;
        if (LOWORD(wp) == kSettingsButton) {
            Launch(L"");
            DestroyWindow(w);
        }
        return 0;
    case WM_CLOSE:
        SendMessageW(w, kMsgCancel, 0, 0);
        return 0;
    case WM_DRAWITEM:
        DrawButton((DRAWITEMSTRUCT*)lp, popup.bodyFont, Colors().card, false);
        return TRUE;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(w, &ps);
        UINT dpi = GetDpiForWindow(w);
        auto d = [&](int v) { return Scale(v, dpi); };
        RECT r;
        GetClientRect(w, &r);
        SetDCBrushColor(dc, Colors().card);
        FillRect(dc, &r, (HBRUSH)GetStockObject(DC_BRUSH));
        DrawLine(dc, L"\xE7F4", {d(18), d(18), d(54), d(54)}, popup.iconFont, popup.status.error ? Colors().error : Colors().accent, DT_SINGLELINE);
        DrawLine(dc, popup.status.title, {d(64), d(16), r.right - d(16), d(40)}, popup.titleFont, Colors().text, DT_SINGLELINE | DT_END_ELLIPSIS);
        DrawLine(dc, popup.status.body, {d(64), d(42), r.right - d(16), r.bottom - d(52)}, popup.bodyFont, Colors().subtle, DT_WORDBREAK);
        EndPaint(w, &ps);
        return 0;
    }
    case WM_DPICHANGED:
        Arrange();
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

void CreatePopup() {
    HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSW wc{};
    wc.lpfnWndProc = PopupProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_APP));
    wc.lpszClassName = kPopupClass;
    RegisterClassW(&wc);
    popup.window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, kPopupClass, kAppName, WS_POPUP | WS_CLIPCHILDREN, 0, 0, 10, 10, nullptr, nullptr, instance, nullptr);
    DWORD corners = DWMWCP_ROUND;
    DwmSetWindowAttribute(popup.window, DWMWA_WINDOW_CORNER_PREFERENCE, &corners, sizeof(corners));
    COLORREF border = Colors().border;
    DwmSetWindowAttribute(popup.window, DWMWA_BORDER_COLOR, &border, sizeof(border));
    auto button = [&](int id) {
        return CreateWindowExW(0, L"BUTTON", L"", WS_CHILD | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 0, 0, popup.window, (HMENU)(INT_PTR)id, instance, nullptr);
    };
    popup.extra = button(kForceButton);
    popup.close = button(IDCANCEL);
    ShowWindow(popup.close, SW_SHOWNA);
}

}  // namespace

int RunSwitch(Direction direction) {
    switching = CreateMutexW(nullptr, TRUE, kSwitchMutex);
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        // Something is already switching. Choosing the menu item again while it waits means "never mind".
        if (direction == Direction::Toggle)
            if (HWND other = FindWindowW(kPopupClass, nullptr)) PostMessageW(other, kMsgCancel, 0, 0);
        CloseHandle(switching);
        return 0;
    }

    Config config = LoadConfig();
    if (HWND old = FindWindowW(kPopupClass, nullptr)) PostMessageW(old, kMsgCancel, 0, 0);  // an earlier error message
    if (config.tv.empty()) {
        CloseHandle(switching);
        Launch(L"");
        return 0;
    }
    if (direction == Direction::Toggle) direction = IsOnDesktop(config.tv) ? Direction::ToMain : Direction::ToTv;

    InitUi();
    cancelled = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    CreatePopup();
    std::thread worker([&] {
        if (direction == Direction::ToTv) ToTv(config);
        else ToMain(config);
        PostMessageW(popup.window, kMsgDone, 0, 0);
    });

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (IsDialogMessageW(popup.window, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    SetEvent(cancelled);
    worker.join();
    if (switching) CloseHandle(switching);
    return 0;
}
