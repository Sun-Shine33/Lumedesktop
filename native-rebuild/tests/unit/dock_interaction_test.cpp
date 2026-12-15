// Regress the user-visible running Dock path, on a private desktop by default.
#include "platform/windows/dock/dock_window.h"
#include "platform/windows/dock/dock_slots.h"
#include "platform/windows/widget_ui/LumeWidgetMenu.h"
#include <windowsx.h>
#include <objbase.h>
#include <cstdio>
#include <cstdlib>
#include <string>

using namespace lume::platform::windows;
using lume::dock::Item;
using lume::dock::Kind;
namespace {
void Check(bool ok, const char* why) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", why); std::fflush(stderr); std::exit(1); }
}
void Pump(DWORD ms) {
    const auto end = GetTickCount64() + ms;
    do {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            // Synthetic mouse input, independent of the user's real cursor.
            if (msg.message == WM_MOUSELEAVE) continue;
            TranslateMessage(&msg); DispatchMessageW(&msg);
        }
        Sleep(2);
    } while (GetTickCount64() < end);
}
HWND Find(const wchar_t* name) {
    struct Search { const wchar_t* name; HWND found = nullptr; } search{name};
    EnumThreadWindows(GetCurrentThreadId(), [](HWND hwnd, LPARAM data) -> BOOL {
        auto& s = *reinterpret_cast<Search*>(data);
        wchar_t cls[128]{}; GetClassNameW(hwnd, cls, 128);
        if (wcscmp(cls, s.name) == 0) { s.found = hwnd; return FALSE; }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&search));
    return search.found;
}
std::wstring Title(HWND window) {
    wchar_t title[512]{}; GetWindowTextW(window, title, 512); return title;
}
LPARAM At(const DockWindow& dock, std::size_t i) {
    RECT r = dock.IconBounds(i), layer{}; GetWindowRect(dock.Handle(), &layer);
    return MAKELPARAM((r.left + r.right) / 2 - layer.left, (r.top + r.bottom) / 2 - layer.top);
}
LPARAM Move(LPARAM p, int dx, int dy = 0) { return MAKELPARAM(GET_X_LPARAM(p) + dx, GET_Y_LPARAM(p) + dy); }
void Hover(DockWindow& dock, std::size_t i) {
    SendMessageW(dock.Handle(), WM_MOUSEMOVE, 0, At(dock, i)); Pump(600);
}
LPARAM Drag(DockWindow& dock, std::size_t i, int dx, int dy = 0) {
    Hover(dock, i);
    const auto p = At(dock, i);
    SendMessageW(dock.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, p);
    for (int n = 1; n <= 24; ++n) {
        SendMessageW(dock.Handle(), WM_MOUSEMOVE, MK_LBUTTON, Move(p, dx * n / 24, dy * n / 24));
        Pump(16);
    }
    Pump(180);
    return Move(p, dx, dy);
}
void Release(DockWindow& dock, LPARAM p) {
    SendMessageW(dock.Handle(), WM_LBUTTONUP, 0, p);
    SendMessageW(dock.Handle(), WM_MOUSELEAVE, 0, 0); Pump(650);
}
void CALLBACK ChoosePenultimate(HWND, UINT, UINT_PTR timer, DWORD) {
    const auto menu = Find(L"LumeWidgetMenuWindow");
    if (!menu) return;
    KillTimer(nullptr, timer);
    PostMessageW(menu, WM_KEYDOWN, VK_END, 0);
    PostMessageW(menu, WM_KEYDOWN, VK_UP, 0);
    PostMessageW(menu, WM_KEYDOWN, VK_RETURN, 0);
}
void CALLBACK ChooseFirst(HWND, UINT, UINT_PTR timer, DWORD) {
    const auto menu = Find(L"LumeWidgetMenuWindow");
    if (!menu) return;
    KillTimer(nullptr, timer);
    PostMessageW(menu, WM_KEYDOWN, VK_HOME, 0);
    PostMessageW(menu, WM_KEYDOWN, VK_RETURN, 0);
}
constexpr COLORREF FirstFixtureColor = RGB(223, 238, 250);
constexpr COLORREF SecondFixtureColor = RGB(235, 226, 248);
void PaintFixture(HWND hwnd, HDC dc, RECT rect, COLORREF color) {
    const auto brush = CreateSolidBrush(color);
    FillRect(dc, &rect, brush);
    DeleteObject(brush);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(30, 70, 120));
    const auto title = Title(hwnd);
    DrawTextW(dc, title.c_str(), -1, &rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}
