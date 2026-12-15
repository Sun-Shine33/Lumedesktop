#include "apps/shell/performance_session.h"
#include "apps/shell/widget_session_common.h"
#include "apps/shell/picker_graphics.h"
#include "core/widget/widget_preferences_store.h"
#include "platform/windows/local_settings_file_store.h"
#include "platform/windows/performance/performance_monitor.h"
#include "platform/windows/performance/performance_view.h"
#include "platform/windows/widget_ui/native_widget_window.h"
#include "platform/windows/widget_ui/LumeWidgetMenu.h"
#include "platform/windows/widget_ui/LumeWidgetColorPicker.h"
#include "platform/windows/widget_ui/resource.h"
#include "vendor/nlohmann/json.hpp"
#include <atomic>
#include <utility>
namespace lume::shell {
using namespace platform::windows;
namespace {
// The strip every rectangular widget starts with (weather, almanac, music).
// The minimum stays small enough for saved square and strip layouts.
constexpr widget::Limits Limits{400,190,kPerformanceMinimumSquare,152,720,720};
// Give a new shape enough room without changing restored or edited bounds.
widget::Preferences Fitted(widget::Preferences value,int style){
    if(PerformanceIsSquare(style)){value.width=kPerformanceSquare;value.height=kPerformanceSquare;}
    else if(value.width<Limits.defaultWidth){value.width=Limits.defaultWidth;value.height=Limits.defaultHeight;}
    return value;
}
// Preserve the result of the 1.1.5 migration for the older default size.
widget::LoadedPreferences Unified(widget::LoadedPreferences loaded){
    if(loaded.value.width==340&&loaded.value.height==216){loaded.value.width=320;loaded.value.height=152;}
    return loaded;
}
// The style and its colour live beside the window preferences, in their own
// small file: the shared widget format has no room for them.
PerformanceLook LoadLook(settings::IFileStore& files,const std::string& path){
    PerformanceLook look;std::string text;
    if(path.empty()||!files.ReadBounded(path,4096,text))return look;
    const auto json=nlohmann::json::parse(text,nullptr,false);
    if(!json.is_object())return look;
    const auto number=[&](const char* key,int low,int high,int& out){
        const auto found=json.find(key);
        if(found!=json.end()&&found->is_number_integer()&&*found>=low&&*found<=high)out=found->get<int>();
    };
    number("style",1,kPerformanceStyles,look.style);number("color",0,0xffffff,look.color);number("alpha",0,255,look.alpha);
    return look;
}
bool SaveLook(settings::IFileStore& files,const std::string& path,const PerformanceLook& look){
    if(path.empty())return true;
    const nlohmann::json json{{"version",1},{"style",look.style},{"color",look.color},{"alpha",look.alpha}};
    const auto pending=path+".tmp";
    if(files.Write(pending,json.dump())&&files.Rename(pending,path))return true;
    files.Remove(pending);return false;
}
}
struct PerformanceSession::Impl{
    Impl(HINSTANCE instance,std::string path,Notify notify,std::function<void()> settings,settings::IFileStore* files):
        path(std::move(path)),notify(std::move(notify)),openSettings(std::move(settings)),
        store(files?*files:localFiles,Limits),loaded(Unified(store.Load(this->path))),prefs(loaded.value),
        lookFiles(files?*files:localFiles),lookPath(this->path.empty()?std::string{}:this->path+".look"),look(LoadLook(lookFiles,lookPath)),
        window(instance,L"Lume 性能",Limits,Ports()),monitor([this]{
            const auto hwnd=target.load();
            if(hwnd&&!pending.exchange(true)&&!PostMessageW(hwnd,NativeWidgetWindow::UpdateMessage,0,0))pending=false;
        }){}
    WidgetWindowPorts Ports(){
        WidgetWindowPorts ports{
            [this](WidgetCanvas& c,float w,float h){DrawPerformance(c,w,h,sample,sampleFailed,1.f,look);},
            [this](WidgetAction a,const auto& bounds){Native(a,bounds);},
            [this]{Updated();},
            [this]{if(!stopped&&!applying&&this->notify)this->notify(State(),false);}
        };
        ports.contentVisibilityChanged=[this](bool visible){monitor.SetActive(visible);};
        ports.glassScope=lume::platform::windows::glass_scope::Performance;
        ports.menu=[this](HWND owner,POINT point,const widget::Preferences& appearance){
            return LumeWidgetMenu::ShowPerformance(owner,point,look.style,appearance.frosted,appearance.locked,create?L"新建性能":nullptr,appearance.transparent,true,appearance.acrylic);
        };
        ports.command=[this](UINT command,const widget::Preferences&){MenuCommand(command);};
        return ports;
    }
    ~Impl(){Shutdown();}
    std::wstring State(bool applied=false,bool saved=false)const{
        auto json=widget_session::StateJson({"performance",prefs.enabled,Running(),prefs.locked,prefs.transparent?"none":prefs.acrylic?"acrylic":prefs.frosted?"frosted-glass":"liquid-glass",window.MaterialState(),loaded.state,error,prefs.width,prefs.height,applied,saved});
        json.pop_back();
        return json+L",\"style\":\""+std::to_wstring(look.style)+L"\",\"color\":\""+widget_session::ColorText(look.color)+L"\"}";
    }
    // A look that cannot be saved is not shown either, so what is on screen
    // is what the next start brings.
    bool ApplyLook(const PerformanceLook& next){
        if(!SaveLook(lookFiles,lookPath,next)){error=L"save";return false;}
        look=next;error.clear();if(window.Handle())window.Paint();return true;
    }
    std::wstring EditColor(HWND owner){
        if(stopped||applying||!owner||!IsWindow(owner))return State();
        PickerGraphics graphics;
        LumeWidgetColor color{static_cast<BYTE>((look.color>>16)&255),static_cast<BYTE>((look.color>>8)&255),
                              static_cast<BYTE>(look.color&255),static_cast<BYTE>(look.alpha)};
        if(!graphics.Ready()||!LumeWidgetColorPicker::Show(owner,color,RGB(255,255,255))||stopped)return State();
        auto next=look;next.color=(color.red<<16)|(color.green<<8)|color.blue;next.alpha=color.alpha;
        const bool saved=ApplyLook(next);return State(true,saved);
    }
    bool Running()const{return window.Handle()!=nullptr&&monitor.Running();}
    void StopRuntime(){
        target=nullptr;monitor.Stop();pending=false;sample.reset();sampleFailed=false;
        const auto hwnd=window.Handle();MSG message{};
        if(hwnd)while(PeekMessageW(&message,hwnd,NativeWidgetWindow::UpdateMessage,NativeWidgetWindow::UpdateMessage,PM_REMOVE)){}
        window.Stop();
    }
    bool Runtime(const widget::Preferences& value){
        if(!value.enabled){StopRuntime();return window.Configure(value);}
        if(!window.Configure(value)||!window.Start())return false;
        target=window.Handle();
        if(!monitor.Start()){StopRuntime();return false;}
        return true;
    }
    bool Restore(){
        if(stopped)return false;
        applying=true;const bool ok=Runtime(prefs);applying=false;
        if(!ok){const bool layer=window.PlacementFailed();StopRuntime();error=layer?L"layer":L"runtime";}
        return ok;
    }
    bool Apply(widget::Preferences next){
        if(stopped||applying)return false;
        applying=true;const auto previous=prefs;
        if(!Runtime(next)){const bool layer=window.PlacementFailed();Runtime(previous);error=layer?L"layer":L"runtime";applying=false;return false;}
        if(next.enabled){const auto bounds=widget::Clamped(window.PreferredBounds(),Limits);next.x=bounds.x;next.y=bounds.y;next.placed=bounds.placed;next.width=bounds.width;next.height=bounds.height;}
        if(!store.Save(path,next)){
            const bool rollback=Runtime(previous);error=rollback?L"save":L"rollback";applying=false;return false;
        }
        prefs=next;loaded.state=widget::LoadState::Loaded;error.clear();applying=false;return true;
    }
    std::optional<std::wstring> HandlePage(ui::PageCommand command){
        if(stopped||applying)return {};
        if(command==ui::PageCommand::Ready)return State();
        if(command==ui::PageCommand::PerformanceStyle1||command==ui::PageCommand::PerformanceStyle2||command==ui::PageCommand::PerformanceStyle3){
            const bool saved=ApplyStyle(command==ui::PageCommand::PerformanceStyle1?1:command==ui::PageCommand::PerformanceStyle2?2:3);
            return State(true,saved);
        }
        if(command>=ui::PageCommand::PerformanceScaleFirst&&command<=ui::PageCommand::PerformanceScaleLast){
            const int percent=widget::MinScalePercent+static_cast<int>(command)-static_cast<int>(ui::PageCommand::PerformanceScaleFirst);
            const int defaultWidth=PerformanceIsSquare(look.style)?190:Limits.defaultWidth;
            const auto next=widget::Scaled(prefs,percent,defaultWidth,Limits);
            const bool saved=Apply(next);return State(true,saved);
        }
        auto next=prefs;
        switch(command){
            case ui::PageCommand::PerformanceEnable:next.enabled=true;break;
            case ui::PageCommand::PerformanceDisable:next.enabled=false;break;
            case ui::PageCommand::PerformanceLiquidGlass:next.acrylic=false;next.frosted=false;next.transparent=false;break;
            case ui::PageCommand::PerformanceFrostedGlass:next.acrylic=false;next.frosted=true;next.transparent=false;break;
            case ui::PageCommand::PerformanceAcrylic:next.acrylic=true;next.frosted=false;next.transparent=false;break;
            case ui::PageCommand::PerformanceMaterialNone:next.acrylic=false;next.frosted=false;next.transparent=true;break;
            case ui::PageCommand::PerformanceReset:next=Fitted(widget::Defaults(Limits),look.style);next.enabled=prefs.enabled;break;
            default:return {};
        }
        // Restore defaults keeps the style in use and puts its colour back.
        bool saved=Apply(next);
        if(command==ui::PageCommand::PerformanceReset){auto plain=PerformanceLook{};plain.style=look.style;saved=ApplyLook(plain)&&saved;}
        return State(true,saved);
    }
    void Native(WidgetAction action,const widget::Preferences& bounds){
        if(stopped||applying)return;
        if(action==WidgetAction::Create){if(const auto another=create)another();return;}
        const auto request=materialSelection;
        if(request&&(action==WidgetAction::Liquid||action==WidgetAction::Frosted||action==WidgetAction::Transparent||action==WidgetAction::Acrylic)){
            request(action==WidgetAction::Transparent?ui::PageCommand::PerformanceMaterialNone:
                action==WidgetAction::Liquid?ui::PageCommand::PerformanceLiquidGlass:action==WidgetAction::Acrylic?ui::PageCommand::PerformanceAcrylic:ui::PageCommand::PerformanceFrostedGlass,window.Handle());return;
        }
        if(action==WidgetAction::Settings){if(openSettings)openSettings();return;}
        const auto next=widget_session::ActionPreferences(action,prefs,bounds,Limits,false);
        if(!next)return;
        const bool ok=Apply(action==WidgetAction::Reset?Fitted(*next,look.style):*next);if(notify)notify(State(),!ok);
    }
    // A style and the window size that goes with it.
    bool ApplyStyle(int style){
        if(style==look.style)return true;
        auto next=look;next.style=style;
        const bool changesShape=PerformanceIsSquare(style)!=PerformanceIsSquare(look.style);
        if(!ApplyLook(next))return false;
        return !changesShape||Apply(Fitted(prefs,style));
    }
    // 性能样式 from the right-click menu; the colour is on the settings page.
    void MenuCommand(UINT command){
        if(stopped||applying)return;
        if(command<LumeWidgetMenu::PerformanceStyleCommand||command>=LumeWidgetMenu::PerformanceStyleCommand+kPerformanceStyles)return;
        const bool ok=ApplyStyle(static_cast<int>(command-LumeWidgetMenu::PerformanceStyleCommand)+1);if(notify)notify(State(),!ok);
    }
    void Updated(){
        pending=false;if(stopped||!window.ContentVisible())return;
        sample=monitor.Latest();const bool failed=!sample;
        const bool changed=failed!=sampleFailed;sampleFailed=failed;
        window.Paint();if(changed&&notify)notify(State(),false);
    }
    void Shutdown(){if(stopped)return;stopped=true;StopRuntime();}
    std::string path;Notify notify;std::function<void()> openSettings;MaterialSelectionHandler materialSelection;
    std::function<void()> create;
    LocalSettingsFileStore localFiles;widget::PreferencesStore store;widget::LoadedPreferences loaded;widget::Preferences prefs;
    settings::IFileStore& lookFiles;std::string lookPath;PerformanceLook look;
    std::optional<performance::Snapshot> sample;bool sampleFailed=false,stopped=false,applying=false;std::wstring error;
    std::atomic<HWND> target{nullptr};std::atomic<bool> pending{false};
    NativeWidgetWindow window;PerformanceMonitor monitor;
};
PerformanceSession::PerformanceSession(HINSTANCE instance,std::string path,Notify notify,std::function<void()> settings,settings::IFileStore* files):
    impl_(std::make_unique<Impl>(instance,std::move(path),std::move(notify),std::move(settings),files)){}
PerformanceSession::~PerformanceSession()=default;
bool PerformanceSession::Restore(){return impl_->Restore();}
void PerformanceSession::SetMaterialSelectionHandler(MaterialSelectionHandler handler){impl_->materialSelection=std::move(handler);}
void PerformanceSession::SetCreateHandler(std::function<void()> handler){impl_->create=std::move(handler);}
void PerformanceSession::SetGlassScope(uint32_t scope){impl_->window.SetGlassScope(scope);}
std::optional<std::wstring> PerformanceSession::HandlePage(ui::PageCommand command){return impl_->HandlePage(command);}
std::wstring PerformanceSession::EditColor(HWND owner){return impl_->EditColor(owner);}
std::wstring PerformanceSession::State()const{return impl_->State();}
void PerformanceSession::Shutdown(){impl_->Shutdown();}
bool PerformanceSession::Running()const{return impl_->Running();}
HWND PerformanceSession::Handle()const{return impl_->window.Handle();}
const widget::Preferences& PerformanceSession::Snapshot()const{return impl_->prefs;}
std::optional<performance::Snapshot> PerformanceSession::Sample()const{return impl_->sample;}
}
