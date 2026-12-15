#pragma once

#include "platform/windows/widget_ui/widget_canvas.h"
#include <memory>
#include <windows.h>

namespace lume::platform::windows {

struct AcrylicSettings {
    std::uint32_t color = 0x203942;
    unsigned opacity = 66;
    unsigned blur = 60;
    unsigned grain = 12;
};

inline constexpr UINT LumeAcrylicChangedMessage = WM_APP + 0x6b2;

void SetAcrylicSettings(std::uint32_t scope, const AcrylicSettings* settings);
AcrylicSettings AcrylicSettingsFor(std::uint32_t scope);
void PaintAcrylic(WidgetCanvas& canvas, HWND window, std::uint32_t scope,
    WidgetRect bounds, float radius, const POINT* screenOrigin = nullptr, float innerRadius = 0,
    unsigned dpiOverride = 0, unsigned rasterLimit = 0);
void ForgetAcrylicWindow(HWND window);
void InvalidateAcrylicWallpaper();

// Offscreen samples use their own wallpaper image independently of the desktop.
struct AcrylicPreviewBackdrop;
std::shared_ptr<const AcrylicPreviewBackdrop> PrepareAcrylicPreview(const WidgetBitmap& wallpaper);
WidgetBitmap RenderAcrylicPreview(const AcrylicPreviewBackdrop&, std::uint32_t scope, RECT bounds, float radius);

}
