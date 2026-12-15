#pragma once
#include <windows.h>
#include <optional>
#include <string>
#include <vector>

class LumeWidgetMenu
{
public:
	// 共用 Windows 原生菜单交互；返回命令由调用方处理，0 为取消。
	// ShowActions: 11 打开设置，其余命令保持调用方约定。
	// createLabel: "新建天气" and the like, the first entry when given; it returns CreateCommand.
	static constexpr UINT CreateCommand = 1460;
	static constexpr UINT AcrylicCommand = 1461;
	static UINT ShowActions(HWND owner, POINT position, bool canRefresh, bool canCreate, bool compact = false, bool list = false, bool frosted = false, bool canMaterial = false, bool locked = false, bool canCalendarTheme = false, int calendarTheme = 0, bool solid = false, const wchar_t* createLabel = nullptr, bool none = false, bool supportsNone = true, bool acrylicAvailable = false, bool acrylic = false);
	static UINT Show(HWND owner, POINT position, int x, int y,
		int scalePercent, bool locked, int timeStyle = 0, int material = -1, bool acrylicAvailable = false);
    // Radial popup has no draggable position; command 13 opens shortcut settings.
	static UINT ShowRadial(HWND owner, POINT position, bool frosted, bool none = false, bool acrylicAvailable = false, bool acrylic = false);
    static constexpr UINT OrganizerRemoveIcon=13, OrganizerDeleteIcon=14, OrganizerOpenSystemItem=40, OrganizerMaterialNone=93;
    static UINT ShowOrganizer(HWND, POINT, bool collapsed, bool list, bool frosted, bool locked,
                              bool none = false, bool acrylicAvailable = false, bool acrylic = false);
    static UINT ShowOrganizerSystemItem(HWND, POINT);
    // 50 edit, 51 delete, 52 new task, 53 new checklist; other widget commands unchanged.
    static UINT ShowTodayTodo(HWND, POINT, bool item, bool writable, bool canCreate, bool frosted, bool locked, bool solid = false, bool none = false, bool acrylicAvailable = false, bool acrylic = false);
    static UINT ShowNotes(HWND owner, POINT position, bool frosted, bool locked, bool acrylic = false);
    static constexpr UINT AddStartMenu = 60;
    // Material submenu adds "无材质" (command 7) for a Dock without glass.
    static UINT ShowDock(HWND owner, POINT position, bool frosted, bool none = false, bool startPinned = true, bool acrylicAvailable = false, bool acrylic = false);
    // Dynamic island: 8/9 material, 7 none, 11 settings, 12 countdown edit, 1 close.
    static UINT ShowIsland(HWND owner, POINT position, bool frosted, bool none, bool editCountdown, bool acrylicAvailable = false, bool acrylic = false);
    // Dock or launchpad item: 20 pin, 21 unpin, 22 open location, 23 remove from launchpad.
    static UINT ShowDockItem(HWND owner, POINT position, bool pinned, bool removable,
                             bool inCollection = false, bool dockActions = false, bool frosted = false, bool none = false,
                              bool runningItem = false, bool startPinned = true, bool acrylicAvailable = false, bool acrylic = false,
                              bool canReveal = true);
    // Launchpad add button: a single "add files" entry plus "new collection",
    // followed by a small file/folder choice for the add entry.
    static UINT ShowLaunchpadAdd(HWND owner, POINT position);
    static UINT ShowLaunchpadAddKind(HWND owner, POINT position);
    // Launchpad collection tile: 40 rename, 41 delete (contents return to the grid).
    static UINT ShowLaunchpadCollection(HWND owner, POINT position, bool dockActions = false, bool pinned = false);
	struct Action { std::wstring label; UINT command=0; bool enabled=true; };
	// Application menus are explicitly invoked tools (for example the tray),
	// independent of desktop-widget visibility and fullscreen suppression.
	enum class Scope { Desktop, Application };
	// Compact text-only layout for short menus such as the application tray.
	static UINT ShowItems(HWND owner, POINT position, const std::vector<Action>& items, bool compact = false,
		Scope scope = Scope::Desktop);
	static UINT ShowScreenshotPin(HWND owner, POINT position);
	// Audio spectrum: 30 + style index, IDM_LUME_WIDGET_SIZE_FIRST.. for 50..300%,
	// shared position commands, then 11 settings, 12 lock and 1 close.
	// 天气：样式子菜单返回 WeatherStyleCommand + 0..3，其余同 ShowActions。
	static constexpr UINT WeatherStyleCommand = 1440;
	static constexpr UINT WeatherLocationCommandFirst = 30000;
	static UINT ShowWeather(HWND owner, POINT position, int style, bool frosted, bool locked, const wchar_t* createLabel = nullptr, bool none = false, bool acrylicAvailable = false, bool acrylic = false, const std::string& city = "auto");
	static std::optional<std::string> WeatherLocationFromCommand(UINT command);
	// 性能：样式子菜单返回 PerformanceStyleCommand + 0..1；样式二另有组件颜色 (IDM_LUME_WIDGET_COLOR)。
	static constexpr UINT PerformanceStyleCommand = 1450;
	// A widget with actions of its own and a list of styles (the tomato timer,
	// the countdown). Returns PanelActionCommand + the entry's index,
	// PanelStyleCommand + the style's index, or the usual 1/8/9/11/12 and
	// CreateCommand.
	static constexpr UINT PanelStyleCommand = 1480;
	static constexpr UINT PanelActionCommand = 1500;  // Styles take 1480..1499.
	enum class PanelIcon { None, Refresh, Reset, Color };
	struct PanelEntry { std::wstring label; PanelIcon icon = PanelIcon::None; };
	static UINT ShowPanel(HWND owner, POINT position, const std::vector<PanelEntry>& actions, const wchar_t* styleTitle,
		const std::vector<std::wstring>& styles, int style, bool frosted, bool locked, const wchar_t* createLabel = nullptr, bool none = false, bool acrylicAvailable = false, bool acrylic = false);
	// 日历样式五..八 (the square styles): CalendarSquareCommand + 0..3.
	static constexpr UINT CalendarSquareCommand = 1470;
	static UINT ShowPerformance(HWND owner, POINT position, int style, bool frosted, bool locked, const wchar_t* createLabel = nullptr, bool none = false, bool acrylicAvailable = false, bool acrylic = false);
	static UINT ShowSpectrum(HWND owner, POINT position, int style, int scalePercent, bool locked, int x, int y, const wchar_t* createLabel = nullptr);
};
