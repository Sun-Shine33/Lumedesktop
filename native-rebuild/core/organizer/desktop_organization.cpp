#include "core/organizer/desktop_organization.h"
#include <algorithm>
#include <map>
#include <set>
namespace lume::organizer {
namespace {
constexpr const char* ApplicationsId="d0c00000-0000-4000-8000-000000000001";
constexpr const char* FilesId="d0c00000-0000-4000-8000-000000000002";
Collection* Role(State& state,DesktopRole role){
    for(auto& collection:state.collections)if(collection.desktopRole==role)return &collection;
    return nullptr;
}
}
State DesktopDefaults(){
    auto state=Defaults();auto& desktop=state.collections.front();
    desktop.title=u8"桌面";desktop.desktopRole=DesktopRole::Applications;
    desktop.bounds=Bounds{0,0,260,680};
    Collection files;files.id=FilesId;files.title=u8"文件";files.desktopRole=DesktopRole::Files;
    files.parent=DefaultCollectionId;state.collections.push_back(std::move(files));
    Collection fresh;fresh.id=NewEntriesDefaultCollectionId;fresh.title=NewEntriesTitle;
    fresh.parent=DefaultCollectionId;state.collections.push_back(std::move(fresh));
    state.newEntries.collection=NewEntriesDefaultCollectionId;
    state.newEntries.defaultTabsMerged=true;
    SyncGroups(state);
    return state;
}
bool EnsureDesktopCollections(State& state){
    bool changed=false,desktopRolesChanged=false;
    for(const auto role:{DesktopRole::Applications,DesktopRole::Files}){
        if(Role(state,role))continue;
        if(role==DesktopRole::Applications?state.applicationsRetired:state.filesRetired)continue;
        const auto title=role==DesktopRole::Applications?u8"桌面":u8"文件";
        auto found=std::find_if(state.collections.begin(),state.collections.end(),[&](const auto& collection){
            return collection.desktopRole==DesktopRole::None&&(collection.title==title||
                (role==DesktopRole::Applications&&collection.id==DefaultCollectionId&&collection.title==u8"桌面收纳"));
        });
        if(found==state.collections.end()){
            if(state.collections.size()>=MaxCollections)continue;
            std::string id=role==DesktopRole::Applications?ApplicationsId:FilesId;
            if(Find(state,id))continue;
            Collection next;next.id=id;next.title=title;state.collections.push_back(std::move(next));
            found=state.collections.end()-1;
        }
        found->desktopRole=role;
        if(role==DesktopRole::Applications&&found->title==u8"桌面收纳")found->title=title;
        changed=true;desktopRolesChanged=true;
    }
    if(desktopRolesChanged){
        const auto* desktop=Role(state,DesktopRole::Applications);const auto* files=Role(state,DesktopRole::Files);
        if(desktop&&files){
            const std::string desktopId=desktop->id,filesId=files->id;
            const auto* desktopHost=Host(state,desktopId);const auto* filesHost=Host(state,filesId);
            if(desktopHost&&filesHost&&desktopHost!=filesHost){
                const std::string hostId=desktopHost->id;
                MergeGroup(state,filesHost->id,hostId);ActivateTab(state,hostId,desktopId);
                changed=true;
            }
        }
    }
    auto& fresh=state.newEntries;
    if(fresh.collection.empty()){
        auto* inbox=Find(state,NewEntriesDefaultCollectionId);
        if(!inbox&&state.collections.size()<MaxCollections){
            Collection collection;collection.id=NewEntriesDefaultCollectionId;collection.title=NewEntriesTitle;
            if(const auto* desktop=Role(state,DesktopRole::Applications))
                if(const auto* host=Host(state,desktop->id))collection.parent=host->id;
            state.collections.push_back(std::move(collection));
            inbox=&state.collections.back();SyncGroups(state);changed=true;
        }
        if(inbox){fresh.collection=inbox->id;changed=true;}
    }
    if(!fresh.replacementCollection&&fresh.collection!=NewEntriesDefaultCollectionId&&
        !Find(state,fresh.collection)&&!Find(state,NewEntriesDefaultCollectionId)&&state.collections.size()<MaxCollections){
        Collection collection;collection.id=NewEntriesDefaultCollectionId;collection.title=NewEntriesTitle;
        if(const auto* desktop=Role(state,DesktopRole::Applications))
            if(const auto* host=Host(state,desktop->id))collection.parent=host->id;
        state.collections.push_back(std::move(collection));
        fresh.collection=NewEntriesDefaultCollectionId;SyncGroups(state);changed=true;
    }
    if(!fresh.defaultTabsMerged){
        const auto* desktop=Role(state,DesktopRole::Applications);
        const auto* files=Role(state,DesktopRole::Files);
        const auto* desktopHost=desktop?Host(state,desktop->id):nullptr;
        const auto* filesHost=files?Host(state,files->id):nullptr;
        if(desktopHost&&filesHost&&desktopHost->id!=filesHost->id){
            const auto targetId=desktopHost->id,sourceId=filesHost->id;
            const auto* active=ActiveTab(state,targetId);
            const std::string activeId=active?active->id:targetId;
            if(files->parent==sourceId||std::any_of(state.collections.begin(),state.collections.end(),[&](const auto& value){
                return value.parent==sourceId;
            })){
                const auto bounds=filesHost->bounds.value_or(Bounds{0,0,420,392});
                DetachTab(state,files->id,bounds);
            }
            const auto* isolatedHost=Host(state,files->id);
            if(isolatedHost&&isolatedHost->id!=targetId){
                MergeGroup(state,isolatedHost->id,targetId);
                ActivateTab(state,targetId,activeId);
            }
            changed=true;
        }
        if(!fresh.collection.empty()){
            const auto* inbox=Find(state,fresh.collection);
            desktop=Role(state,DesktopRole::Applications);
            const auto* inboxHost=inbox?Host(state,inbox->id):nullptr;
            desktopHost=desktop?Host(state,desktop->id):nullptr;
            if(inboxHost&&desktopHost&&inboxHost->id!=desktopHost->id){
                const auto sourceId=inboxHost->id,targetId=desktopHost->id;
                const auto* active=ActiveTab(state,targetId);
                const std::string activeId=active?active->id:targetId;
                if(inbox->parent==sourceId||std::any_of(state.collections.begin(),state.collections.end(),[&](const auto& value){
                    return value.parent==sourceId;
                })){
                    const auto bounds=inboxHost->bounds.value_or(Bounds{0,0,420,392});
                    DetachTab(state,inbox->id,bounds);
                }
                const auto* isolatedHost=Host(state,inbox->id);
                if(!isolatedHost||isolatedHost->id!=targetId){
                    MergeGroup(state,isolatedHost?isolatedHost->id:sourceId,targetId);
                    ActivateTab(state,targetId,activeId);
                }
                changed=true;
            }
        }
        fresh.defaultTabsMerged=true;changed=true;
    }
    return changed;
}
bool RestoreDesktopCollections(State& state){
    const bool retired=state.applicationsRetired||state.filesRetired;
    state.applicationsRetired=state.filesRetired=false;
    return EnsureDesktopCollections(state)||retired;
}
DesktopSync SyncDesktop(State& state,const DesktopSnapshot& source,const TextKey& key,const std::string& newCollectionId){
    DesktopSync result;if(!source.complete||!key)return result;
    auto next=state;result.changed=EnsureDesktopCollections(next);
    auto* applications=Role(next,DesktopRole::Applications);auto* files=Role(next,DesktopRole::Files);
    auto& fresh=next.newEntries;
    if(!applications&&!files&&!fresh.enabled){
        // Both desktop tabs were deleted by the user: nothing is collected.
        if(result.changed&&Valid(next,key))state=std::move(next);else result.changed=false;
        return result;
    }
    std::map<std::string,const DesktopEntry*> live;
    for(const auto& entry:source.entries){
        const auto normalized=NormalizeLocalPath(entry.item.path);
        if(!normalized||*normalized!=entry.item.path||!ValidId(entry.item.id))continue;
        live.emplace(key(entry.item.path),&entry);
    }
    // Entries the user took out stay out. A dismissal ends only when the user
    // puts the entry back into a collection: an entry missing from one desktop
    // scan (a shortcut an update rewrites, a briefly unavailable folder) must
    // not return on the next. Older dismissals are never evicted by item count.
    // Present: in any collection, so an entry the user moved to a custom tab
    // is not added to the desktop tabs a second time.
    std::set<std::string> present,dismissed;
    for(const auto& collection:next.collections)
        for(const auto& item:collection.items)present.insert(key(item.path));
    std::vector<Collection*> roles;for(auto* collection:{applications,files})if(collection)roles.push_back(collection);
    for(auto* collection:roles){
        std::vector<std::string> keep;
        for(auto& path:collection->dismissed){
            const auto identity=key(path);
            if(present.count(identity)||!dismissed.insert(identity).second){result.changed=true;continue;}
            keep.push_back(std::move(path));
        }
        collection->dismissed=std::move(keep);
    }
    for(const auto& identity:dismissed)live.erase(identity);
    // New entries (State::newEntries). The first scan with the switch on is
    // the starting point; later ones put what is new into its own collection.
    const bool collecting=fresh.enabled&&fresh.seeded;
    if(fresh.enabled){
        // An ignored entry that left the desktop, or was put into a collection
        // by the user, is no longer remembered.
        std::vector<std::string> keep;
        for(auto& path:fresh.ignored){
            const auto identity=key(path);
            if(!live.count(identity)||present.count(identity)){result.changed=true;continue;}
            live.erase(identity);keep.push_back(std::move(path));
        }
        fresh.ignored=std::move(keep);
    }else if(fresh.seeded||!fresh.ignored.empty()){
        fresh.seeded=false;fresh.ignored.clear();result.changed=true;
    }
    Collection* inbox=nullptr;
    if(fresh.enabled&&!fresh.collection.empty()){
        inbox=Find(next,fresh.collection);
        if(inbox&&inbox->desktopRole!=DesktopRole::None)inbox=nullptr;
        if(inbox&&!fresh.replacementCollection&&inbox->title!=NewEntriesTitle)inbox=nullptr;
        if(inbox){
            // An automatic reference whose desktop entry is gone goes with it.
            const auto before=inbox->items.size();
            inbox->items.erase(std::remove_if(inbox->items.begin(),inbox->items.end(),[&](const Item& item){
                return item.desktop&&!live.count(key(item.path));}),inbox->items.end());
            if(inbox->items.size()!=before)result.changed=true;
        }
    }
    // Entries already shown in a custom collection stay there only.
    std::set<std::string> custom;
    for(const auto& collection:next.collections)if(collection.desktopRole==DesktopRole::None)
        for(const auto& item:collection.items)custom.insert(key(item.path));
    std::vector<DesktopEntry> moving;
    std::set<std::string> movingKeys;
    std::set<std::string> retained;
    for(auto* collection:roles){
        const auto role=collection->desktopRole;
        std::vector<Item> keep;
        for(auto item:collection->items){
            const auto identity=key(item.path);const auto found=live.find(identity);
            if(found==live.end()){
                if(item.desktop){result.changed=true;continue;}
                keep.push_back(std::move(item));continue;
            }
            const auto& entry=*found->second;
            const auto expected=entry.application?DesktopRole::Applications:DesktopRole::Files;
            if(!item.desktop){item.desktop=true;result.changed=true;}
            const auto name=DisplayName(entry.item.path,entry.item.kind);
            if(item.kind!=entry.item.kind||item.name!=name){item.kind=entry.item.kind;item.name=name;result.changed=true;}
            // The proper tab was deleted by the user: leave the entry where it is.
            if(role!=expected&&(expected==DesktopRole::Applications?applications:files)){
                movingKeys.insert(identity);moving.push_back({std::move(item),entry.application});result.changed=true;}
            else{retained.insert(identity);keep.push_back(std::move(item));}
        }
        collection->items=std::move(keep);
    }
    std::vector<DesktopEntry> arrived;
    for(const auto& [identity,entry]:live)if(!retained.count(identity)&&!custom.count(identity)&&movingKeys.insert(identity).second){
        if(collecting)arrived.push_back(*entry);
        else if(fresh.enabled&&!(entry->application?applications:files)){
            // Starting point, and its desktop tab was deleted: it stays out.
            fresh.ignored.push_back(entry->item.path);result.changed=true;
        }
        else moving.push_back(*entry);
    }
    if(fresh.enabled&&!fresh.seeded){fresh.seeded=true;result.changed=true;}
    if(!arrived.empty()){
        if(!inbox){
            if(next.collections.size()>=MaxCollections||!ValidId(newCollectionId)||Find(next,newCollectionId))result.limited=true;
            else{
                Collection collection;collection.id=newCollectionId;collection.title=NewEntriesFallbackTitle;
                collection.bounds=Bounds{0,0,NewCollectionDefaultWidth,NewCollectionDefaultHeight};
                if(const auto* desktop=Role(next,DesktopRole::Applications))
                    if(const auto* host=Host(next,desktop->id))collection.parent=host->id;
                next.collections.push_back(std::move(collection));
                // The vector may have moved.
                applications=Role(next,DesktopRole::Applications);files=Role(next,DesktopRole::Files);
                inbox=&next.collections.back();next.newEntries.collection=newCollectionId;next.newEntries.replacementCollection=true;
                SyncGroups(next);
            }
        }
        if(inbox){
            // A collection the user closed opens again for what is new.
            inbox->enabled=true;
            if(!inbox->parent.empty())if(auto* host=Find(next,inbox->parent);host&&host->id!=DefaultCollectionId)host->enabled=true;
        }
        if(inbox)for(auto& entry:arrived){
            entry.item.desktop=true;entry.item.name=DisplayName(entry.item.path,entry.item.kind);
            inbox->items.push_back(std::move(entry.item));result.changed=true;
        }
    }
    for(auto& entry:moving){
        auto* target=entry.application?applications:files;const auto identity=key(entry.item.path);
        if(!target)continue;  // That desktop tab was deleted by the user.
        if(!retained.insert(identity).second)continue;
        entry.item.desktop=true;entry.item.name=DisplayName(entry.item.path,entry.item.kind);
        target->items.push_back(std::move(entry.item));result.changed=true;
    }
    if(result.changed&&Valid(next,key))state=std::move(next);
    else if(result.changed)result.changed=false;
    return result;
}
}
