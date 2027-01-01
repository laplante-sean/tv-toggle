// The settings window. Every change is saved as soon as it is made.
#include "app.h"
#include "config.h"
#include "controller.h"
#include "menu_package.h"
#include "tv.h"
#include "ui.h"

#include <commctrl.h>
#include <objbase.h>
#include <windowsx.h>

#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <thread>

namespace {

constexpr UINT kMsgResult = WM_APP + 30;  // lParam: std::function<void()>*, run on the window's thread
constexpr wchar_t kBadgeClass[] = L"TvToggle.Badge";

enum Id {
    idTitleDisplays = 100, idIdentify, idTvLabel, idTv, idMainLabel, idMain,
    idTitleWays, idMenuLabel, idMenuStatus, idMenu, idButtonLabel, idButtonHint, idButton,
    idHelperLabel, idHelperStatus, idHelper,
    idTitlePower, idAddressLabel, idAddress, idFind, idKeyLabel, idKey, idKeyHint, idInputLabel, idInput,
    idBackWhenOff, idTurnOff, idPowerStatus,
    idFooter, idSwitch,
};

HWND window;
Config config;
std::vector<Monitor> monitors;
std::vector<MonitorId> choices;  // what the two monitor lists show, in order
std::map<int, HWND> controls;
HFONT titleFont, bodyFont, smallFont;
RECT cardDisplays, cardWays, cardPower, mapArea;
MenuState menuState = MenuState::Absent;
bool menuBusy = false, statusIsError = false, menuIsError = false;
int statusRequest = 0;

HWND Ctl(int id) { return controls[id]; }
void SetText(int id, const std::wstring& text) { SetWindowTextW(Ctl(id), text.c_str()); }
std::wstring GetText(int id) {
    std::wstring s(GetWindowTextLengthW(Ctl(id)) + 1, 0);
    s.resize(GetWindowTextW(Ctl(id), s.data(), (int)s.size()));
    size_t a = s.find_first_not_of(L" \t"), b = s.find_last_not_of(L" \t");
    return a == std::wstring::npos ? L"" : s.substr(a, b - a + 1);
}

// Runs `work` in the background, then the function it returns on the window's own thread.
void InBackground(std::function<std::function<void()>()> work) {
    std::thread([work = std::move(work), target = window] {
        bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
        auto* done = new std::function<void()>(work());
        if (!PostMessageW(target, kMsgResult, 0, (LPARAM)done)) delete done;
        if (com) CoUninitialize();
    }).detach();
}

const Monitor* Tv() { return FindMonitor(monitors, config.tv); }
const Monitor* Main() { return FindMonitor(monitors, config.main); }

void Save() {
    if (!SaveConfig(config)) {
        SetText(idFooter, L"Couldn't save to " + ProgramFolder() + L". Is the folder read-only?");
        return;
    }
    SetText(idFooter, L"Changes are saved as you make them.");
    if (HWND helper = FindWindowW(kHelperClass, nullptr)) PostMessageW(helper, kMsgReload, 0, 0);
}

// Remembers the TV's resolution and position while it is on the desktop.
void RememberTvMode() {
    const Monitor *tv = Tv(), *main = Main();
    if (!tv || !tv->active || !main) return;
    DisplayLayout layout;
    std::optional<TvMode> mode;
    if (ReadLayout(layout, QDC_DATABASE_CURRENT) == ERROR_SUCCESS) mode = CaptureTvMode(layout, *tv, main);
    if (!mode && ReadLayout(layout) == ERROR_SUCCESS) mode = CaptureTvMode(layout, *tv, main);
    if (mode) config.tvMode = mode;
}

// ---- state shown in the window ----

std::wstring DescribeMonitor(const MonitorId& id) {
    const Monitor* m = FindMonitor(monitors, id);
    if (!m) return id.name + L"  (not connected)";
    std::wstring s = std::to_wstring(m->number) + L"   " + m->id.name;
    if (!m->active) return s + L"  (not in use)";
    s += L"   " + std::to_wstring(m->rect.right - m->rect.left) + L" \x00D7 " + std::to_wstring(m->rect.bottom - m->rect.top);
    return m->primary ? s + L", main now" : s;
}

void FillMonitorLists() {
    choices.clear();
    for (auto& m : monitors) choices.push_back(m.id);
    for (auto* saved : {&config.tv, &config.main})
        if (!saved->empty() && !FindMonitor(monitors, *saved)) choices.push_back(*saved);
    for (int id : {idTv, idMain}) {
        const MonitorId& selected = id == idTv ? config.tv : config.main;
        const Monitor* m = FindMonitor(monitors, selected);
        ComboBox_ResetContent(Ctl(id));
        for (size_t i = 0; i < choices.size(); ++i) {
            ComboBox_AddString(Ctl(id), DescribeMonitor(choices[i]).c_str());
            if (choices[i].path == (m ? m->id.path : selected.path)) ComboBox_SetCurSel(Ctl(id), (int)i);
        }
    }
}

void ShowSwitchButton() {
    const Monitor* tv = Tv();
    SetText(idSwitch, tv && tv->active ? L"Switch back now" : L"Switch to TV now");
}

void ShowMenuState(const std::wstring& problem = {}) {
    menuIsError = !problem.empty();
    if (menuBusy) SetText(idMenuStatus, L"Working\x2026");
    else if (!problem.empty()) SetText(idMenuStatus, problem);
    else if (menuState == MenuState::Present) SetText(idMenuStatus, L"Added. Right-click the desktop to use it.");
    else if (menuState == MenuState::OtherFolder) SetText(idMenuStatus, L"Points to another copy of TV Toggle.");
    else SetText(idMenuStatus, L"Asks once for administrator permission.");
    SetText(idMenu, menuState == MenuState::Present ? L"Remove" : menuState == MenuState::OtherFolder ? L"Use this copy" : L"Add");
    EnableWindow(Ctl(idMenu), !menuBusy);
    InvalidateRect(Ctl(idMenuStatus), nullptr, TRUE);
}

void ShowHelperState() {
    bool on = IsHelperInstalled();
    SetText(idHelperStatus, on ? L"On. Starts when you sign in." : L"Off. The controller button needs it.");
    SetText(idHelper, on ? L"Turn off" : L"Turn on");
}

void ShowStatus(const std::wstring& text, bool error = false) {
    statusIsError = error;
    SetText(idPowerStatus, text);
    InvalidateRect(Ctl(idPowerStatus), nullptr, TRUE);
}

void CheckTv() {
    int request = ++statusRequest;
    if (config.address.empty()) {
        ShowStatus(L"Without a network address, TV Toggle can only tell whether Windows sees the TV.");
        return;
    }
    ShowStatus(L"Checking the TV\x2026");
    InBackground([=, address = config.address, key = config.key] {
        TvPower power = QueryTvPower(address);
        std::wstring model = power == TvPower::NoAnswer ? L"" : QueryTvModel(address);
        std::wstring mac = power == TvPower::NoAnswer ? L"" : ReadMac(address);
        bool remoteStart = true;
        TvKey keyState = key.empty() || power == TvPower::NoAnswer ? TvKey::NoAnswer : CheckTvKey(address, key, &remoteStart);
        return std::function<void()>([=] {
            if (request != statusRequest) return;  // something newer is on its way
            if (power == TvPower::NoAnswer) {
                ShowStatus(L"Nothing answered at " + address + L". The TV may be off, or the address may be wrong.", true);
                return;
            }
            if (!mac.empty() && mac != config.mac) {
                config.mac = mac;
                Save();
            }
            std::wstring s = (model.empty() ? L"The TV" : model) + (power == TvPower::On ? L" is on. " : L" is in standby. ");
            if (key.empty()) s += L"Without a key, it can only be turned on if Remote start is enabled on the TV.";
            else if (keyState == TvKey::Rejected) s += L"It didn't accept this key.";
            else if (keyState == TvKey::NoAnswer) s += L"It didn't answer when checking the key.";
            else if (!remoteStart) s += L"The key works. Enable Remote start on the TV so it can also wake from deep sleep.";
            else s += L"The key works, and Remote start is enabled.";
            ShowStatus(s, !key.empty() && keyState != TvKey::Accepted);
        });
    });
}

void UseAddress(const std::wstring& address) {
    if (address != config.address) {
        config.address = address;
        config.mac.clear();
        Save();
    }
    SetText(idAddress, address);
    CheckTv();
}

void FindTv(bool asked) {
    ++statusRequest;
    EnableWindow(Ctl(idFind), FALSE);
    ShowStatus(L"Looking for the TV on your network\x2026");
    InBackground([asked] {
        auto found = FindTvs();
        return std::function<void()>([=] {
            EnableWindow(Ctl(idFind), TRUE);
            if (found.empty()) {
                ShowStatus(L"No Sony TV answered. Check that it's on and connected to the same network.", asked);
            } else if (found.size() == 1) {
                UseAddress(found[0].address);
            } else if (!asked) {
                ShowStatus(L"Found more than one Sony TV. Choose Find to pick yours.");
            } else {
                HMENU menu = CreatePopupMenu();
                for (size_t i = 0; i < found.size(); ++i)
                    AppendMenuW(menu, MF_STRING, i + 1, (found[i].model + L"   " + found[i].address).c_str());
                RECT r;
                GetWindowRect(Ctl(idFind), &r);
                int pick = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, r.left, r.bottom, 0, window, nullptr);
                DestroyMenu(menu);
                if (pick) UseAddress(found[pick - 1].address);
                else CheckTv();
            }
        });
    });
}

