#pragma once

#include "platform/windows/material/acrylic_background.h"
#include <vector>

namespace lume::platform::windows {

// The clock and calendar use their own font renderers. Their foreground pixels
// use the same premultiplied format as WidgetCanvas.
inline void BlendAcrylicBehind(WidgetCanvas& canvas, WidgetBitmap& background,
    std::vector<std::uint32_t>& foreground, unsigned width, unsigned height, unsigned dpi,
    HWND window, std::uint32_t scope, float radius, const POINT* screenOrigin = nullptr) {
    const auto dip = 96.f / static_cast<float>(dpi);
    const WidgetRect bounds{0, 0, width * dip, height * dip};
    if (!canvas.Begin(bounds.width, bounds.height, dpi)) return;
    PaintAcrylic(canvas, window, scope, bounds, radius, screenOrigin, 0, dpi);
    if (!canvas.Finish(background) || background.width != width || background.height != height ||
        background.pixels.size() != foreground.size()) return;

    for (std::size_t i = 0; i < foreground.size(); ++i) {
        auto& pixel = foreground[i];
        const auto under = background.pixels[i];
        const auto remaining = 255u - (pixel >> 24);
        if (!remaining || !under) continue;
        if (!pixel) { pixel = under; continue; }
        for (const unsigned shift : {0u, 8u, 16u, 24u})
            pixel += (((((under >> shift) & 255u) * remaining) + 127u) / 255u) << shift;
    }
}

}