LRESULT CALLBACK FixtureProcedure(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_PAINT) {
        PAINTSTRUCT paint{}; const auto dc = BeginPaint(hwnd, &paint);
        RECT rect{}; GetClientRect(hwnd, &rect);
        PaintFixture(hwnd, dc, rect, FirstFixtureColor);
        EndPaint(hwnd, &paint); return 0;
    }
    return DefWindowProcW(hwnd, message, w, l);
}
// Publish the content of an owned test window through the normal Dock snapshot
// path so the pixel comparison also runs without a visible DWM desktop.
HANDLE FixtureSnapshot(HWND hwnd, COLORREF color) {
    const auto name = dock_slots::SnapshotName(reinterpret_cast<std::uint64_t>(hwnd));
    const auto mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
        0, dock_slots::SnapshotBytes, name.c_str());
    Check(mapping && GetLastError() != ERROR_ALREADY_EXISTS, "own fixture snapshot mapping");
    auto* bytes = static_cast<unsigned char*>(MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, dock_slots::SnapshotBytes));
    Check(bytes != nullptr, "map fixture snapshot pixels");
    auto& header = *reinterpret_cast<dock_slots::SnapshotHeader*>(bytes);
    header.serial = 1;
    header.width = dock_slots::SnapshotSide;
    header.height = header.width * 9 / 16;
    BITMAPINFO info{};
    auto& dib = info.bmiHeader;
    dib.biSize = sizeof(dib);
    dib.biWidth = header.width;
    dib.biHeight = -header.height;
    dib.biPlanes = 1;
    dib.biBitCount = 32;
    dib.biCompression = BI_RGB;
    void* nativePixels = nullptr;
    const auto bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &nativePixels, nullptr, 0);
    const auto dc = CreateCompatibleDC(nullptr);
    Check(bitmap && nativePixels && dc, "create fixture snapshot surface");
    const auto previous = SelectObject(dc, bitmap);
    PaintFixture(hwnd, dc, {0, 0, header.width, header.height}, color);
    GdiFlush();
    const auto* source = static_cast<const std::uint32_t*>(nativePixels);
    auto* destination = reinterpret_cast<std::uint32_t*>(bytes + sizeof(header));
    for (LONG i = 0; i < header.width * header.height; ++i) destination[i] = source[i] | 0xff000000U;
    SelectObject(dc, previous);
    DeleteDC(dc);
    DeleteObject(bitmap);
    InterlockedExchange(&header.serial, 2);
    UnmapViewOfFile(bytes);
    return mapping;
}
void ExportPreview(const WidgetBitmap& bitmap) {
    const DWORD size = GetEnvironmentVariableW(L"LUME_DOCK_PREVIEW_BMP", nullptr, 0);
    if (!size) return;
    std::wstring path(size, L'\0');
    const DWORD written = GetEnvironmentVariableW(L"LUME_DOCK_PREVIEW_BMP", path.data(), size);
    Check(written && written < size, "read Dock preview export path");

    // Flatten the premultiplied preview over a fixed neutral backdrop.
    auto pixels = bitmap.pixels;
    for (auto& pixel : pixels) {
        const unsigned remaining = 255 - (pixel >> 24);
        pixel = (pixel & 0xffffffU) + ((remaining * 83 / 255) << 16) +
            ((remaining * 94 / 255) << 8) + (remaining * 112 / 255);
    }
    BITMAPINFOHEADER info{};
    info.biSize = sizeof(info);
    info.biWidth = static_cast<LONG>(bitmap.width);
    info.biHeight = -static_cast<LONG>(bitmap.height);
    info.biPlanes = 1;
    info.biBitCount = 32;
    info.biCompression = BI_RGB;
    info.biSizeImage = static_cast<DWORD>(pixels.size() * sizeof(pixels[0]));
    BITMAPFILEHEADER file{};
    file.bfType = 0x4d42;
    file.bfOffBits = sizeof(file) + sizeof(info);
    file.bfSize = file.bfOffBits + info.biSizeImage;
    FILE* stream = nullptr;
    Check(_wfopen_s(&stream, path.c_str(), L"wb") == 0 && stream, "open Dock preview export");
    const bool saved = std::fwrite(&file, sizeof(file), 1, stream) == 1 &&
        std::fwrite(&info, sizeof(info), 1, stream) == 1 &&
        std::fwrite(pixels.data(), sizeof(pixels[0]), pixels.size(), stream) == pixels.size();
    Check(std::fclose(stream) == 0 && saved, "save rendered Dock preview");
}
void Scenario(bool visual) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    WNDCLASSW wc{}; wc.lpfnWndProc = FixtureProcedure; wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"LumeDockInteractionFixture"; wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH));
    RegisterClassW(&wc);
    HWND first = CreateWindowExW(0, wc.lpszClassName, L"文档一 · Lume 预览验证", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
        100, 100, 620, 360, nullptr, nullptr, wc.hInstance, nullptr);
    HWND second = CreateWindowExW(0, wc.lpszClassName, L"文档二 · Lume 预览验证", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
        180, 140, 620, 360, nullptr, nullptr, wc.hInstance, nullptr);
    Check(first && second, "fixture windows created");
    ShowWindow(first, SW_SHOWNOACTIVATE); ShowWindow(second, SW_SHOWNOACTIVATE);
    UpdateWindow(first); UpdateWindow(second);
    const auto h1 = reinterpret_cast<std::uint64_t>(first), h2 = reinterpret_cast<std::uint64_t>(second);
    std::vector<lume::dock::ProgramWindow> windows{{"C:/A.exe", "文档一", h1, false}};
    std::string activated, contextual, discarded;
    std::uint64_t selected = 0;
    unsigned places = 0, collections = 0;
    DockWindow* view = nullptr;
    DockWindowPorts ports;
    ports.slotsName = L"Local\\LumeDockInteractionSlots-" + std::to_wstring(GetCurrentProcessId());
    ports.icon = [](const Item&) {
        auto image = std::make_shared<WidgetBitmap>(); image->width = image->height = 48;
        image->pixels.assign(48 * 48, 0xff3388cc); return image;
    };
    ports.windowsFor = [&](const Item&) { return windows; };
    ports.focusWindow = [&](std::uint64_t handle) { selected = handle; };
    ports.activate = [&](std::size_t i) { activated = view->ItemAt(i)->path; };
    ports.context = [&](std::size_t i, POINT) { contextual = view->ItemAt(i)->path; };
    ports.place = [&](std::size_t, std::size_t, std::size_t) { ++places; };
    ports.collect = [&](const std::string&, const std::string&) { ++collections; return true; };
    ports.discard = [&](const Item& item) { discarded = item.path; };
    DockWindow dock(wc.hInstance, ports); view = &dock;
    std::vector<Item> items{{Kind::Launchpad}, {Kind::Collection, "collection:fixture", "收纳"},
        {Kind::Pinned, "C:/pin1.exe", "左一", false, 0}, {Kind::Pinned, "C:/pin2.exe", "左二", false, 1},
        {Kind::Separator}, {Kind::Running, "C:/A.exe", "应用 A", true},
        {Kind::Running, "C:/B.exe", "应用 B", true}, {Kind::Running, "C:/C.exe", "应用 C", true}};
    // Only the application area is visible. Observe the real popup moving inward on each edge.
    Item pinned{Kind::Pinned, "C:/A.lnk", "Pinned A", true, 0};
    pinned.target = windows.front().executable;
    BOOL animation = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animation, 0);
    for (auto edge : {lume::dock::Edge::Bottom, lume::dock::Edge::Top, lume::dock::Edge::Left, lume::dock::Edge::Right}) {
        DockAppearance look;
        look.edge = edge;
        look.transparent = true;
        Check(dock.Show({pinned, items[3]}, look), "show pinned apps without a running area");
        Pump(300);
        Hover(dock, 1);
        HWND gallery = Find(L"LumeNativeDockPreview");
        Check(!gallery || !IsWindowVisible(gallery), "closed pin has no gallery");
        SendMessageW(dock.Handle(), WM_MOUSEMOVE, 0, At(dock, 0));
        Pump(350);
        gallery = Find(L"LumeNativeDockPreview");
        Check(!gallery || !IsWindowVisible(gallery), "brief hover keeps the gallery closed");
        const auto timeout = GetTickCount64() + 1000;
        do { Pump(3); gallery = Find(L"LumeNativeDockPreview"); }
        while ((!gallery || !IsWindowVisible(gallery)) && GetTickCount64() < timeout);
        Check(gallery && IsWindowVisible(gallery), "running pin opens the window gallery without the running area");
        RECT start{}, end{};
        GetWindowRect(gallery, &start); Pump(300); GetWindowRect(gallery, &end);
        const LONG dx = end.left - start.left, dy = end.top - start.top;
        if (animation) {
            const auto inward = edge == lume::dock::Edge::Bottom ? -dy : edge == lume::dock::Edge::Top ? dy :
                                edge == lume::dock::Edge::Left ? dx : -dx;
            Check(inward > 1, "gallery slides inward from its Dock edge");
        } else Check(dx == 0 && dy == 0, "reduced motion shows the final gallery immediately");
    }
    // Two similar Explorer-style windows: the gallery uses each current HWND
    // caption even when its enumerated entry held an older title.
    DockAppearance leftPreview;
    leftPreview.edge = lume::dock::Edge::Left;
    leftPreview.transparent = true;
    leftPreview.iconScale = 125;
    windows.push_back({"C:/A.exe", "过期的窗口标题", h2, false});
    SetWindowTextW(first, L"主文件夹");
    SetWindowTextW(second, L"jmetter");
    const auto firstSnapshot = FixtureSnapshot(first, FirstFixtureColor);
    const auto secondSnapshot = FixtureSnapshot(second, SecondFixtureColor);
    auto previewItem = items[5];
    previewItem.window = h1;
    Check(dock.Show({previewItem}, leftPreview), "show running preview on an enlarged left Dock");
    Pump(300);
    Hover(dock, 0);
    Pump(250);
    const HWND leftGallery = Find(L"LumeNativeDockPreview");
    RECT leftGalleryBounds{}, leftBarBounds{};
    const auto leftMonitor = MonitorFromWindow(dock.Handle(), MONITOR_DEFAULTTONEAREST);
    MONITORINFO leftMonitorInfo{sizeof(leftMonitorInfo)};
    Check(leftGallery && IsWindowVisible(leftGallery) && GetWindowRect(leftGallery, &leftGalleryBounds) &&
          GetWindowRect(dock.BarHandle(), &leftBarBounds) && GetMonitorInfoW(leftMonitor, &leftMonitorInfo),
          "left gallery and work area are available");
    Check(leftGalleryBounds.left >= leftBarBounds.right && leftGalleryBounds.top >= leftMonitorInfo.rcWork.top &&
          leftGalleryBounds.right <= leftMonitorInfo.rcWork.right && leftGalleryBounds.bottom <= leftMonitorInfo.rcWork.bottom,
          "left gallery stays inside the work area beside the enlarged Dock");
    Check(dock.PreviewCaption(h1) == L"主文件夹" && dock.PreviewCaption(h2) == L"jmetter",
          "every card draws the title of its own current source window");
    const auto& bitmap = dock.PreviewBitmap();
    const auto scale = [dpi = GetDpiForWindow(leftGallery)](int dip) { return MulDiv(dip, static_cast<int>(dpi), 96); };
    const auto width = static_cast<int>(bitmap.width);
    const auto height = static_cast<int>(bitmap.height);
    Check(width == leftGalleryBounds.right - leftGalleryBounds.left &&
        height == leftGalleryBounds.bottom - leftGalleryBounds.top &&
        bitmap.pixels.size() == static_cast<std::size_t>(width) * height &&
        width >= 2 * scale(100) && height > scale(90), "read the two rendered preview cards");
    const auto pixel = [&](int x, int y) { return bitmap.pixels[static_cast<std::size_t>(y) * bitmap.width + x]; };
    const auto alpha = [&](int x, int y) { return pixel(x, y) >> 24; };
    const int firstCenter = width / 4, secondCenter = width * 3 / 4, gap = width / 2;
    for (int y = scale(18); y <= scale(54); ++y) {
        Check(alpha(firstCenter, y) >= 230 && alpha(secondCenter, y) >= 230,
            "a continuous card surface joins each caption and thumbnail");
        Check(alpha(gap, y) == 0, "the space between the two cards stays transparent");
    }
    Check(alpha(0, 0) < 32 && alpha(width - 1, 0) < 32, "outer card corners stay rounded");
    const auto matchesColor = [](std::uint32_t actual, COLORREF expected) {
        return std::abs(static_cast<int>((actual >> 16) & 255) - GetRValue(expected)) <= 3 &&
               std::abs(static_cast<int>((actual >> 8) & 255) - GetGValue(expected)) <= 3 &&
               std::abs(static_cast<int>(actual & 255) - GetBValue(expected)) <= 3;
    };
    Check(matchesColor(pixel(firstCenter, scale(72)), FirstFixtureColor) &&
        matchesColor(pixel(secondCenter, scale(72)), SecondFixtureColor),
        "each card contains pixels from its own source window");
    ExportPreview(bitmap);

    const auto click = [&](int x, int y) {
        const auto point = MAKELPARAM(x, y);
        SendMessageW(leftGallery, WM_LBUTTONDOWN, MK_LBUTTON, point);
        SendMessageW(leftGallery, WM_LBUTTONUP, 0, point);
    };
    click(gap, scale(28));
    Check(!selected && IsWindowVisible(leftGallery), "clicking between cards does not select a window");
    click(secondCenter, scale(28));
    Check(selected == h2 && !IsWindowVisible(leftGallery), "the former caption gap activates its card's window");
    CloseHandle(secondSnapshot);
    CloseHandle(firstSnapshot);
    windows.pop_back();

    items[5].window = h1;
    Check(dock.Show(items, false), "running Dock shows"); Pump(650);
    Hover(dock, 5);
    auto popup = Find(L"LumeNativeDockPreview");
    Check(popup && IsWindowVisible(popup) && Title(popup).find(L"1 个窗口") != std::wstring::npos,
        "single running window has a visible preview and count");
    Check(!(GetWindowLongPtrW(popup, GWL_EXSTYLE) & WS_EX_TRANSPARENT), "preview receives clicks");
    Check(dock.SummonTemporarily(), "summon Dock for a preview");
    SendMessageW(dock.Handle(), WM_CANCELMODE, 0, 0);
    Hover(dock, 5); Pump(250);
    RECT popupBounds{}; GetWindowRect(popup, &popupBounds);
    POINT middle{(popupBounds.left + popupBounds.right)/2, (popupBounds.top + popupBounds.bottom)/2};
    Check(IsWindowVisible(popup) && (GetWindowLongPtrW(popup, GWL_EXSTYLE) & WS_EX_TOPMOST) &&
          dock.ContainsPreviewPoint(middle), "summoned preview follows the Dock and receives clicks outside the bar");
    const int unit = static_cast<int>(GetDpiForWindow(popup));
    const auto card = [&](int column) { return MAKELPARAM(MulDiv(110 + column * 224, unit, 96), MulDiv(105, unit, 96)); };
    SendMessageW(popup, WM_LBUTTONDOWN, MK_LBUTTON, card(0));
    SendMessageW(popup, WM_LBUTTONUP, 0, card(0));
    Check(selected == h1 && !IsWindowVisible(popup), "single preview selects its HWND and dismisses");
    dock.RestoreDesktopLayer();
    Check(!dock.ContainsPreviewPoint(middle), "closing a summoned preview releases its click area");
    windows.push_back({"C:/A.exe", "文档二", h2, false});
    SendMessageW(dock.Handle(), WM_MOUSELEAVE, 0, 0); Hover(dock, 5);
    Check(IsWindowVisible(popup) && Title(popup).find(L"2 个窗口") != std::wstring::npos, "all grouped windows appear");
    SendMessageW(dock.Handle(), WM_MOUSELEAVE, 0, 0); Pump(150);
    Check(IsWindowVisible(popup), "preview stays visible while crossing the gap");
    SendMessageW(popup, WM_MOUSEMOVE, 0, card(1)); Pump(400);
    Check(IsWindowVisible(popup), "entering the preview cancels its dismissal");
    if (visual) { Pump(45000); }  // Allow a screenshot without racing the gallery timeout.
    SendMessageW(popup, WM_LBUTTONDOWN, MK_LBUTTON, card(1));
    SendMessageW(popup, WM_LBUTTONUP, 0, card(1));
    Check(selected == h2, "second card selects the second HWND");
    Hover(dock, 5);
    SendMessageW(dock.Handle(), WM_MOUSELEAVE, 0, 0); Pump(450);
    Check(!IsWindowVisible(popup), "leaving the Dock and gallery dismisses it");

    SendMessageW(dock.Handle(), WM_MOUSELEAVE, 0, 0); Pump(600);
    const RECT left1 = dock.IconBounds(2), left2 = dock.IconBounds(3);
    const int pitch = dock.IconBounds(6).left - dock.IconBounds(5).left;
    Release(dock, Drag(dock, 5, pitch * 2 + pitch / 3));
    Check(dock.IconBounds(6).left < dock.IconBounds(7).left && dock.IconBounds(7).left < dock.IconBounds(5).left,
        "right icons actually reorder past two neighbours");
    Check(std::abs(dock.IconBounds(2).left - left1.left) <= 2 && std::abs(dock.IconBounds(3).left - left2.left) <= 2,
        "right reorder returns left icons to unchanged positions");
    Check(places == 0 && collections == 0, "right reorder never writes pinned order");
    dock.Show(items, false); Pump(650);
    Check(dock.IconBounds(7).left < dock.IconBounds(5).left, "refresh retains running order");
    SendMessageW(dock.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, At(dock, 5));
    SendMessageW(dock.Handle(), WM_LBUTTONUP, 0, At(dock, 5));
    SendMessageW(dock.Handle(), WM_RBUTTONUP, 0, At(dock, 5));
    Check(activated == "C:/A.exe" && contextual == "C:/A.exe", "reordered click and context keep application identity");

    Drag(dock, 5, left1.left - dock.IconBounds(5).left);
    SendMessageW(dock.Handle(), WM_KEYDOWN, VK_ESCAPE, 0); Pump(650);
    Check(places == 0 && dock.IconBounds(7).left < dock.IconBounds(5).left, "Escape cancels cross-section pinning and restores running order");
    const auto runningPoint = At(dock, 5);
    Drag(dock, 5, left1.left - dock.IconBounds(5).left);
    Release(dock, runningPoint);
    Check(places == 0 && discarded.empty(), "returning to running area before release cancels pinning");
    auto away = Drag(dock, 5, 0, -MulDiv(200, unit, 96));
    const auto ghost = Find(L"LumeNativeDockDragIcon");
    Check(dock.Removing() && ghost && IsWindowVisible(ghost) && Title(ghost) == L"关闭窗口",
        "dragging running icon outside displays close-window feedback");
    if (visual) { Pump(12000); }
    auto back = At(dock, 2);
    SendMessageW(dock.Handle(), WM_MOUSEMOVE, MK_LBUTTON, back); Pump(250);
    Check(!dock.Removing(), "returning to Dock cancels close feedback");
    Release(dock, back);
    Check(discarded.empty() && places == 1 && collections == 0, "dropping back into the apps section pins rather than closing or collecting");
    Check(dock.IconBounds(2).left < dock.IconBounds(3).left && dock.IconBounds(3).left < dock.IconBounds(5).left,
        "left pinned icons remain before all running icons");
    away = Drag(dock, 5, 0, -MulDiv(200, unit, 96));
    auto refreshed = items; refreshed.erase(refreshed.begin() + 6);
    dock.Show(refreshed, false); // refresh while capture is held
    Release(dock, away);
    Check(discarded == "C:/A.exe", "drag-out closes the captured application despite pending refresh");
    Check(dock.IconBounds(2).left < dock.IconBounds(3).left, "drag-out preserves left order");
    SetTimer(nullptr, 0, visual ? 12000 : 30, ChoosePenultimate);
    Check(LumeWidgetMenu::ShowDockItem(dock.Handle(), {300, 300}, true, false, false, true) == 21,
        "left remove action is directly above Close Dock");
    SetTimer(nullptr, 0, visual ? 12000 : 30, ChoosePenultimate);
    Check(LumeWidgetMenu::ShowDockItem(dock.Handle(), {300, 300}, false, false, false, true, false, false, true) == 24,
        "right close-window action is directly above Close Dock");
    SetTimer(nullptr, 0, 30, ChooseFirst);
    Check(LumeWidgetMenu::ShowDockItem(dock.Handle(), {300, 300}, true, false, false, true) == 40,
        "pinned Dock menu starts with new collection instead of open location");
    dock.Stop(); DestroyWindow(first); DestroyWindow(second); CoUninitialize();
    std::puts("PASS single/multiple previews, unified cards on a scaled left Dock, preview selection, gap transition, running reorder/refresh/cancel/identity, drag-out/back, section isolation, bottom menu actions");
}
}
int wmain(int argc, wchar_t** argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (argc > 1) { Scenario(wcscmp(argv[1], L"--visual") == 0); return 0; }
    const auto name = L"LumeDockInteraction-" + std::to_wstring(GetCurrentProcessId());
    HDESK desktop = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    Check(desktop != nullptr, "create isolated desktop");
    wchar_t executable[32768]{}; GetModuleFileNameW(nullptr, executable, 32768);
    auto command = std::wstring(L"\"") + executable + L"\" --scenario";
    auto location = std::wstring(L"WinSta0\\") + name;
    STARTUPINFOW startup{}; startup.cb = sizeof(startup); startup.lpDesktop = location.data();
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE); startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE); startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION child{};
    const HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{}; limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    Check(job && SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)), "bound fixture job");
    Check(CreateProcessW(executable, command.data(), nullptr, nullptr, TRUE, CREATE_SUSPENDED | CREATE_NO_WINDOW,
        nullptr, nullptr, &startup, &child), "start isolated scenario");
    Check(AssignProcessToJobObject(job, child.hProcess), "assign fixture job"); ResumeThread(child.hThread);
    Check(WaitForSingleObject(child.hProcess, 50000) == WAIT_OBJECT_0, "scenario completes");
    DWORD code = 1; GetExitCodeProcess(child.hProcess, &code);
    CloseHandle(child.hThread); CloseHandle(child.hProcess); CloseHandle(job); CloseDesktop(desktop);
    return static_cast<int>(code);
}
