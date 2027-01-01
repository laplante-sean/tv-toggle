// Settings, kept in TvToggle.ini next to the program so the .exe and the menu DLL read the same file.
#pragma once
#include "display.h"

#include <cstdint>

struct Config {
    MonitorId tv, main;
    std::optional<TvMode> tvMode;

    std::wstring address;  // the TV on the network; empty if unused
    std::wstring key;      // pre-shared key; encrypted for this Windows account in the file
    std::wstring mac;
    int hdmiPort = 0;      // 0 = leave the TV's input alone
    bool turnOffTv = false;    // when switching back by hand
    bool backWhenOff = true;   // switch back by itself when the TV is turned off

    uint32_t controllerButton = 0x10;  // Steam Controller button that switches to the TV and back; 0 = none
};

// Folder holding the .exe (or, inside Explorer, the DLL).
std::wstring ProgramFolder();

Config LoadConfig();
MonitorId LoadTvId();  // just the part the right-click menu needs
bool SaveConfig(const Config& c);
