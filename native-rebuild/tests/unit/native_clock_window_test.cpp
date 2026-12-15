#include "platform/windows/clock/native_clock_window.h"
#include "platform/windows/clock/clock_renderer.h"
#include "platform/windows/clock/clock_window_bounds.h"
#include "platform/windows/calendar/native_calendar_window.h"
#include "platform/windows/widget_ui/widget_snap_protocol.h"
#include "platform/windows/widget_ui/widget_corner.h"
#include "platform/windows/widget_ui/LumeWidgetColorPicker.h"
#include "platform/windows/widget_ui/LumeWidgetPositionEditor.h"
#include "platform/windows/lume_window_ids.h"
#include "platform/windows/widget_ui/window_layer_policy.h"
#include "widget_snap_message_probe.h"
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <cstring>

namespace {
void Stage(const char* text) { std::cout<<"clock test: "<<text<<'\n'<<std::flush; }
void WriteBitmap(const lume::platform::windows::ClockBitmap& bitmap, const char* name) {
    const char* destination=std::getenv("LUME_CLOCK_PROBE_OUTPUT");
    if (!destination) return;
    std::filesystem::create_directories(destination);
    std::ofstream stream(std::filesystem::path(destination)/(std::string(name)+".bmp"),std::ios::binary);
    BITMAPFILEHEADER file{};
    file.bfType=0x4d42; file.bfOffBits=sizeof(BITMAPFILEHEADER)+sizeof(BITMAPINFOHEADER);
    file.bfSize=file.bfOffBits+static_cast<DWORD>(bitmap.pixels.size()*4);
    BITMAPINFOHEADER header{};
    header.biSize=sizeof(header); header.biWidth=static_cast<LONG>(bitmap.width);
    header.biHeight=-static_cast<LONG>(bitmap.height); header.biPlanes=1;
    header.biBitCount=32; header.biCompression=BI_RGB;
    stream.write(reinterpret_cast<const char*>(&file),sizeof(file));
    stream.write(reinterpret_cast<const char*>(&header),sizeof(header));
    // Flatten the diagnostic artifact only; the renderer's original transparent pixels stay intact.
    for (auto pixel:bitmap.pixels) {
      const unsigned inverse=255-(pixel>>24);
      const unsigned background=32*inverse/255;
      const auto opaque=0xff000000u | (std::min(255u,((pixel>>16)&255)+background)<<16) |
          (std::min(255u,((pixel>>8)&255)+background)<<8) | std::min(255u,(pixel&255)+background);
      stream.write(reinterpret_cast<const char*>(&opaque),4);
    }
}
UINT expectedPopupCount=0;
ULONGLONG popupCancelDeadline=0;
BOOL CALLBACK FindWidgetMenu(HWND window,LPARAM data) {
    DWORD process=0;GetWindowThreadProcessId(window,&process);
    wchar_t className[32]{};GetClassNameW(window,className,32);
    if(process==GetCurrentProcessId()&&IsWindowVisible(window)&&
       std::wstring(className)==lume::window_ids::WidgetMenuClass){
        *reinterpret_cast<HWND*>(data)=window;return FALSE;
    }
    return TRUE;
}
void CALLBACK CancelPopup(HWND,UINT,UINT_PTR timer,DWORD) {
    HWND menu=nullptr;EnumThreadWindows(GetCurrentThreadId(),FindWidgetMenu,reinterpret_cast<LPARAM>(&menu));
    if(menu) {
        ++expectedPopupCount;KillTimer(nullptr,timer);
        SendMessageW(menu,WM_KEYDOWN,VK_ESCAPE,0);
    } else if(GetTickCount64()>=popupCancelDeadline) {
        KillTimer(nullptr,timer);PostQuitMessage(-778);
    }
}
const wchar_t* quittingModalClass=nullptr;
bool quittingModalWasVisible=false;
int modalExitCode=0;
void CALLBACK QuitModal(HWND,UINT,UINT_PTR timer,DWORD) {
    KillTimer(nullptr,timer);
    const HWND dialog=FindWindowW(quittingModalClass,nullptr);
    quittingModalWasVisible=dialog && IsWindowVisible(dialog);
    PostQuitMessage(modalExitCode);
}
void CALLBACK MissingQuitWatchdog(HWND,UINT,UINT_PTR timer,DWORD) {
    KillTimer(nullptr,timer);
    PostQuitMessage(-777);
}
}

