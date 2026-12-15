#pragma once
#include "platform/windows/organizer/dock_shell_menu.h"
#include "platform/windows/widget_ui/widget_canvas.h"
#include <windows.h>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace lume::platform::windows {
// Opens Shell targets outside LumeShell so broken third-party shell
// extensions cannot be loaded into the main process.
bool OpenOrganizerTarget(const std::wstring&);
// Uses desktop Shell automation for ordinary local applications, with the
// isolated Shell host for other targets. True means the request was accepted.
bool OpenDesktopApplication(const std::wstring&);
// Prestarts the isolated STA used by organizer context menus.
void WarmOrganizerShellContextMenuHost();
void StopOrganizerShellContextMenuHost();
// Runs the Windows Shell context menu outside LumeShell so third-party
// context-menu extensions cannot block or crash the application.
bool ShowOrganizerShellContextMenu(HWND owner,POINT screenPoint,const std::vector<std::wstring>& paths);
// Posts DockShellMenuResultMessage to reply with the request token and selected action.
bool ShowDockShellContextMenu(HWND owner,POINT screenPoint,const std::wstring& path,
                             DockShellMenuOptions options,HWND reply,UINT_PTR token);

// A finite extraction batch owns one helper. A blocked third-party Shell
// extension can only block that disposable process, never the application.
class OrganizerIconExtractor final {
public:
    explicit OrganizerIconExtractor(std::wstring executable={},unsigned timeoutMs=2500);
    ~OrganizerIconExtractor();
    OrganizerIconExtractor(const OrganizerIconExtractor&)=delete;
    OrganizerIconExtractor& operator=(const OrganizerIconExtractor&)=delete;
    std::shared_ptr<const WidgetBitmap> Read(const std::wstring&,const std::atomic_bool&,unsigned pixelSize=64);
    // False retains observable cleanup ownership; it never means "released".
    bool Stop();
    unsigned ProcessId()const;
    static unsigned ActiveHosts();
    static unsigned PendingCleanup();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
