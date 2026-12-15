#include "core/dock/dock_model.h"
#include "core/ui/page_bridge.h"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <iostream>

using namespace lume::dock;
namespace {
int failures = 0;
void Check(bool ok, const char* text) { if (!ok) { std::cerr << "FAIL: " << text << '\n'; ++failures; } }
std::string Lower(std::string_view text) {
    std::string result(text);
    std::transform(result.begin(), result.end(), result.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return result;
}
const TextKey key = [](std::string_view text) { return Lower(text); };
}  // namespace
int main() {
    {
        Preferences prefs, restored;
        std::string encoded;
        prefs.screen = 2;
        prefs.screenIdentity = "4361041199930947808";
        Check(Encode(prefs, encoded) && Decode(encoded, restored, key) && restored.screenIdentity == prefs.screenIdentity,
              "physical monitor identity round-trips without numeric conversion");
        const std::string prefix = R"({"version":1,"enabled":true,"frosted":false,"pinned":[],"added":[],"screen":2,"screenIdentity":)";
        for (const auto& bad : std::vector<std::string>{"42", R"("a\u0000b")", "\"" + std::string(1025, 'a') + "\""})
            Check(!Decode(prefix + bad + "}", restored, key), "invalid monitor identity rejected");
        prefs.screen = 0;
        Check(!Valid(prefs, key) && !Encode(prefs, encoded), "all screens cannot carry a single panel identity");
    }
    Check(Preferences{}.reflectionTransparency == 50, "Dock reflection defaults to half opacity");
    Preferences defaultReflection, savedReflection;
    Check(Decode(R"({"version":1,"enabled":false,"frosted":false,"pinned":[],"added":[]})",
                 defaultReflection, key) && defaultReflection.reflectionTransparency == 50,
          "missing reflection transparency uses the new default");
    Check(Decode(R"({"version":1,"enabled":false,"frosted":false,"pinned":[],"added":[],"reflectionTransparency":18})",
                 savedReflection, key) && savedReflection.reflectionTransparency == 18,
          "explicitly saved reflection transparency remains unchanged");
    // Launchpad merge, de-duplication, ordering and "added" marking.
    const auto items = LaunchpadItems({"C:\\Users\\a\\Desktop\\Zed.lnk", "C:\\Users\\a\\Desktop\\notes.txt",
                                       "C:\\Users\\a\\Desktop\\Apps"},
                                      {"D:\\Tools\\calc.exe", "c:\\users\\a\\desktop\\NOTES.TXT"}, {}, key, key);
    Check(items.size() == 4, "duplicate added/desktop path appears once");
    Check(items[0].name == "Apps" && items[1].name == "calc.exe" && items[2].name == "notes.txt" && items[3].name == "Zed",
          "items are sorted by case-insensitive name; shortcuts drop .lnk");
    Check(items[2].added && items[1].added && !items[0].added, "user-added items are marked even when also on the desktop");

    // Removing from the launchpad: added items leave `added`, desktop items are
    // hidden (the file stays); adding the path again shows it once more.
    {
        const std::vector<std::string> desktop{"C:\\D\\a.txt", "C:\\D\\b.txt"};
        Preferences removal;
        removal.added = {"C:\\E\\tool.exe", "C:\\D\\b.txt"};
        removal.order = {"C:\\D\\a.txt", "C:\\D\\b.txt"};
        Check(RemoveFromLaunchpad(removal, "C:\\D\\a.txt", desktop, key) == Change::Changed &&
              removal.removed == std::vector<std::string>{"C:\\D\\a.txt"} &&
              removal.order == std::vector<std::string>{"C:\\D\\b.txt"}, "desktop item is hidden from the launchpad");
        Check(RemoveFromLaunchpad(removal, "C:\\E\\tool.exe", desktop, key) == Change::Changed &&
              removal.added == std::vector<std::string>{"C:\\D\\b.txt"} && removal.removed.size() == 1,
              "added-only item leaves the added list");
        Check(RemoveFromLaunchpad(removal, "C:\\D\\b.txt", desktop, key) == Change::Changed &&
              removal.added.empty() && removal.removed.size() == 2, "added desktop item is both unlisted and hidden");
        Check(RemoveFromLaunchpad(removal, "C:\\D\\b.txt", desktop, key) == Change::Unchanged, "removing twice is unchanged");
        Check(LaunchpadItems(desktop, removal.added, removal.order, key, key, {}, removal.removed).empty(),
              "removed desktop items are not listed");
        removal.launchpadMaximized = true;
        std::string encodedRemoval;
        Preferences decodedRemoval;
        Check(Valid(removal, key) && Encode(removal, encodedRemoval) && Decode(encodedRemoval, decodedRemoval, key) &&
              decodedRemoval.removed == removal.removed && decodedRemoval.launchpadMaximized,
              "removed paths and maximized launchpad round-trip");
        Check(Add(removal, {"C:\\D\\a.txt"}, key) == Change::Changed &&
              removal.removed == std::vector<std::string>{"C:\\D\\b.txt"} &&
              LaunchpadItems(desktop, removal.added, removal.order, key, key, {}, removal.removed).size() == 1,
              "adding a removed path shows it again");
    }

    // A saved arrangement comes first; unlisted items follow by name.
    const auto arranged = LaunchpadItems({"C:\\D\\b.txt", "C:\\D\\a.txt", "C:\\D\\c.txt"}, {},
                                         {"c:\\d\\C.TXT", "C:\\D\\gone.txt", "C:\\D\\b.txt"}, key, key);
    Check(arranged.size() == 3 && arranged[0].name == "c.txt" && arranged[1].name == "b.txt" && arranged[2].name == "a.txt",
          "arrangement order, stale entries ignored");
    const auto moved = Moved(arranged, 0, 2);
    Check(moved.size() == 3 && moved[0] == "C:\\D\\b.txt" && moved[2] == "C:\\D\\c.txt", "moved arrangement");
    // Search terms all must match.
    Check(Filter(items, "  ", key).size() == 4, "blank query keeps everything");
    Check(Filter(items, "ZE", key).size() == 1 && Filter(items, "ZE", key)[0].name == "Zed", "case-insensitive term");
    Check(Filter(items, "no txt", key).size() == 1 && Filter(items, "no exe", key).empty(), "every term must occur");

    // Launchpad collections hide their members from the flat grid, expose one
    // tile, and return the members when the collection is removed.
    Preferences folders;
    Check(CreateCollection(folders, "c1", "项目") == Change::Changed, "create launchpad collection");
    Check(AddToCollection(folders, "c1", {"C:\\D\\a.txt", "C:\\D\\b.txt"}, key) == Change::Changed,
          "add paths to launchpad collection");
    const auto collected = LaunchpadItems({"C:\\D\\a.txt", "C:\\D\\c.txt"}, folders.added, {}, key, key,
                                          folders.collections);
    Check(collected.size() == 2, "collection members are hidden from the flat grid");
    const auto tile = std::find_if(collected.begin(), collected.end(), [](const auto& item) { return item.collection; });
    Check(tile != collected.end() && tile->collectionId == "c1" && tile->name == "项目",
          "collection tile is exposed");
    Check(tile != collected.end() && tile->previewPaths == folders.collections[0].paths,
          "collection preview contains its members in saved order");
    Check(CollectionItems(folders.collections[0], key).size() == 2, "collection contents are readable");
    Check(RenameCollection(folders, "c1", "归档") == Change::Changed &&
          LaunchpadItems({}, {}, {}, key, key, folders.collections)[0].name == "归档", "rename collection");
    Check(ArrangeCollection(folders, "c1", {"C:\\D\\b.txt", "C:\\D\\a.txt"}, key) == Change::Changed &&
          CollectionItems(folders.collections[0], key)[0].path == "C:\\D\\b.txt", "collection arrangement");
    Check(LaunchpadItems({}, {}, {}, key, key, folders.collections)[0].previewPaths == folders.collections[0].paths,
          "collection preview follows member reorder");
    Check(RemoveFromCollection(folders, "c1", "C:\\D\\b.txt", key) == Change::Changed, "remove collection member");
    const auto ordered = LaunchpadItems({}, {}, {CollectionKey("c1")}, key, key, folders.collections);
    Check(!ordered.empty() && ordered.front().collection, "collection order key places the tile first");
    Preferences restoredPrefs;
    std::string folderText;
    Check(Encode(folders, folderText) && Decode(folderText, restoredPrefs, key) &&
          restoredPrefs.collections.size() == 1 && restoredPrefs.collections[0].title == "归档",
          "collection preferences round-trip");
    Check(LaunchpadItems({}, {}, {}, key, key, restoredPrefs.collections)[0].previewPaths == folders.collections[0].paths,
          "preview rebuilds from persisted members after removal and restart");
    const Collection preview{"preview", "Preview", {"C:\\D\\1.exe", "C:\\D\\2.exe", "C:\\D\\3.exe",
                                                   "C:\\D\\4.exe", "C:\\D\\5.exe"}};
    Check(LaunchpadItems({}, {}, {}, key, key, {preview})[0].previewPaths ==
          std::vector<std::string>(preview.paths.begin(), preview.paths.begin() + 4), "preview bounded to first four members");
    Check(LaunchpadItems({}, {}, {}, key, key, {{"empty", "Empty", {}}})[0].previewPaths.empty(),
          "empty collection has no member previews");
    Check(DeleteCollection(folders, "c1") == Change::Changed && folders.collections.empty(),
          "delete collection");
    const auto restored = LaunchpadItems({}, folders.added, {}, key, key, folders.collections);
    Check(restored.size() == 2, "deleted collection returns its members to the launchpad");

    // Paging: 7 x 3 per page, clamped.
    std::vector<Entry> many(45);
    for (std::size_t i = 0; i < many.size(); ++i) many[i].name = std::to_string(i);
    Check(PageCount(0) == 1 && PageCount(21) == 1 && PageCount(22) == 2 && PageCount(45) == 3, "page count");
    Check(PageItems(many, 0).size() == 21 && PageItems(many, 2).size() == 3 && PageItems(many, 2)[0].name == "42", "page slice");
    Check(PageItems(many, 9).size() == 3 && PageItems(many, -4).size() == 21, "out-of-range pages clamp");

    // Dock: launchpad, Lume, pinned (running dot via resolved target), separator, other running programs.
    const std::vector<std::string> pinned{"C:\\Users\\a\\Desktop\\Chrome.lnk", "C:\\Apps\\music.exe"};
    const std::vector<std::string> targets{"C:\\Program Files\\Chrome\\chrome.exe", "C:\\Apps\\music.exe"};
    const auto dockItems = DockItems(pinned, targets,
        {{"c:\\program files\\chrome\\CHROME.EXE", "Chrome"}, {"C:\\Apps\\editor.exe", "Editor"}, {"C:\\Apps\\editor.exe", "Editor"}}, key);
    Check(dockItems.size() == 7, "launchpad, Lume, 2 pinned, separator, 2 running");
    Check(dockItems[0].kind == Kind::Launchpad && dockItems[1].kind == Kind::Lume, "fixed first two items");
    Check(dockItems[2].kind == Kind::Pinned && dockItems[2].running && dockItems[2].name == "Chrome", "shortcut target matches running program");
    Check(dockItems[3].kind == Kind::Pinned && !dockItems[3].running, "idle pinned program has no dot");
    Check(dockItems[4].kind == Kind::Separator && dockItems[5].kind == Kind::Running && dockItems[5].name == "Chrome" &&
          dockItems[6].kind == Kind::Running && dockItems[6].name == "Editor" && dockItems[6].running,
          "pinned apps also appear on the right, with duplicate windows grouped once");
    Check(DockItems({}, {}, {}, key).size() == 2, "no separator without running extras");
    {   // A launcher whose UI runs from a subfolder under another name keeps one icon.
        const std::vector<std::string> launcher{"C:\\Users\\a\\Desktop\\WeGame.lnk"};
        const std::vector<std::string> launcherTarget{"C:\\Program Files (x86)\\WeGame\\wegame.exe"};
        const auto claimed = DockItems(launcher, launcherTarget,
            {{"C:\\Program Files (x86)\\WeGame\\x64\\wegameui.exe", "WeGame UI"}}, key);
        Check(claimed.size() == 5 && claimed[2].running && claimed[4].kind == Kind::Running &&
              claimed[2].runningProgram == "C:\\Program Files (x86)\\WeGame\\x64\\wegameui.exe",
              "pinned launcher claims its UI program from a subfolder");
        const auto sibling = DockItems(launcher, launcherTarget,
            {{"C:\\Program Files (x86)\\WeGame\\other.exe", "Other"}}, key);
        Check(sibling.size() == 5 && !sibling[2].running, "a program beside the target is a separate program");
        const auto shared = DockItems({"C:\\Apps\\music.exe"}, {"C:\\Apps\\music.exe"},
            {{"C:\\Apps\\tools\\editor.exe", "Editor"}}, key);
        Check(shared.size() == 5 && !shared[2].running, "a shallow shared folder does not claim programs");
        const auto system = DockItems({"C:\\Windows\\System32\\cmd.exe"}, {"C:\\Windows\\System32\\cmd.exe"},
            {{"C:\\Windows\\System32\\wbem\\wmic.exe", "WMIC"}}, key);
        Check(system.size() == 5 && !system[2].running, "Windows folders never claim programs");
    }
    {   // A program whose windows are all minimized appears only as its window thumbnails,
        // but a pinned one still shows its running dot.
        RunningApp hidden{"C:\\Apps\\music.exe", "Music"}, other{"C:\\Apps\\editor.exe", "Editor"};
        hidden.asWindows = other.asWindows = true;
        const auto quiet = DockItems(pinned, targets, {hidden, other}, key);
        Check(quiet.size() == 4 && quiet[3].running, "minimized-only programs add no running icon; pinned keeps its dot");
    }
    const auto movedLume = DockItems(pinned, targets, {}, key, true, 1);
    Check(movedLume.size() == 4 && movedLume[0].kind == Kind::Launchpad &&
          movedLume[1].kind == Kind::Pinned && movedLume[2].kind == Kind::Lume &&
          movedLume[1].orderIndex == 0 && movedLume[2].orderIndex == 1,
          "Lume follows its saved insertion slot");
    Check(DockItems(pinned, targets, {}, key, false, 0).size() == 3 &&
          DockItems(pinned, targets, {}, key, false, 0)[1].kind == Kind::Pinned,
          "Lume can be hidden without removing pinned items");
    {
        Preferences manager;
        manager.showNotificationArea = false;
        manager.showStartMenu = false;
        manager.controlCenter = false;
        manager.lumeVisible = false;
        manager.pinned = pinned;
        manager.lumePosition = 1;
        const std::string executable = "C:\\Lume\\Lume.exe";
        const std::vector<RunningApp> other{{"C:\\Apps\\editor.exe", "Editor"}};
        const auto open = DockItemsFor(manager, targets, other, key, executable, true);
        Check(open.size() == 6 && open[3].kind == Kind::Separator && open[4].name == "Editor" &&
              open[5].kind == Kind::Running && open[5].path == executable && open[5].name == "Lume" && open[5].running,
              "open manager appears after other running programs even when its pin is hidden");
        const auto closed = DockItemsFor(manager, targets, other, key, executable, false);
        Check(closed.size() == 5 && closed.back().name == "Editor", "closed manager leaves the running section");
        const auto quiet = DockItemsFor(manager, targets, {}, key, executable, false);
        Check(quiet.size() == 3 && quiet.back().kind == Kind::Pinned, "resident widgets alone add no running Lume or separator");
        manager.lumeVisible = true;
        const auto both = DockItemsFor(manager, targets, other, key, executable, true);
        Check(both.size() == 7 && both[2].kind == Kind::Lume && both.back().kind == Kind::Running &&
              MotionKey(both[2]) != MotionKey(both.back()), "fixed and running Lume have independent animation identities");
        auto duplicate = other;
        duplicate.push_back({"c:\\lume\\LUME.EXE", "Lume"});
        Check(DockItemsFor(manager, targets, duplicate, key, executable, true).size() == both.size(),
              "self entry is deduplicated by path key");
        Check(DockItemsFor(manager, targets, other, key, {}, true).size() == closed.size() + 1,
              "missing executable never creates a synthetic running entry");
        Check(manager.lumePosition == 1 && manager.pinned == pinned, "manager visibility never changes stored pin order");
    }
    {
        Preferences tray;
        Check(tray.controlCenter, "the control center is on by default");
        const auto withTray = DockItems({}, {}, {}, key, true, 0, {}, true);
        Check(withTray.size() == 4 && withTray[2].kind == Kind::Separator &&
              withTray[3].kind == Kind::SystemTray && withTray.back().name == "控制中心",
              "control center stays at the far right behind a separator");
        Check(!Movable(withTray.back()) && !Removable(withTray.back()),
              "system tray is fixed and cannot be removed by dragging");
        std::string encoded;
        Preferences reopened;
        tray.controlCenter = false;
        Check(Encode(tray, encoded) && Decode(encoded, reopened, key) && !reopened.controlCenter,
              "control center visibility survives save and restart");
        const auto trayOnly = DockItemsFor(reopened, {}, {}, key);
        Check(trayOnly.size() == 5 && trayOnly.back().kind == Kind::NotificationArea &&
              !Movable(trayOnly.back()), "disabling Control Center leaves an independent fixed tray icon");
        Preferences old;
        Check(Decode(R"({"version":1,"enabled":true,"frosted":false,"pinned":[],"added":[],"systemTray":false})", old, key) && old.controlCenter &&
              DockItemsFor(old, {}, {}, key).back().kind == Kind::SystemTray,
              "files from before the control center show it at the right end");
        const auto both = DockItemsFor(old, {}, {}, key);
        Check(both.size() == 6 && both[3].kind == Kind::Separator && both[4].kind == Kind::NotificationArea &&
              both[5].kind == Kind::SystemTray, "older preferences show the two separate system icons by default");
        old.showNotificationArea = false;
        Check(Encode(old, encoded) && Decode(encoded, reopened, key) && !reopened.showNotificationArea && reopened.controlCenter &&
              DockItemsFor(reopened, {}, {}, key).size() == 5, "the tray can be hidden across restarts without hiding Control Center");
        // Minimized-window thumbnails are appended later; the control center moves back to the end.
        auto withWindows = DockItemsFor(old, {}, {}, key);
        withWindows.push_back({Kind::Window, "C:/Apps/a.exe", "A", false});
        KeepControlCenterLast(withWindows);
        Check(withWindows.back().kind == Kind::SystemTray && withWindows[withWindows.size() - 2].kind == Kind::Separator,
              "control center stays last after window thumbnails");
    }
    {
        Preferences visibility;
        visibility.showNotificationArea = false;
        visibility.showStartMenu = false;
        Check(visibility.showRunning, "the separate running section is on by default");
        std::string encoded;
        Preferences reopened;
        Check(Encode(visibility, encoded) && encoded.find("\"showRunning\":true") != std::string::npos &&
              Decode(encoded, reopened, key) && reopened.showRunning,
              "enabled running-section visibility is explicitly encoded and round-trips");
        visibility.showRunning = false;
        Check(Encode(visibility, encoded) && encoded.find("\"showRunning\":false") != std::string::npos &&
              Decode(encoded, reopened, key) && !reopened.showRunning,
              "hidden running-section visibility survives save and reopen");
        Check(Decode(R"({"version":1,"enabled":true,"frosted":false,"pinned":[],"added":[]})", reopened, key) &&
              reopened.showRunning, "older preferences without showRunning restore its enabled default");
        reopened.showRunning = false;
        for (const auto* invalid : {"0", "1", "\"false\"", "null", "[]", "{}"})
            Check(!Decode(std::string(R"({"version":1,"enabled":true,"frosted":false,"pinned":[],"added":[],"showRunning":)") +
                          invalid + "}", reopened, key) && !reopened.showRunning,
                  "showRunning rejects non-boolean values without changing the previous preferences");
    }
    {
        Preferences visibility;
        visibility.showNotificationArea = false;
        visibility.controlCenter = false;
        visibility.showStartMenu = false;
        visibility.pinned = {pinned[0], "C:\\Users\\a\\Desktop\\WeGame.lnk", pinned[1]};
        visibility.lumePosition = 1;
        const std::vector<std::string> resolved{targets[0], "C:\\Program Files (x86)\\WeGame\\wegame.exe", targets[1]};
        const std::string launcherUi = "C:\\Program Files (x86)\\WeGame\\x64\\wegameui.exe";
        const std::string executable = "C:\\Lume\\Lume.exe";
        const std::vector<RunningApp> active{{"c:\\program files\\chrome\\CHROME.EXE", "Chrome"},
            {launcherUi, "WeGame UI", false, 12}, {"C:\\Apps\\editor.exe", "Editor"},
            {"C:\\Apps\\editor.exe", "Editor duplicate"}, {targets[1], "Music", true}};
        const auto before = DockItemsFor(visibility, resolved, active, key, executable, true);
        Check(before.size() == 10 && before[5].kind == Kind::Separator &&
              before[6].name == "Chrome" && before[7].name == "WeGame UI" &&
              before[8].name == "Editor" && before[9].path == executable,
              "enabled running section preserves first-seen app order and the open manager");
        visibility.runningPreview = true;
        const auto previews = DockItemsFor(visibility, resolved, active, key, executable, true);
        Check(previews.size() == before.size() && previews[7].window == 12 && !before[7].window &&
              previews[3].running && !previews[3].window && MotionKey(previews[7]) == MotionKey(before[7]) &&
              Movable(previews[7]), "preview style keeps pinned icons, app grouping and drag identity");
        const auto savedPins = visibility.pinned;
        visibility.showRunning = false;
        const auto hidden = DockItemsFor(visibility, resolved, active, key, executable, true);
        Check(hidden.size() == 5 && hidden[0].kind == Kind::Launchpad && hidden[2].kind == Kind::Lume &&
              std::none_of(hidden.begin(), hidden.end(), [](const auto& item) {
                  return item.kind == Kind::Running || item.kind == Kind::Separator;
              }), "hiding running apps removes every running entry and its separator but keeps fixed Lume");
        Check(hidden.size() == 5 && hidden[1].kind == Kind::Pinned && hidden[1].running &&
              hidden[1].target == resolved[0] && hidden[1].orderIndex == 0 &&
              hidden[3].kind == Kind::Pinned && hidden[3].running && hidden[3].target == resolved[1] &&
              hidden[3].runningProgram == launcherUi && hidden[3].orderIndex == 1 &&
              hidden[4].kind == Kind::Pinned && hidden[4].running && hidden[4].target == resolved[2] &&
              hidden[4].orderIndex == 2,
              "hidden running section preserves pinned dots, shortcut targets, launcher association and minimized state");
        visibility.controlCenter = true;
        const auto centered = DockItemsFor(visibility, resolved, active, key, executable, true);
        Check(centered.size() == 7 && centered[5].kind == Kind::Separator && centered[6].kind == Kind::SystemTray &&
              std::count_if(centered.begin(), centered.end(), [](const auto& item) { return item.kind == Kind::Separator; }) == 1,
              "hidden running section retains only the control center's own separator");
        visibility.controlCenter = false;
        visibility.lumeVisible = false;
        const auto noLume = DockItemsFor(visibility, resolved, active, key, executable, true);
        Check(noLume.size() == 4 && std::none_of(noLume.begin(), noLume.end(), [](const auto& item) {
                  return item.kind == Kind::Lume || item.kind == Kind::Running || item.kind == Kind::Separator;
              }), "an open manager cannot recreate the hidden running section when its fixed icon is also hidden");
        visibility.lumeVisible = true;
        visibility.showRunning = true;
        const auto restoredRunning = DockItemsFor(visibility, resolved, active, key, executable, true);
        Check(restoredRunning.size() == before.size() && std::equal(before.begin(), before.end(), restoredRunning.begin(),
              [](const auto& a, const auto& b) {
                  return a.kind == b.kind && a.path == b.path && a.name == b.name && a.running == b.running &&
                         a.orderIndex == b.orderIndex && a.target == b.target && a.runningProgram == b.runningProgram;
              }) && visibility.pinned == savedPins && visibility.lumePosition == 1,
              "reenabling the running section restores its original order without changing pinned preferences");
    }

    // Pin, unpin, add, remove and validation.
    Preferences prefs;
    Check(Pin(prefs, "C:\\Apps\\a.exe", key) == Change::Changed && Pin(prefs, "c:\\apps\\A.EXE", key) == Change::Unchanged,
          "pin once per path key");
    Check(Pin(prefs, "relative\\a.exe", key) == Change::Invalid, "relative paths rejected");
    Check(IsPinned(prefs, "C:\\APPS\\a.exe", key) && Unpin(prefs, "c:\\apps\\a.exe", key) == Change::Changed &&
          prefs.pinned.empty(), "unpin by path key");
    for (std::size_t i = 0; i < MaxPinned; ++i) Pin(prefs, "C:\\Apps\\" + std::to_string(i) + ".exe", key);
    Check(Pin(prefs, "C:\\Apps\\extra.exe", key) == Change::Limit, "pin limit");
    Check(Add(prefs, {"C:\\Docs", "C:\\Docs\\a.txt", "c:\\docs"}, key) == Change::Changed && prefs.added.size() == 2,
          "add de-duplicates");
    Check(Add(prefs, {"C:\\Docs"}, key) == Change::Unchanged, "re-adding is unchanged");
    Check(Add(prefs, {"C:\\Docs\\b.txt", "bad"}, key) == Change::Invalid && prefs.added.size() == 2, "invalid batch is atomic");
    Check(RemoveAdded(prefs, "c:\\docs\\A.TXT", key) == Change::Changed && prefs.added.size() == 1, "remove added");

    // Pinned reordering and arrangement.
    Preferences order;
    for (const auto* path : {"C:\\A\\1.exe", "C:\\A\\2.exe", "C:\\A\\3.exe"}) Pin(order, path, key);
    Check(MovePinned(order, 0, 2) == Change::Changed && order.pinned[2] == "C:\\A\\1.exe" && order.pinned[0] == "C:\\A\\2.exe",
          "move pinned item");
    Check(MovePinned(order, 1, 1) == Change::Unchanged && MovePinned(order, 3, 0) == Change::Invalid, "move bounds");
    Check(Arrange(order, {"C:\\X\\b", "C:\\X\\a"}, key) == Change::Changed && order.order.size() == 2, "arrange");
    Check(Arrange(order, {"C:\\X\\a", "c:\\x\\A"}, key) == Change::Invalid, "duplicate arrangement rejected");
    Check(PinAt(order, "C:\\A\\4.exe", 1, key) == Change::Changed && order.pinned.size() == 4 && order.pinned[1] == "C:\\A\\4.exe",
          "pin at a position");
    Check(PinAt(order, "c:\\a\\4.EXE", 9, key) == Change::Changed && order.pinned[3] == "C:\\A\\4.exe" && order.pinned.size() == 4,
          "pinning an already pinned path moves it");
    order.lumePosition = 2;
    Check(Unpin(order, "C:\\A\\2.exe", key) == Change::Changed && order.lumePosition == 1,
          "removing a pinned item before Lume shifts its slot");
    Check(PinAt(order, "C:\\A\\5.exe", 1, key) == Change::Changed && order.lumePosition == 2,
          "inserting before Lume shifts its slot");
    // Encoding round trip and strict decoding.
    prefs.enabled = true;
    prefs.frosted = true;
    prefs.order = {"C:\\X\\b", "C:\\X\\a"};
    std::string text;
    Preferences decoded;
    Check(Encode(prefs, text) && Decode(text, decoded, key) && decoded.enabled && decoded.frosted &&
          decoded.pinned == prefs.pinned && decoded.added == prefs.added && decoded.order == prefs.order, "round trip");
    Check(Decode("{\"version\":1,\"enabled\":true,\"frosted\":false,\"pinned\":[],\"added\":[]}", decoded, key) &&
          decoded.order.empty(), "files saved before the arrangement still load");
    const std::string previousRelease = R"({
        "version":1,"enabled":true,"frosted":true,"iconScale":83,"position":72,"bottomOffset":21,
        "summonEnabled":true,"pinned":["C:\\Apps\\Zeta.lnk","C:\\Apps\\Alpha.lnk"],
        "added":["C:\\Apps\\Gamma.lnk"],"order":["C:\\Apps\\Gamma.lnk","C:\\Apps\\Alpha.lnk"]
    })";
    const auto preservedPreviousLayout = [&](const Preferences& value) {
        return value.enabled && value.frosted && value.iconScale == 83 && value.position == 72 &&
            value.bottomOffset == 21 && value.summonEnabled &&
            value.pinned == std::vector<std::string>{R"(C:\Apps\Zeta.lnk)", R"(C:\Apps\Alpha.lnk)"} &&
            value.added == std::vector<std::string>{R"(C:\Apps\Gamma.lnk)"} &&
            value.order == std::vector<std::string>{R"(C:\Apps\Gamma.lnk)", R"(C:\Apps\Alpha.lnk)"};
    };
    Check(Decode(previousRelease, decoded, key) && preservedPreviousLayout(decoded) &&
          decoded.summonMode == SummonMode::Shortcut, "1.1.5 keeps the Dock layout and uses its existing shortcut mode");
    decoded.summonMode = SummonMode::Edge;
    Check(Encode(decoded, text) && Decode(text, decoded, key) && preservedPreviousLayout(decoded) &&
          decoded.summonMode == SummonMode::Edge, "saving the new Dock mode preserves the old layout and pin order");
    Check(!Decode("{\"version\":1,\"enabled\":true,\"frosted\":false,\"pinned\":[\"C:\\\\a\",\"c:\\\\A\"],\"added\":[]}", decoded, key),
          "duplicate pinned paths rejected");
    Check(!Decode("{\"version\":2,\"enabled\":true,\"frosted\":false,\"pinned\":[],\"added\":[]}", decoded, key), "unknown version");
    Check(!Decode("{\"version\":1,\"enabled\":true,\"frosted\":false,\"pinned\":[]}", decoded, key), "missing field");
    Check(!Decode(std::string("{\"version\":1}\0", 14), decoded, key) && !Decode("not json", decoded, key), "malformed input");

    Preferences appearance;
    appearance.position = 0; appearance.bottomOffset = 160; appearance.iconSpacing = 24;
    Check(Encode(appearance, text) && Decode(text, decoded, key) && decoded.position == 0 &&
          decoded.bottomOffset == 160 && decoded.iconSpacing == 24, "Dock position and spacing survive save/reopen");
    appearance.launchpadScale=83;appearance.launchpadIconScale=50;
    Check(Encode(appearance,text)&&Decode(text,decoded,key)&&decoded.launchpadScale==83&&decoded.launchpadIconScale==50,"launchpad size and icons persist independently");
    for(const auto* invalid:{"\"launchpadScale\":59","\"launchpadScale\":141","\"launchpadIconScale\":49","\"launchpadIconScale\":121","\"launchpadScale\":4294967396"})
        Check(!Decode(std::string("{\"version\":1,\"enabled\":true,\"frosted\":false,\"pinned\":[],\"added\":[],")+invalid+"}",decoded,key),"launchpad scale rejects out of bounds and integer overflow");
    Check(Decode("{\"version\":1,\"enabled\":true,\"frosted\":false,\"pinned\":[],\"added\":[],\"iconScale\":140}",decoded,key)&&decoded.iconScale==120,"old Dock icon scale migrates without losing preferences");
    appearance.pinned = {"C:\\A\\1.exe", "C:\\A\\2.exe"};
    appearance.lumeVisible = false;
    appearance.lumePosition = 2;
    Check(Encode(appearance, text) && Decode(text, decoded, key) && !decoded.lumeVisible &&
          decoded.lumePosition == 2, "Lume visibility and position survive save/reopen");
        Check(Decode("{\"version\":1,\"enabled\":true,\"frosted\":false,\"pinned\":[],\"added\":[]}", decoded, key) &&
          decoded.position == 50 && decoded.positionMode == lume::dock::PositionCenter && decoded.positionOffset == 0 &&
          decoded.bottomOffset == 0 && decoded.iconSpacing == 10,
          "older preferences preserve the original Dock layout");
    for (const auto* invalid : {"\"position\":101", "\"position\":-1", "\"positionMode\":3", "\"positionOffset\":51", "\"bottomOffset\":-20",
                               "\"bottomOffset\":180", "\"iconSpacing\":3", "\"iconSpacing\":25",
                               "\"iconSpacing\":\"10\"",
                               "\"lumePosition\":33", "\"lumeVisible\":\"false\""})
        Check(!Decode(std::string("{\"version\":1,\"enabled\":true,\"frosted\":false,\"pinned\":[],\"added\":[],") +
                      invalid + "}", decoded, key), "invalid layout preference is rejected");
    using lume::ui::PageCommand;
        appearance.positionMode = lume::dock::PositionRight;
        appearance.positionOffset = 25;
        Check(Encode(appearance, text) && Decode(text, decoded, key) &&
              decoded.positionMode == lume::dock::PositionRight && decoded.positionOffset == 25,
              "Dock position mode and offset survive save/reopen");
        Check(lume::ui::ParsePageCommand(L"v1|dock|position|75") ==
              static_cast<PageCommand>(static_cast<int>(PageCommand::DockPositionFirst) + 75) &&
          lume::ui::ParsePageCommand(L"v1|dock|positionMode|center") == PageCommand::DockPositionModeCenter &&
          lume::ui::ParsePageCommand(L"v1|dock|positionMode|left") == PageCommand::DockPositionModeLeft &&
          lume::ui::ParsePageCommand(L"v1|dock|positionMode|right") == PageCommand::DockPositionModeRight &&
          lume::ui::ParsePageCommand(L"v1|dock|positionOffset|50") == PageCommand::DockPositionOffsetLast &&
          lume::ui::ParsePageCommand(L"v1|dock|positionOffset|51") == PageCommand::Invalid &&
          lume::ui::ParsePageCommand(L"v1|dock|bottomOffset|160") ==
              static_cast<PageCommand>(static_cast<int>(PageCommand::DockBottomOffsetFirst) + 160) &&
          lume::ui::ParsePageCommand(L"v1|dock|iconSpacing|24") ==
              static_cast<PageCommand>(static_cast<int>(PageCommand::DockIconSpacingFirst) + 20) &&
          lume::ui::ParsePageCommand(L"v1|dock|iconScale|51") ==
              static_cast<PageCommand>(static_cast<int>(PageCommand::DockIconScaleFirst) + 1) &&
          lume::ui::ParsePageCommand(L"v1|dock|position|075") == PageCommand::Invalid &&
          lume::ui::ParsePageCommand(L"v1|dock|iconSpacing|25") == PageCommand::Invalid &&
          lume::ui::ParsePageCommand(L"v1|dock|bottomOffset|161") == PageCommand::Invalid,
          "native layout commands accept every integer in range");
    Check(lume::ui::ParsePageCommand(L"v1|dock|launchpadScale|60")==PageCommand::DockLaunchpadScaleFirst&&
        lume::ui::ParsePageCommand(L"v1|dock|launchpadIconScale|120")==PageCommand::DockLaunchpadIconScaleLast&&
        lume::ui::ParsePageCommand(L"v1|dock|launchpadIconScale|121")==PageCommand::Invalid,"launchpad numeric commands enforce separate bounds");
    Check(lume::ui::ParsePageCommand(L"v1|dock|systemTray|true")==PageCommand::DockSystemTrayOn&&
          lume::ui::ParsePageCommand(L"v1|dock|systemTray|false")==PageCommand::DockSystemTrayOff&&
          lume::ui::ParsePageCommand(L"v1|dock|systemTray|True")==PageCommand::Invalid,
          "system tray setting uses the exact persisted preference protocol");

    {
        Preferences grouped;
        const std::string a = "C:\\CollectionTest\\a.exe", b = "C:\\CollectionTest\\b.exe";
        grouped.pinned = {a, b};
        Check(CreateCollection(grouped, "dock1", "Dock group") == Change::Changed &&
              AddToCollection(grouped, "dock1", {a}, key) == Change::Changed &&
              PinCollection(grouped, "dock1", key) == Change::Changed && grouped.pinned == std::vector<std::string>{b},
              "pinning a launchpad collection moves its pinned members atomically");
        auto visible = DockItemsFor(grouped, grouped.pinned, {}, key);
        Check(visible[0].kind == Kind::Launchpad && visible[1].kind == Kind::StartMenu && visible[2].kind == Kind::Collection &&
              visible[2].path == CollectionKey("dock1") && visible[2].previewPaths == std::vector<std::string>{a},
              "Start follows launchpad before the collection preview");
        Check(MoveToDockCollection(grouped, "dock1", {b}, key) == Change::Changed && grouped.pinned.empty() &&
              FindCollection(grouped, "dock1")->paths == std::vector<std::string>{a, b}, "Dock icon moves into collection");
        grouped.animation = true;
        const std::string launcher = R"(C:\Apps\Example\Launcher.exe)", uiProgram = R"(C:\Apps\Example\bin\UI.exe)";
        const auto groupedApps = DockItemsFor(grouped, {}, {{uiProgram, "UI", false, 41, {41, 42}}}, key,
                                              {}, false, {{"dock1", {launcher}}});
        Check(groupedApps[2].collectionPrograms == std::vector<std::string>{launcher} &&
              groupedApps[2].animationWindows == std::vector<std::uint64_t>{41,42},
              "collection maps a resolved shortcut before launch and all its running UI windows");
        Check(MoveFromDockCollection(grouped, "dock1", a, 0, key) == Change::Changed &&
              grouped.pinned == std::vector<std::string>{a} && FindCollection(grouped, "dock1")->paths == std::vector<std::string>{b},
              "member moves back to Dock without losing its original path");
        Check(RenameCollection(grouped, "dock1", "Renamed") == Change::Changed &&
              DockItemsFor(grouped, grouped.pinned, {}, key)[2].name == "Renamed", "Dock label follows shared collection title");
        std::string saved;
        Preferences reopened;
        Check(Encode(grouped, saved) && Decode(saved, reopened, key) && reopened.dockCollections == grouped.dockCollections &&
              FindCollection(reopened, "dock1")->paths == std::vector<std::string>{b}, "Dock collection persists across restart");
        const auto unchanged = saved;
        Check(MoveToDockCollection(grouped, "dock1", {a, "https://invalid"}, key) == Change::Invalid &&
              Encode(grouped, saved) && saved == unchanged, "failed mixed drop changes neither pinned icons nor members");
        grouped.dockCollections.push_back("dock1");
        Check(!Valid(grouped, key), "duplicate Dock binding rejected");
        grouped.dockCollections = {"missing"};
        Check(!Valid(grouped, key), "orphaned Dock binding rejected");
        grouped = reopened;
        for (std::size_t i = grouped.pinned.size(); i < MaxPinned; ++i)
            grouped.pinned.push_back("C:\\CollectionTest\\full" + std::to_string(i) + ".exe");
        Check(Encode(grouped, saved), "encode full Dock fixture");
        const auto full = saved;
        Check(MoveFromDockCollection(grouped, "dock1", b, 0, key) == Change::Limit &&
              Encode(grouped, saved) && saved == full, "full Dock rejects drag-out without removing member");
        grouped = reopened;
        Check(DeleteCollection(grouped, "dock1") == Change::Changed && grouped.dockCollections.empty() &&
              std::find(grouped.added.begin(), grouped.added.end(), b) != grouped.added.end(),
              "deleting collection removes binding while keeping its files in launchpad");
        Preferences capacity;
        CreateCollection(capacity, "full", "Full");
        PinCollection(capacity, "full", key);
        capacity.pinned = {a};
        for (std::size_t i = 0; i < MaxAdded; ++i) capacity.added.push_back("C:\\CollectionTest\\member" + std::to_string(i));
        Check(MoveToDockCollection(capacity, "full", {a}, key) == Change::Limit && capacity.pinned == std::vector<std::string>{a} &&
              FindCollection(capacity, "full")->paths.empty(), "full collection preserves source Dock icon");
    }
    {
        Item lume{Kind::Lume}, pinnedItem{Kind::Pinned}, runningItem{Kind::Running}, separator{Kind::Separator},
            launchpad{Kind::Launchpad}, collection{Kind::Collection}, windowItem{Kind::Window};
        Check(Movable(lume) && Movable(pinnedItem) && Movable(runningItem) && !Movable(separator) && !Movable(launchpad) &&
              !Movable(collection) && !Movable(windowItem), "movable kinds");
        Check(Removable(lume) && Removable(pinnedItem) && Removable(runningItem) && !Removable(separator) &&
              !Removable(launchpad) && !Removable(collection) && !Removable(windowItem), "removable kinds");
        pinnedItem.path = "C:\\A.exe"; windowItem.path = "C:\\A.exe"; windowItem.window = 42;
        Item other = windowItem; other.window = 43;
        Check(MotionKey(pinnedItem) == "2|C:\\A.exe" && MotionKey(windowItem) == "6|C:\\A.exe#42" &&
              MotionKey(windowItem) != MotionKey(other), "motion keys");
    }
    {
        const Preferences defaults;
        Check(!defaults.summonEnabled && defaults.summonMode == SummonMode::Shortcut &&
              defaults.summonShortcutCode == 2093, "Dock summon defaults off with Win+Insert selected");
        Check(ValidSummonShortcut(0) && ValidSummonShortcut(2093) && ValidSummonShortcut(544) && ValidSummonShortcut(800),
              "Win+Insert default and custom summon shortcuts are valid");
        Check(!ValidSummonShortcut(371) && !ValidSummonShortcut(2130) && !ValidSummonShortcut(123),
              "Alt+F4, Win+R and F12 are unavailable for Dock summon");
        Preferences summon;
        summon.summonEnabled = true;
        summon.summonShortcutCode = 544;
        for (const auto mode : {SummonMode::Shortcut, SummonMode::Edge}) {
            summon.summonMode = mode;
            std::string encoded;
            Preferences reopened;
            reopened.summonMode = mode == SummonMode::Shortcut ? SummonMode::Edge : SummonMode::Shortcut;
            Check(Encode(summon, encoded) && Decode(encoded, reopened, key) && reopened.summonEnabled &&
                  reopened.summonMode == mode && reopened.summonShortcutCode == 544,
                  "both Dock summon modes preserve the enabled setting and custom shortcut");
        }
        Preferences reopened;
        reopened.summonMode = SummonMode::Edge;
        Check(Decode(R"({"version":1,"enabled":false,"frosted":false,"pinned":[],"added":[],"summonEnabled":true,"summonShortcutCode":544})",
                     reopened, key) && reopened.summonEnabled && reopened.summonMode == SummonMode::Shortcut &&
              reopened.summonShortcutCode == 544, "old Dock preferences retain shortcut summon without a stored mode");
        Check(!Decode(R"({"version":1,"enabled":false,"frosted":false,"pinned":[],"added":[],"summonMode":"unknown"})", reopened, key) &&
              !Decode(R"({"version":1,"enabled":false,"frosted":false,"pinned":[],"added":[],"summonMode":true})", reopened, key),
              "unknown names and non-string Dock summon modes are rejected from preferences");
        Check(!Decode(R"({"version":1,"enabled":false,"frosted":false,"pinned":[],"added":[],"summonShortcutCode":371})", reopened, key),
              "reserved Dock summon shortcut is rejected from preferences");
    }
    if (failures) return 1;
    std::cout << "dock model passed\n";
    return 0;
}
