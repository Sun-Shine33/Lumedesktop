#include "platform/windows/material/acrylic_background.h"

#include "platform/windows/material/glass_scope.h"
#include "platform/windows/wallpaper/static_image.h"

#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <condition_variable>
#include <map>
#include <mutex>
#include <tuple>
#include <thread>
#include <utility>

namespace lume::platform::windows {
namespace {
using Microsoft::WRL::ComPtr;
constexpr unsigned BlurLevels = 6;
constexpr int AtlasLimit = 512, PaneLimit = 384;
constexpr std::size_t DisplayLimit = 8;

struct ScreenRect {
    LONG left, top, right, bottom;
    auto Key() const { return std::tie(left, top, right, bottom); }
    bool operator<(const ScreenRect& other) const { return Key() < other.Key(); }
    bool operator==(const ScreenRect& other) const { return Key() == other.Key(); }
    bool Contains(double x, double y) const {
        return x >= left && x < right && y >= top && y < bottom;
    }
    LONG Width() const { return right - left; }
    LONG Height() const { return bottom - top; }
};

struct WallpaperAtlas {
    ScreenRect area{};
    int width = 0, height = 0;
    std::array<std::vector<std::uint32_t>, BlurLevels> pixels;

    std::uint32_t Pixel(unsigned level, double x, double y) const {
        const int column = std::clamp(static_cast<int>((x - area.left) * width / area.Width()), 0, width - 1);
        const int row = std::clamp(static_cast<int>((y - area.top) * height / area.Height()), 0, height - 1);
        return pixels[level][static_cast<std::size_t>(row) * width + column];
    }
};

std::uint32_t Bgr(int red, int green, int blue, int alpha = 255) {
    return (static_cast<std::uint32_t>(alpha) << 24) | (static_cast<std::uint32_t>(red) << 16) |
           (static_cast<std::uint32_t>(green) << 8) | static_cast<std::uint32_t>(blue);
}

int Channel(std::uint32_t pixel, unsigned shift) {
    return static_cast<int>((pixel >> shift) & 255);
}

// Each line uses a running sum with replicated edge pixels.
void BoxBlur(const std::vector<std::uint32_t>& source, std::vector<std::uint32_t>& target,
    int width, int height, int radius, bool horizontal) {
    const int lineCount = horizontal ? height : width;
    const int length = horizontal ? width : height;
    const int divisor = 2 * radius + 1;
    for (int line = 0; line < lineCount; ++line) {
        const auto index = [&](int offset) {
            return static_cast<std::size_t>(horizontal ? line * width + offset : offset * width + line);
        };
        std::array<int, 3> sums{};
        const auto add = [&](std::uint32_t pixel, int direction) {
            for (unsigned channel = 0; channel < sums.size(); ++channel)
                sums[channel] += direction * Channel(pixel, channel * 8);
        };
        for (int i = -radius; i <= radius; ++i) add(source[index(std::clamp(i, 0, length - 1))], 1);
        for (int offset = 0; offset < length; ++offset) {
            target[index(offset)] = Bgr(sums[2] / divisor, sums[1] / divisor, sums[0] / divisor);
            add(source[index(std::max(0, offset - radius))], -1);
            add(source[index(std::min(length - 1, offset + radius + 1))], 1);
        }
    }
}

void BuildBlurLevels(WallpaperAtlas& atlas) {
    const auto& original = atlas.pixels.front();
    std::vector<std::uint32_t> temporary(original.size());
    for (unsigned level = 1; level < BlurLevels; ++level) {
        auto& image = atlas.pixels[level];
        image.resize(original.size());
        const int radius = std::max(1, std::min(atlas.width, atlas.height) * static_cast<int>(level) / 90);
        BoxBlur(original, temporary, atlas.width, atlas.height, radius, true);
        BoxBlur(temporary, image, atlas.width, atlas.height, radius, false);
        BoxBlur(image, temporary, atlas.width, atlas.height, radius, true);
        BoxBlur(temporary, image, atlas.width, atlas.height, radius, false);
    }
}

std::wstring WallpaperFor(IDesktopWallpaper& desktop, ScreenRect area) {
    UINT count = 0;
    if (FAILED(desktop.GetMonitorDevicePathCount(&count))) return {};
    for (UINT index = 0; index < count; ++index) {
        LPWSTR device = nullptr;
        if (FAILED(desktop.GetMonitorDevicePathAt(index, &device)) || !device) continue;
        RECT rect{};
        LPWSTR path = nullptr;
        const bool match = SUCCEEDED(desktop.GetMonitorRECT(device, &rect)) &&
            ScreenRect{rect.left, rect.top, rect.right, rect.bottom} == area;
        if (match) desktop.GetWallpaper(device, &path);
        CoTaskMemFree(device);
        std::wstring result = path ? path : L"";
        CoTaskMemFree(path);
        if (match) return result;
    }
    return {};
}

std::shared_ptr<const WallpaperAtlas> LoadWallpaper(ScreenRect monitor) {
    ComPtr<IDesktopWallpaper> desktop;
    if (FAILED(CoCreateInstance(CLSID_DesktopWallpaper, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&desktop))))
        return {};
    const auto path = WallpaperFor(*desktop.Get(), monitor);
    if (path.empty()) return {};
    // Skip network paths, including mapped shares, so an unavailable file
    // server cannot block either painting or shutdown of its worker.
    if (path.size() < 3 || path[1] != L':' || path[2] != L'\\' ||
        GetDriveTypeW(path.substr(0, 3).c_str()) != DRIVE_FIXED) return {};
    wallpaper::StaticImage source;
    std::string error;
    if (wallpaper::LoadStaticImage(path, nullptr, AtlasLimit, AtlasLimit, false, nullptr, source, error) !=
        wallpaper::StaticImageLoad::Loaded || !source.sourceWidth || !source.sourceHeight) return {};

