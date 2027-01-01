#include "ui.h"

#include <commctrl.h>
#include <dwmapi.h>
#include <uxtheme.h>
#include <vsstyle.h>
#include <windowsx.h>

#include <algorithm>

// The GDI+ headers rely on the min/max macros that the rest of the program does without.
namespace Gdiplus {
using std::max;
using std::min;
}
#include <objidl.h>
#include <gdiplus.h>

namespace {

Palette palette;

bool AppsUseDark() {
    DWORD light = 1, size = sizeof(light);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size);
    return light == 0;
}

COLORREF Mix(COLORREF a, COLORREF b, int percentB) {
    auto mix = [&](int x, int y) { return (x * (100 - percentB) + y * percentB) / 100; };
    return RGB(mix(GetRValue(a), GetRValue(b)), mix(GetGValue(a), GetGValue(b)), mix(GetBValue(a), GetBValue(b)));
}

int Brightness(COLORREF c) { return (GetRValue(c) * 299 + GetGValue(c) * 587 + GetBValue(c) * 114) / 1000; }

// Undocumented uxtheme exports, by ordinal. They are what Explorer uses for its own dark menus and
// scrollbars; everything still works, just lighter, if a future Windows drops them.
using SetPreferredAppMode_t = int(WINAPI*)(int);
using AllowDarkModeForWindow_t = bool(WINAPI*)(HWND, bool);
using FlushMenuThemes_t = void(WINAPI*)();
SetPreferredAppMode_t setPreferredAppMode;
AllowDarkModeForWindow_t allowDarkModeForWindow;
FlushMenuThemes_t flushMenuThemes;

}  // namespace

const Palette& Colors() { return palette; }

void ReloadColors() {
    HIGHCONTRASTW hc{sizeof(hc)};
    SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0);
    if (hc.dwFlags & HCF_HIGHCONTRASTON) {
        COLORREF bg = GetSysColor(COLOR_WINDOW), text = GetSysColor(COLOR_WINDOWTEXT);
        palette = {Brightness(bg) < 128, bg, bg, text, bg, text, text, GetSysColor(COLOR_HIGHLIGHT), GetSysColor(COLOR_HIGHLIGHTTEXT), text};
        return;
    }
    DWORD accent = 0xFFD47800, size = sizeof(accent);  // stored as 0xAABBGGRR
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\DWM", L"AccentColor", RRF_RT_REG_DWORD, nullptr, &accent, &size);
    COLORREF a = accent & 0xFFFFFF;
    if (AppsUseDark()) {
        while (Brightness(a) < 120) a = Mix(a, RGB(255, 255, 255), 15);
        palette = {true, RGB(32, 32, 32), RGB(43, 43, 43), RGB(60, 60, 60), RGB(55, 55, 55), RGB(255, 255, 255), RGB(190, 190, 190), a, 0, RGB(255, 153, 164)};
    } else {
        while (Brightness(a) > 140) a = Mix(a, RGB(0, 0, 0), 15);
        palette = {false, RGB(243, 243, 243), RGB(251, 251, 251), RGB(225, 225, 225), RGB(255, 255, 255), RGB(26, 26, 26), RGB(95, 95, 95), a, 0, RGB(196, 43, 28)};
    }
    palette.onAccent = Brightness(a) > 130 ? RGB(0, 0, 0) : RGB(255, 255, 255);
    if (setPreferredAppMode) setPreferredAppMode(palette.dark ? 2 : 3);  // force dark / force light
    if (flushMenuThemes) flushMenuThemes();
}

void InitUi() {
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);
    static ULONG_PTR gdiplus;  // stays loaded until the process ends
    Gdiplus::GdiplusStartupInput input;
    Gdiplus::GdiplusStartup(&gdiplus, &input, nullptr);
    if (HMODULE ux = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
        setPreferredAppMode = (SetPreferredAppMode_t)(void*)GetProcAddress(ux, MAKEINTRESOURCEA(135));
        allowDarkModeForWindow = (AllowDarkModeForWindow_t)(void*)GetProcAddress(ux, MAKEINTRESOURCEA(133));
        flushMenuThemes = (FlushMenuThemes_t)(void*)GetProcAddress(ux, MAKEINTRESOURCEA(136));
    }
    ReloadColors();
}

