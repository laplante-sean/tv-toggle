#include "controller.h"

#include <cfgmgr32.h>
#include <hidsdi.h>
#include <initguid.h>

#include <algorithm>
#include <memory>

// Report layout and button bits as documented by SDL's open-source driver for this controller:
//   byte 0  report id (0x42, 0x45 or 0x47 carry the controls)
//   byte 1  sequence number
//   byte 2  buttons, 32 bits, little-endian
const ControllerButton kControllerButtons[9] = {
    {L"Quick Access (\x2022\x2022\x2022)", 0x00000010},
    {L"Left grip, upper (L4)", 0x00020000},
    {L"Left grip, lower (L5)", 0x00040000},
    {L"Right grip, upper (R4)", 0x00000080},
    {L"Right grip, lower (R5)", 0x00000100},
    {L"View", 0x00000040},
    {L"Menu", 0x00004000},
    {L"Left stick click (L3)", 0x00008000},
    {L"Right stick click (R3)", 0x00000020},
};

namespace {

constexpr USHORT kValve = 0x28DE;
// 1302 cable, 1303 Bluetooth, 1304 and 1305 wireless receivers
bool IsSteamController(const HIDD_ATTRIBUTES& a) {
    return a.VendorID == kValve && a.ProductID >= 0x1302 && a.ProductID <= 0x1305;
}

struct Device {
    HANDLE file = INVALID_HANDLE_VALUE;
    OVERLAPPED io{};
    std::vector<BYTE> report;
    std::wstring path;
    bool pressed = false, fired = false;
    ULONGLONG since = 0;
    uint32_t last = 0;

    ~Device() {
        if (file != INVALID_HANDLE_VALUE) {
            DWORD n;
            if (CancelIoEx(file, &io) || GetLastError() != ERROR_NOT_FOUND) GetOverlappedResult(file, &io, &n, TRUE);
            CloseHandle(file);
        }
        if (io.hEvent) CloseHandle(io.hEvent);
    }
    bool Listen() {
        return ReadFile(file, report.data(), (DWORD)report.size(), nullptr, &io) || GetLastError() == ERROR_IO_PENDING;
    }
};

// Calls `use` with an open handle and report size for each controller interface.
template <class F>
void ForEachController(F use) {
    GUID hid;
    HidD_GetHidGuid(&hid);
    std::vector<wchar_t> list;
    CONFIGRET r;
    do {
        ULONG size = 0;
        if (CM_Get_Device_Interface_List_SizeW(&size, &hid, nullptr, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS) return;
        list.resize(size);
        r = CM_Get_Device_Interface_ListW(&hid, nullptr, list.data(), size, CM_GET_DEVICE_INTERFACE_LIST_PRESENT);
    } while (r == CR_BUFFER_SMALL);
    if (r != CR_SUCCESS) return;

    for (const wchar_t* path = list.data(); *path; path += wcslen(path) + 1) {
        std::wstring lower = path;
        std::transform(lower.begin(), lower.end(), lower.begin(), ::towlower);
        if (lower.find(L"28de") == std::wstring::npos) continue;  // don't even open other devices
        HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        if (f == INVALID_HANDLE_VALUE) continue;  // its keyboard and mouse halves belong to Windows
        HIDD_ATTRIBUTES a{sizeof(a)};
        PHIDP_PREPARSED_DATA parsed = nullptr;
        HIDP_CAPS caps{};
        bool wanted = HidD_GetAttributes(f, &a) && IsSteamController(a) && HidD_GetPreparsedData(f, &parsed) &&
                      HidP_GetCaps(parsed, &caps) == HIDP_STATUS_SUCCESS && caps.UsagePage >= 0xFF00 &&
                      caps.InputReportByteLength >= 6;
        if (parsed) HidD_FreePreparsedData(parsed);
        if (!wanted || !use(f, caps.InputReportByteLength, path)) CloseHandle(f);
    }
}

void OpenNew(std::vector<std::unique_ptr<Device>>& devices) {
    ForEachController([&](HANDLE f, USHORT size, const wchar_t* path) {
        if (devices.size() >= MAXIMUM_WAIT_OBJECTS - 2) return false;
        for (auto& d : devices)
            if (d->path == path) return false;
        auto d = std::make_unique<Device>();
        d->file = f;
        d->path = path;
        d->report.resize(size);
        d->io.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (d->Listen()) devices.push_back(std::move(d));
        return true;  // the handle now belongs to `d`, which closes it if it was not kept
    });
}

}  // namespace

std::vector<std::wstring> FindControllers() {
    std::vector<std::wstring> paths;
    ForEachController([&](HANDLE, USHORT, const wchar_t* path) {
        paths.push_back(path);
        return false;
    });
    return paths;
}

void ControllerListener::Start(uint32_t mask, std::function<void()> onHeld) {
    Stop();
    mask_ = mask;
    onHeld_ = std::move(onHeld);
    stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    rescan_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    thread_ = std::thread([this] { Run(); });
}

void ControllerListener::Stop() {
    if (!thread_.joinable()) return;
    SetEvent(stop_);
    thread_.join();
    CloseHandle(stop_);
    CloseHandle(rescan_);
    stop_ = rescan_ = nullptr;
}

void ControllerListener::Rescan() {
    if (rescan_) SetEvent(rescan_);
}

void ControllerListener::Run() {
    std::vector<std::unique_ptr<Device>> devices;
    OpenNew(devices);

    for (;;) {
        std::vector<HANDLE> wait{stop_, rescan_};
        DWORD timeout = INFINITE;
        ULONGLONG now = GetTickCount64();
        for (auto& d : devices) {
            wait.push_back(d->io.hEvent);
            if (d->pressed && !d->fired) {
                ULONGLONG due = d->since + kHoldMs;
                timeout = std::min(timeout, due > now ? (DWORD)(due - now) : 0);
            }
        }

        DWORD r = WaitForMultipleObjects((DWORD)wait.size(), wait.data(), FALSE, timeout);
        if (r == WAIT_OBJECT_0 || r == WAIT_FAILED) return;
        if (r == WAIT_OBJECT_0 + 1) {
            OpenNew(devices);
            continue;
        }

        for (size_t i = 0; i < devices.size();) {
            Device& d = *devices[i];
            DWORD n = 0;
            if (WaitForSingleObject(d.io.hEvent, 0) == WAIT_OBJECT_0) {
                if (!GetOverlappedResult(d.file, &d.io, &n, FALSE)) {  // unplugged
                    devices.erase(devices.begin() + i);
                    continue;
                }
                BYTE id = d.report[0];
                if (n >= 6 && (id == 0x42 || id == 0x45 || id == 0x47)) {
                    uint32_t buttons = d.report[2] | d.report[3] << 8 | d.report[4] << 16 | (uint32_t)d.report[5] << 24;
                    if (onChange && buttons != d.last) onChange(buttons);
                    d.last = buttons;
                    bool down = mask_ && (buttons & mask_) == mask_;
                    if (down && !d.pressed) d.since = GetTickCount64();
                    if (!down) d.fired = false;
                    d.pressed = down;
                }
                ResetEvent(d.io.hEvent);
                if (!d.Listen()) {
                    devices.erase(devices.begin() + i);
                    continue;
                }
            }
            if (d.pressed && !d.fired && GetTickCount64() - d.since >= kHoldMs) {
                d.fired = true;
                if (onHeld_) onHeld_();
            }
            ++i;
        }
    }
}