    DESKTOP_WALLPAPER_POSITION mode = DWPOS_FILL;
    desktop->GetPosition(&mode);
    COLORREF desktopColor = RGB(0, 0, 0);
    desktop->GetBackgroundColor(&desktopColor);
    const auto letterbox = Bgr(GetRValue(desktopColor), GetGValue(desktopColor), GetBValue(desktopColor));
    ScreenRect projection = monitor;
    if (mode == DWPOS_SPAN) {
        const auto x = GetSystemMetrics(SM_XVIRTUALSCREEN), y = GetSystemMetrics(SM_YVIRTUALSCREEN);
        const auto width = GetSystemMetrics(SM_CXVIRTUALSCREEN), height = GetSystemMetrics(SM_CYVIRTUALSCREEN);
        if (width > 0 && height > 0) projection = {x, y, x + width, y + height};
    }
    double contentWidth = projection.Width(), contentHeight = projection.Height();
    if (mode != DWPOS_STRETCH) {
        double scale = 1;
        const auto alongX = contentWidth / source.sourceWidth, alongY = contentHeight / source.sourceHeight;
        if (mode == DWPOS_FIT) scale = std::min(alongX, alongY);
        if (mode == DWPOS_FILL || mode == DWPOS_SPAN) scale = std::max(alongX, alongY);
        contentWidth = scale * source.sourceWidth;
        contentHeight = scale * source.sourceHeight;
    }
    const bool tile = mode == DWPOS_TILE;
    const double left = projection.left + (tile ? 0 : (projection.Width() - contentWidth) / 2.0);
    const double top = projection.top + (tile ? 0 : (projection.Height() - contentHeight) / 2.0);
    const double reduction = std::min(1.0, static_cast<double>(AtlasLimit) /
        std::max(monitor.Width(), monitor.Height()));
    auto atlas = std::make_shared<WallpaperAtlas>();
    atlas->area = monitor;
    atlas->width = std::max(1, static_cast<int>(std::lround(monitor.Width() * reduction)));
    atlas->height = std::max(1, static_cast<int>(std::lround(monitor.Height() * reduction)));
    const std::size_t count = static_cast<std::size_t>(atlas->width) * atlas->height;
    auto& original = atlas->pixels.front();
    original.resize(count, letterbox);
    for (int y = 0; y < atlas->height; ++y) {
        const double screenY = monitor.top + (y + .5) * monitor.Height() / atlas->height;
        double v = (screenY - top) / contentHeight;
        if (tile) v -= std::floor(v);
        if (v < 0 || v >= 1) continue;
        const auto row = static_cast<std::size_t>(std::min(source.height - 1, static_cast<unsigned>(v * source.height)));
        for (int x = 0; x < atlas->width; ++x) {
            const double screenX = monitor.left + (x + .5) * monitor.Width() / atlas->width;
            double u = (screenX - left) / contentWidth;
            if (tile) u -= std::floor(u);
            if (u < 0 || u >= 1) continue;
            const auto column = std::min(source.width - 1, static_cast<unsigned>(u * source.width));
            original[static_cast<std::size_t>(y) * atlas->width + x] = source.pixels[row * source.width + column];
        }
    }
    BuildBlurLevels(*atlas);
    return atlas;
}

struct SampleArea {
    ScreenRect monitor{};
    std::shared_ptr<const WallpaperAtlas> image;
};
struct PaintInputs {
    AcrylicSettings settings;
    std::array<SampleArea, DisplayLimit> displays{};
    std::size_t displayCount = 0;
    std::uint64_t generation = 0;
};
bool Same(const AcrylicSettings& left, const AcrylicSettings& right) {
    return left.color == right.color && left.opacity == right.opacity && left.blur == right.blur &&
        left.grain == right.grain;
}

struct FrameKey {
    double x, y, width, height;
    float radius, innerRadius;
    unsigned scale, rasterLimit;
    AcrylicSettings settings;
    std::uint64_t generation;
    bool operator==(const FrameKey& other) const {
        return x == other.x && y == other.y && width == other.width && height == other.height &&
            radius == other.radius && innerRadius == other.innerRadius && scale == other.scale &&
            rasterLimit == other.rasterLimit && Same(settings, other.settings) &&
            generation == other.generation;
    }
};

class AcrylicRuntime final {
public:
    ~AcrylicRuntime() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stop_ = true;
        }
        wake_.notify_one();
        if (worker_.joinable()) worker_.join();
    }

    void Set(std::uint32_t scope, const AcrylicSettings* settings) {
        if (!scope) return;
        const AcrylicSettings next = settings ? AcrylicSettings{settings->color & 0xffffff,
            std::min(settings->opacity, 100u), std::min(settings->blur, 100u),
            std::min(settings->grain, 100u)} : AcrylicSettings{};
        std::lock_guard<std::mutex> lock(mutex_);
        const auto found = settings_.find(scope);
        if (settings) {
            if (found != settings_.end() && Same(found->second, next)) return;
            settings_[scope] = next;
        } else {
            if (found == settings_.end()) return;
            settings_.erase(found);
        }
        for (const auto& [window, entry] : windows_)
            if (scope == entry.scope || scope == glass_scope::KindOf(entry.scope)) Repaint(window);
    }

    void Forget(HWND window) {
        std::lock_guard<std::mutex> lock(mutex_);
        windows_.erase(window);
        if (windows_.empty()) sources_.clear();
    }

    AcrylicSettings Settings(std::uint32_t scope) {
        std::lock_guard<std::mutex> lock(mutex_);
        return ResolveSettings(scope);
    }

    void Invalidate() {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto now = GetTickCount64();
        if (lastInvalidation_ && now - lastInvalidation_ < 250) return;  // One broadcast reaches every widget.
        lastInvalidation_ = now;
        ++revision_;
        ++generation_;
        sources_.clear();
        for (const auto& [window, entry] : windows_) Repaint(window);
    }

    PaintInputs Prepare(HWND window, std::uint32_t scope, const RECT& clip) {
        PaintInputs inputs;
        EnumDisplayMonitors(nullptr, &clip, [](HMONITOR monitor, HDC, LPRECT, LPARAM data) -> BOOL {
            auto& result = *reinterpret_cast<PaintInputs*>(data);
            if (result.displayCount == result.displays.size()) return FALSE;
            MONITORINFO info{}; info.cbSize = sizeof(info);
            if (GetMonitorInfoW(monitor, &info)) {
                const auto& rect = info.rcMonitor;
                if (rect.right > rect.left && rect.bottom > rect.top)
                    result.displays[result.displayCount++].monitor = {rect.left, rect.top, rect.right, rect.bottom};
            }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&inputs));
        std::lock_guard<std::mutex> lock(mutex_);
        windows_[window].scope = scope;
        inputs.settings = ResolveSettings(scope);
        inputs.generation = generation_;
        if (!inputs.settings.blur) return inputs;
        for (std::size_t i = 0; i < inputs.displayCount; ++i) {
            auto& display = inputs.displays[i];
            auto source = sources_.find(display.monitor);
            if (source == sources_.end() && sources_.size() < DisplayLimit &&
                (worker_.joinable() || StartWorker())) {
                source = sources_.emplace(display.monitor, Source{++ticket_}).first;
                wake_.notify_one();
            }
            if (source != sources_.end()) display.image = source->second.image;
        }
        return inputs;
    }

    std::shared_ptr<const WidgetBitmap> Previous(HWND window, const FrameKey& key) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto found = windows_.find(window);
        if (found != windows_.end() && found->second.image && found->second.key == key) return found->second.image;
        return {};
    }

    void Remember(HWND window, const FrameKey& key, const std::shared_ptr<const WidgetBitmap>& pixels) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto found = windows_.find(window);
        if (found != windows_.end()) {
            found->second.key = key;
            found->second.image = pixels;
        }
    }

