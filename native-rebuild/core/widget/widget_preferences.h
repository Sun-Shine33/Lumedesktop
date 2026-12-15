#pragma once
#include <string>
namespace lume::widget {
// Only geometry and common appearance; each feature owns its own file/lifecycle.
struct Preferences {
    bool enabled=false,locked=false,frosted=false,placed=false;  // New widgets start on liquid glass.
    bool transparent=false;  // No material or hover pane; draw directly over the desktop.
    bool solid=false;  // "普通": an opaque panel without glass.
    int panelColor=0x2c2c2e;  // RGB of the solid panel.
    int x=0,y=0,width=400,height=190;
    bool acrylic=false;
};
// fitToScreen: the first-run default size shrinks on small displays
// (window::FitScale); sizes the user has set are kept.
struct Limits {int defaultWidth=400,defaultHeight=190,minWidth=320,minHeight=152,maxWidth=720,maxHeight=720;bool fitToScreen=false;};
inline constexpr int MinScalePercent=50,MaxScalePercent=300;
Preferences Defaults(Limits);
bool Valid(const Preferences&,Limits);
// A live window measured on a display with another DPI can come out a pixel
// outside the limits; clamp it before saving so enabling cannot fail.
Preferences Clamped(Preferences,Limits);
int ScalePercent(const Preferences&,int defaultWidth);
Preferences Scaled(Preferences,int percent,int defaultWidth,Limits);
bool Decode(const std::string&,Preferences&,Limits);
bool Encode(const Preferences&,std::string&,Limits);
}
