#include "display.h"

#include <algorithm>
#include <cwchar>

namespace {

bool SameLuid(const LUID& a, const LUID& b) { return a.LowPart == b.LowPart && a.HighPart == b.HighPart; }

bool IsTarget(const DISPLAYCONFIG_PATH_INFO& p, const Monitor& m) {
    return p.targetInfo.id == m.target && SameLuid(p.targetInfo.adapterId, m.adapter);
}

bool IsActive(const DISPLAYCONFIG_PATH_INFO& p) { return (p.flags & DISPLAYCONFIG_PATH_ACTIVE) != 0; }

DISPLAYCONFIG_SOURCE_MODE* SourceMode(DisplayLayout& l, const DISPLAYCONFIG_PATH_INFO& p) {
    UINT32 i = p.sourceInfo.modeInfoIdx;
    if (i >= l.modes.size() || l.modes[i].infoType != DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE) return nullptr;
    return &l.modes[i].sourceMode;
}
const DISPLAYCONFIG_SOURCE_MODE* SourceMode(const DisplayLayout& l, const DISPLAYCONFIG_PATH_INFO& p) {
    return SourceMode(const_cast<DisplayLayout&>(l), p);
}

const DISPLAYCONFIG_PATH_INFO* FindPath(const DisplayLayout& l, const Monitor& m) {
    for (auto& p : l.paths)
        if (IsActive(p) && IsTarget(p, m)) return &p;
    return nullptr;
}

MonitorId ReadId(const DISPLAYCONFIG_PATH_INFO& p) {
    DISPLAYCONFIG_TARGET_DEVICE_NAME n{};
    n.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
    n.header.size = sizeof(n);
    n.header.adapterId = p.targetInfo.adapterId;
    n.header.id = p.targetInfo.id;
    if (DisplayConfigGetDeviceInfo(&n.header) != ERROR_SUCCESS) return {};
    MonitorId id;
    id.path = n.monitorDevicePath;
    for (const wchar_t* c = n.monitorFriendlyDeviceName; *c; ++c)  // "SONY TV  *30" -> "SONY TV *30"
        if (*c != L' ' || (!id.name.empty() && id.name.back() != L' ')) id.name += *c;
    if (id.name.empty()) id.name = L"Display";
    return id;
}

int GdiNumber(const DISPLAYCONFIG_PATH_INFO& p) {
    DISPLAYCONFIG_SOURCE_DEVICE_NAME n{};
    n.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
    n.header.size = sizeof(n);
    n.header.adapterId = p.sourceInfo.adapterId;
    n.header.id = p.sourceInfo.id;
    int number = 0;
    if (DisplayConfigGetDeviceInfo(&n.header) == ERROR_SUCCESS)
        swscanf_s(n.viewGdiDeviceName, L"\\\\.\\DISPLAY%d", &number);
    return number;
}

// \\?\DISPLAY#SNYB905#7&1bd4b3b4&0&UID268#{guid}  ->  maker "SNY", connector "7&1bd4b3b4&0&UID268"
struct PathParts {
    std::wstring maker, connector;
};
PathParts SplitPath(const std::wstring& path) {
    size_t a = path.find(L'#');
    if (a == std::wstring::npos) return {};
    size_t b = path.find(L'#', a + 1);
    if (b == std::wstring::npos || b - a < 4) return {};
    size_t c = path.find(L'#', b + 1);
    if (c == std::wstring::npos) c = path.size();
    return {path.substr(a + 1, 3), path.substr(b + 1, c - b - 1)};
}

bool Same(const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) == 0; }

// Returns the index of the remembered monitor in `ids`, or -1.
int MatchId(const std::vector<MonitorId>& ids, const MonitorId& wanted) {
    if (wanted.empty()) return -1;
    for (size_t i = 0; i < ids.size(); ++i)
        if (Same(ids[i].path, wanted.path)) return (int)i;

    PathParts w = SplitPath(wanted.path);
    if (w.maker.empty()) return -1;
    for (size_t i = 0; i < ids.size(); ++i) {
        PathParts p = SplitPath(ids[i].path);
        if (Same(p.maker, w.maker) && Same(p.connector, w.connector)) return (int)i;
    }

    int match = -1;
    for (size_t i = 0; i < ids.size(); ++i) {
        if (!Same(SplitPath(ids[i].path).maker, w.maker) || !Same(ids[i].name, wanted.name)) continue;
        if (match >= 0) return -1;  // several identical monitors: refuse to guess
        match = (int)i;
    }
    return match;
}