private:
    AcrylicSettings ResolveSettings(std::uint32_t scope) const {
        auto found = settings_.find(scope);
        if (found == settings_.end()) found = settings_.find(glass_scope::KindOf(scope));
        return found != settings_.end() ? found->second : AcrylicSettings{};
    }

    struct Source {
        std::uint64_t request;
        bool begun = false;
        std::shared_ptr<const WallpaperAtlas> image;
    };
    struct Window {
        std::uint32_t scope = 0;
        FrameKey key{};
        std::shared_ptr<const WidgetBitmap> image;
    };
    static void Repaint(HWND window) { PostMessageW(window, LumeAcrylicChangedMessage, 0, 0); }
    bool StartWorker() {
        try { worker_ = std::thread([this] { Work(); }); }
        catch (...) { return false; }
        return true;
    }
    void Work() {
        const auto apartment = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        std::unique_lock<std::mutex> lock(mutex_);
        for (;;) {
            auto pending = [&] {
                return std::find_if(sources_.begin(), sources_.end(), [](const auto& pair) { return !pair.second.begun; });
            };
            wake_.wait(lock, [&] { return stop_ || pending() != sources_.end(); });
            if (stop_) break;
            const auto next = pending();
            next->second.begun = true;
            const auto rect = next->first;
            const auto ticket = next->second.request;
            const auto revision = revision_;
            lock.unlock();
            std::shared_ptr<const WallpaperAtlas> image;
            if (SUCCEEDED(apartment)) {
                try { image = LoadWallpaper(rect); }
                catch (...) {}  // A failed decorative image leaves the tinted pane usable.
            }
            lock.lock();
            const auto found = sources_.find(rect);
            if (revision == revision_ && found != sources_.end() && found->second.request == ticket) {
                found->second.image = std::move(image);
                if (found->second.image) {
                    ++generation_;
                    for (const auto& [window, entry] : windows_) Repaint(window);
                }
            }
        }
        lock.unlock();
        if (SUCCEEDED(apartment)) CoUninitialize();
    }

    std::mutex mutex_;
    std::condition_variable wake_;
    std::thread worker_;
    std::map<ScreenRect, Source> sources_;
    std::map<HWND, Window> windows_;
    std::map<std::uint32_t, AcrylicSettings> settings_;
    std::uint64_t revision_ = 0, generation_ = 0, ticket_ = 0;
    ULONGLONG lastInvalidation_ = 0;
    bool stop_ = false;
};

