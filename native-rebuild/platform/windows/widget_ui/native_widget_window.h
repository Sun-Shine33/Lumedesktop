#pragma once
#include "core/widget/widget_preferences.h"
#include "platform/windows/widget_ui/widget_canvas.h"
#include "platform/windows/material/widget_material_runtime.h"
#include <functional>
#include <memory>
#include <optional>
namespace lume::platform::windows {
// Create: 新建 in the right-click menu asks for another widget of this kind.
enum class WidgetAction { Close,Settings,Reset,Lock,Liquid,Frosted,Bounds,Refresh,Solid,Transparent,Create,Acrylic };
struct WidgetWindowPorts {
    std::function<void(WidgetCanvas&,float,float)> draw;
    std::function<void(WidgetAction,const widget::Preferences&)> action;
    std::function<void()> update;
    std::function<void()> materialChanged;
    // Optional feature input/timer handling; common lifecycle cannot be intercepted.
    std::function<std::optional<LRESULT>(HWND,UINT,WPARAM,LPARAM)> event={};
    std::function<std::vector<LumeMaterialPanel>(float,float)> panels={};
    std::function<bool(float,float)> interactiveAt={};
    bool canRefresh=false;
    bool canDropFiles=false;
    bool showCloseButton=true;
    // Reserve a transparent strip below the glass body (DIP); foreground still
    // uses the full client area. The feature owns when this geometry changes.
    std::function<unsigned(float,float)> materialBottomInset={};
    // False: no material behind the foreground (a bare widget over the
    // wallpaper). Hover shows a faint pane so the window stays findable.
    bool glass=true;
    // With glass off: false keeps the window bare even under the pointer.
    bool hoverPane=true;
    // True: always at the bottom of the desktop layer, under the Dock and
    // other widgets; a click does not raise it, and only what it draws takes
    // the mouse (clicks between its bars reach whatever is below).
    bool bottom=false;
    // Optional own right-click menu. Close/settings/reset/lock results (1, 11,
    // 10, 12) are handled as usual; any other nonzero result goes to command.
    std::function<UINT(HWND,POINT,const widget::Preferences&)> menu={};
    std::function<void(UINT,const widget::Preferences&)> command={};
    // True: holds desktop icons (the organizer). It stays above every other
    // widget and below the Dock; clicking a widget never lifts it over this.
    bool shelf=false;
    // Fixed hit region (DIP) for a widget whose drawing changes every frame.
    // Then draw output goes to a click-through display window, and only these
    // rects take the mouse: they follow the layout (asked again on size and
    // Configure), never the frame, so the clickable area does not flicker
    // with the content and stays grabbable when the content is empty.
    std::function<std::vector<WidgetRect>(float,float)> hitShape={};
    // Optional feature shape; the hit surface and material use the same radius.
    std::function<float(float,float)> cornerRadius={};
    // UI-thread notification; also sent after the first successful Start.
    // Independent of data updates so a suspended sampler can resume itself.
    std::function<void(bool)> contentVisibilityChanged={};
    // Optional monitor source for isolated display-mode regression scenarios.
    // Production reads GetMonitorInfoW; no global display settings are changed.
    std::function<bool(HMONITOR,MONITORINFO&)> monitorInfo={};
    // Optional visible body inside a fixed-size client during a reveal. Draw
    // uses the final layout size, translated and clipped to this body.
    std::function<std::optional<WidgetRect>(float,float)> revealBounds={};
    // Whose liquid glass settings this window uses (glass_scope.h).
    uint32_t glassScope=glass_scope::None;
    // "新建天气" and the like: shown at the top of the default right-click
    // menu when set; choosing it sends WidgetAction::Create.
    std::wstring createLabel={};
    bool supportsNoMaterial=true;
};
inline WidgetWindowPorts WithCreate(WidgetWindowPorts ports,std::wstring label){ports.createLabel=std::move(label);return ports;}
inline WidgetWindowPorts WithGlassScope(WidgetWindowPorts ports,uint32_t scope){ports.glassScope=scope;return ports;}
// UI-thread owner; no data sampling, persistence, business models or timers.
class NativeWidgetWindow final {
public:
    NativeWidgetWindow(HINSTANCE,std::wstring title,widget::Limits,WidgetWindowPorts);
    // Whose glass settings and corner radius this window uses from now on.
    void SetGlassScope(uint32_t scope);
    ~NativeWidgetWindow();
    bool Configure(const widget::Preferences&);
    bool Start();
    void Stop();
    bool Paint();
    bool ContentVisible()const;
    // Start() reports false when the desktop layer refused the window; callers
    // surface that as its own error instead of a generic start failure.
    bool PlacementFailed()const;
    HWND Handle()const;
    widget::Preferences Bounds()const;
    // Screen rectangle Place would use, including monitor fitting, without moving the HWND.
    std::optional<RECT> PlacementFor(const widget::Preferences&)const;
    // User placement, before temporary display/work-area constraints. Use this
    // when persisting settings; Bounds() remains the actual layout/hit bounds.
    widget::Preferences PreferredBounds()const;
    WidgetMaterialState MaterialState()const;
    static constexpr UINT UpdateMessage=WM_APP+0x620;
private:
    struct State;
    std::unique_ptr<State> state_;
};
}
