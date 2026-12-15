#pragma once
#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace lume::platform::windows {
struct DisplayMonitor {
    std::wstring device;
    RECT bounds{}, work{};
    bool primary=false;
    std::wstring identity, friendlyName;
    // Wallpaper IDs remain compatible with existing per-display assignments.
    std::uint64_t id=0, legacyId=0;
};
inline bool operator==(const DisplayMonitor& a,const DisplayMonitor& b) {
    return a.device==b.device&&a.primary==b.primary&&a.identity==b.identity&&a.friendlyName==b.friendlyName&&
        EqualRect(&a.bounds,&b.bounds)&&EqualRect(&a.work,&b.work);
}

std::vector<DisplayMonitor> ConnectedDisplayMonitors();

inline const std::wstring& DisplayMonitorIdentity(const DisplayMonitor& monitor) {
    return monitor.identity;
}
inline std::vector<std::wstring> DisplayMonitorNames(const std::vector<DisplayMonitor>& monitors) {
    std::vector<std::wstring> result;
    result.reserve(monitors.size());
    for (const auto& monitor : monitors) result.push_back(monitor.friendlyName);
    return result;
}

// Only an unbound legacy choice can follow a numeric slot. An offline
// monitor must not silently bind to a replacement occupying its old slot.
inline int DisplayMonitorSelection(const std::vector<DisplayMonitor>& monitors, int screen, std::wstring_view identity) {
    if (screen <= 0) return 0;
    if (identity.empty()) return screen <= static_cast<int>(monitors.size()) ? screen : 0;
    const auto match = std::find_if(monitors.begin(), monitors.end(), [&](const auto& monitor) {
        return monitor.identity == identity;
    });
    return match == monitors.end() ? 0 : static_cast<int>(match - monitors.begin()) + 1;
}
}  // namespace lume::platform::windows