AcrylicRuntime& Runtime() {
    static AcrylicRuntime runtime;
    return runtime;
}

WidgetBitmap DrawPane(const FrameKey& key, const PaintInputs& inputs) {
    auto frame = WidgetBitmap{};
    const auto scale = std::min(1.0, key.rasterLimit / std::max(key.width, key.height));
    frame.width = std::max(1u, static_cast<unsigned>(std::lround(key.width * scale)));
    frame.height = std::max(1u, static_cast<unsigned>(std::lround(key.height * scale)));
    frame.pixels.resize(static_cast<std::size_t>(frame.width) * frame.height);
    const auto tint = key.settings.color;
    const auto tintStrength = static_cast<int>(key.settings.opacity);
    const auto tintAlpha = std::max(1, tintStrength * 255 / 100);  // Keep the pane hit-testable at zero.
    const double shiftFrom = key.settings.blur * (BlurLevels - 1) / 100.0;
    const auto low = static_cast<unsigned>(shiftFrom);
    const auto high = std::min(low + 1, BlurLevels - 1);
    const auto blend = static_cast<int>(std::lround((shiftFrom - low) * 100.0));
    const double halfWidth = key.width / 2, halfHeight = key.height / 2;
    const double radius = std::clamp<double>(key.radius * key.scale / 96.0, 0, std::min(halfWidth, halfHeight));
    const double cutout = std::clamp<double>(key.innerRadius * key.scale / 96.0, 0, radius);
    for (unsigned y = 0; y < frame.height; ++y) {
        const double localY = (y + .5) * key.height / frame.height;
        const double dy = std::abs(localY - halfHeight) - (halfHeight - radius);
        for (unsigned x = 0; x < frame.width; ++x) {
            const double localX = (x + .5) * key.width / frame.width;
            const double dx = std::abs(localX - halfWidth) - (halfWidth - radius);
            double distance = std::hypot(std::max(dx, 0.0), std::max(dy, 0.0)) +
                std::min(std::max(dx, dy), 0.0) - radius;
            if (cutout > 0) distance = std::max(distance, cutout - std::hypot(localX - halfWidth, localY - halfHeight));
            const double coverage = std::clamp(.5 - distance * scale, 0.0, 1.0);
            if (coverage <= 0) continue;
            const double screenX = key.x + localX, screenY = key.y + localY;
            const WallpaperAtlas* atlas = nullptr;
            for (std::size_t display = 0; display < inputs.displayCount; ++display) {
                const auto& candidate = inputs.displays[display];
                if (candidate.monitor.Contains(screenX, screenY)) {
                    atlas = candidate.image.get();
                    break;
                }
            }
            const auto first = atlas ? atlas->Pixel(low, screenX, screenY) : tint;
            const auto second = atlas && blend ? atlas->Pixel(high, screenX, screenY) : first;
            // A deterministic grayscale grain keeps the texture still while dragging.
            auto seed = (x + 23) * 0x45d9f3bu ^ (y + 57) * 0x9e3779b9u;
            seed = (seed ^ (seed >> 16)) * 0x45d9f3bu;
            const int grain = (static_cast<int>(seed >> 25) - 64) * static_cast<int>(key.settings.grain) / 320;
            const int highlight = distance >= -1.5 && key.settings.opacity > 0 ?
                static_cast<int>(std::lround(15 * (1.0 - localY / key.height))) : 0;
            const int alpha = static_cast<int>(std::lround(coverage * (atlas ? 255 : tintAlpha)));
            const auto channel = [&](unsigned offset) {
                const int backdrop = (Channel(first, offset) * (100 - blend) + Channel(second, offset) * blend) / 100;
                const int color = (backdrop * (100 - tintStrength) + Channel(tint, offset) * tintStrength) / 100;
                return (std::clamp(color + grain + highlight, 0, 255) * alpha + 127) / 255;
            };
            frame.pixels[static_cast<std::size_t>(y) * frame.width + x] = Bgr(channel(16), channel(8), channel(0), alpha);
        }
    }
    return frame;
}
}  // namespace