void RefreshMonitors() {
    monitors = ListMonitors();
    FillMonitorLists();
    ShowSwitchButton();
    InvalidateRect(window, &mapArea, FALSE);
}

void ChooseDefaults() {
    if (config.tv.empty()) {
        for (auto& m : monitors)
            if (config.tv.empty() && m.id.name.find(L"TV") != std::wstring::npos) config.tv = m.id;
    }
    const Monitor* tv = Tv();
    if (config.main.empty()) {
        for (auto& m : monitors)
            if (&m != tv && m.active && (config.main.empty() || m.primary)) config.main = m.id;
    }
}

void PickMonitor(bool pickedTv) {
    int index = ComboBox_GetCurSel(Ctl(pickedTv ? idTv : idMain));
    if (index < 0 || index >= (int)choices.size()) return;
    MonitorId& changed = pickedTv ? config.tv : config.main;
    MonitorId& other = pickedTv ? config.main : config.tv;
    const Monitor* oldMain = Main();
    MonitorId before = changed;
    changed = choices[index];
    if (other.path == changed.path) other = before;  // they can't be the same monitor, so swap them

    const Monitor* newMain = Main();
    if (pickedTv || other.path == before.path) config.tvMode.reset();
    else if (config.tvMode && oldMain && newMain && oldMain->active && newMain->active) {
        // The TV's position is kept relative to the main monitor.
        config.tvMode->offset.x += oldMain->rect.left - newMain->rect.left;
        config.tvMode->offset.y += oldMain->rect.top - newMain->rect.top;
    } else config.tvMode.reset();
    RememberTvMode();
    Save();
    FillMonitorLists();
    ShowSwitchButton();
    InvalidateRect(window, &mapArea, FALSE);
}