// Copies the chosen paths together with just the modes they use.
DisplayLayout Compact(const DisplayLayout& from, const std::vector<DISPLAYCONFIG_PATH_INFO>& paths) {
    DisplayLayout out;
    std::vector<UINT32> moved(from.modes.size(), DISPLAYCONFIG_PATH_MODE_IDX_INVALID);
    auto keep = [&](UINT32& index) {
        if (index >= from.modes.size()) {
            index = DISPLAYCONFIG_PATH_MODE_IDX_INVALID;
            return;
        }
        if (moved[index] == DISPLAYCONFIG_PATH_MODE_IDX_INVALID) {
            moved[index] = (UINT32)out.modes.size();
            out.modes.push_back(from.modes[index]);
        }
        index = moved[index];
    };
    for (auto p : paths) {
        keep(p.sourceInfo.modeInfoIdx);
        keep(p.targetInfo.modeInfoIdx);
        out.paths.push_back(p);
    }
    return out;
}

// Windows treats whichever monitor sits at (0,0) as the primary one, so making a monitor primary
// means sliding the whole desktop until it gets there. The arrangement itself does not change.
void MoveOriginTo(DisplayLayout& l, POINTL origin) {
    for (auto& m : l.modes) {
        if (m.infoType != DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE) continue;
        m.sourceMode.position.x -= origin.x;
        m.sourceMode.position.y -= origin.y;
    }
}

// Adds a monitor to the layout using a source (a "GPU head") nothing else is using.
DISPLAYCONFIG_PATH_INFO* AddPath(DisplayLayout& l, const DisplayLayout& all, const Monitor& m) {
    for (const auto& candidate : all.paths) {
        if (!IsTarget(candidate, m)) continue;
        bool taken = std::any_of(l.paths.begin(), l.paths.end(), [&](const auto& p) {
            return p.sourceInfo.id == candidate.sourceInfo.id &&
                   SameLuid(p.sourceInfo.adapterId, candidate.sourceInfo.adapterId);
        });
        if (taken) continue;
        DISPLAYCONFIG_PATH_INFO p = candidate;
        p.flags = DISPLAYCONFIG_PATH_ACTIVE;
        p.sourceInfo.modeInfoIdx = DISPLAYCONFIG_PATH_MODE_IDX_INVALID;
        p.targetInfo.modeInfoIdx = DISPLAYCONFIG_PATH_MODE_IDX_INVALID;
        p.targetInfo.rotation = DISPLAYCONFIG_ROTATION_IDENTITY;
        p.targetInfo.scaling = DISPLAYCONFIG_SCALING_PREFERRED;
        p.targetInfo.refreshRate = {};
        p.targetInfo.scanLineOrdering = DISPLAYCONFIG_SCANLINE_ORDERING_UNSPECIFIED;
        l.paths.push_back(p);
        return &l.paths.back();
    }
    return nullptr;
}

LONG MakePrimary(const Monitor& m) {
    DisplayLayout l;
    LONG e = ReadLayout(l);
    if (e != ERROR_SUCCESS) return e;
    const auto* path = FindPath(l, m);
    const auto* mode = path ? SourceMode(l, *path) : nullptr;
    if (!mode) return ERROR_NOT_FOUND;
    if (mode->position.x == 0 && mode->position.y == 0) return ERROR_SUCCESS;
    MoveOriginTo(l, mode->position);
    return ApplyLayout(l);
}

LONG ApplyPlan(const LayoutPlan& plan, const Monitor* primary) {
    LONG e = ApplyLayout(plan.layout);
    if (e == ERROR_SUCCESS && !plan.placed && primary) e = MakePrimary(*primary);
    return e;
}

}  // namespace

LONG ReadLayout(DisplayLayout& out, UINT32 flags) {
    for (int attempt = 0; attempt < 5; ++attempt) {
        UINT32 paths = 0, modes = 0;
        LONG e = GetDisplayConfigBufferSizes(flags, &paths, &modes);
        if (e != ERROR_SUCCESS) return e;
        out.paths.resize(paths);
        out.modes.resize(modes);
        DISPLAYCONFIG_TOPOLOGY_ID topology;
        e = QueryDisplayConfig(flags, &paths, out.paths.data(), &modes, out.modes.data(),
                               flags & QDC_DATABASE_CURRENT ? &topology : nullptr);
        if (e == ERROR_INSUFFICIENT_BUFFER) continue;  // the layout changed between the two calls
        if (e != ERROR_SUCCESS) return e;
        out.paths.resize(paths);
        out.modes.resize(modes);
        return ERROR_SUCCESS;
    }
    return ERROR_INSUFFICIENT_BUFFER;
}

