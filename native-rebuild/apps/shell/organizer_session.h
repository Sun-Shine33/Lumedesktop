#pragma once
#include "apps/shell/material_selection_request.h"
#include "core/organizer/organizer_store.h"
#include "core/organizer/desktop_organization.h"
#include "core/ui/page_bridge.h"
#include <windows.h>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>
namespace lume::platform::windows { struct OrganizerLayout; }
namespace lume::shell {
namespace detail {
// Internal resource planning: visible icons first, nearby prefetch within the
// existing cache budget. Collection capacity is independent of this window.
std::vector<std::wstring> OrganizerIconPathsForViewport(const organizer::Collection&,
    const platform::windows::OrganizerLayout&);
}
class OrganizerSession final {
public:
    using Notify=std::function<void(const std::wstring&,bool)>;
    using OpenTarget=std::function<bool(HWND,const std::wstring&)>;
    // Drags files out to other programs; true when they were released over the
    // Windows desktop, which takes the icons back out of the organizer.
    using DragTargets=std::function<bool(HWND,const std::vector<std::wstring>&)>;
    using ShellContextMenu=std::function<bool(HWND,POINT,const std::vector<std::wstring>&)>;
    OrganizerSession(HINSTANCE,std::string,Notify,std::function<void()> settings,
        settings::IFileStore* files=nullptr,OpenTarget open={},DragTargets drag={},bool automaticDesktop=false,
        std::vector<std::wstring> desktopRoots={},ShellContextMenu shellContextMenu={});
    ~OrganizerSession();
    bool Restore();
    void SetMaterialSelectionHandler(MaterialSelectionHandler);
    // Every organizer window has its own glass settings and corner radius.
    // inherit: a window that just got a scope of its own starts with a copy
    // of the organizer's first set. changed: the settings page now shows
    // another window.
    void SetGlassHandlers(std::function<void(uint32_t scope)> inherit,std::function<void()> changed);
    // The glass scope of the window the settings page shows.
    uint32_t SelectedGlassScope()const;
    std::optional<std::wstring> HandlePage(ui::PageCommand);
    std::optional<std::wstring> RenameFromPage(const ui::OrganizerRenamePageCommand&);
    std::wstring State()const;
    void Shutdown();
    bool Running()const;
    HWND Handle()const;
    HWND Handle(std::string_view collectionId)const;
    bool AddPaths(const std::vector<std::string>&);
    bool AddPaths(std::string_view collectionId,const std::vector<std::string>&);
    const organizer::State& Snapshot()const;
    // UI-thread snapshot port, also used by deterministic desktop fixtures.
    void SynchronizeDesktop(organizer::DesktopSnapshot);
    // Verification: runs the end-of-move-loop merge for collectionId's window
    // at the current cursor position, as releasing a dragged header does.
    bool MergeAtCursorForTest(std::string_view collectionId);
    // Verification: decides whether a screen point counts as the Windows desktop.
    void SetDesktopProbeForTest(std::function<bool(POINT)>);
    // Verification: feed the same client-pixel hover event as the OLE adapter.
    void DropHoverForTest(std::string_view collectionId,POINT client,bool active);
private:
    struct Impl;std::unique_ptr<Impl> impl_;
};
}