void SaveTextFields() {
    std::wstring address = GetText(idAddress), key = GetText(idKey);
    if (address == config.address && key == config.key) return;
    if (address != config.address) config.mac.clear();
    config.address = address;
    config.key = key;
    Save();
    CheckTv();
}

void ToggleMenu() {
    menuBusy = true;
    ShowMenuState();
    bool remove = menuState == MenuState::Present;
    InBackground([remove] {
        std::wstring problem = remove ? RemoveMenu(window) : AddMenu(window);
        MenuState state = GetMenuState();
        return std::function<void()>([=] {
            menuBusy = false;
            menuState = state;
            ShowMenuState(problem);
        });
    });
}

// ---- drawing ----

void DrawMap(HDC dc) {
    const auto& c = Colors();
    UINT dpi = GetDpiForWindow(window);
    FillRounded(dc, mapArea, Scale(6, dpi), c.window, c.window);

    struct Box { RECT r; const Monitor* m; };
    std::vector<Box> boxes;
    RECT all{};
    for (auto& m : monitors)
        if (m.active) {
            boxes.push_back({m.rect, &m});
            if (boxes.size() == 1) all = m.rect;
            else UnionRect(&all, &all, &m.rect);
        }
    for (auto& m : monitors)  // monitors not in use are drawn to the right of the desktop
        if (!m.active) {
            RECT r{all.right + 250, all.top + 200, all.right + 250 + 2600, all.top + 200 + 1460};
            boxes.push_back({r, &m});
            UnionRect(&all, &all, &r);
        }
    if (boxes.empty()) return;

    RECT area = mapArea;
    InflateRect(&area, -Scale(14, dpi), -Scale(12, dpi));
    double k = std::min((double)(area.right - area.left) / (all.right - all.left), (double)(area.bottom - area.top) / (all.bottom - all.top));
    int left = (int)((area.left + area.right - (all.right - all.left) * k) / 2), top = (int)((area.top + area.bottom - (all.bottom - all.top) * k) / 2);
    const Monitor *tv = Tv(), *main = Main();
    for (auto& b : boxes) {
        RECT r{left + (int)((b.r.left - all.left) * k), top + (int)((b.r.top - all.top) * k), left + (int)((b.r.right - all.left) * k), top + (int)((b.r.bottom - all.top) * k)};
        InflateRect(&r, -Scale(2, dpi), -Scale(2, dpi));
        bool isTv = b.m == tv, isMain = b.m == main;
        bool filled = isTv && b.m->active;
        FillRounded(dc, r, Scale(4, dpi), filled ? c.accent : b.m->active ? c.field : c.window, isTv ? c.accent : isMain ? c.text : c.border);
        COLORREF text = filled ? c.onAccent : b.m->active ? c.text : c.subtle;
        int mid = (r.top + r.bottom) / 2;
        bool tagged = isTv || isMain;
        DrawLine(dc, std::to_wstring(b.m->number), {r.left, mid - Scale(tagged ? 20 : 12, dpi), r.right, mid + Scale(tagged ? 4 : 12, dpi)}, titleFont, text, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        if (tagged) DrawLine(dc, isTv ? (b.m->active ? L"TV" : L"TV, not in use") : L"Main", {r.left, mid + Scale(2, dpi), r.right, mid + Scale(20, dpi)}, smallFont, text, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_END_ELLIPSIS);
    }
}

RECT FieldRect(int id) {
    RECT r;
    GetWindowRect(Ctl(id), &r);
    MapWindowPoints(nullptr, window, (POINT*)&r, 2);
    UINT dpi = GetDpiForWindow(window);
    InflateRect(&r, Scale(10, dpi), 0);
    int middle = (r.top + r.bottom) / 2;
    r.top = middle - Scale(16, dpi);
    r.bottom = middle + Scale(16, dpi);
    return r;
}

void Paint(HDC target, const RECT& client) {
    const auto& c = Colors();
    UINT dpi = GetDpiForWindow(window);
    HDC dc = CreateCompatibleDC(target);
    HGDIOBJ old = SelectObject(dc, CreateCompatibleBitmap(target, client.right, client.bottom));
    SetDCBrushColor(dc, c.window);
    FillRect(dc, &client, (HBRUSH)GetStockObject(DC_BRUSH));
    for (auto& card : {cardDisplays, cardWays, cardPower}) FillRounded(dc, card, Scale(8, dpi), c.card, c.border);
    DrawMap(dc);
    for (int id : {idAddress, idKey}) FillRounded(dc, FieldRect(id), Scale(4, dpi), c.field, GetFocus() == Ctl(id) ? c.accent : c.border);
    BitBlt(target, 0, 0, client.right, client.bottom, dc, 0, 0, SRCCOPY);
    DeleteObject(SelectObject(dc, old));
    DeleteDC(dc);
}

void Arrange() {
    UINT dpi = GetDpiForWindow(window);
    auto d = [&](int v) { return Scale(v, dpi); };
    for (HFONT f : {titleFont, bodyFont, smallFont})
        if (f) DeleteObject(f);
    titleFont = MakeFont(dpi, 15, FW_SEMIBOLD);
    bodyFont = MakeFont(dpi, 14);
    smallFont = MakeFont(dpi, 12);
    for (auto& [id, h] : controls) {
        bool title = id == idTitleDisplays || id == idTitleWays || id == idTitlePower;
        bool isSmall = id == idMenuStatus || id == idButtonHint || id == idHelperStatus || id == idKeyHint || id == idFooter || id == idPowerStatus;
        SendMessageW(h, WM_SETFONT, (WPARAM)(title ? titleFont : isSmall ? smallFont : bodyFont), TRUE);
    }
    auto put = [&](int id, int x, int y, int w, int h) { MoveWindow(Ctl(id), d(x), d(y), d(w), d(h), TRUE); };
    auto combo = [&](int id, int x, int y, int w) {
        SendMessageW(Ctl(id), CB_SETITEMHEIGHT, (WPARAM)-1, d(26));
        MoveWindow(Ctl(id), d(x), d(y), d(w), d(300), TRUE);
    };
    auto card = [&](RECT& r, int x, int y, int w, int h) { r = {d(x), d(y), d(x + w), d(y + h)}; };

    // Left column: which monitors, and the ways to switch.
    int x = 16, y = 16, w = 480;
    card(cardDisplays, x, y, w, 296);
    put(idTitleDisplays, x + 16, y + 14, 200, 22);
    put(idIdentify, x + w - 16 - 92, y + 10, 92, 30);
    mapArea = {d(x + 16), d(y + 50), d(x + w - 16), d(y + 196)};
    put(idTvLabel, x + 16, y + 211, 150, 20);
    combo(idTv, x + 172, y + 208, w - 188);
    put(idMainLabel, x + 16, y + 251, 150, 20);
    combo(idMain, x + 172, y + 248, w - 188);

    y += 296 + 12;
    card(cardWays, x, y, w, 212);
    put(idTitleWays, x + 16, y + 14, 300, 22);
    int row = y + 48;
    put(idMenuLabel, x + 16, row, 290, 20);
    put(idMenuStatus, x + 16, row + 20, 300, 32);
    put(idMenu, x + w - 16 - 116, row + 3, 116, 32);
    row += 56;
    put(idButtonLabel, x + 16, row, 230, 20);
    put(idButtonHint, x + 16, row + 20, 230, 18);
    combo(idButton, x + w - 16 - 196, row + 3, 196);
    row += 52;
    put(idHelperLabel, x + 16, row, 290, 20);
    put(idHelperStatus, x + 16, row + 20, 300, 18);
    put(idHelper, x + w - 16 - 116, row + 3, 116, 32);
    int bottom = y + 212;

    // Right column: the TV itself.
    x = 508, y = 16, w = 420;
    card(cardPower, x, y, w, bottom - y);
    put(idTitlePower, x + 16, y + 14, 300, 22);
    put(idPowerStatus, x + 16, y + 42, w - 32, 50);
    row = y + 104;
    auto edit = [&](int id, int ex, int ey, int ew) { put(id, ex + 10, ey + 6, ew - 20, 20); };
    put(idAddressLabel, x + 16, row + 6, 130, 20);
    edit(idAddress, x + 150, row, w - 166 - 84);
    put(idFind, x + w - 16 - 76, row, 76, 32);
    row += 44;
    put(idKeyLabel, x + 16, row + 6, 130, 20);
    edit(idKey, x + 150, row, w - 166);
    put(idKeyHint, x + 150, row + 40, w - 166, 70);
    row += 120;
    put(idInputLabel, x + 16, row + 3, 130, 20);
    combo(idInput, x + 150, row, w - 166);
    row += 52;
    put(idBackWhenOff, x + 16, row, w - 32, 28);
    put(idTurnOff, x + 16, row + 34, w - 32, 28);

    put(idFooter, 20, bottom + 21, 600, 18);
    put(idSwitch, x + w - 160, bottom + 12, 160, 34);
    InvalidateRect(window, nullptr, TRUE);
}

SIZE ClientSize(UINT dpi) { return {Scale(944, dpi), Scale(16 + 296 + 12 + 212 + 12 + 34 + 14, dpi)}; }

// ---- "Identify": a big number on each monitor for a moment ----

LRESULT CALLBACK BadgeProc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_TIMER:
        DestroyWindow(w);
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(w, &ps);
        RECT r;
        GetClientRect(w, &r);
        SetDCBrushColor(dc, Colors().card);
        FillRect(dc, &r, (HBRUSH)GetStockObject(DC_BRUSH));
        HFONT font = CreateFontW(-(r.bottom * 6 / 10), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI Variable Display");
        DrawLine(dc, std::to_wstring(GetWindowLongPtrW(w, GWLP_USERDATA)), r, font, Colors().text, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        DeleteObject(font);
        EndPaint(w, &ps);
        return 0;
    }
    }
    return DefWindowProcW(w, m, wp, lp);
}