void StyleWindow(HWND window) {
    BOOL dark = palette.dark;
    DwmSetWindowAttribute(window, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    COLORREF caption = palette.window;
    DwmSetWindowAttribute(window, DWMWA_CAPTION_COLOR, &caption, sizeof(caption));
    if (allowDarkModeForWindow) allowDarkModeForWindow(window, palette.dark);
}

void StyleControl(HWND control) {
    wchar_t name[32];
    GetClassNameW(control, name, 32);
    if (allowDarkModeForWindow) allowDarkModeForWindow(control, palette.dark);
    bool combo = _wcsicmp(name, L"ComboBox") == 0;
    SetWindowTheme(control, palette.dark ? (combo ? L"DarkMode_CFD" : L"DarkMode_Explorer") : (combo ? L"CFD" : L"Explorer"), nullptr);
    if (combo) {
        COMBOBOXINFO info{sizeof(info)};
        if (GetComboBoxInfo(control, &info) && info.hwndList)
            SetWindowTheme(info.hwndList, palette.dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
    }
}

HFONT MakeFont(UINT dpi, int size, int weight, const wchar_t* face) {
    return CreateFontW(-Scale(size, dpi), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, face);
}

void FillRounded(HDC dc, const RECT& r, int radius, COLORREF fill, COLORREF border) {
    using namespace Gdiplus;
    auto color = [](COLORREF c) { return Color(GetRValue(c), GetGValue(c), GetBValue(c)); };
    Graphics g(dc);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    REAL x = r.left + 0.5f, y = r.top + 0.5f, w = r.right - r.left - 1.0f, h = r.bottom - r.top - 1.0f, d = radius * 2.0f;
    GraphicsPath path;
    path.AddArc(x, y, d, d, 180, 90);
    path.AddArc(x + w - d, y, d, d, 270, 90);
    path.AddArc(x + w - d, y + h - d, d, d, 0, 90);
    path.AddArc(x, y + h - d, d, d, 90, 90);
    path.CloseFigure();
    SolidBrush brush(color(fill));
    Pen pen(color(border));
    g.FillPath(&brush, &path);
    g.DrawPath(&pen, &path);
}

void DrawLine(HDC dc, const std::wstring& text, RECT r, HFONT font, COLORREF color, UINT format) {
    HGDIOBJ old = SelectObject(dc, font);
    SetTextColor(dc, color);
    SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, text.c_str(), (int)text.size(), &r, format | DT_NOPREFIX);
    SelectObject(dc, old);
}

LRESULT DrawCheckbox(const NMCUSTOMDRAW* draw, HFONT font, COLORREF background) {
    if (draw->dwDrawStage != CDDS_PREPAINT) return CDRF_DODEFAULT;
    HWND box = draw->hdr.hwndFrom;
    HDC dc = draw->hdc;
    RECT r = draw->rc;
    SetDCBrushColor(dc, background);
    FillRect(dc, &r, (HBRUSH)GetStockObject(DC_BRUSH));

    bool checked = SendMessageW(box, BM_GETCHECK, 0, 0) == BST_CHECKED;
    bool enabled = IsWindowEnabled(box);
    int base = checked ? CBS_CHECKEDNORMAL : CBS_UNCHECKEDNORMAL;
    int state = base + (!enabled ? 3 : draw->uItemState & CDIS_SELECTED ? 2 : draw->uItemState & CDIS_HOT ? 1 : 0);

    UINT dpi = GetDpiForWindow(box);
    SIZE size{Scale(18, dpi), Scale(18, dpi)};
    HTHEME theme = OpenThemeDataForDpi(box, L"Button", dpi);
    if (theme) GetThemePartSize(theme, dc, BP_CHECKBOX, state, nullptr, TS_DRAW, &size);
    RECT mark{r.left, r.top + (r.bottom - r.top - size.cy) / 2, 0, 0};
    mark.right = mark.left + size.cx;
    mark.bottom = mark.top + size.cy;
    if (theme) {
        DrawThemeBackground(theme, dc, BP_CHECKBOX, state, &mark, nullptr);
        CloseThemeData(theme);
    } else {
        DrawFrameControl(dc, &mark, DFC_BUTTON, DFCS_BUTTONCHECK | (checked ? DFCS_CHECKED : 0));
    }

    wchar_t text[200];
    GetWindowTextW(box, text, 200);
    RECT label{mark.right + Scale(8, dpi), r.top, r.right, r.bottom};
    DrawLine(dc, text, label, font, enabled ? palette.text : palette.subtle, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    if (draw->uItemState & CDIS_FOCUS && !(SendMessageW(box, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS)) {
        SetTextColor(dc, palette.text);
        SetBkColor(dc, background);
        DrawFocusRect(dc, &label);
    }
    return CDRF_SKIPDEFAULT;
}

void DrawButton(const DRAWITEMSTRUCT* item, HFONT font, COLORREF background, bool prominent) {
    HDC dc = item->hDC;
    RECT r = item->rcItem;
    SetDCBrushColor(dc, background);
    FillRect(dc, &r, (HBRUSH)GetStockObject(DC_BRUSH));

    bool disabled = item->itemState & ODS_DISABLED;
    bool pressed = item->itemState & ODS_SELECTED;
    POINT cursor;
    GetCursorPos(&cursor);
    bool hot = !disabled && WindowFromPoint(cursor) == item->hwndItem;

    COLORREF fill = prominent && !disabled ? palette.accent : Mix(palette.card, palette.text, 7);
    COLORREF text = disabled ? Mix(palette.card, palette.text, 45) : prominent ? palette.onAccent : palette.text;
    if (pressed) fill = Mix(fill, palette.card, 25);
    else if (hot) fill = Mix(fill, palette.dark ? RGB(255, 255, 255) : RGB(0, 0, 0), 6);
    COLORREF border = prominent && !disabled ? fill : Mix(fill, palette.text, 10);

    UINT dpi = GetDpiForWindow(item->hwndItem);
    FillRounded(dc, r, Scale(4, dpi), fill, border);
    wchar_t label[128];
    GetWindowTextW(item->hwndItem, label, 128);
    DrawLine(dc, label, r, font, text, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    if (item->itemState & ODS_FOCUS && !(item->itemState & ODS_NOFOCUSRECT)) {
        InflateRect(&r, -Scale(2, dpi), -Scale(2, dpi));
        HGDIOBJ brush = SelectObject(dc, GetStockObject(NULL_BRUSH));
        HGDIOBJ pen = SelectObject(dc, CreatePen(PS_SOLID, std::max(1, Scale(1, dpi)), text));
        RoundRect(dc, r.left, r.top, r.right, r.bottom, Scale(6, dpi), Scale(6, dpi));
        DeleteObject(SelectObject(dc, pen));
        SelectObject(dc, brush);
    }
}
