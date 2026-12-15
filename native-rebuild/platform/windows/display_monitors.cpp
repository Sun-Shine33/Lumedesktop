#include "platform/windows/display_monitors.h"

#include <algorithm>
#include <cwctype>
#include <map>
#include <set>

namespace lume::platform::windows {
namespace {
std::wstring UppercaseIdentity(std::wstring value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](wchar_t character) { return static_cast<wchar_t>(std::towupper(character)); });
    return value;
}

std::uint64_t HashIdentity(const std::wstring& identity) {
    std::uint64_t hash = 14695981039346656037ull;
    for (const auto character : identity) {
        const auto value = static_cast<std::uint16_t>(std::towupper(character));
        hash ^= value & 0xffu;
        hash *= 1099511628211ull;
        hash ^= value >> 8u;
        hash *= 1099511628211ull;
    }
    return hash == 0 ? 1 : hash;
}

std::uint64_t LegacyDisplayId(const std::wstring& name) {
    return HashIdentity(name);
}

struct MonitorTargets {
    std::set<std::wstring> paths;
    std::wstring friendlyName;
};
using MonitorPathsBySource = std::map<std::wstring, MonitorTargets>;

MonitorPathsBySource ActiveMonitorPathsBySource() {
    MonitorPathsBySource result;
    for (int attempt = 0; attempt < 3; ++attempt) {
        UINT32 pathCount = 0;
        UINT32 modeCount = 0;
        if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) != ERROR_SUCCESS) return result;

        std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
        std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
        const auto status = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(), &modeCount,
                                               modes.data(), nullptr);
        if (status == ERROR_INSUFFICIENT_BUFFER) continue;
        if (status != ERROR_SUCCESS) return result;

        paths.resize(pathCount);
        for (const auto& path : paths) {
            DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
            source.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
            source.header.size = sizeof(source);
            source.header.adapterId = path.sourceInfo.adapterId;
            source.header.id = path.sourceInfo.id;
            if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS || !source.viewGdiDeviceName[0]) continue;

            DISPLAYCONFIG_TARGET_DEVICE_NAME target{};
            target.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
            target.header.size = sizeof(target);
            target.header.adapterId = path.targetInfo.adapterId;
            target.header.id = path.targetInfo.id;
            if (DisplayConfigGetDeviceInfo(&target.header) != ERROR_SUCCESS || !target.monitorDevicePath[0]) continue;

            auto& targets = result[UppercaseIdentity(source.viewGdiDeviceName)];
            targets.paths.insert(UppercaseIdentity(target.monitorDevicePath));
            if (targets.friendlyName.empty()) targets.friendlyName = target.monitorFriendlyDeviceName;
        }
        return result;
    }
    return result;
}

std::set<std::wstring> MonitorPnpIds(const std::wstring& sourceName) {
    std::set<std::wstring> result;
    for (DWORD index = 0; index < 32; ++index) {
        DISPLAY_DEVICEW monitor{};
        monitor.cb = sizeof(monitor);
        if (!EnumDisplayDevicesW(sourceName.c_str(), index, &monitor, EDD_GET_DEVICE_INTERFACE_NAME)) break;
        if (monitor.DeviceID[0]) result.insert(UppercaseIdentity(monitor.DeviceID));
    }
    return result;
}

std::uint64_t PersistentDisplayId(const std::wstring& prefix, const std::set<std::wstring>& identities) {
    std::wstring identity = L"LUME-PHYSICAL-DISPLAY-V1|";
    identity += prefix;
    for (const auto& value : identities) {
        identity.push_back(L'|');
        identity += value;
    }
    return HashIdentity(identity);
}

std::uint64_t FallbackDisplayId(const std::wstring& name) {
    std::wstring identity = L"LUME-GDI-SOURCE-V1|";
    identity += UppercaseIdentity(name);
    return HashIdentity(identity);
}

}  // namespace

std::vector<DisplayMonitor> ConnectedDisplayMonitors() {
    std::vector<DisplayMonitor> displays;
    const auto monitorPaths = ActiveMonitorPathsBySource();
    struct EnumerationContext {
        std::vector<DisplayMonitor>& displays;
        const MonitorPathsBySource& monitorPaths;
    } enumeration{displays, monitorPaths};
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR monitor, HDC, LPRECT, LPARAM context) -> BOOL {
        MONITORINFOEXW info{};
        info.cbSize = sizeof(info);
        if (GetMonitorInfoW(monitor, &info) && !IsRectEmpty(&info.rcMonitor)) {
            auto& enumeration = *reinterpret_cast<EnumerationContext*>(context);
            const std::wstring name(info.szDevice);
            const auto sourceName = UppercaseIdentity(name);
            std::uint64_t id = 0;
            bool stableIdentity = false;
            std::wstring friendlyName;
            const auto paths = enumeration.monitorPaths.find(sourceName);
            if (paths != enumeration.monitorPaths.end() && !paths->second.paths.empty()) {
                id = PersistentDisplayId(L"DISPLAYCONFIG", paths->second.paths);
                friendlyName = paths->second.friendlyName;
                stableIdentity = true;
            } else {
                const auto pnpIds = MonitorPnpIds(name);
                if (!pnpIds.empty()) {
                    id = PersistentDisplayId(L"PNP", pnpIds);
                    stableIdentity = true;
                }
            }
            if (!stableIdentity) id = FallbackDisplayId(name);
            const RECT work = IsRectEmpty(&info.rcWork) ? info.rcMonitor : info.rcWork;
            enumeration.displays.push_back({name, info.rcMonitor, work,
                (info.dwFlags & MONITORINFOF_PRIMARY) != 0, stableIdentity ? std::to_wstring(id) : L"",
                friendlyName, id, LegacyDisplayId(name)});
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&enumeration));
    std::map<std::uint64_t, std::size_t> identityCounts;
    for (const auto& display : displays) ++identityCounts[display.id];
    for (auto& display : displays) {
        if (identityCounts[display.id] > 1) {
            display.id = FallbackDisplayId(display.device);
            display.identity.clear();
        }
    }
    std::sort(displays.begin(), displays.end(), [](const DisplayMonitor& a, const DisplayMonitor& b) {
        if (a.identity.empty() != b.identity.empty()) return !a.identity.empty();
        if (a.id != b.id) return a.id < b.id;
        if (a.primary != b.primary) return a.primary;
        const auto order = CompareStringOrdinal(a.device.data(), static_cast<int>(a.device.size()),
                                                b.device.data(), static_cast<int>(b.device.size()), TRUE);
        return order == CSTR_LESS_THAN;
    });
    if (displays.size() > 64) displays.resize(64);
    return displays;
}

}  // namespace lume::platform::windows