void Identify() {
    for (auto& m : monitors) {
        if (!m.active) continue;
        int size = std::min(m.rect.right - m.rect.left, m.rect.bottom - m.rect.top) / 6, gap = size / 4;
        HWND b = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kBadgeClass, nullptr, WS_POPUP, m.rect.left + gap, m.rect.bottom - size - gap * 2, size, size, window, nullptr, GetModuleHandleW(nullptr), nullptr);
        SetWindowLongPtrW(b, GWLP_USERDATA, m.number);
        SetTimer(b, 1, 3000, nullptr);
        ShowWindow(b, SW_SHOWNOACTIVATE);
    }
}

// ---- window plumbing ----

LRESULT CALLBACK HoverProc(HWND w, UINT m, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (m == WM_MOUSEMOVE) {
        TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE | TME_QUERY, w, 0};
        TrackMouseEvent(&t);
        if (!(t.dwFlags & TME_LEAVE)) {
            t = {sizeof(t), TME_LEAVE, w, 0};
            TrackMouseEvent(&t);
            InvalidateRect(w, nullptr, FALSE);
        }
    } else if (m == WM_MOUSELEAVE) InvalidateRect(w, nullptr, FALSE);
    return DefSubclassProc(w, m, wp, lp);
}

void CreateControls() {
    HINSTANCE instance = GetModuleHandleW(nullptr);
    auto add = [&](int id, const wchar_t* type, const wchar_t* text, DWORD style) {
        controls[id] = CreateWindowExW(0, type, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0, window, (HMENU)(INT_PTR)id, instance, nullptr);
    };
    auto label = [&](int id, const wchar_t* text) { add(id, L"STATIC", text, SS_LEFT | SS_NOPREFIX); };
    auto button = [&](int id, const wchar_t* text) {
        add(id, L"BUTTON", text, BS_OWNERDRAW | WS_TABSTOP);
        SetWindowSubclass(Ctl(id), HoverProc, 1, 0);
    };
    auto list = [&](int id) { add(id, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP); };

    label(idTitleDisplays, L"Displays");
    button(idIdentify, L"Identify");
    label(idTvLabel, L"TV");
    list(idTv);
    label(idMainLabel, L"Go back to");
    list(idMain);

    label(idTitleWays, L"Ways to switch");
    label(idMenuLabel, L"Desktop right-click menu");
    label(idMenuStatus, L"");
    button(idMenu, L"Add");
    label(idButtonLabel, L"Steam Controller button");
    label(idButtonHint, L"Hold for a second to switch or go back.");
    list(idButton);
    label(idHelperLabel, L"Background helper");
    label(idHelperStatus, L"");
    button(idHelper, L"Turn on");

    label(idTitlePower, L"TV power");
    label(idPowerStatus, L"");
    label(idAddressLabel, L"Network address");
    add(idAddress, L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP);
    button(idFind, L"Find");
    label(idKeyLabel, L"Pre-shared key");
    add(idKey, L"EDIT", L"", ES_AUTOHSCROLL | ES_PASSWORD | WS_TABSTOP);
    label(idKeyHint, L"Lets TV Toggle turn the TV on. Choose one on the TV, in its network settings under Home network > IP control, with Authentication set to Normal and Pre-Shared Key.");
    label(idInputLabel, L"Switch TV input to");
    list(idInput);
    add(idBackWhenOff, L"BUTTON", L"Switch back when the TV is turned off", BS_AUTOCHECKBOX | WS_TABSTOP);
    add(idTurnOff, L"BUTTON", L"Turn the TV off when I switch back", BS_AUTOCHECKBOX | WS_TABSTOP);

    label(idFooter, L"Changes are saved as you make them.");
    button(idSwitch, L"Switch to TV now");

    SendMessageW(Ctl(idKey), EM_LIMITTEXT, 128, 0);
    SendMessageW(Ctl(idAddress), EM_LIMITTEXT, 128, 0);
    ComboBox_AddString(Ctl(idButton), L"None");
    ComboBox_SetCurSel(Ctl(idButton), 0);
    for (int i = 0; i < (int)std::size(kControllerButtons); ++i) {
        ComboBox_AddString(Ctl(idButton), kControllerButtons[i].name);
        if (kControllerButtons[i].mask == config.controllerButton) ComboBox_SetCurSel(Ctl(idButton), i + 1);
    }
    for (auto* text : {L"Don't change", L"HDMI 1", L"HDMI 2", L"HDMI 3", L"HDMI 4"}) ComboBox_AddString(Ctl(idInput), text);
    ComboBox_SetCurSel(Ctl(idInput), config.hdmiPort);
    Button_SetCheck(Ctl(idBackWhenOff), config.backWhenOff);
    Button_SetCheck(Ctl(idTurnOff), config.turnOffTv);
    SetText(idAddress, config.address);
    SetText(idKey, config.key);
}

