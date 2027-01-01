// Prints Steam Controller button presses for a while, to confirm they can be read next to Steam.
//
//   controller_check [seconds]     default: 60
#include "../src/controller.h"

#include <cstdio>
#include <cstdlib>

int main(int argc, char** argv) {
    int seconds = argc > 1 ? atoi(argv[1]) : 60;
    auto paths = FindControllers();
    printf("%zu controller connection(s) can be read\n", paths.size());
    for (auto& p : paths) printf("  %ls\n", p.c_str());
    fflush(stdout);
    if (paths.empty()) return 1;

    ControllerListener listener;
    listener.onChange = [](uint32_t buttons) {
        buttons &= 0x000FFFFF;  // leave out the touch sensors, which change constantly
        static uint32_t last = 0;
        if (buttons == last) return;
        last = buttons;
        printf("buttons %08x", buttons);
        for (auto& b : kControllerButtons)
            if (buttons & b.mask) printf("  [%ls]", b.mask == 0x10 ? L"Quick Access" : b.name);
        printf("\n");
        fflush(stdout);
    };
    listener.Start(kControllerButtons[0].mask, [] {
        printf("HELD Quick Access: this is what starts the switch\n");
        fflush(stdout);
    });
    Sleep(seconds * 1000);
    listener.Stop();
    printf("done\n");
    return 0;
}
