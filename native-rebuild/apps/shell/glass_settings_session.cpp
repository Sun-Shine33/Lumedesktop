#include "apps/shell/glass_settings_session.h"
#include "platform/windows/local_settings_file_store.h"
#include "platform/windows/material/glass_scope.h"
#include "platform/windows/material/studio-shape.h"
#include "platform/windows/material/widget_material_runtime.h"
#include "platform/windows/widget_ui/widget_corner.h"
#include "vendor/nlohmann/json.hpp"
#include <cmath>
#include <utility>

namespace lume::shell {
namespace {
using Json=nlohmann::json;
namespace glass_scope=platform::windows::glass_scope;
using platform::windows::AcrylicSettings;
using platform::windows::SetAcrylicSettings;

struct Field {
    const char* key;
    float LumeStudioSettings::*member;
};
// The page and the file use these names; blurEdge, a switch, is handled apart.
constexpr Field Fields[]={
    {"refThickness",&LumeStudioSettings::refThickness},{"refFactor",&LumeStudioSettings::refFactor},
    {"refDistance",&LumeStudioSettings::refDistance},{"refDispersion",&LumeStudioSettings::refDispersion},
    {"tintRed",&LumeStudioSettings::tintRed},{"tintGreen",&LumeStudioSettings::tintGreen},
    {"tintBlue",&LumeStudioSettings::tintBlue},{"tintAlpha",&LumeStudioSettings::tintAlpha},
    {"blurRadius",&LumeStudioSettings::blurRadius},
    {"glareAngle",&LumeStudioSettings::glareAngle},{"glareFactor",&LumeStudioSettings::glareFactor},
    {"glareRange",&LumeStudioSettings::glareRange},{"glareHardness",&LumeStudioSettings::glareHardness},
    {"glareConvergence",&LumeStudioSettings::glareConvergence},
    {"glareOppositeFactor",&LumeStudioSettings::glareOppositeFactor},
    {"fresnelFactor",&LumeStudioSettings::fresnelFactor},{"fresnelRange",&LumeStudioSettings::fresnelRange},
    {"fresnelHardness",&LumeStudioSettings::fresnelHardness},
    {"darkEdgeFactor",&LumeStudioSettings::darkEdgeFactor},{"darkEdgeWidth",&LumeStudioSettings::darkEdgeWidth},
    {"darkEdgeRange",&LumeStudioSettings::darkEdgeRange},{"darkEdgeFade",&LumeStudioSettings::darkEdgeFade},
    {"darkEdgeSoftness",&LumeStudioSettings::darkEdgeSoftness},
    {"darkEdgeLighting",&LumeStudioSettings::darkEdgeLighting},
    {"shadowFactor",&LumeStudioSettings::shadowFactor},{"shadowExpand",&LumeStudioSettings::shadowExpand},
    {"shadowX",&LumeStudioSettings::shadowX},{"shadowY",&LumeStudioSettings::shadowY},
    {"frostTint",&LumeStudioSettings::frostTint},{"frostBlur",&LumeStudioSettings::frostBlur},
    {"frostBrightness",&LumeStudioSettings::frostBrightness},
};
constexpr const char* BlurEdge="blurEdge";
constexpr const char* AcrylicColor="acrylicColor";
struct AcrylicField {
    const char* key;
    unsigned AcrylicSettings::*member;
};
constexpr AcrylicField AcrylicFields[]={
    {"acrylicOpacity",&AcrylicSettings::opacity},
    {"acrylicBlur",&AcrylicSettings::blur},
    {"acrylicGrain",&AcrylicSettings::grain},
};
// The widget's corner radius (DIP) is no glass value: it also shapes a solid
// panel, and the widget draws with it (widget_corner.h). It is stored here
// because it is per component and set from the same block of the page.
constexpr const char* CornerRadius="cornerRadius";
namespace widget_corner=platform::windows::widget_corner;
constexpr std::size_t FileLimit=512*1024; // Enough for all supported component slots.

// Three decimals: the finest control step, without float noise in the text.
double Rounded(float value) {return std::round(static_cast<double>(value)*1000.0)/1000.0;}

Json Encode(const LumeStudioSettings& settings,float corner) {
    Json result=Json::object();
    for(const auto& field:Fields)result[field.key]=Rounded(settings.*field.member);
    result[BlurEdge]=settings.blurEdge!=0;
    result[CornerRadius]=Rounded(corner);
    return result;
}
void EncodeAcrylic(Json& result,const AcrylicSettings& settings) {
    result[AcrylicColor]=settings.color;
    for(const auto& field:AcrylicFields)result[field.key]=settings.*field.member;
}
std::optional<unsigned> BoundedInteger(const Json& value,unsigned max) {
    if(!value.is_number())return {};
    const auto number=value.get<double>();
    if(!(number>=0&&number<=max&&std::trunc(number)==number))return {};
    return static_cast<unsigned>(number);
}
bool SetAcrylicValue(AcrylicSettings& settings,const std::string& key,const Json& value) {
    if(key==AcrylicColor) {
        if(const auto color=BoundedInteger(value,0xffffff)) {settings.color=*color;return true;}
        return false;
    }
    for(const auto& field:AcrylicFields)if(key==field.key) {
        if(const auto number=BoundedInteger(value,100)) {settings.*field.member=*number;return true;}
        return false;
    }
    return false;
}
std::optional<AcrylicSettings> DecodeAcrylic(const Json& entry) {
    if(!entry.is_object())return {};
    AcrylicSettings result;
    bool found=false;
    for(const auto& field:entry.items())found=SetAcrylicValue(result,field.key(),field.value())||found;
    if(found)return result;
    return {};
}
// The radius a component's entry holds, or nothing.
std::optional<float> DecodeCorner(const Json& value) {
    const auto found=value.is_object()?value.find(CornerRadius):value.end();
    if(!value.is_object()||found==value.end()||!found->is_number())return {};
    const float radius=found->get<float>();
    if(!(radius>=widget_corner::Minimum&&radius<=widget_corner::Maximum))return {};
    return radius;
}
// Unknown or mistyped entries keep the default, so an old or damaged file
// still loads what it can.
LumeStudioSettings Decode(const Json& value) {
    LumeStudioSettings settings=LumeStudioSettingsDefaults;
    if(!value.is_object())return settings;
    for(const auto& field:Fields) {
        const auto found=value.find(field.key);
        if(found!=value.end()&&found->is_number())settings.*field.member=found->get<float>();
    }
    const auto edge=value.find(BlurEdge);
    if(edge!=value.end()&&edge->is_boolean())settings.blurEdge=edge->get<bool>()?1u:0u;
    return lume_studio_shape::Sanitized(settings);
}
bool HasGlassSettings(const Json& entry) {
    if(!entry.is_object())return false;
    if(entry.contains(BlurEdge))return true;
    for(const auto& field:Fields)if(entry.contains(field.key))return true;
    return false;
}
bool SetValue(LumeStudioSettings& settings,const std::string& key,const Json& value) {
    if(key==BlurEdge) {
        if(!value.is_boolean())return false;
        settings.blurEdge=value.get<bool>()?1u:0u;return true;
    }
    if(!value.is_number())return false;
    for(const auto& field:Fields)if(key==field.key) {
        settings.*field.member=value.get<float>();settings=lume_studio_shape::Sanitized(settings);return true;
    }
    return false;
}
// The first widget of a kind is stored under the kind's key ("weather"), an
// added one under "<key>.<slot>" ("weather.2").
std::string KeyOf(uint32_t scope) {
    const auto kind=glass_scope::KindOf(scope),slot=glass_scope::SlotOf(scope);
    for(const auto& name:glass_scope::Names)if(name.scope==kind)
        return slot?std::string(name.key)+"."+std::to_string(slot):std::string(name.key);
    return {};
}
uint32_t ScopeOfKey(const std::string& key) {
    const auto dot=key.find('.');
    const auto kind=glass_scope::FromKey(std::string_view(key).substr(0,dot));
    if(kind==glass_scope::None||dot==std::string::npos)return kind;
    const auto limit=glass_scope::LimitOf(kind);
    uint32_t slot=0;
    for(std::size_t at=dot+1;at<key.size();++at) {
        if(key[at]<'0'||key[at]>'9'||slot>=limit)return glass_scope::None;
        slot=slot*10+static_cast<uint32_t>(key[at]-'0');
    }
    return dot+1<key.size()&&slot>0&&slot<limit?glass_scope::ForInstance(kind,slot):glass_scope::None;
}
}  // namespace

GlassSettingsSession::GlassSettingsSession(std::string path):path_(std::move(path)) {Restore();}

LumeStudioSettings GlassSettingsSession::Current(uint32_t scope) const {
    const auto found=settings_.find(scope);
    return found==settings_.end()?LumeStudioSettingsDefaults:found->second;
}
AcrylicSettings GlassSettingsSession::Acrylic(uint32_t scope) const {
    const auto found=acrylic_.find(scope);
    return found==acrylic_.end()?AcrylicSettings{}:found->second;
}

float GlassSettingsSession::Corner(uint32_t scope) const {
    const auto found=corners_.find(scope);
    return found==corners_.end()?widget_corner::Default:found->second;
}

void GlassSettingsSession::Apply(uint32_t scope) const {
    const auto found=settings_.find(scope);
    platform::windows::WidgetMaterialRuntime::SetStudioSettings(scope,found==settings_.end()?nullptr:&found->second);
    const auto corner=corners_.find(scope);
    widget_corner::Set(scope,corner==corners_.end()?nullptr:&corner->second);
}

void GlassSettingsSession::ApplyAcrylic(uint32_t scope) const {
    const auto found=acrylic_.find(scope);
    SetAcrylicSettings(scope,found==acrylic_.end()?nullptr:&found->second);
}

void GlassSettingsSession::Restore() {
    auto previousAcrylic=std::move(acrylic_);
    acrylic_.clear();
    settings_.clear();corners_.clear();dirty_=false;
    std::string text;
    platform::windows::LocalSettingsFileStore files;
    if(!path_.empty()&&files.ReadBounded(path_,FileLimit,text)) {
        const auto document=Json::parse(text,nullptr,false);
        const auto components=document.is_object()?document.find("components"):document.end();
        if(document.is_object()&&components!=document.end()&&components->is_object())
            for(const auto& entry:components->items()) {
                const auto scope=ScopeOfKey(entry.key());
                if(scope==glass_scope::None)continue;
                if(HasGlassSettings(entry.value()))settings_[scope]=Decode(entry.value());
                if(const auto corner=DecodeCorner(entry.value()))corners_[scope]=*corner;
                if(const auto acrylic=DecodeAcrylic(entry.value()))acrylic_[scope]=*acrylic;
            }
    }
    for(const auto& name:glass_scope::Names)Apply(name.scope);
    for(const auto& entry:settings_)Apply(entry.first);
    for(const auto& entry:corners_)Apply(entry.first);
    for(const auto& entry:previousAcrylic)if(!acrylic_.count(entry.first))ApplyAcrylic(entry.first);
    for(const auto& entry:acrylic_)ApplyAcrylic(entry.first);
}

void GlassSettingsSession::ResetScope(uint32_t scope) {
    ResetScope(scope,ResetTarget::All);
}

void GlassSettingsSession::ResetScope(uint32_t scope, ResetTarget target) {
    if(scope==glass_scope::None)return;
    if(target!=ResetTarget::Acrylic) {
        if(settings_.erase(scope))dirty_=true;
        if(corners_.erase(scope))dirty_=true;
        Apply(scope);
    }
    if(target!=ResetTarget::Glass&&acrylic_.erase(scope)) {
        dirty_=true;
        ApplyAcrylic(scope);
    }
}

void GlassSettingsSession::CopyScope(uint32_t from,uint32_t to) {
    if(from==glass_scope::None||to==glass_scope::None||from==to)return;
    if(const auto found=settings_.find(from);found!=settings_.end())settings_[to]=found->second;else settings_.erase(to);
    if(const auto found=corners_.find(from);found!=corners_.end())corners_[to]=found->second;else corners_.erase(to);
    if(const auto found=acrylic_.find(from);found!=acrylic_.end())acrylic_[to]=found->second;else acrylic_.erase(to);
    dirty_=true;
    Apply(to);
    ApplyAcrylic(to);
}

bool GlassSettingsSession::Reset(std::string_view component) {
    return Reset(component,ResetTarget::All);
}

bool GlassSettingsSession::Reset(std::string_view component, ResetTarget target) {
    const auto scope=Shown(glass_scope::FromKey(component));
    if(scope==glass_scope::None)return false;
    ResetScope(scope,target);
    return true;
}

bool GlassSettingsSession::Flush() {
    if(!dirty_)return !saveFailed_;
    if(path_.empty()){dirty_=false;return true;}
    Json components=Json::object();
    std::map<uint32_t,bool> stored;
    for(const auto& entry:settings_)stored[entry.first]=true;
    for(const auto& entry:corners_)stored[entry.first]=true;
    for(const auto& entry:acrylic_)stored[entry.first]=true;
    for(const auto& item:stored) {
        const auto scope=item.first;const auto key=KeyOf(scope);
        if(key.empty())continue;
        const auto found=settings_.find(scope);
        const auto corner=corners_.find(scope);
        auto entry=found==settings_.end()?Json::object():Encode(found->second,0);
        if(corner==corners_.end())entry.erase(CornerRadius);else entry[CornerRadius]=Rounded(corner->second);
        if(const auto acrylic=acrylic_.find(scope);acrylic!=acrylic_.end())EncodeAcrylic(entry,acrylic->second);
        components[key]=std::move(entry);
    }
    const Json document{{"version",1},{"components",std::move(components)}};
    // Written beside the target and renamed over it: a failed write leaves the
    // old settings intact.
    platform::windows::LocalSettingsFileStore files;
    const auto pending=path_+".tmp";
    saveFailed_=!(files.Write(pending,document.dump(2))&&files.Rename(pending,path_));
    if(saveFailed_)files.Remove(pending);else dirty_=false;
    return !saveFailed_;
}

std::wstring GlassSettingsSession::State() const {
    Json components=Json::object();
    // Each component as the widget its settings page shows.
    for(const auto& name:glass_scope::Names) {
        const auto scope=Shown(name.scope);
        auto entry=Encode(Current(scope),Corner(scope));
        EncodeAcrylic(entry,Acrylic(scope));
        components[std::string(name.key)]=std::move(entry);
    }
    const Json state{{"version",1},{"type","glass-settings-state"},{"components",std::move(components)},
        {"saved",!saveFailed_}};
    const auto encoded=state.dump(-1,' ',true);
    return {encoded.begin(),encoded.end()};
}

std::optional<std::wstring> GlassSettingsSession::Handle(std::wstring_view raw) {
    if(raw.size()>512||raw.find(L"glass-settings")==std::wstring_view::npos)return {};
    const auto message=Json::parse(raw,nullptr,false);
    if(!message.is_object()||!message.contains("scope")||message["scope"]!="glass-settings")return {};
    // From here on the message is ours: anything malformed is answered with the
    // real state, so the page puts its controls back.
    const auto text=[&](const char* key){
        const auto found=message.find(key);
        return found!=message.end()&&found->is_string()?found->get<std::string>():std::string{};
    };
    const auto version=message.find("version");
    if(version==message.end()||!version->is_number_integer()||*version!=1)return State();
    const auto action=text("action");
    if(action=="reset") {
        const auto target=text("target");
        if(message.contains("target")&&target!="glass"&&target!="acrylic")return State();
        Reset(text("component"),target=="acrylic"?ResetTarget::Acrylic:target=="glass"?ResetTarget::Glass:ResetTarget::All);
        Flush();
        return State();
    }
    if(action=="set") {
        const auto scope=Shown(glass_scope::FromKey(text("component")));
        const auto value=message.find("value");
        const auto last=message.find("final");
        const bool settled=last==message.end()||!last->is_boolean()||last->get<bool>();
        if(scope==glass_scope::None||value==message.end())return State();
        const auto key=text("key");
        auto acrylic=Acrylic(scope);
        if(SetAcrylicValue(acrylic,key,*value)) {
            acrylic_[scope]=acrylic;
            dirty_=true;
            ApplyAcrylic(scope);
        } else if(key==CornerRadius) {
            if(!value->is_number()||!(value->get<float>()>=widget_corner::Minimum&&value->get<float>()<=widget_corner::Maximum))return State();
            corners_[scope]=value->get<float>();
            dirty_=true;
            Apply(scope);
        } else {
            auto next=Current(scope);
            if(!SetValue(next,key,*value))return State();
            settings_[scope]=next;
            dirty_=true;
            Apply(scope);
        }
        if(!settled)return {};  // Still dragging: the engine follows, the file and the page wait.
        Flush();
    }
    return State();
}

}  // namespace lume::shell
