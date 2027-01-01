// Reading and changing the Windows display layout (the "CCD" API: QueryDisplayConfig and friends).
#pragma once
#include <windows.h>

#include <optional>
#include <string>
#include <vector>

// What we remember about a monitor between runs. Adapter LUIDs and target ids change across
// reboots, so only the device path and the friendly name are kept.
struct MonitorId {
    std::wstring path;
    std::wstring name;
    bool empty() const { return path.empty(); }
};

struct Monitor {
    MonitorId id;
    LUID adapter{};
    UINT32 target = 0;
    bool active = false;   // part of the desktop right now
    bool primary = false;
    RECT rect{};           // desktop position in physical pixels; only when active
    double hz = 0;
    int number = 0;        // small number shown to the user
};

// How the TV was set up the last time it was on the desktop, so it comes back the same way.
struct TvMode {
    UINT32 version = 1;
    POINTL offset{};  // top-left corner relative to the main monitor's
    DISPLAYCONFIG_SOURCE_MODE source{};
    DISPLAYCONFIG_TARGET_MODE target{};
    DISPLAYCONFIG_ROTATION rotation{};
    DISPLAYCONFIG_SCALING scaling{};
    DISPLAYCONFIG_RATIONAL refresh{};
    DISPLAYCONFIG_SCANLINE_ORDERING scanline{};
};

struct DisplayLayout {
    std::vector<DISPLAYCONFIG_PATH_INFO> paths;
    std::vector<DISPLAYCONFIG_MODE_INFO> modes;
};

LONG ReadLayout(DisplayLayout& out, UINT32 flags = QDC_ONLY_ACTIVE_PATHS);

// Every monitor Windows can see, whether or not it is part of the desktop.
std::vector<Monitor> ListMonitors();

// Finds a remembered monitor. Tolerates a changed hardware id on the same connector (TVs report
// different ids depending on their HDMI settings) and a move to another port when unambiguous.
const Monitor* FindMonitor(const std::vector<Monitor>& monitors, const MonitorId& id);

// True if the remembered TV is part of the desktop. Cheap enough to call while a menu is opening.
bool IsOnDesktop(const MonitorId& id);

std::optional<TvMode> CaptureTvMode(const DisplayLayout& layout, const Monitor& tv, const Monitor* main);

// Planning is separate from applying so that a layout can be checked without touching the screens.
// `placed` is false when Windows still has to choose a mode and a second pass must set positions.
struct LayoutPlan {
    DisplayLayout layout;
    bool placed = true;
};
std::optional<LayoutPlan> PlanWithTv(const DisplayLayout& current, const DisplayLayout& all, const Monitor& tv,
                                     const Monitor* main, const std::optional<TvMode>& saved);
std::optional<LayoutPlan> PlanWithoutTv(const DisplayLayout& current, const DisplayLayout& all, const Monitor& tv,
                                        const Monitor* main);

LONG ValidateLayout(const DisplayLayout& layout);
LONG ApplyLayout(const DisplayLayout& layout);

// The two operations the app exists for. Both return a Win32 error code.
LONG SwitchToTv(const Monitor& tv, const Monitor* main, const std::optional<TvMode>& saved);
LONG SwitchToMain(const Monitor& tv, const Monitor* main);