void Check(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
namespace {
unsigned PumpClockTicks(HWND window, DWORD duration) {
    const auto end=GetTickCount64()+duration;
    unsigned ticks=0;
    do {
        MSG message{};
        while(PeekMessageW(&message,nullptr,0,0,PM_REMOVE)) {
            if(message.hwnd==window && message.message==WM_TIMER && message.wParam==1) ++ticks;
            TranslateMessage(&message); DispatchMessageW(&message);
        }
        Sleep(5);
    } while(GetTickCount64()<end);
    return ticks;
}
void DigitalClockRegression() {
    using namespace lume;
    using namespace lume::platform::windows;
    ClockRenderer renderer;
    SYSTEMTIME time{2026,11,4,26,19,10,58,0};
    for(const auto style:{clock::Style::Simple,clock::Style::LargeDate}) {
        ClockBitmap first,second;
        Check(renderer.Render(style,clock::Appearance{},time,96,first),"digital clock renders HH:mm:ss");
        WriteBitmap(first,clock::StyleName(style));
        for(auto pixel:first.pixels) {
            const auto alpha=pixel>>24;
            Check(((pixel>>16)&255)==alpha && ((pixel>>8)&255)==alpha && (pixel&255)==alpha,
                  "new clock styles default to white on transparent pixels");
        }
        auto next=time; next.wSecond=59;
        Check(renderer.Render(style,clock::Appearance{},next,96,second),"next second renders");
        Check(first.width==second.width && first.height==second.height && first.pixels!=second.pixels,
              "seconds change without moving or resizing the clock");
        Check(first.width==400 && first.height==190,"text styles are the 400x190 strip at 100%");
        // The block is placed by reference digits, so a passing second leaves
        // the hours and minutes (the left half) exactly where they were.
        for(unsigned y=0;y<first.height;++y) for(unsigned x=0;x<first.width/2;++x)
            Check(first.pixels[y*first.width+x]==second.pixels[y*first.width+x],"second tick leaves hours and minutes unchanged");
        for(const unsigned dpi:{96u,120u,144u,192u}) for(const int scale:{50,100,170,300}) {
            clock::Appearance appearance; appearance.scale=scale; appearance.customColor=true;
            appearance.color=0xa0c4ff; appearance.alpha=128;
            next.wHour=23; next.wMinute=59; next.wSecond=59;
            Check(renderer.Render(style,appearance,next,dpi,first),"scaled tinted digital clock renders");
            unsigned ink=0;
            for(unsigned y=0;y<first.height;++y) for(unsigned x=0;x<first.width;++x) {
                const auto pixel=first.pixels[y*first.width+x]; const auto alpha=pixel>>24;
                if(alpha) {
                    ++ink;
                    Check(alpha<=128 && (pixel&255)>=((pixel>>8)&255) && ((pixel>>8)&255)>=((pixel>>16)&255),
                          "digital clock honors tint and opacity");
                    Check(x>0 && y>0 && x+1<first.width && y+1<first.height,"no glyph is clipped at the surface boundary");
                }
            }
            Check(ink>100,"scaled digits remain visible");
            next.wHour=0; next.wMinute=0; next.wSecond=0;
            Check(renderer.Render(style,appearance,next,dpi,second) && first.width==second.width &&
                first.height==second.height && first.pixels!=second.pixels,"midnight rolls over with fixed geometry");
        }
    }
    NativeClockWindow window(GetModuleHandleW(nullptr),[](clock::Action){});
    Check(window.Configure(clock::Style::Welfare,{}) && window.Start(),"start existing minute clock");
    Check(window.Configure(clock::Style::Simple,{}),"switch running minute clock to style four");
    Check(PumpClockTicks(window.Handle(),1200)>=1,"style four re-arms a running minute timer for seconds");
    window.Suspend();
    Check(window.Configure(clock::Style::LargeDate,{}) && PumpClockTicks(window.Handle(),1100)==0,
          "style switch while suspended does not start a timer");
    window.Resume();
    Check(PumpClockTicks(window.Handle(),1200)>=1,"style five resumes with second updates");
    for(const auto style:{clock::Style::Simple,clock::Style::LargeDate}) {
        Check(window.Configure(style,{}),"new date style configures on the same window");
        Check(PumpClockTicks(window.Handle(),1200)>=1,"new date styles update every second");
    }
    Check(window.Configure(clock::Style::Mond,{}),"return to minute clock");
    Check(PumpClockTicks(window.Handle(),1200)<=1,"existing clock returns to minute cadence");
    window.Stop();
}
void LegacyClockSizeRegression() {
    using namespace lume;
    using namespace lume::platform::windows;
    ClockRenderer renderer;
    const SYSTEMTIME time{2026,11,4,26,19,10,58,0};
    for (const auto style : {clock::Style::Mond,clock::Style::AnalogClassic}) {
        const bool card=clock::IsCard(style);
        clock::Appearance appearance;
        appearance.material=clock::kMaterialFrosted;
        ClockBitmap bitmap;
        Check(renderer.Render(style,appearance,time,96,bitmap) && bitmap.panel &&
            bitmap.width==(card ? 190u : 400u) && bitmap.height==190,
            "a new clock retains the 1.1.6 default dimensions");
        appearance.legacySize=true;
        Check(renderer.Render(style,appearance,time,96,bitmap) && bitmap.panel &&
            bitmap.width==(card ? 152u : 320u) && bitmap.height==152,
            "a saved clock keeps the 1.1.5 dimensions and material");
        appearance.scale=150;
        Check(renderer.Render(style,appearance,time,144,bitmap) && bitmap.panel &&
            bitmap.width==(card ? 342u : 720u) && bitmap.height==342,
            "a saved clock keeps its chosen scale at 150 percent display DPI");
    }
}
void ClockResizeRegression() {
    using namespace lume;
    using namespace lume::platform::windows;
    clock::Appearance appearance;
    appearance.x=GetSystemMetrics(SM_XVIRTUALSCREEN)+100;
    appearance.y=GetSystemMetrics(SM_YVIRTUALSCREEN)+100;
    auto style=clock::Style::DigitalCard;
    unsigned saves=0;
    NativeClockWindow* clockWindow=nullptr;
    NativeClockWindow window(GetModuleHandleW(nullptr),[&](clock::Action action){
        if(clock::IsCard(style)) {
            Check(action.type==clock::ActionType::Bounds,"card sends a single bounds action");
            appearance.x=action.value;
            appearance.y=action.secondary;
            appearance.width=action.width;
            appearance.height=action.height;
        } else {
            if(action.type==clock::ActionType::ScaleAndPosition) {
                appearance.x=action.value;
                appearance.y=action.secondary;
                appearance.scale=action.scale;
            } else {
                Check(action.type==clock::ActionType::Scale,"strip sends a scale action");
                appearance.scale=action.value;
            }
        }
        ++saves;
        Check(clockWindow->Configure(style,appearance),"apply saved clock geometry");
    });
    clockWindow=&window;
    Check(window.Configure(style,appearance)&&window.Start(),"start clock for resize");
    const HWND hwnd=window.Handle();
    const auto px=[&](int dip){return MulDiv(dip,GetDpiForWindow(hwnd),96);};
    const auto bounds=[&] {
        RECT r{};
        Check(GetWindowRect(hwnd,&r)!=FALSE,"read clock bounds");
        return r;
    };
    const auto input=[&](UINT message,POINT screen) {
        ScreenToClient(hwnd,&screen);
        SendMessageW(hwnd,message,message==WM_LBUTTONUP ? 0 : MK_LBUTTON,MAKELPARAM(screen.x,screen.y));
    };
    const auto origin=appearance;
    struct Drag {clock::Style style; int horizontal,vertical;};
    const Drag cases[]{
        {clock::Style::DigitalCard,1,0},{clock::Style::AnalogClassic,-1,0},
        {clock::Style::AnalogMinimal,0,-1},{clock::Style::AnalogSquare,0,1},
        {clock::Style::CityCard,-1,-1},{clock::Style::AnalogSquare,-1,1},
        {clock::Style::DigitalCard,1,-1},{clock::Style::DigitalCard,1,1}
    };
    for(const auto& drag:cases) {
        appearance=origin;
        style=drag.style;
        Check(window.Configure(style,appearance),"configure clock card for edge test");
        const auto start=bounds();
        const LONG inset=px(drag.horizontal&&drag.vertical ? 14 : 3);
        const POINT down{drag.horizontal<0 ? start.left+inset : drag.horizontal>0 ? start.right-inset : (start.left+start.right)/2,
                         drag.vertical<0 ? start.top+inset : drag.vertical>0 ? start.bottom-inset : (start.top+start.bottom)/2};
        Check(WindowFromPoint(down)==hwnd,"visible edge or rounded corner receives mouse input");
        const auto previousSaves=saves;
        input(WM_LBUTTONDOWN,down);
        Check(GetCapture()==hwnd,"clock captures edge or corner");
        const POINT end{down.x+px(drag.horizontal*48),down.y+px(drag.vertical*24)};
        input(WM_MOUSEMOVE,end);
        const auto preview=bounds();
        Check(saves==previousSaves &&
              (drag.horizontal<0 ? preview.right==start.right : preview.left==start.left) &&
              (drag.vertical<0 ? preview.bottom==start.bottom : preview.top==start.top),
              "preview anchors opposite edges without saving");
        Check((drag.horizontal ? preview.right-preview.left>start.right-start.left : preview.right-preview.left==start.right-start.left) &&
              (drag.vertical ? preview.bottom-preview.top>start.bottom-start.top : preview.bottom-preview.top==start.bottom-start.top),
              "card edges change only their own axes");
        input(WM_LBUTTONUP,end);
        const auto saved=bounds();
        Check(GetCapture()!=hwnd&&saves==previousSaves+1&&EqualRect(&saved,&preview)&&
              appearance.width==190+(drag.horizontal?48:0)&&appearance.height==190+(drag.vertical?24:0)&&
              appearance.x==preview.left&&appearance.y==preview.top&&appearance.scale==100,
              "release stores independent DIP dimensions and screen position once");
    }
    const auto saved=bounds();
    const auto previousSaves=saves;
    const POINT leftEdge{saved.left+px(3),(saved.top+saved.bottom)/2};
    input(WM_LBUTTONDOWN,leftEdge);
    input(WM_MOUSEMOVE,{leftEdge.x-px(40),leftEdge.y});
    SendMessageW(hwnd,WM_CANCELMODE,0,0);
    auto cancelled=bounds();
    Check(GetCapture()!=hwnd&&saves==previousSaves&&EqualRect(&saved,&cancelled),"cancel restores anchored position and size");
    appearance.locked=true;
    Check(window.Configure(style,appearance),"lock resized card");
    input(WM_LBUTTONDOWN,leftEdge);
    input(WM_MOUSEMOVE,{leftEdge.x-px(40),leftEdge.y});
    input(WM_LBUTTONUP,leftEdge);
    const auto locked=bounds();
    Check(GetCapture()!=hwnd&&saves==previousSaves&&EqualRect(&saved,&locked),"locked card ignores edge gestures");

    appearance=origin;
    style=clock::Style::Welfare;
    Check(window.Configure(style,appearance),"configure strip for proportional scaling");
    const auto strip=bounds();
    const POINT corner{strip.right-px(14),strip.bottom-px(14)};
    input(WM_LBUTTONDOWN,corner);
    const POINT outward{corner.x+(strip.right-strip.left)/2,corner.y+(strip.bottom-strip.top)/2};
    input(WM_MOUSEMOVE,outward);
    input(WM_LBUTTONUP,outward);
    Check(appearance.scale==150&&saves==previousSaves+1,"strip keeps proportional corner scaling");

    struct StripDrag {clock::Style style; int horizontal,vertical;};
    const StripDrag stripDrags[]{
        {clock::Style::Welfare,1,0},
        {clock::Style::Mond,-1,0},
        {clock::Style::InsideDream,0,-1},
        {clock::Style::Simple,0,1},
        {clock::Style::LargeDate,-1,1}
    };
    for(const auto& drag:stripDrags) {
        appearance=origin;
        style=drag.style;
        Check(window.Configure(style,appearance),"configure strip for edge resize");
        const auto start=bounds();
        const LONG inset=px(drag.horizontal&&drag.vertical ? 14 : 3);
        const POINT down{drag.horizontal<0 ? start.left+inset : drag.horizontal>0 ? start.right-inset : (start.left+start.right)/2,
                         drag.vertical<0 ? start.top+inset : drag.vertical>0 ? start.bottom-inset : (start.top+start.bottom)/2};
        Check(WindowFromPoint(down)==hwnd,"strip edge receives mouse input");
        const auto before=saves;
        input(WM_LBUTTONDOWN,down);
        Check(GetCapture()==hwnd,"strip edge captures resize");
        const POINT end{down.x+px(drag.horizontal*48),down.y+px(drag.vertical*24)};
        input(WM_MOUSEMOVE,end);
        const auto preview=bounds();
        Check(saves==before && preview.right-preview.left>start.right-start.left &&
              preview.bottom-preview.top>start.bottom-start.top &&
              (drag.horizontal<0 ? preview.right==start.right : preview.left==start.left) &&
              (drag.vertical<0 ? preview.bottom==start.bottom : preview.top==start.top),
              "strip edge previews proportional resize with the opposite edge anchored");
        input(WM_LBUTTONUP,end);
        const auto savedStrip=bounds();
        Check(saves==before+1 && appearance.scale>origin.scale && EqualRect(&savedStrip,&preview),
              "strip edge commits proportional scale once");
    }
}

void CardMaterialRegression() {
    using namespace lume;
    using namespace lume::platform::windows;
    ClockRenderer renderer;
    SYSTEMTIME time{2026,11,4,26,19,10,58,0};
    for (const auto style:{clock::Style::Welfare,clock::Style::Mond,clock::Style::InsideDream,
                           clock::Style::Simple,clock::Style::LargeDate,clock::Style::AnalogClassic,
                           clock::Style::DigitalCard,clock::Style::AnalogMinimal,clock::Style::AnalogSquare,
                           clock::Style::CityCard}) {
        clock::Appearance bareLook,glassLook;
        glassLook.material=clock::kMaterialFrosted;
        ClockBitmap bare,glassFallback;
        Check(renderer.Render(style,bareLook,time,96,bare,true),"render transparent clock baseline with hit surface");
        Check(renderer.Render(style,glassLook,time,96,glassFallback,true) && glassFallback.panel,
              "render clock with unavailable glass and retain its material hit surface");
        Check(glassFallback.pixels==bare.pixels,
              "unavailable clock glass leaves a transparent background without hiding clock artwork");
        Check(std::count_if(glassFallback.pixels.begin(),glassFallback.pixels.end(),
                            [](auto pixel){return (pixel>>24)>1;})>100,
              "clock artwork remains visible over the transparent material fallback");
    }
    for (const auto style:{clock::Style::AnalogClassic,clock::Style::DigitalCard,clock::Style::AnalogMinimal,
                           clock::Style::AnalogSquare,clock::Style::CityCard}) {
        clock::Appearance look;
        look.material=clock::kMaterialNone;
        ClockBitmap bare,glass;
        Check(renderer.Render(style,look,time,96,bare) && !bare.panel,"bare clock card never paints a material panel");
        look.material=clock::kMaterialFrosted;
        Check(renderer.Render(style,look,time,96,glass) && glass.panel,"glass clock retains the rounded hit surface");
        Check(bare.width==glass.width && bare.height==glass.height,"material switch preserves the clock size");
        unsigned foreground=0,cleared=0;
        for (std::size_t n=0;n<bare.pixels.size();++n) {
            if (bare.pixels[n]==0 && glass.pixels[n]==0x01000000u) { ++cleared; continue; }
            Check(bare.pixels[n]==glass.pixels[n],"removing the clock panel preserves the dial pixels");
            if ((bare.pixels[n]>>24)>1) ++foreground;
        }
        Check(cleared>bare.pixels.size()/2 && foreground>100,"bare clock shows the dial over a clear background");

        // A longer edge should add space on both sides of the same dial.
        // Compare the foreground silhouette at 150% display scale.
        look.material=clock::kMaterialNone;
        Check(renderer.Render(style,look,time,144,bare),"render reference square card");
        for (const bool wide : {true,false}) {
            look.width=wide ? 310 : 190;
            look.height=wide ? 190 : 310;
            ClockBitmap stretched;
            Check(renderer.Render(style,look,time,144,stretched,true),"render non-square interactive card");
            Check(stretched.width==(wide ? 465u : 285u) && stretched.height==(wide ? 285u : 465u) &&
                  stretched.cornerRadius==widget_corner::Default,"card uses requested bounds and the standard panel corner");
            Check(stretched.pixels[0]==0 && stretched.pixels[stretched.width/2]==0x01000000u,
                  "edge receives input and rounded corner stays clear");
            const unsigned dx=(stretched.width-bare.width)/2,dy=(stretched.height-bare.height)/2;
            unsigned mismatches=0,ink=0;
            for (unsigned y=0;y<stretched.height;++y) for (unsigned x=0;x<stretched.width;++x) {
                const bool expected=x>=dx && x<dx+bare.width && y>=dy && y<dy+bare.height &&
                    (bare.pixels[(y-dy)*bare.width+x-dx]>>24)>16;
                const bool drawn=(stretched.pixels[y*stretched.width+x]>>24)>16;
                if(expected) ++ink;
                if(expected!=drawn) ++mismatches;
            }
            Check(ink>100 && mismatches<ink/20,"clock artwork stays centred with its original proportions");
        }
    }
    clock::Appearance custom;
    custom.material=clock::kMaterialFrosted;
    custom.scale=200;
    custom.width=410;
    custom.height=260;
    const float radius=12;
    widget_corner::Set(glass_scope::Clock,&radius);
    ClockBitmap overridden;
    Check(renderer.Render(clock::Style::DigitalCard,custom,time,144,overridden) &&
          overridden.cornerRadius==radius,"custom card radius is independent of clock scale");
    widget_corner::Set(glass_scope::Clock,nullptr);
    NativeClockWindow window(GetModuleHandleW(nullptr),[](clock::Action){});
    clock::Appearance look;
    look.material=clock::kMaterialFrosted;
    Check(window.Configure(clock::Style::AnalogMinimal,look) && window.Start(),"start frosted clock card");
    look.material=clock::kMaterialNone;
    Check(window.Configure(clock::Style::AnalogMinimal,look) && !GetPropW(window.Handle(),window_ids::GlassOwnerProp),
          "switching to a bare card leaves no glass attached to the live clock");
    for (const auto style:{clock::Style::AnalogMinimal,clock::Style::Simple}) {
        Check(window.Configure(style,look),"configure transparent clock for hit testing");
        ClockBitmap interactive;
        Check(renderer.Render(style,look,time,96,interactive,true),"render clock with live hit surface");
        Check(interactive.pixels[interactive.width*3+interactive.width/2]==0x01000000u && !interactive.pixels.front(),
              "blank area has only hit-test alpha and rounded corners are clear");
        RECT r{};
        Check(GetWindowRect(window.Handle(),&r)!=FALSE,"read the clock bounds");
        const POINT blank{(r.left+r.right)/2,r.top+3},corner{r.left,r.top};
        const HWND hit=WindowFromPoint(blank);
        Check(hit==window.Handle() && WindowFromPoint(corner)!=hit,"Windows hits the empty clock face but passes its outer corners");
        const LPARAM local=MAKELPARAM(blank.x-r.left,blank.y-r.top);
        SendMessageW(hit,WM_LBUTTONDOWN,MK_LBUTTON,local);
        Check(GetCapture()==hit,"bare clock starts dragging from its blank margin");
        SendMessageW(hit,WM_LBUTTONUP,0,local);
        const auto opened=expectedPopupCount;
        popupCancelDeadline=GetTickCount64()+3000;
        Check(SetTimer(nullptr,0,20,CancelPopup)!=0,"arm menu close probe");
        SendMessageW(hit,WM_CONTEXTMENU,reinterpret_cast<WPARAM>(hit),MAKELPARAM(blank.x,blank.y));
        Check(expectedPopupCount==opened+1,"blank margin opens the clock context menu");
        auto invisible=look;invisible.customColor=true;invisible.alpha=0;
        Check(renderer.Render(style,invisible,time,96,interactive,true) &&
              std::all_of(interactive.pixels.begin(),interactive.pixels.end(),[](auto p){return p==0;}),
              "intentionally invisible clocks remain click-through including the second hand");
    }
}
void PumpSnapMessages() {
    MSG message{};
    while(PeekMessageW(&message,nullptr,lume::platform::windows::widget_snap::Message,
        lume::platform::windows::widget_snap::Message+16,PM_REMOVE))DispatchMessageW(&message);
}
int SnapRegression(unsigned scenario) {
    using namespace lume;
    using namespace lume::platform::windows;
    unsigned failures=0,positionActions=0;
    const auto verify=[&](bool valid,const char* text){
        if(!valid){++failures;std::cerr<<"FAIL: "<<text<<'\n';}
    };
    clock::Appearance appearance;appearance.x=80;appearance.y=120;
    NativeClockWindow clockWindow(GetModuleHandleW(nullptr),[&](clock::Action action){
        if(action.type==clock::ActionType::Position)++positionActions;
    });
    Check(clockWindow.Configure(clock::Style::Welfare,appearance)&&clockWindow.Start(),"clock snap regression source starts");
    calendar::Preferences preferences;preferences.enabled=true;preferences.ActiveAppearance().material=calendar::Material::FrostedGlass;
    preferences.Active()->hasPosition=true;preferences.Active()->x=800;preferences.Active()->y=160;
    NativeCalendarWindow calendarWindow(GetModuleHandleW(nullptr),[](calendar::Action){},[]{});
    Check(calendarWindow.Configure(preferences)&&calendarWindow.Start(),"clock snap regression peer starts");
    RECT clockBounds{},calendarBounds{};
    GetWindowRect(clockWindow.Handle(),&clockBounds);GetWindowRect(calendarWindow.Handle(),&calendarBounds);
    if(scenario){
        test::WidgetSnapMessageProbe messages(clockWindow.Handle());
        Check(messages.Attached(),"observe real calendar-to-clock snap messages");
        const auto width=calendarBounds.right-calendarBounds.left,height=calendarBounds.bottom-calendarBounds.top;
        RECT sizing{clockBounds.left-width-8,clockBounds.top,clockBounds.left-8,clockBounds.top+height};
        SendMessageW(calendarWindow.Handle(),WM_ENTERSIZEMOVE,0,0);
        SendMessageW(calendarWindow.Handle(),WM_SIZING,WMSZ_RIGHT,reinterpret_cast<LPARAM>(&sizing));
        SendMessageW(calendarWindow.Handle(),WM_SIZE,SIZE_RESTORED,0);
        PumpSnapMessages();
        Check(GetPropW(clockWindow.Handle(),widget_snap::ActiveEdges)&&GetPropW(calendarWindow.Handle(),widget_snap::ActiveEdges),
            "calendar to clock handoff begins with both guides");
        if(scenario==2){
            const auto firstMessages=messages.Count();
            for(unsigned repeat=0;repeat<3;++repeat){
                SendMessageW(calendarWindow.Handle(),WM_SIZING,WMSZ_RIGHT,reinterpret_cast<LPARAM>(&sizing));
                PumpSnapMessages();
            }
            verify(messages.Count()==firstMessages,"unchanged calendar target and edge signature does not enqueue peer messages");
        }else{
            SendMessageW(clockWindow.Handle(),WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(20,20));
            PumpSnapMessages();
            verify(!GetPropW(clockWindow.Handle(),widget_snap::ActiveEdges),
                "clock drag start clears the prior calendar's received guide");
            verify(!GetPropW(calendarWindow.Handle(),widget_snap::ActiveEdges),
                "clock drag start clears the previous calendar source guide");
            SendMessageW(clockWindow.Handle(),WM_LBUTTONUP,0,MAKELPARAM(20,20));
        }
        SendMessageW(calendarWindow.Handle(),WM_EXITSIZEMOVE,0,0);
    }else{
        SendMessageW(clockWindow.Handle(),WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(20,20));
        Check(GetCapture()==clockWindow.Handle(),"clock owns the in-flight drag");
        const auto width=clockBounds.right-clockBounds.left,height=clockBounds.bottom-clockBounds.top;
        RECT moving{calendarBounds.left-width-7,calendarBounds.top,calendarBounds.left-7,calendarBounds.top+height};
        SendMessageW(clockWindow.Handle(),WM_MOVING,0,reinterpret_cast<LPARAM>(&moving));PumpSnapMessages();
        Check(GetPropW(clockWindow.Handle(),widget_snap::ActiveEdges)&&GetPropW(calendarWindow.Handle(),widget_snap::ActiveEdges),
            "in-flight clock drag highlights both peers");
        appearance.locked=true;
        Check(clockWindow.Configure(clock::Style::Welfare,appearance),"lock the clock during its drag");
        PumpSnapMessages();
        verify(GetCapture()!=clockWindow.Handle(),"locking an in-flight clock drag releases mouse capture");
        verify(!GetPropW(clockWindow.Handle(),widget_snap::ActiveEdges)&&!GetPropW(calendarWindow.Handle(),widget_snap::ActiveEdges),
            "locking an in-flight clock drag clears both guide owners");
        RECT lockedBounds{},afterMove{};GetWindowRect(clockWindow.Handle(),&lockedBounds);
        // Drive the owned HWND directly on the inactive test desktop. The
        // canceled interaction must reject movement without moving the user's
        // system pointer or requiring the test desktop to become interactive.
        SendMessageW(clockWindow.Handle(),WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(70,60));
        RECT afterLock{lockedBounds.left+50,lockedBounds.top+40,lockedBounds.right+50,lockedBounds.bottom+40};
        SendMessageW(clockWindow.Handle(),WM_MOVING,0,reinterpret_cast<LPARAM>(&afterLock));
        GetWindowRect(clockWindow.Handle(),&afterMove);
        verify(EqualRect(&lockedBounds,&afterMove)!=FALSE,"a locked in-flight clock cannot continue moving");
        SendMessageW(clockWindow.Handle(),WM_LBUTTONUP,0,MAKELPARAM(70,60));
        verify(positionActions==0,"a canceled clock drag cannot persist a position on button release");
    }
    clockWindow.Stop();calendarWindow.Stop();PumpSnapMessages();
    return failures?1:0;
}
}
int RunTests(int argc,char** argv) {
  try {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    using namespace lume;
    using namespace lume::platform::windows;
    if(argc==2&&std::strcmp(argv[1],"--close-only")==0) {
        NativeClockWindow* active=nullptr;
        NativeClockWindow window(GetModuleHandleW(nullptr),[&](clock::Action action){
            if(action.type==clock::ActionType::Enable&&!action.value)active->Stop();
        });
        active=&window;
        Check(window.Configure(clock::Style::Welfare,clock::Appearance{})&&window.Start(),"isolated close-only clock starts");
        SendMessageW(window.Handle(),WM_CLOSE,0,0);
        Check(!window.Handle(),"close-only callback synchronously destroys the native clock");
        Stage("close-only passed");return 0;
    }
    if(argc==2&&(std::strcmp(argv[1],"--snap-lock")==0||std::strcmp(argv[1],"--snap-handoff")==0||
        std::strcmp(argv[1],"--snap-calendar-dedup")==0))
        return SnapRegression(std::strcmp(argv[1],"--snap-calendar-dedup")==0?2u:
            std::strcmp(argv[1],"--snap-handoff")==0?1u:0u);
    if(argc==2&&std::strcmp(argv[1],"--card-material")==0){CardMaterialRegression();Stage("card materials passed");return 0;}
    if(argc==2&&std::strcmp(argv[1],"--resize")==0){ClockResizeRegression();Stage("clock resize passed");return 0;}
    if(argc==2&&std::strcmp(argv[1],"--upgrade-size")==0){LegacyClockSizeRegression();Stage("upgrade size passed");return 0;}
    Check(argc==1,"Usage: lume-native-clock-window-test [--snap-lock|--snap-handoff|--snap-calendar-dedup|--close-only|--card-material|--upgrade-size|--resize]");
    LegacyClockSizeRegression();
    CardMaterialRegression();
    ClockResizeRegression();
    Stage("digital styles and second refresh");
    DigitalClockRegression();
    Stage("snap regressions");
    Check(SnapRegression(0)==0&&SnapRegression(1)==0&&SnapRegression(2)==0,"clock snap lock, handoff and calendar dedup regressions");
    Stage("rendering and bounds");
    for(unsigned dpi:{96u,120u,144u,168u,192u,288u}) {
      const SIZE size{MulDiv(721,static_cast<int>(dpi),96),MulDiv(165,static_cast<int>(dpi),96)};
      const auto grip=ClockGrip(size,dpi);
      // Laptops, 1080p, 4K, portrait, left/above secondary screens and taskbar offsets.
      for(RECT work:{RECT{0,0,1366,728},RECT{0,0,1920,1040},RECT{0,0,3840,2080},
          RECT{-1920,0,0,1040},RECT{0,-2160,3840,0},RECT{2560,80,4000,2560},RECT{60,40,1920,1080}}) {
        const LONG y=work.top+100;
        for(LONG x:{work.left-size.cx/2,work.right-size.cx/2}) {
          RECT crossing{x,y,x+size.cx,y+size.cy};
          Check(ClockHasGrip(crossing,work,grip),"matrix keeps partially visible canvas at both horizontal edges");
          auto kept=RecoverClockPosition({x,y},size,work,grip);
          Check(kept.x==x&&kept.y==y,"matrix retains reachable edge coordinates");
        }
        for(POINT lost:{POINT{-32768,-32768},POINT{32767,32767}}) {
          auto recovered=RecoverClockPosition(lost,size,work,grip);
          Check(ClockHasGrip({recovered.x,recovered.y,recovered.x+size.cx,recovered.y+size.cy},work,grip),
                "matrix recovers disconnected screen placement with visible grip");
        }
      }
    }
    SYSTEMTIME time{2026,9,4,24,15,6,0,0};
    ClockRenderer renderer;
    Check(renderer.Initialize(), "private original fonts must load");
    for (clock::Style style : {clock::Style::Welfare,clock::Style::Mond,clock::Style::InsideDream}) {
      ClockBitmap bitmap;
      Check(renderer.Render(style, clock::Appearance{},time,96,bitmap), "all original TTF/OTF faces render");
      Check(bitmap.width==400&&bitmap.height==190,"original text clock styles share a 400x190 strip at 100 percent");
      std::size_t ink = 0, transparent = 0;
      for (auto pixel : bitmap.pixels) { if (pixel >> 24) ++ink; else ++transparent; }
      Check(ink > 500 && transparent > ink, "layered bitmap has text and transparent background");
      WriteBitmap(bitmap,clock::StyleName(style));
      clock::Appearance invisible; invisible.customColor=true; invisible.alpha=0;
      Check(renderer.Render(style,invisible,time,144,bitmap), "DPI render succeeds");
      for (auto pixel : bitmap.pixels) Check(pixel == 0, "zero alpha retains transparency");
    }
    NativeClockWindow* active = nullptr;
    Stage("window lifecycle and snapping");
    unsigned actions=0;
    clock::Action lastAction{};
    NativeClockWindow window(GetModuleHandleW(nullptr), [&](clock::Action action) {
      ++actions; lastAction=action;
      if (action.type == clock::ActionType::Enable && !action.value) active->Stop();
    });
    active=&window;
    Check(!window.Handle() && !window.IsRunning(), "initial state stopped");
    Check(window.Configure(clock::Style::Welfare,clock::Appearance{}), "configure valid");
    clock::Appearance invalid; invalid.scale=49;
    Check(!window.Configure(clock::Style::Mond,invalid), "reject invalid appearance");
    Check(window.Start() && window.Handle() && window.IsRunning(), "starts native layered window");
    const auto ex=GetWindowLongPtrW(window.Handle(),GWL_EXSTYLE);
    Check((ex & WS_EX_LAYERED) && (ex & WS_EX_TOOLWINDOW) && (ex & WS_EX_NOACTIVATE), "desktop window styles");
    Check(!(ex & WS_EX_TOPMOST), "clock is not always on top");
    Check(widget_snap::Compatible(window.Handle()),"clock advertises generic snap protocol");
    calendar::Preferences calendarPrefs;calendarPrefs.enabled=true;calendarPrefs.ActiveAppearance().material=calendar::Material::FrostedGlass;
    NativeCalendarWindow calendarWindow(GetModuleHandleW(nullptr),[](calendar::Action){},[]{});
    Check(calendarWindow.Configure(calendarPrefs)&&calendarWindow.Start(),"owned calendar neighbor starts");
    SendMessageW(window.Handle(),widget_snap::Message,widget_snap::Left,reinterpret_cast<LPARAM>(calendarWindow.Handle()));
    Check(reinterpret_cast<UINT_PTR>(GetPropW(window.Handle(),widget_snap::ActiveEdges))==widget_snap::Left,"calendar can highlight owned clock edge");
    SendMessageW(window.Handle(),widget_snap::Message,0,reinterpret_cast<LPARAM>(calendarWindow.Handle()));
    Check(!GetPropW(window.Handle(),widget_snap::ActiveEdges),"calendar clears owned clock edge");
    RECT clockBounds{},calendarBounds{};GetWindowRect(window.Handle(),&clockBounds);GetWindowRect(calendarWindow.Handle(),&calendarBounds);
    const int proposedWidth=calendarBounds.right-calendarBounds.left,proposedHeight=calendarBounds.bottom-calendarBounds.top;
    RECT proposed{clockBounds.left-proposedWidth-8,clockBounds.top,clockBounds.left-8,clockBounds.top+proposedHeight};
    SendMessageW(calendarWindow.Handle(),WM_ENTERSIZEMOVE,0,0);
    SendMessageW(calendarWindow.Handle(),WM_SIZING,WMSZ_RIGHT,reinterpret_cast<LPARAM>(&proposed));
    MSG snapMessage{};while(PeekMessageW(&snapMessage,nullptr,0,0,PM_REMOVE)){TranslateMessage(&snapMessage);DispatchMessageW(&snapMessage);}
    Check(reinterpret_cast<UINT_PTR>(GetPropW(window.Handle(),widget_snap::ActiveEdges))==widget_snap::Left,"resize detection highlights actual adjacent clock edge");
    SendMessageW(calendarWindow.Handle(),WM_EXITSIZEMOVE,0,0);
    while(PeekMessageW(&snapMessage,nullptr,0,0,PM_REMOVE)){TranslateMessage(&snapMessage);DispatchMessageW(&snapMessage);}
    Check(!GetPropW(window.Handle(),widget_snap::ActiveEdges),"resize end clears neighboring highlight");
    SendMessageW(window.Handle(),widget_snap::Message,widget_snap::Left|widget_snap::Linger,reinterpret_cast<LPARAM>(calendarWindow.Handle()));
    const auto deadline=GetTickCount64()+310;do{while(PeekMessageW(&snapMessage,nullptr,0,0,PM_REMOVE)){TranslateMessage(&snapMessage);DispatchMessageW(&snapMessage);}Sleep(5);}while(GetTickCount64()<deadline);
    Check(!GetPropW(window.Handle(),widget_snap::ActiveEdges),"drag linger guide expires after 260ms");
    RECT movingClock{calendarBounds.left-(clockBounds.right-clockBounds.left)-7,calendarBounds.top,
                     calendarBounds.left-7,calendarBounds.top+(clockBounds.bottom-clockBounds.top)};
    SendMessageW(window.Handle(),WM_MOVING,0,reinterpret_cast<LPARAM>(&movingClock));
    Check(movingClock.right==calendarBounds.left-static_cast<LONG>(lume::widget::SnapSpacing(GetDpiForWindow(window.Handle())))&&movingClock.top==calendarBounds.top,
          "clock actively snaps toward another widget at the shared spacing");
    while(PeekMessageW(&snapMessage,nullptr,0,0,PM_REMOVE)){TranslateMessage(&snapMessage);DispatchMessageW(&snapMessage);}
    Check(GetPropW(window.Handle(),widget_snap::ActiveEdges)&&GetPropW(calendarWindow.Handle(),widget_snap::ActiveEdges),
          "active clock movement highlights both aligned widgets");
    window.Suspend();
    while(PeekMessageW(&snapMessage,nullptr,0,0,PM_REMOVE)){TranslateMessage(&snapMessage);DispatchMessageW(&snapMessage);}
    Check(!GetPropW(window.Handle(),widget_snap::ActiveEdges)&&!GetPropW(calendarWindow.Handle(),widget_snap::ActiveEdges),
          "suspending the active snap source clears both guide owners");
    window.Resume();
    calendarWindow.Stop();
    Stage("edge positions");
    // Transparent clock canvas may straddle a screen edge; it must not be
    // forced wholly into one monitor on move, refresh, or restart.
    for(auto edgeStyle:{clock::Style::Welfare,clock::Style::Mond,clock::Style::InsideDream}) {
      Check(window.Configure(edgeStyle,clock::Appearance{}),"prepare edge test style");
      MONITORINFO monitor{};monitor.cbSize=sizeof(monitor);
      Check(GetMonitorInfoW(MonitorFromWindow(window.Handle(),MONITOR_DEFAULTTONEAREST),&monitor)!=FALSE,"clock test monitor");
      RECT initial{};GetWindowRect(window.Handle(),&initial);
      clock::Appearance edge;edge.x=monitor.rcWork.right-(initial.right-initial.left)/2;
      edge.y=monitor.rcWork.top+80;
      Check(window.Configure(edgeStyle,edge),"configure clock across monitor edge");
      RECT crossed{};GetWindowRect(window.Handle(),&crossed);
      Check(crossed.right>monitor.rcWork.right,"clock canvas can straddle right screen edge");
      SendMessageW(window.Handle(),WM_TIMECHANGE,0,0);
      RECT refreshed{};GetWindowRect(window.Handle(),&refreshed);
      Check(refreshed.left==crossed.left,"minute refresh preserves edge position");
      window.Stop();Check(window.Start(),"restart clock at edge");
      GetWindowRect(window.Handle(),&refreshed);
      Check(refreshed.left==crossed.left,"restart preserves edge position");
      edge.x=monitor.rcWork.left-(initial.right-initial.left)/2;
      Check(window.Configure(edgeStyle,edge),"configure clock across left screen edge");
      GetWindowRect(window.Handle(),&refreshed);
      Check(refreshed.left<monitor.rcWork.left&&refreshed.right>monitor.rcWork.left,"clock can use left edge without canvas clamp");
      edge.x=monitor.rcWork.left+80;edge.y=monitor.rcWork.top-30;
      Check(window.Configure(edgeStyle,edge),"configure partially above screen");
      GetWindowRect(window.Handle(),&refreshed);
      Check(refreshed.top<monitor.rcWork.top&&refreshed.bottom>monitor.rcWork.top,"clock can use top edge without canvas clamp");
      edge.x=32767;edge.y=32767;
      Check(window.Configure(edgeStyle,edge),"recover inaccessible saved clock");
      GetWindowRect(window.Handle(),&refreshed);
      Check(MonitorFromRect(&refreshed,MONITOR_DEFAULTTONULL)!=nullptr,"fully offscreen clock remains recoverable");
      Check(window.Configure(clock::Style::Welfare,clock::Appearance{}),"restore isolated test placement");
    }
    window.Center();
    Check(actions==1 && lastAction.type==clock::ActionType::Position, "center emits position for controller acceptance");
    const auto beforeCancel=actions;
    const auto beforeMenus=expectedPopupCount;
    Stage("context menu cancellation");
    popupCancelDeadline=GetTickCount64()+1000;
    const UINT_PTR cancelTimer=SetTimer(nullptr,0,30,CancelPopup);
    Check(cancelTimer!=0,"cancel probe timer");
    SendMessageW(window.Handle(),WM_CONTEXTMENU,0,MAKELPARAM(100,100));
    KillTimer(nullptr,cancelTimer);
    Check(expectedPopupCount==beforeMenus+1 && actions==beforeCancel,"original popup cancellation leaves settings untouched");
    clock::Appearance locked; locked.locked=true;
    Check(window.Configure(clock::Style::Welfare,locked),"lock clock");
    SendMessageW(window.Handle(),WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(20,20));
    Check(GetCapture()!=window.Handle(),"locked clock does not capture drag");
    popupCancelDeadline=GetTickCount64()+1000;
    const auto lockedCancelTimer=SetTimer(nullptr,0,30,CancelPopup);
    Check(lockedCancelTimer!=0,"locked cancel probe timer");
    SendMessageW(window.Handle(),WM_CONTEXTMENU,0,MAKELPARAM(100,100));
    KillTimer(nullptr,lockedCancelTimer);
    Check(expectedPopupCount==beforeMenus+2 && actions==beforeCancel,"locked clock still supports original context menu");
    Stage("shared modal quit forwarding");
    ULONG_PTR graphicsToken=0;
    Gdiplus::GdiplusStartupInput graphicsInput;
    Check(Gdiplus::GdiplusStartup(&graphicsToken,&graphicsInput,nullptr)==Gdiplus::Ok,"shared picker graphics startup");
    for (bool colorPicker : {true,false}) {
      quittingModalClass=colorPicker ? L"LumeWidgetColorPickerWindow" : L"LumeWidgetPositionEditorWindow";
      quittingModalWasVisible=false;
      modalExitCode=colorPicker ? 71 : 72;
      const auto quitTimer=SetTimer(nullptr,0,30,QuitModal);
      Check(quitTimer!=0,"modal quit probe timer");
      LumeWidgetColor color{12,34,56,78};
      int positionX=-123,positionY=456;
      const bool accepted=colorPicker ? LumeWidgetColorPicker::Show(window.Handle(),color) :
          LumeWidgetPositionEditor::Show(window.Handle(),positionX,positionY);
      KillTimer(nullptr,quitTimer);
      Check(quittingModalWasVisible && !accepted,"shared modal exits without accepting changes on WM_QUIT");
      Check(color.red==12 && color.green==34 && color.blue==56 && color.alpha==78 &&
          positionX==-123 && positionY==456,"modal exit preserves original values");
      Check(!FindWindowW(quittingModalClass,nullptr),"modal quit destroys dialog HWND");
      Check(IsWindowEnabled(window.Handle()),"modal quit restores owner interaction");
      // PostQuitMessage synthesizes a low-priority WM_QUIT only after pending messages
      // have been consumed. A single filtered PeekMessage can return false even when
      // the quit is correctly queued. Exercise the application's actual message loop.
      const auto missingQuitTimer=SetTimer(nullptr,0,500,MissingQuitWatchdog);
      Check(missingQuitTimer!=0,"forwarded quit watchdog timer");
      MSG quit{};
      BOOL result=0;
      while ((result=GetMessageW(&quit,nullptr,0,0))>0) {
        TranslateMessage(&quit);
        DispatchMessageW(&quit);
      }
      KillTimer(nullptr,missingQuitTimer);
      Check(result==0 && quit.message==WM_QUIT && static_cast<int>(quit.wParam)==modalExitCode,
          "shared modal forwards WM_QUIT exit code to application loop");
    }
    Gdiplus::GdiplusShutdown(graphicsToken);
    Stage("suspend, resume and cleanup");
    window.Suspend(); Check(!window.IsRunning(), "suspends and releases rendering");
    window_layer::desktopForeground=[] { return true; };
    window_layer::RestoreDesktop(window.Handle());
    Check(!IsWindowVisible(window.Handle()),"desktop recovery preserves explicitly suspended clock visibility");
    window_layer::desktopForeground={};
    window.Resume(); Check(window.IsRunning(), "resumes");
    SendMessageW(window.Handle(),WM_CLOSE,0,0);
    Check(!window.Handle() && !window.IsRunning(), "close callback can synchronously destroy window");
    Check(window.Start(), "restart after close");
    window.Dispose(); window.Dispose();
    Check(!window.Handle(), "dispose idempotent");
    std::cout << "Native clock original font rendering and lifecycle passed\n"<<std::flush;
  } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
  return 0;
}

int main(int argc,char** argv) {
    if(argc>1&&std::strcmp(argv[1],"--isolated")==0)return RunTests(argc-1,argv+1);
    if(argc>2){std::cerr<<"too many clock test arguments\n";return 2;}
    std::wstring argument;
    if(argc==2) {
        const std::string value=argv[1];
        if(value!="--snap-lock"&&value!="--snap-handoff"&&value!="--snap-calendar-dedup"&&value!="--close-only"&&
            value!="--card-material"&&value!="--upgrade-size"&&value!="--resize") {
            std::cerr<<"unknown clock test argument\n";return 2;
        }
        argument.assign(value.begin(),value.end());
    }
    const auto name=L"LumeClockTest-"+std::to_wstring(GetCurrentProcessId());
    HDESK desktop=CreateDesktopW(name.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);
    if(!desktop){std::cerr<<"create isolated clock test desktop failed\n";return 2;}
    // Bind the whole child process before any GUI/IME worker is created. Only
    // moving a runner thread leaves input-method workers on a different desktop
    // and can block their teardown while DestroyWindow waits for that worker.
    const auto desktopPath=L"WinSta0\\"+name;
    PROCESS_INFORMATION process{};HANDLE job=nullptr;bool assigned=false;int result=1;
    try {
        wchar_t executable[32768]{};
        Check(GetModuleFileNameW(nullptr,executable,32768)!=0,"find isolated clock executable");
        std::wstring command=std::wstring(L"\"")+executable+L"\" --isolated";
        if(!argument.empty())command+=L" "+argument;
        STARTUPINFOW startup{};startup.cb=sizeof(startup);startup.lpDesktop=const_cast<wchar_t*>(desktopPath.c_str());
        startup.dwFlags=STARTF_USESTDHANDLES;
        startup.hStdInput=GetStdHandle(STD_INPUT_HANDLE);startup.hStdOutput=GetStdHandle(STD_OUTPUT_HANDLE);
        startup.hStdError=GetStdHandle(STD_ERROR_HANDLE);
        job=CreateJobObjectW(nullptr,nullptr);Check(job!=nullptr,"create isolated clock lifetime job");
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        Check(SetInformationJobObject(job,JobObjectExtendedLimitInformation,&limits,sizeof(limits)),"bound clock fixture lifetime");
        Check(CreateProcessW(executable,command.data(),nullptr,nullptr,TRUE,CREATE_SUSPENDED|CREATE_NO_WINDOW,
              nullptr,nullptr,&startup,&process),"start clock process on isolated desktop");
        assigned=AssignProcessToJobObject(job,process.hProcess)!=FALSE;Check(assigned,"assign clock fixture lifetime job");
        Check(ResumeThread(process.hThread)!=static_cast<DWORD>(-1),"resume isolated clock process");
        Check(WaitForSingleObject(process.hProcess,20000)==WAIT_OBJECT_0,"isolated clock scenario finishes within timeout");
        DWORD code=1;Check(GetExitCodeProcess(process.hProcess,&code)!=FALSE,"read isolated clock result");
        result=static_cast<int>(code);
    }catch(const std::exception& error){std::cerr<<error.what()<<'\n';}
    if(process.hProcess&&!assigned)TerminateProcess(process.hProcess,1);
    if(job)CloseHandle(job);
    if(process.hThread)CloseHandle(process.hThread);
    if(process.hProcess){WaitForSingleObject(process.hProcess,1000);CloseHandle(process.hProcess);}
    if(!CloseDesktop(desktop)){std::cerr<<"close isolated clock test desktop failed\n";return 2;}
    return result;
}