void OnCommand(int id, int code) {
    switch (id) {
    case idTv:
    case idMain:
        if (code == CBN_SELCHANGE) PickMonitor(id == idTv);
        break;
    case idIdentify: Identify(); break;
    case idFind: FindTv(true); break;
    case idMenu: ToggleMenu(); break;
    case idHelper:
        if (IsHelperInstalled()) RemoveHelper();
        else if (!InstallHelper()) SetText(idHelperStatus, L"Couldn't turn it on.");
        ShowHelperState();
        break;
    case idButton:
        if (code == CBN_SELCHANGE) {
            int i = ComboBox_GetCurSel(Ctl(idButton));
            config.controllerButton = i > 0 ? kControllerButtons[i - 1].mask : 0;
            Save();
        }
        break;
    case idInput:
        if (code == CBN_SELCHANGE) {
            config.hdmiPort = ComboBox_GetCurSel(Ctl(idInput));
            Save();
        }
        break;
    case idBackWhenOff:
    case idTurnOff:
        config.backWhenOff = Button_GetCheck(Ctl(idBackWhenOff)) == BST_CHECKED;
        config.turnOffTv = Button_GetCheck(Ctl(idTurnOff)) == BST_CHECKED;
        Save();
        break;
    case idAddress:
    case idKey:
        if (code == EN_SETFOCUS || code == EN_KILLFOCUS) {
            RECT r = FieldRect(id);
            InvalidateRect(window, &r, FALSE);
        }
        if (code == EN_KILLFOCUS) SaveTextFields();
        break;
    case idSwitch:
        SaveTextFields();
        Launch(L"--toggle");
        break;
    }
}

