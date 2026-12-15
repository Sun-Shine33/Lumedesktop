#pragma once
#include <windows.h>
#include "platform/windows/material/glass_scope.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>

// The corner radius the user chose for a desktop widget (settings page, 圆角).
// One value per component, keyed like its glass settings (glass_scope.h) and
// stored with them. A component without a choice keeps the radius its layout
// gives it.
namespace lume::platform::windows::widget_corner {
inline constexpr float Minimum=0,Maximum=48,Default=22;  // DIP
// Room for every kind's added widgets (glass_scope::ForInstance).
inline constexpr std::size_t Scopes=glass_scope::TodayTodoExtraBase+glass_scope::InstancesPerKind;
// Stored as the radius plus one, so that zero-initialised means no choice.
// Atomic because renderers may read from a worker thread.
inline std::array<std::atomic<float>,Scopes>& Stored() {
    static std::array<std::atomic<float>,Scopes> values{};
    return values;
}
// Sent to every window of the thread that changed a radius: repaint with it.
inline UINT Message() {
    static const UINT message=RegisterWindowMessageW(L"Lume.WidgetCorner.v1");
    return message;
}
// natural: the radius at 100% size when nothing was chosen. scale: the
// widget's own size factor (the time widget's 50-300%), applied to both.
inline float Resolve(uint32_t scope,float natural,float scale=1) {
    const float stored=scope<Scopes?Stored()[scope].load():0;
    return stored<1?natural:(stored-1)*scale;
}
// Default shape for resizable desktop panels. The override is a radius in DIP.
inline float PanelRadius(uint32_t scope,float width,float height) {
    const float natural=std::max(Default,std::min(width*.064705882353f,height*.061111111111f));
    return std::clamp(Resolve(scope,natural),0.f,std::min(width,height)/2);
}
// radius null: back to the layout's own. Call on the thread that owns the
// widget windows; they repaint when the value changed.
inline void Set(uint32_t scope,const float* radius) {
    if(scope==glass_scope::None||scope>=Scopes)return;
    const float next=radius?(*radius<Minimum?Minimum:*radius>Maximum?Maximum:*radius)+1:0;
    if(Stored()[scope].exchange(next)==next)return;
    EnumThreadWindows(GetCurrentThreadId(),[](HWND window,LPARAM)->BOOL {
        PostMessageW(window,Message(),0,0);
        return TRUE;
    },0);
}
}  // namespace lume::platform::windows::widget_corner