void SetAcrylicSettings(std::uint32_t scope, const AcrylicSettings* settings) {
    Runtime().Set(scope, settings);
}

AcrylicSettings AcrylicSettingsFor(std::uint32_t scope) { return Runtime().Settings(scope); }

void PaintAcrylic(WidgetCanvas& canvas, HWND window, std::uint32_t scope,
    WidgetRect bounds, float radius, const POINT* screenOrigin, float innerRadius,
    unsigned dpiOverride, unsigned rasterLimit) {
    if (!window || !std::isfinite(bounds.x) || !std::isfinite(bounds.y) || !std::isfinite(radius) ||
        !std::isfinite(innerRadius) || !std::isfinite(bounds.width) || !std::isfinite(bounds.height) ||
        bounds.width <= 0 || bounds.height <= 0) return;
    POINT origin{};
    if (screenOrigin) origin = *screenOrigin;
    else if (!ClientToScreen(window, &origin)) return;
    const unsigned dpi = dpiOverride ? dpiOverride : GetDpiForWindow(window);
    const double scale = (dpi ? dpi : 96) / 96.0;
    const double left = origin.x + bounds.x * scale, top = origin.y + bounds.y * scale;
    const double width = bounds.width * scale, height = bounds.height * scale;
    const RECT clip{static_cast<LONG>(std::floor(left)), static_cast<LONG>(std::floor(top)),
        static_cast<LONG>(std::ceil(left + width)), static_cast<LONG>(std::ceil(top + height))};
    auto& runtime = Runtime();
    const auto inputs = runtime.Prepare(window, scope, clip);
    const bool hasWallpaper = std::any_of(inputs.displays.begin(), inputs.displays.begin() + inputs.displayCount,
        [](const auto& display) { return display.image != nullptr; });
    const auto effectiveRasterLimit = rasterLimit ? std::clamp(rasterLimit, 1u, 8192u) : PaneLimit;
    const FrameKey key{hasWallpaper ? left : 0, hasWallpaper ? top : 0, width, height, radius, innerRadius, dpi ? dpi : 96,
        effectiveRasterLimit, inputs.settings, inputs.generation};
    auto image = runtime.Previous(window, key);
    if (!image) {
        try {
            image = std::make_shared<WidgetBitmap>(DrawPane(key, inputs));
            runtime.Remember(window, key, image);
        } catch (...) {}
    }
    if (!image || !canvas.ImageFrame(image, bounds)) {
        const float alpha = std::max(1.f / 255.f, key.settings.opacity / 100.f);
        if (innerRadius > 0) canvas.AnnularSector(bounds.x + bounds.width / 2, bounds.y + bounds.height / 2,
            innerRadius, radius, 0, 359.999f, key.settings.color, alpha);
        else canvas.Rounded(bounds, radius, key.settings.color, alpha);
    }
}