LRESULT CALLBACK SettingsProc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case kMsgResult:
        (*std::unique_ptr<std::function<void()>>((std::function<void()>*)lp))();
        return 0;
    case WM_COMMAND:
        OnCommand(LOWORD(wp), HIWORD(wp));
        return 0;
    case WM_NOTIFY: {
        auto* n = (NMHDR*)lp;
        if (n->code == NM_CUSTOMDRAW && (n->idFrom == idBackWhenOff || n->idFrom == idTurnOff)) return DrawCheckbox((NMCUSTOMDRAW*)lp, bodyFont, Colors().card);
        return 0;
    }
    case WM_DRAWITEM:
        if (((DRAWITEMSTRUCT*)lp)->CtlType == ODT_BUTTON) DrawButton((DRAWITEMSTRUCT*)lp, bodyFont, wp == idSwitch ? Colors().window : Colors().card, wp == idSwitch);
        return TRUE;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
    case WM_CTLCOLORBTN: {
        const auto& c = Colors();
        int id = GetDlgCtrlID((HWND)lp);
        bool subtle = id == idMenuStatus || id == idButtonHint || id == idHelperStatus || id == idKeyHint || id == idFooter || id == idPowerStatus;
        bool error = (id == idPowerStatus && statusIsError) || (id == idMenuStatus && menuIsError);
        COLORREF back = m == WM_CTLCOLORSTATIC ? (id == idFooter ? c.window : c.card) : c.field;
        SetTextColor((HDC)wp, error ? c.error : subtle ? c.subtle : c.text);
        SetBkColor((HDC)wp, back);
        SetDCBrushColor((HDC)wp, back);
        return (LRESULT)GetStockObject(DC_BRUSH);
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(w, &ps);
        RECT r;
        GetClientRect(w, &r);
        Paint(dc, r);
        EndPaint(w, &ps);
        return 0;
    }
    case WM_LBUTTONDOWN:
        SetFocus(w);  // clicking empty space finishes editing
        return 0;
    case WM_DISPLAYCHANGE:
        SetTimer(w, 1, 500, nullptr);  // several arrive in a row
        return 0;
    case WM_TIMER:
        KillTimer(w, 1);
        RefreshMonitors();
        return 0;
    case WM_SETTINGCHANGE:
        if (lp && !wcscmp((PCWSTR)lp, L"ImmersiveColorSet")) {
            ReloadColors();
            StyleWindow(w);
            for (auto& [id, h] : controls) StyleControl(h);
            InvalidateRect(w, nullptr, TRUE);
        }
        return 0;
    case WM_DPICHANGED: {
        auto* r = (RECT*)lp;
        SetWindowPos(w, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        Arrange();
        return 0;
    }
    case WM_ACTIVATE:
        if (LOWORD(wp) != WA_INACTIVE && !controls.empty()) ShowHelperState();
        break;
    case WM_CLOSE:
        SaveTextFields();
        DestroyWindow(w);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

}  // namespace

