// Runs the real background helper, but prints the command it would start instead of starting it.
// Reads TvToggle.ini from its own folder.   helper_check <seconds> [--signin]
#include "../src/app.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

bool Launch(const wchar_t* arguments) {
    printf("  would run: TvToggle %ls\n", arguments);
    fflush(stdout);
    return true;
}
bool IsHelperInstalled() { return true; }

int main(int argc, char** argv) {
    int seconds = atoi(argv[1]);
    CloseHandle(CreateThread(nullptr, 0, [](void* s) -> DWORD {
        Sleep((DWORD)(INT_PTR)s * 1000);
        PostMessageW(FindWindowW(kHelperClass, nullptr), kMsgQuit, 0, 0);
        return 0;
    }, (void*)(INT_PTR)seconds, 0, nullptr));
    return RunHelper(argc > 2 && !strcmp(argv[2], "--signin"));
}
