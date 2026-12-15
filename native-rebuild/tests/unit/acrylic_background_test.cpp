#include "platform/windows/material/acrylic_background.h"
#include "platform/windows/material/glass_scope.h"

#include <objbase.h>

#include <iostream>

namespace {
using namespace lume::platform::windows;
bool passed = true;
void Check(bool result, const char* message) {
    if (result) return;
    passed = false;
    std::cerr << message << '\n';
}
}

int main() {
    const auto apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(apartment)) return 1;
    const auto window = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP,
        37, 46, 96, 96, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!window) {
        CoUninitialize();
        return 1;
    }

    const auto kind = glass_scope::Weather;
    const auto instance = glass_scope::ForInstance(kind, 2);
    AcrylicSettings settings{0x406080, 50, 0, 0};
    SetAcrylicSettings(kind, &settings);
    Check(AcrylicSettingsFor(instance).color == settings.color, "a widget instance inherits its kind's acrylic settings");

    auto canvas = std::make_unique<WidgetCanvas>();
    const auto dpi = GetDpiForWindow(window);
    const auto paint = [&](float innerRadius = 0) {
        WidgetBitmap bitmap;
        Check(canvas->Begin(64, 64, dpi), "start acrylic paint");
        PaintAcrylic(*canvas, window, instance, {0, 0, 64, 64}, 32, nullptr, innerRadius);
        Check(canvas->Finish(bitmap), "finish acrylic paint");
        return bitmap;
    };
    const auto sample = [](const WidgetBitmap& frame, unsigned x, unsigned y) {
        if (frame.pixels.empty()) return 0u;
        return frame.pixels[(frame.height * y / 64) * frame.width + frame.width * x / 64];
    };
    const auto tinted = paint();
    Check(sample(tinted, 32, 32) == 0x7f203040u, "a tinted pane is usable with wallpaper blur disabled");
    Check(sample(tinted, 0, 0) == 0, "acrylic preserves transparent corners");
    const auto ring = paint(16);
    Check(sample(ring, 32, 32) == 0 && sample(ring, 32, 8) > 0, "annular acrylic preserves the center cutout");

    settings = {0x803020, 80, 0, 100};
    SetAcrylicSettings(instance, &settings);
    MSG repaint{};
    Check(PeekMessageW(&repaint, window, LumeAcrylicChangedMessage, LumeAcrylicChangedMessage, PM_REMOVE) != 0,
        "an acrylic setting change requests a repaint for the current window");
    const auto grain = paint();
    Check(sample(grain, 32, 32) >> 24 == 204 && sample(grain, 32, 32) != sample(grain, 28, 32),
        "the instance settings apply the opacity and vary the grain");
    Check(paint().pixels == grain.pixels, "the grain does not flicker between unchanged frames");
    Check(!GetModuleHandleW(L"LumeGlass.dll"), "acrylic does not attach the glass capture module");
    canvas.reset();
    ForgetAcrylicWindow(window);
    SetAcrylicSettings(instance, nullptr);
    SetAcrylicSettings(kind, nullptr);
    DestroyWindow(window);
    CoUninitialize();
    return passed ? 0 : 1;
}