std::vector<Monitor> ListMonitors() {
    DisplayLayout all;
    if (ReadLayout(all, QDC_ALL_PATHS) != ERROR_SUCCESS) return {};

    std::vector<Monitor> monitors;
    for (const auto& p : all.paths) {
        if (!p.targetInfo.targetAvailable) continue;
        auto known = std::find_if(monitors.begin(), monitors.end(), [&](const Monitor& m) { return IsTarget(p, m); });
        if (known == monitors.end()) {
            Monitor m;
            m.id = ReadId(p);
            if (m.id.path.empty()) continue;
            m.adapter = p.targetInfo.adapterId;
            m.target = p.targetInfo.id;
            known = monitors.insert(monitors.end(), m);
        }
        if (!IsActive(p)) continue;
        known->active = true;
        known->number = GdiNumber(p);
        if (p.targetInfo.refreshRate.Denominator)
            known->hz = (double)p.targetInfo.refreshRate.Numerator / p.targetInfo.refreshRate.Denominator;
        if (const auto* s = SourceMode(all, p)) {
            LONG w = (LONG)s->width, h = (LONG)s->height;
            if (p.targetInfo.rotation == DISPLAYCONFIG_ROTATION_ROTATE90 ||
                p.targetInfo.rotation == DISPLAYCONFIG_ROTATION_ROTATE270)
                std::swap(w, h);  // the mode describes the unrotated picture
            known->rect = {s->position.x, s->position.y, s->position.x + w, s->position.y + h};
            known->primary = s->position.x == 0 && s->position.y == 0;
        }
    }

    int next = 1;
    for (auto& m : monitors) {
        if (m.number) continue;
        while (std::any_of(monitors.begin(), monitors.end(), [&](const Monitor& o) { return o.number == next; })) ++next;
        m.number = next;
    }
    std::sort(monitors.begin(), monitors.end(), [](const Monitor& a, const Monitor& b) { return a.number < b.number; });
    return monitors;
}

const Monitor* FindMonitor(const std::vector<Monitor>& monitors, const MonitorId& id) {
    std::vector<MonitorId> ids;
    for (auto& m : monitors) ids.push_back(m.id);
    int i = MatchId(ids, id);
    return i < 0 ? nullptr : &monitors[i];
}

bool IsOnDesktop(const MonitorId& id) {
    DisplayLayout l;
    if (ReadLayout(l) != ERROR_SUCCESS) return false;
    std::vector<MonitorId> ids;
    for (auto& p : l.paths) ids.push_back(ReadId(p));
    return MatchId(ids, id) >= 0;
}

std::optional<TvMode> CaptureTvMode(const DisplayLayout& layout, const Monitor& tv, const Monitor* main) {
    const auto* path = FindPath(layout, tv);
    const auto* source = path ? SourceMode(layout, *path) : nullptr;
    if (!source) return std::nullopt;
    UINT32 t = path->targetInfo.modeInfoIdx;
    if (t >= layout.modes.size() || layout.modes[t].infoType != DISPLAYCONFIG_MODE_INFO_TYPE_TARGET) return std::nullopt;

    const auto* mainPath = main ? FindPath(layout, *main) : nullptr;
    const auto* anchor = mainPath ? SourceMode(layout, *mainPath) : nullptr;
    if (!anchor) return std::nullopt;

    TvMode m;
    m.offset = {source->position.x - anchor->position.x, source->position.y - anchor->position.y};
    m.source = *source;
    m.target = layout.modes[t].targetMode;
    m.rotation = path->targetInfo.rotation;
    m.scaling = path->targetInfo.scaling;
    m.refresh = path->targetInfo.refreshRate;
    m.scanline = path->targetInfo.scanLineOrdering;
    return m;
}