int RunSettings() {
    if (HWND open = FindWindowW(kSettingsClass, nullptr)) {
        if (IsIconic(open)) ShowWindow(open, SW_RESTORE);
        SetForegroundWindow(open);
        return 0;
    }
    InitUi();
    HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSW wc{};
    wc.lpfnWndProc = BadgeProc;
    wc.hInstance = instance;
    wc.lpszClassName = kBadgeClass;
    RegisterClassW(&wc);
    wc.lpfnWndProc = SettingsProc;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_APP));
    wc.lpszClassName = kSettingsClass;
    RegisterClassW(&wc);

    config = LoadConfig();
    monitors = ListMonitors();
    ChooseDefaults();

    constexpr DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    window = CreateWindowExW(WS_EX_CONTROLPARENT, kSettingsClass, kAppName, style, CW_USEDEFAULT, CW_USEDEFAULT, 400, 300, nullptr, nullptr, instance, nullptr);
    UINT dpi = GetDpiForWindow(window);
    SIZE size = ClientSize(dpi);
    RECT r{0, 0, size.cx, size.cy};
    AdjustWindowRectExForDpi(&r, style, FALSE, WS_EX_CONTROLPARENT, dpi);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY), &mi);
    int w = r.right - r.left, h = r.bottom - r.top;
    SetWindowPos(window, nullptr, (mi.rcWork.left + mi.rcWork.right - w) / 2, std::max(mi.rcWork.top, (mi.rcWork.top + mi.rcWork.bottom - h) / 2), w, h, SWP_NOZORDER | SWP_NOACTIVATE);

    CreateControls();
    StyleWindow(window);
    for (auto& [id, c] : controls) StyleControl(c);
    FillMonitorLists();
    ShowSwitchButton();
    ShowMenuState();
    ShowHelperState();
    Arrange();
    RememberTvMode();
    if (!config.tv.empty()) Save();
    ShowWindow(window, SW_SHOW);

    InBackground([] {
        MenuState state = GetMenuState();
        return std::function<void()>([=] {
            menuState = state;
            ShowMenuState();
        });
    });
    bool sony = config.tv.path.find(L"DISPLAY#SNY") != std::wstring::npos;
    if (config.address.empty() && sony) FindTv(false);
    else CheckTv();

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (IsDialogMessageW(window, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}
