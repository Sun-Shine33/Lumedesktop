#pragma once
#include <cstdint>
#include <string_view>

// Each component owns one set of liquid glass settings (LumeStudioSettings):
// its windows attach with the component's number as
// LumeMaterialParameters::studioScope, and the settings page addresses the same
// set by its key. Numbers and keys are stored in glass-settings.json: add new
// ones at the end and never reuse one.
namespace lume::platform::windows::glass_scope {
inline constexpr uint32_t None=0;          // The defaults; nothing can change them.
inline constexpr uint32_t Dock=1;          // Also the launchpad and the control centre it opens.
inline constexpr uint32_t DynamicIsland=2;
inline constexpr uint32_t Calendar=3;      // Also its popups.
inline constexpr uint32_t Notes=4;
inline constexpr uint32_t Organizer=5;
inline constexpr uint32_t Radial=6;
inline constexpr uint32_t Music=7;
inline constexpr uint32_t Weather=8;
inline constexpr uint32_t Almanac=9;
inline constexpr uint32_t Performance=10;
inline constexpr uint32_t TodayTodo=11;
inline constexpr uint32_t Clock=12;         // The time widget, every style.
inline constexpr uint32_t Pomodoro=13;      // The tomato timer.
inline constexpr uint32_t Countdown=14;     // The countdown to a day.
inline constexpr uint32_t Moments=15;       // 时光: photos and videos.
// A widget added with 新建 has a scope of its own, derived from its kind's:
// slot 0 is the kind's first widget and keeps the number above.
inline constexpr uint32_t InstanceBase=32,InstancesPerKind=16;
// The to-do widget predates the shared instance container and has 32 slots.
// Preserve every existing scope number in the lower range.
inline constexpr uint32_t TodayTodoExtraBase=288;
constexpr uint32_t LimitOf(uint32_t kind) { return kind==TodayTodo?32u:InstancesPerKind; }
constexpr uint32_t ForInstance(uint32_t kind,uint32_t slot) {
    if(slot==0||slot>=LimitOf(kind))return kind;
    if(kind==TodayTodo&&slot>=InstancesPerKind)return TodayTodoExtraBase+slot-InstancesPerKind;
    return InstanceBase+kind*InstancesPerKind+slot;
}
constexpr bool IsTodayTodoExtra(uint32_t scope) {
    return scope>=TodayTodoExtraBase&&scope<TodayTodoExtraBase+InstancesPerKind;
}
constexpr uint32_t KindOf(uint32_t scope) {
    return scope<InstanceBase?scope:IsTodayTodoExtra(scope)?TodayTodo:(scope-InstanceBase)/InstancesPerKind;
}
constexpr uint32_t SlotOf(uint32_t scope) {
    return scope<InstanceBase?0:IsTodayTodoExtra(scope)?scope-TodayTodoExtraBase+InstancesPerKind:
        (scope-InstanceBase)%InstancesPerKind;
}
struct Name { uint32_t scope; std::string_view key; };
inline constexpr Name Names[]={
    {Dock,"dock"},{DynamicIsland,"dynamicIsland"},{Calendar,"calendar"},{Notes,"notes"},
    {Organizer,"organizer"},{Radial,"radial"},{Music,"music"},{Weather,"weather"},
    {Almanac,"almanac"},{Performance,"performance"},{TodayTodo,"todayTodo"},{Clock,"clock"},
    {Pomodoro,"pomodoro"},{Countdown,"countdown"},{Moments,"moments"},
};
constexpr uint32_t FromKey(std::string_view key) {
    for(const auto& name:Names)if(name.key==key)return name.scope;
    return None;
}
}
