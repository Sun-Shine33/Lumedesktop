#include "apps/shell/pomodoro_session.h"
#include "apps/shell/picker_graphics.h"
#include "apps/shell/widget_shell.h"
#include "platform/windows/material/glass_scope.h"
#include "platform/windows/pomodoro/pomodoro_view.h"
#include "platform/windows/widget_ui/LumeWidgetColorPicker.h"
#include "platform/windows/widget_ui/LumeWidgetMenu.h"
#include "vendor/nlohmann/json.hpp"
#include <windowsx.h>
#include <utility>
namespace lume::shell {
using namespace platform::windows;
namespace {
constexpr UINT_PTR kTick=0x7101;
// What is kept beside the window preferences.
struct Stored {
    pomodoro::Settings settings;
    PomodoroLook look;
    int completed=0,day=0;  // The day's finished sessions and which day that is.
};
int Today(){
    SYSTEMTIME now{};GetLocalTime(&now);
    // Days since 1970-01-01, from the civil date.
    int y=now.wYear,m=now.wMonth;const int d=now.wDay;
    y-=m<=2;const int era=(y>=0?y:y-399)/400;const unsigned yoe=static_cast<unsigned>(y-era*400);
    const unsigned doy=(153u*static_cast<unsigned>(m+(m>2?-3:9))+2)/5+static_cast<unsigned>(d)-1;
    const unsigned doe=yoe*365+yoe/4-yoe/100+doy;
    return era*146097+static_cast<int>(doe)-719468;
}
Stored Load(settings::IFileStore& files,const std::string& path){
    Stored stored;std::string text;
    if(path.empty()||!files.ReadBounded(path,4096,text))return stored;
    const auto json=nlohmann::json::parse(text,nullptr,false);
    if(!json.is_object())return stored;
    const auto number=[&](const char* key,int low,int high,int& out){
        const auto found=json.find(key);
        if(found!=json.end()&&found->is_number_integer()&&*found>=low&&*found<=high)out=found->get<int>();
    };
    const auto flag=[&](const char* key,bool& out){
        const auto found=json.find(key);if(found!=json.end()&&found->is_boolean())out=found->get<bool>();
    };
    number("focus",1,120,stored.settings.focusMinutes);number("shortBreak",1,60,stored.settings.shortBreakMinutes);
    number("longBreak",1,60,stored.settings.longBreakMinutes);number("rounds",2,8,stored.settings.rounds);
    flag("autoStart",stored.settings.autoStart);flag("sound",stored.settings.sound);
    // Version 1 had a flip clock as style 2 and the square as style 3.
    int version=1,style=stored.look.style;number("version",1,2,version);number("style",1,3,style);
    if(version<2)style=style==3?2:1;
    if(style<=kPomodoroStyles)stored.look.style=style;
    number("color",0,0xffffff,stored.look.color);number("alpha",0,255,stored.look.alpha);
    number("completed",0,10000,stored.completed);number("day",0,3000000,stored.day);
    return stored;
}
bool Save(settings::IFileStore& files,const std::string& path,const Stored& stored){
    if(path.empty())return true;
    const nlohmann::json json{{"version",2},{"focus",stored.settings.focusMinutes},{"shortBreak",stored.settings.shortBreakMinutes},
        {"longBreak",stored.settings.longBreakMinutes},{"rounds",stored.settings.rounds},{"autoStart",stored.settings.autoStart},
        {"sound",stored.settings.sound},{"style",stored.look.style},{"color",stored.look.color},{"alpha",stored.look.alpha},
        {"completed",stored.completed},{"day",stored.day}};
    const auto pending=path+".tmp";
    if(files.Write(pending,json.dump())&&files.Rename(pending,path))return true;
    files.Remove(pending);return false;
}
const std::vector<std::wstring> kStyleNames{L"样式一",L"样式二"};
}
struct PomodoroSession::Impl{
    Impl(HINSTANCE instance,std::string path,Notify notify,std::function<void()> settings,settings::IFileStore* files):
        shell(instance,std::move(path),std::move(notify),std::move(settings),files,Ports()),
        filePath(shell.Path().empty()?std::string{}:shell.Path()+".timer"),stored(Load(shell.Files(),filePath)),timer(stored.settings){
        if(stored.day!=Today()){stored.completed=0;stored.day=Today();}
        timer.SetCompleted(stored.completed);
    }
    WidgetShellPorts Ports(){
        WidgetShellPorts ports;
        ports.type="pomodoro";ports.windowTitle=L"Lume 番茄钟";
        ports.enable=ui::PageCommand::PomodoroEnable;ports.disable=ui::PageCommand::PomodoroDisable;
        ports.liquid=ui::PageCommand::PomodoroLiquidGlass;ports.frosted=ui::PageCommand::PomodoroFrostedGlass;ports.none=ui::PageCommand::PomodoroMaterialNone;ports.acrylic=ui::PageCommand::PomodoroAcrylic;
        ports.reset=ui::PageCommand::PomodoroReset;
        ports.scaleFirst=ui::PageCommand::PomodoroScaleFirst;ports.scaleLast=ui::PageCommand::PomodoroScaleLast;
        ports.draw=[this](WidgetCanvas& canvas,float w,float h){width=w;height=h;DrawPomodoro(canvas,w,h,timer.State(),stored.look,hover,pressed);};
        ports.menu=[this](HWND owner,POINT point,const widget::Preferences& prefs,bool canCreate){
            // The timer is worked from the widget's buttons and the settings
            // page; the menu has only what every widget's menu has.
            return LumeWidgetMenu::ShowPanel(owner,point,{},L"番茄钟样式",kStyleNames,stored.look.style,prefs.frosted,prefs.locked,
                canCreate?L"新建番茄钟":nullptr,prefs.transparent,true,prefs.acrylic);
        };
        ports.command=[this](UINT command){
            if(command>=LumeWidgetMenu::PanelStyleCommand&&command<LumeWidgetMenu::PanelStyleCommand+kPomodoroStyles){
                const bool ok=ApplyStyle(static_cast<int>(command-LumeWidgetMenu::PanelStyleCommand)+1);shell.Notify_(!ok);
            }
        };
        ports.square=[this]{return PomodoroIsSquare(stored.look.style);};
        ports.interactiveAt=[this](float x,float y){return At(x,y)!=PomodoroControl::None;};
        ports.event=[this](HWND hwnd,UINT message,WPARAM w,LPARAM l){return Event(hwnd,message,w,l);};
        ports.running=[this](bool on){
            if(const HWND hwnd=shell.Handle()){if(on)SetTimer(hwnd,kTick,250,nullptr);else KillTimer(hwnd,kTick);}
            // Hidden: the timer stops where it is rather than running unseen.
            if(!on&&timer.State().running){timer.Pause(now());}
        };
        ports.extra=[this]{return Extra();};
        ports.resetOwn=[this]{
            auto next=stored;next.settings={};next.look.color=0xffffff;next.look.alpha=255;
            if(!Save(shell.Files(),filePath,next))return false;
            stored=next;timer.Configure(stored.settings,now());shell.Paint();return true;
        };
        return ports;
    }
    PomodoroControl At(float x,float y)const{
        for(const auto& button:PomodoroButtons(width,height,stored.look.style))if(x>=button.rect.x&&y>=button.rect.y&&x<button.rect.x+button.rect.width&&y<button.rect.y+button.rect.height)return button.control;
        return PomodoroControl::None;
    }
    std::optional<LRESULT> Event(HWND hwnd,UINT message,WPARAM w,LPARAM l){
        if(message==WM_TIMER){if(w!=kTick)return {};Tick();return 0;}
        if(message!=WM_LBUTTONDOWN&&message!=WM_LBUTTONUP&&message!=WM_MOUSEMOVE&&message!=WM_MOUSELEAVE&&
           message!=WM_CAPTURECHANGED&&message!=WM_LBUTTONDBLCLK)return {};
        const float scale=96.f/static_cast<float>(std::max(48u,GetDpiForWindow(hwnd)));
        const auto over=message==WM_MOUSELEAVE||message==WM_CAPTURECHANGED?PomodoroControl::None:
            At(static_cast<float>(GET_X_LPARAM(l))*scale,static_cast<float>(GET_Y_LPARAM(l))*scale);
        if(message==WM_MOUSEMOVE||message==WM_MOUSELEAVE){
            if(over!=hover){hover=over;shell.Paint();}
            return {};  // The window keeps its own hover and close-button handling.
        }
        if(message==WM_CAPTURECHANGED){if(pressed!=PomodoroControl::None){pressed=PomodoroControl::None;shell.Paint();}return {};}
        if(message==WM_LBUTTONDOWN||message==WM_LBUTTONDBLCLK){
            if(over==PomodoroControl::None)return {};  // Elsewhere the window is dragged.
            pressed=over;SetCapture(hwnd);shell.Paint();return 0;
        }
        if(pressed==PomodoroControl::None)return {};
        const auto released=pressed;pressed=PomodoroControl::None;
        if(GetCapture()==hwnd)ReleaseCapture();
        if(released==over)Act(released);else shell.Paint();
        return 0;
    }
    void Act(PomodoroControl control){
        if(control==PomodoroControl::Toggle)timer.Toggle(now());
        else if(control==PomodoroControl::Skip)timer.Skip(now());
        else if(control==PomodoroControl::Reset)timer.Reset(now());
        Changed(control!=PomodoroControl::Toggle);
    }
    // The timer's state changed: redraw, tell the page, and keep the day's count.
    void Changed(bool save){
        shown=PomodoroTime(timer.State().remaining);
        if(save)Persist();
        shell.Paint();shell.Notify_();
    }
    void Persist(){
        auto next=stored;next.completed=timer.State().completed;next.day=Today();
        if(next.completed==stored.completed&&next.day==stored.day)return;
        if(Save(shell.Files(),filePath,next))stored=next;
    }
    void Tick(){
        if(stored.day!=Today()){timer.NewDay();Persist();shell.Paint();shell.Notify_();}
        const auto previous=timer.State();
        const bool ended=timer.Advance(now());
        if(ended){
            if(stored.settings.sound&&MessageBeep(MB_ICONINFORMATION)&&onCompletion)
                onCompletion(previous.phase);
            Changed(true);return;
        }
        if(!previous.running)return;
        // The ring and bar move a little every tick; the digits once a second.
        shell.Paint();
        const auto text=PomodoroTime(timer.State().remaining);
        if(text!=shown){shown=text;if(timer.State().remaining%60000<1000)shell.Notify_();}
    }
    std::wstring Extra()const{
        const auto state=timer.State();const auto& s=stored.settings;
        const wchar_t* phase=state.phase==pomodoro::Phase::Focus?L"focus":state.phase==pomodoro::Phase::ShortBreak?L"shortBreak":L"longBreak";
        return L",\"style\":\""+std::to_wstring(stored.look.style)+L"\",\"color\":\""+widget_session::ColorText(stored.look.color)+
            L"\",\"focus\":"+std::to_wstring(s.focusMinutes)+L",\"shortBreak\":"+std::to_wstring(s.shortBreakMinutes)+
            L",\"longBreak\":"+std::to_wstring(s.longBreakMinutes)+L",\"rounds\":"+std::to_wstring(s.rounds)+
            L",\"autoStart\":"+(s.autoStart?L"true":L"false")+L",\"sound\":"+(s.sound?L"true":L"false")+
            L",\"phase\":\""+phase+L"\",\"timing\":"+(state.running?L"true":L"false")+
            L",\"round\":"+std::to_wstring(state.round)+L",\"completed\":"+std::to_wstring(state.completed)+
            L",\"remaining\":"+std::to_wstring((state.remaining+999)/1000);
    }
    bool Store(const Stored& next){
        if(!Save(shell.Files(),filePath,next)){shell.SetError(L"save");return false;}
        stored=next;shell.SetError({});return true;
    }
    bool ApplyStyle(int style){
        if(style==stored.look.style)return true;
        const bool shape=PomodoroIsSquare(style)!=PomodoroIsSquare(stored.look.style);
        auto next=stored;next.look.style=style;
        if(!Store(next))return false;
        hover=pressed=PomodoroControl::None;
        if(shape)return shell.Refit();
        shell.Paint();return true;
    }
    bool ApplySettings(const pomodoro::Settings& settings){
        auto next=stored;next.settings=settings;
        if(!pomodoro::Valid(settings)||!Store(next))return false;
        timer.Configure(settings,now());shell.Paint();return true;
    }
    std::optional<std::wstring> HandlePage(ui::PageCommand command){
        using C=ui::PageCommand;
        if(shell.Busy())return {};
        const auto in=[&](C first,C last){return command>=first&&command<=last;};
        const auto offset=[&](C first){return static_cast<int>(command)-static_cast<int>(first);};
        auto settings=stored.settings;
        if(in(C::PomodoroStyleFirst,C::PomodoroStyleLast))return shell.State(true,ApplyStyle(offset(C::PomodoroStyleFirst)+1));
        if(in(C::PomodoroFocusFirst,C::PomodoroFocusLast))settings.focusMinutes=offset(C::PomodoroFocusFirst)+1;
        else if(in(C::PomodoroShortBreakFirst,C::PomodoroShortBreakLast))settings.shortBreakMinutes=offset(C::PomodoroShortBreakFirst)+1;
        else if(in(C::PomodoroLongBreakFirst,C::PomodoroLongBreakLast))settings.longBreakMinutes=offset(C::PomodoroLongBreakFirst)+1;
        else if(in(C::PomodoroRoundsFirst,C::PomodoroRoundsLast))settings.rounds=offset(C::PomodoroRoundsFirst)+2;
        else if(command==C::PomodoroAutoStartOn||command==C::PomodoroAutoStartOff)settings.autoStart=command==C::PomodoroAutoStartOn;
        else if(command==C::PomodoroSoundOn||command==C::PomodoroSoundOff)settings.sound=command==C::PomodoroSoundOn;
        else if(command==C::PomodoroToggle||command==C::PomodoroSkip||command==C::PomodoroRestart){
            if(!shell.Running())return shell.State();
            if(command==C::PomodoroToggle)timer.Toggle(now());
            else if(command==C::PomodoroSkip)timer.Skip(now());
            else timer.Reset(now(),true);
            shown=PomodoroTime(timer.State().remaining);Persist();shell.Paint();
            return shell.State(true,true);
        }
        else return shell.HandlePage(command);
        return shell.State(true,ApplySettings(settings));
    }
    std::wstring EditColor(HWND owner){
        if(shell.Busy()||!owner||!IsWindow(owner))return shell.State();
        PickerGraphics graphics;
        LumeWidgetColor color{static_cast<BYTE>((stored.look.color>>16)&255),static_cast<BYTE>((stored.look.color>>8)&255),
                              static_cast<BYTE>(stored.look.color&255),static_cast<BYTE>(stored.look.alpha)};
        if(!graphics.Ready()||!LumeWidgetColorPicker::Show(owner,color,RGB(255,255,255))||shell.Busy())return shell.State();
        auto next=stored;next.look.color=(color.red<<16)|(color.green<<8)|color.blue;next.look.alpha=color.alpha;
        const bool saved=Store(next);shell.Paint();return shell.State(true,saved);
    }
    std::function<std::int64_t()> now=[]{return static_cast<std::int64_t>(GetTickCount64());};
    std::function<void(pomodoro::Phase)> onCompletion;
    float width=400,height=190;
    PomodoroControl hover=PomodoroControl::None,pressed=PomodoroControl::None;
    std::wstring shown;
    WidgetShell shell;
    std::string filePath;Stored stored;pomodoro::Timer timer;
};
PomodoroSession::PomodoroSession(HINSTANCE instance,std::string path,Notify notify,std::function<void()> settings,settings::IFileStore* files):
    impl_(std::make_unique<Impl>(instance,std::move(path),std::move(notify),std::move(settings),files)){}
// The window goes first: stopping it reaches back into the timer.
PomodoroSession::~PomodoroSession(){impl_->shell.Shutdown();}
bool PomodoroSession::Restore(){return impl_->shell.Restore();}
void PomodoroSession::SetMaterialSelectionHandler(MaterialSelectionHandler handler){impl_->shell.SetMaterialSelectionHandler(std::move(handler));}
void PomodoroSession::SetCreateHandler(std::function<void()> handler){impl_->shell.SetCreateHandler(std::move(handler));}
void PomodoroSession::SetCompletionHandler(std::function<void(pomodoro::Phase)> handler){
    impl_->onCompletion=std::move(handler);
}
void PomodoroSession::SetGlassScope(uint32_t scope){impl_->shell.SetGlassScope(scope);}
std::optional<std::wstring> PomodoroSession::HandlePage(ui::PageCommand command){return impl_->HandlePage(command);}
std::wstring PomodoroSession::EditColor(HWND owner){return impl_->EditColor(owner);}
std::wstring PomodoroSession::State()const{return impl_->shell.State();}
void PomodoroSession::Shutdown(){impl_->shell.Shutdown();}
bool PomodoroSession::Running()const{return impl_->shell.Running();}
HWND PomodoroSession::Handle()const{return impl_->shell.Handle();}
const widget::Preferences& PomodoroSession::Snapshot()const{return impl_->shell.Preferences();}
pomodoro::Snapshot PomodoroSession::Timer()const{return impl_->timer.State();}
void PomodoroSession::SetClockForTest(std::function<std::int64_t()> clock){if(clock)impl_->now=std::move(clock);}
void PomodoroSession::TickForTest(){impl_->Tick();}
}