void ForgetAcrylicWindow(HWND window) { if (window) Runtime().Forget(window); }
void InvalidateAcrylicWallpaper() { Runtime().Invalidate(); }

struct AcrylicPreviewBackdrop {
    std::shared_ptr<const WallpaperAtlas> atlas;
};

std::shared_ptr<const AcrylicPreviewBackdrop> PrepareAcrylicPreview(const WidgetBitmap& wallpaper) {
    if (!wallpaper.width || !wallpaper.height || wallpaper.width > 1024 || wallpaper.height > 1024 ||
        wallpaper.pixels.size() != static_cast<std::size_t>(wallpaper.width) * wallpaper.height) return {};
    try {
        auto atlas = std::make_shared<WallpaperAtlas>();
        atlas->width = static_cast<int>(wallpaper.width);
        atlas->height = static_cast<int>(wallpaper.height);
        atlas->area = {0, 0, atlas->width, atlas->height};
        atlas->pixels.front() = wallpaper.pixels;
        BuildBlurLevels(*atlas);
        return std::make_shared<AcrylicPreviewBackdrop>(AcrylicPreviewBackdrop{std::move(atlas)});
    } catch (...) { return {}; }
}

WidgetBitmap RenderAcrylicPreview(const AcrylicPreviewBackdrop& backdrop, std::uint32_t scope, RECT bounds, float radius) {
    const auto& atlas = backdrop.atlas;
    if (!atlas || bounds.left < 0 || bounds.top < 0 || bounds.right > atlas->width || bounds.bottom > atlas->height ||
        IsRectEmpty(&bounds) || !std::isfinite(radius)) return {};
    const auto width = static_cast<double>(bounds.right - bounds.left);
    const auto height = static_cast<double>(bounds.bottom - bounds.top);
    PaintInputs inputs;
    inputs.displayCount = 1;
    inputs.displays[0] = {atlas->area, atlas};
    try {
        return DrawPane({static_cast<double>(bounds.left), static_cast<double>(bounds.top), width, height, radius, 0, 96, 1024,
            Runtime().Settings(scope), 0}, inputs);
    } catch (...) { return {}; }
}
}
