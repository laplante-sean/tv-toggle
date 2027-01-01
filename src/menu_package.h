// Adding and removing the entry in the Windows 11 right-click menu.
#pragma once
#include <windows.h>

#include <string>

enum class MenuState { Absent, Present, OtherFolder };

MenuState GetMenuState();

// These take a few seconds, so call them from a worker thread. They show Windows' administrator
// prompt when the certificate has to be trusted or forgotten. Empty result = success.
std::wstring AddMenu(HWND owner);
std::wstring RemoveMenu(HWND owner);

// Runs in the elevated copy of the program. Returns a process exit code.
int TrustCertificate(bool trust);
