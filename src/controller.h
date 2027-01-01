// Listens for one button on the 2026 Steam Controller, alongside Steam. It only ever reads what the
// controller is already sending, so Steam Input keeps working as usual.
#pragma once
#include <windows.h>

#include <cstdint>
#include <functional>
#include <string>
#include <thread>
#include <vector>

struct ControllerButton {
    const wchar_t* name;
    uint32_t mask;
};
extern const ControllerButton kControllerButtons[9];

// Paths of every Steam Controller connection: cable, Bluetooth, and each slot of the wireless puck.
std::vector<std::wstring> FindControllers();

class ControllerListener {
public:
    static constexpr DWORD kHoldMs = 800;  // long enough not to fire by accident in a game

    ~ControllerListener() { Stop(); }
    void Start(uint32_t mask, std::function<void()> onHeld);
    void Stop();
    void Rescan();  // call when devices come and go

    // For testing: reports every change of the button state instead of waiting for a hold.
    std::function<void(uint32_t)> onChange;

private:
    void Run();
    uint32_t mask_ = 0;
    std::function<void()> onHeld_;
    HANDLE stop_ = nullptr, rescan_ = nullptr;
    std::thread thread_;
};
