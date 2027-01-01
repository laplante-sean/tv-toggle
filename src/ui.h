// Small helpers that make plain Win32 windows follow the Windows light/dark setting and display scaling.
#pragma once
#include <windows.h>
#include <commctrl.h>

#include <string>

struct Palette {
    bool dark;
    COLORREF window, card, border, field, text, subtle, accent, onAccent, error;
};
const Palette& Colors();
void ReloadColors();

void InitUi();                   // once per process, before creating windows
void StyleWindow(HWND window);   // dark title bar, dark menus
void StyleControl(HWND control);

inline int Scale(int value, UINT dpi) { return MulDiv(value, (int)dpi, 96); }
HFONT MakeFont(UINT dpi, int size, int weight = FW_NORMAL, const wchar_t* face = L"Segoe UI Variable Text");

void FillRounded(HDC dc, const RECT& r, int radius, COLORREF fill, COLORREF border);
void DrawLine(HDC dc, const std::wstring& text, RECT r, HFONT font, COLORREF color, UINT format);

// Draws a themed checkbox ourselves: Windows' own ignores the dark text colour.
LRESULT DrawCheckbox(const NMCUSTOMDRAW* draw, HFONT font, COLORREF background);

// WM_DRAWITEM for push buttons created with BS_OWNERDRAW.
void DrawButton(const DRAWITEMSTRUCT* item, HFONT font, COLORREF background, bool prominent);
