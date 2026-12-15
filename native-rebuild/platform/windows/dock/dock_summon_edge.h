#pragma once
#include "core/dock/dock_model.h"
#include "platform/windows/display_monitors.h"
#include <cstddef>
#include <optional>
#include <vector>

namespace lume::platform::windows {
class DockSummonEdge {
public:
    // A reserved strip (usually the Windows taskbar) keeps its whole hit
    // area. On that side the trigger is a narrow band in the work area.
    static bool Occupied(const DisplayMonitor& screen, dock::Edge edge) {
        if (IsRectEmpty(&screen.work)) return false;
        switch (edge) {
        case dock::Edge::Bottom: return screen.work.bottom < screen.bounds.bottom;
        case dock::Edge::Top: return screen.work.top > screen.bounds.top;
        case dock::Edge::Left: return screen.work.left > screen.bounds.left;
        case dock::Edge::Right: return screen.work.right < screen.bounds.right;
        }
        return false;
    }

    static bool AtEdge(POINT point, const DisplayMonitor& screen, dock::Edge edge) {
        const bool occupied = Occupied(screen, edge);
        const auto& bounds = occupied ? screen.work : screen.bounds;
        const LONG depth = occupied ? 4 : 1;
        if (!PtInRect(&screen.bounds, point) || !PtInRect(&bounds, point)) return false;
        switch (edge) {
        case dock::Edge::Bottom: return bounds.bottom - point.y <= depth;
        case dock::Edge::Top: return point.y - bounds.top < depth;
        case dock::Edge::Left: return point.x - bounds.left < depth;
        case dock::Edge::Right: return bounds.right - point.x <= depth;
        }
        return false;
    }

    void Reset(std::optional<POINT> point, const std::vector<DisplayMonitor>& screens, dock::Edge edge) {
        touching_ = !point || Target(*point, screens, edge).has_value();
    }

    std::optional<std::size_t> Move(POINT point, const std::vector<DisplayMonitor>& screens, dock::Edge edge) {
        const auto target = Target(point, screens, edge);
        const bool entered = target.has_value() && !touching_;
        touching_ = target.has_value();
        return entered ? target : std::nullopt;
    }

private:
    static std::optional<std::size_t> Target(POINT point, const std::vector<DisplayMonitor>& screens, dock::Edge edge) {
        for (std::size_t slot = 0; slot < screens.size(); ++slot)
            if (AtEdge(point, screens[slot], edge)) return slot;
        return std::nullopt;
    }

    bool touching_ = true;
};
}  // namespace lume::platform::windows