std::optional<LayoutPlan> PlanWithTv(const DisplayLayout& current, const DisplayLayout& all, const Monitor& tv,
                                     const Monitor* main, const std::optional<TvMode>& saved) {
    LayoutPlan plan;
    plan.layout = Compact(current, current.paths);
    DisplayLayout& l = plan.layout;

    if (const auto* existing = FindPath(l, tv)) {  // already extended, just not primary
        const auto* mode = SourceMode(l, *existing);
        if (!mode) return std::nullopt;
        MoveOriginTo(l, mode->position);
        return plan;
    }

    DISPLAYCONFIG_PATH_INFO* path = AddPath(l, all, tv);
    if (!path) return std::nullopt;

    const auto* mainPath = main ? FindPath(current, *main) : nullptr;
    const auto* anchor = mainPath ? SourceMode(current, *mainPath) : nullptr;
    if (!saved || !anchor) {
        plan.placed = false;
        return plan;
    }

    DISPLAYCONFIG_MODE_INFO source{}, target{};
    source.infoType = DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE;
    source.adapterId = path->sourceInfo.adapterId;
    source.id = path->sourceInfo.id;
    source.sourceMode = saved->source;
    source.sourceMode.position = {anchor->position.x + saved->offset.x, anchor->position.y + saved->offset.y};
    target.infoType = DISPLAYCONFIG_MODE_INFO_TYPE_TARGET;
    target.adapterId = path->targetInfo.adapterId;
    target.id = path->targetInfo.id;
    target.targetMode = saved->target;

    path->targetInfo.rotation = saved->rotation;
    path->targetInfo.scaling = saved->scaling;
    path->targetInfo.refreshRate = saved->refresh;
    path->targetInfo.scanLineOrdering = saved->scanline;
    path->sourceInfo.modeInfoIdx = (UINT32)l.modes.size();
    l.modes.push_back(source);
    path->targetInfo.modeInfoIdx = (UINT32)l.modes.size();
    l.modes.push_back(target);

    MoveOriginTo(l, source.sourceMode.position);
    return plan;
}

std::optional<LayoutPlan> PlanWithoutTv(const DisplayLayout& current, const DisplayLayout& all, const Monitor& tv,
                                        const Monitor* main) {
    std::vector<DISPLAYCONFIG_PATH_INFO> keep;
    for (auto& p : current.paths)
        if (!IsTarget(p, tv)) keep.push_back(p);

    LayoutPlan plan;
    plan.layout = Compact(current, keep);
    DisplayLayout& l = plan.layout;

    const auto* path = main ? FindPath(l, *main) : nullptr;
    if (!path && main) {  // the main monitor was switched off too, so bring it back
        if (!AddPath(l, all, *main)) return std::nullopt;
        plan.placed = false;
        return plan;
    }
    if (!path) {  // no usable main monitor: fall back to whichever one is left
        if (l.paths.empty()) return std::nullopt;
        path = &l.paths.front();
    }
    const auto* mode = SourceMode(l, *path);
    if (!mode) return std::nullopt;
    MoveOriginTo(l, mode->position);
    return plan;
}

static LONG SetLayout(const DisplayLayout& layout, UINT32 flags) {
    DisplayLayout l = layout;  // the API takes non-const pointers
    return SetDisplayConfig((UINT32)l.paths.size(), l.paths.data(), (UINT32)l.modes.size(), l.modes.data(),
                            flags | SDC_USE_SUPPLIED_DISPLAY_CONFIG | SDC_ALLOW_CHANGES);
}

LONG ValidateLayout(const DisplayLayout& layout) { return SetLayout(layout, SDC_VALIDATE); }
LONG ApplyLayout(const DisplayLayout& layout) { return SetLayout(layout, SDC_APPLY | SDC_SAVE_TO_DATABASE); }

LONG SwitchToTv(const Monitor& tv, const Monitor* main, const std::optional<TvMode>& saved) {
    DisplayLayout current, all;
    LONG e = ReadLayout(current);
    if (e == ERROR_SUCCESS) e = ReadLayout(all, QDC_ALL_PATHS);
    if (e != ERROR_SUCCESS) return e;

    auto plan = PlanWithTv(current, all, tv, main, saved);
    if (!plan) return ERROR_NOT_FOUND;
    if (plan->placed && saved && ValidateLayout(plan->layout) != ERROR_SUCCESS) {
        // The remembered mode no longer works (new cable, changed HDMI setting): let Windows choose.
        plan = PlanWithTv(current, all, tv, main, std::nullopt);
        if (!plan) return ERROR_NOT_FOUND;
    }
    return ApplyPlan(*plan, &tv);
}

LONG SwitchToMain(const Monitor& tv, const Monitor* main) {
    DisplayLayout current, all;
    LONG e = ReadLayout(current);
    if (e == ERROR_SUCCESS) e = ReadLayout(all, QDC_ALL_PATHS);
    if (e != ERROR_SUCCESS) return e;
    auto plan = PlanWithoutTv(current, all, tv, main);
    if (!plan) return ERROR_NOT_FOUND;
    return ApplyPlan(*plan, main);
}
