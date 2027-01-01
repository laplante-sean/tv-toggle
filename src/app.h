// Shared between the parts of TvToggle.exe.
#pragma once

#define IDI_APP 101
#define IDR_PACKAGE 201
#define IDR_CERTIFICATE 202

#ifndef RC_INVOKED
#include <windows.h>

#include <string>

constexpr wchar_t kAppName[] = L"TV Toggle";

// Held while a switch is running or waiting for the TV. The menu DLL checks for it too.
constexpr wchar_t kSwitchMutex[] = L"Local\\TvToggle.Switch";
constexpr wchar_t kHelperMutex[] = L"Local\\TvToggle.Helper";
constexpr wchar_t kPopupClass[] = L"TvToggle.Popup";
constexpr wchar_t kHelperClass[] = L"TvToggle.Helper";
constexpr wchar_t kSettingsClass[] = L"TvToggle.Settings";

constexpr UINT kMsgCancel = WM_APP + 1;  // to the popup: stop waiting for the TV
constexpr UINT kMsgReload = WM_APP + 2;  // to the helper: settings changed
constexpr UINT kMsgQuit = WM_APP + 3;    // to the helper: exit
constexpr UINT kMsgWanted = WM_APP + 4;  // to the helper: the TV was switched to on request

enum class Direction { Toggle, ToTv, ToMain };

int RunSwitch(Direction direction);  // switcher.cpp
int RunHelper(bool signIn);          // helper.cpp
int RunSettings();                   // settings.cpp

// Starts another copy of TvToggle.exe with the given arguments.
bool Launch(const wchar_t* arguments);

// The background helper: started at sign-in when turned on in the settings window.
bool IsHelperInstalled();
bool InstallHelper();
void RemoveHelper();
bool IsHelperRunning();
#endif
