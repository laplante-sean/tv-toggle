// Checks the display logic against the real hardware WITHOUT changing anything: every layout is
// passed to Windows with SDC_VALIDATE, which answers "would this work?" and stops there.
//
//   display_check [part of the TV's name]     default: "TV"
#include "../src/display.h"

#include <cstdio>

static int failures = 0;
static void Check(bool ok, const char* what) {
    printf("  %s  %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++failures;
}

static void Dump(const DisplayLayout& l) {
    for (auto& p : l.paths) {
        UINT32 i = p.sourceInfo.modeInfoIdx;
        if (i < l.modes.size()) {
            auto& s = l.modes[i].sourceMode;
            printf("    target %-6u source %u  %ux%u at (%ld,%ld)%s  %.2f Hz\n", p.targetInfo.id, p.sourceInfo.id, s.width,
                   s.height, s.position.x, s.position.y, s.position.x == 0 && s.position.y == 0 ? "  PRIMARY" : "",
                   p.targetInfo.refreshRate.Denominator
                       ? (double)p.targetInfo.refreshRate.Numerator / p.targetInfo.refreshRate.Denominator
                       : 0.0);
        } else {
            printf("    target %-6u source %u  (Windows picks the mode)\n", p.targetInfo.id, p.sourceInfo.id);
        }
    }
}

static bool PrimaryIs(const DisplayLayout& l, const Monitor& m) {
    for (auto& p : l.paths) {
        if (p.targetInfo.id != m.target || p.sourceInfo.modeInfoIdx >= l.modes.size()) continue;
        auto& s = l.modes[p.sourceInfo.modeInfoIdx].sourceMode;
        return s.position.x == 0 && s.position.y == 0;
    }
    return false;
}

static bool Has(const DisplayLayout& l, const Monitor& m) {
    for (auto& p : l.paths)
        if (p.targetInfo.id == m.target) return true;
    return false;
}

static void DumpMode(const char* label, const TvMode& m) {
    auto& v = m.target.targetVideoSignalInfo;
    printf("    %-7s offset %ld,%ld  %ux%u fmt %d | pixelRate %llu hsync %u/%u vsync %u/%u active %ux%u total %ux%u std %u scan %d"
           " | rot %d scaling %d refresh %u/%u scan %d\n",
           label, m.offset.x, m.offset.y, m.source.width, m.source.height, (int)m.source.pixelFormat, v.pixelRate,
           v.hSyncFreq.Numerator, v.hSyncFreq.Denominator, v.vSyncFreq.Numerator, v.vSyncFreq.Denominator, v.activeSize.cx,
           v.activeSize.cy, v.totalSize.cx, v.totalSize.cy, v.videoStandard, (int)v.scanLineOrdering, (int)m.rotation,
           (int)m.scaling, m.refresh.Numerator, m.refresh.Denominator, (int)m.scanline);
}

static void CheckMatching() {
    printf("\nRecognising remembered monitors\n");
    auto path = [](const wchar_t* hw, const wchar_t* port) {
        return std::wstring(L"\\\\?\\DISPLAY#") + hw + L"#7&1bd4b3b4&0&" + port + L"#{e6f07b5f}";
    };
    auto make = [&](const wchar_t* hw, const wchar_t* port, const wchar_t* name) {
        Monitor m;
        m.id = {path(hw, port), name};
        return m;
    };
    std::vector<Monitor> now{make(L"DELD0E6", L"UID256", L"S2719DGF"), make(L"DELD0E6", L"UID260", L"S2719DGF"),
                             make(L"SNYB905", L"UID268", L"SONY TV *30")};
    Check(FindMonitor(now, {path(L"DELD0E6", L"UID260"), L"S2719DGF"}) == &now[1], "identical monitors are told apart by port");
    Check(FindMonitor(now, {path(L"SNYF305", L"UID268"), L"SONY TV *30"}) == &now[2], "TV is found after its hardware id changes");
    Check(FindMonitor(now, {path(L"SNYB905", L"UID272"), L"SONY TV *30"}) == &now[2], "TV is found on another port");
    Check(FindMonitor(now, {path(L"DELD0E6", L"UID272"), L"S2719DGF"}) == nullptr, "won't guess between identical monitors");
    Check(FindMonitor(now, {path(L"GSM0001", L"UID268"), L"LG TV"}) == nullptr, "a different maker on the TV's port is not the TV");
}

int main(int argc, char** argv) {
    std::wstring wanted = L"TV";
    if (argc > 1) wanted.assign(argv[1], argv[1] + strlen(argv[1]));

    auto monitors = ListMonitors();
    const Monitor *tv = nullptr, *main = nullptr;
    printf("Monitors\n");
    for (auto& m : monitors) {
        printf("  %d  %-14ls %s%s  %ldx%ld at (%ld,%ld) %.2f Hz\n     %ls\n", m.number, m.id.name.c_str(),
               m.active ? "on desktop" : "not on desktop", m.primary ? ", primary" : "", m.rect.right - m.rect.left,
               m.rect.bottom - m.rect.top, m.rect.left, m.rect.top, m.hz, m.id.path.c_str());
        if (!tv && m.id.name.find(wanted) != std::wstring::npos) tv = &m;
        else if (m.primary || !main) main = &m;
    }
    CheckMatching();
    if (!tv || !main) {
        printf("\nNo TV and main monitor here, so the layouts were not tested.\n");
        return failures ? 1 : 0;
    }

    DisplayLayout current, all;
    ReadLayout(current);
    ReadLayout(all, QDC_ALL_PATHS);

    printf("\nSwitching back (TV removed, main monitor primary)\n");
    auto without = PlanWithoutTv(current, all, *tv, main);
    Check(without.has_value(), "a layout was planned");
    if (!without) return 1;
    Dump(without->layout);
    Check(!Has(without->layout, *tv) && PrimaryIs(without->layout, *main), "TV gone, main monitor primary");
    Check(ValidateLayout(without->layout) == ERROR_SUCCESS, "Windows accepts it");

    auto saved = CaptureTvMode(current, *tv, main);
    DisplayLayout stored;
    LONG read = ReadLayout(stored, QDC_DATABASE_CURRENT);
    auto fromStore = CaptureTvMode(stored, *tv, main);
    printf("\nLayout Windows has stored for these monitors (error %ld)\n", read);
    Dump(stored);
    if (saved && fromStore) {
        DumpMode("live", *saved);
        DumpMode("stored", *fromStore);
        auto plan = PlanWithTv(without->layout, all, *tv, main, fromStore);
        Check(plan && ValidateLayout(plan->layout) == ERROR_SUCCESS, "Windows accepts the stored TV mode");
    }
    if (saved) {
        printf("\nSwitching to the TV with its remembered mode\n");
        auto with = PlanWithTv(without->layout, all, *tv, main, saved);
        Check(with && with->placed, "a complete layout was planned");
        if (with) {
            Dump(with->layout);
            Check(PrimaryIs(with->layout, *tv) && Has(with->layout, *main), "TV primary, other monitors kept");
            LONG e = ValidateLayout(with->layout);
            Check(e == ERROR_SUCCESS, "Windows accepts it");
            if (e) printf("        error %ld\n", e);
        }
    } else {
        printf("\n(TV is not on the desktop, so there is no current mode to remember.)\n");
    }

    printf("\nSwitching to the TV for the first time (no remembered mode)\n");
    auto first = PlanWithTv(without->layout, all, *tv, main, std::nullopt);
    Check(first.has_value(), "a layout was planned");
    if (first) {
        Dump(first->layout);
        LONG e = ValidateLayout(first->layout);
        Check(e == ERROR_SUCCESS, "Windows accepts it");
        if (e) printf("        error %ld\n", e);
    }

    printf("\n%s\n", failures ? "SOME CHECKS FAILED" : "All checks passed. Nothing was changed.");
    return failures ? 1 : 0;
}
