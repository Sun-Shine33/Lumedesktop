#include "platform/windows/taskbar/taskbar_runtime.h"
#include "platform/windows/taskbar/taskbar_core_process.h"
#include "vendor/nlohmann/json.hpp"
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <iostream>
#include <fstream>
#include <map>
#include <mutex>
#include <thread>

using namespace lume::taskbar;
using namespace lume::platform::windows;
namespace {
void Check(bool ok, const char* what) { if (!ok) { std::cerr << "FAIL: " << what << '\n'; std::exit(1); } }
struct CrashFixtureState {
    DWORD child = 0, createdLow = 0, createdHigh = 0, memberAtCreation = 0;
};
HANDLE observedJob = nullptr, observedProcess = nullptr;
bool memberAtCreation = false, failObservedWait = false;
std::atomic_bool observedChildCreated{false};
CrashFixtureState* crashFixture = nullptr;
HANDLE WINAPI ObserveCreateJob(LPSECURITY_ATTRIBUTES attributes, LPCWSTR name) {
    observedJob = CreateJobObjectW(attributes, name); return observedJob;
}
BOOL WINAPI ObserveCreateProcess(LPCWSTR application, LPWSTR command,
    LPSECURITY_ATTRIBUTES processAttributes, LPSECURITY_ATTRIBUTES threadAttributes,
    BOOL inherit, DWORD flags, LPVOID environment, LPCWSTR directory,
    LPSTARTUPINFOW startup, LPPROCESS_INFORMATION created) {
    const BOOL result = CreateProcessW(application, command, processAttributes, threadAttributes,
        inherit, flags, environment, directory, startup, created);
    if (result) {
        BOOL member = FALSE;
        memberAtCreation = IsProcessInJob(created->hProcess, observedJob, &member) && member;
        observedProcess = created->hProcess;
        observedChildCreated = true;
        if (crashFixture) {
            FILETIME birth{}, end{}, kernel{}, user{};
            GetProcessTimes(created->hProcess, &birth, &end, &kernel, &user);
            crashFixture->createdLow = birth.dwLowDateTime;
            crashFixture->createdHigh = birth.dwHighDateTime;
            crashFixture->memberAtCreation = memberAtCreation;
            InterlockedExchange(reinterpret_cast<volatile LONG*>(&crashFixture->child),
                                static_cast<LONG>(created->dwProcessId));
            // Die at the first instruction after the kernel creates the still
            // suspended child, before any caller-side job assignment can run.
            TerminateProcess(GetCurrentProcess(), 93);
            ExitProcess(94);
        }
    }
    return result;
}
DWORD WINAPI ObserveWait(HANDLE handle, DWORD milliseconds) {
    if (failObservedWait && handle == observedProcess) { SetLastError(ERROR_INVALID_HANDLE); return WAIT_FAILED; }
    return WaitForSingleObject(handle, milliseconds);
}
TaskbarCoreProcessApi ObservedApi() { return {ObserveCreateJob, ObserveCreateProcess, ObserveWait}; }
std::filesystem::path FixtureExecutable() {
    wchar_t path[32768]{};
    Check(GetModuleFileNameW(nullptr, path, 32768) != 0, "locate isolated process fixture");
    return path;
}
int CrashImmediatelyAfterChildCreation(const char* name) {
    const std::string text(name); const std::wstring wide(text.begin(), text.end());
    const auto mapping = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, wide.c_str());
    if (!mapping) return 3;
    crashFixture = static_cast<CrashFixtureState*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(CrashFixtureState)));
    if (!crashFixture) return 4;
    std::atomic_bool cancel{false};
    TaskbarCoreTimings timings; timings.xamlWaitMs = 0;
    TaskbarCoreProcess core(cancel, [](bool, TaskbarCoreLaunch& launch) {
        launch.executable = FixtureExecutable(); launch.arguments = L"--taskbar-kernel-fixture";
        return Error::None;
    }, timings, ObservedApi());
    core.Start();
    return 5;
}
bool AtomicProcessRegression() {
    bool passed = true;
    const auto expect = [&](bool value, const char* text) {
        if (!value) { passed = false; std::cerr << "FAIL: " << text << '\n'; }
    };
    std::atomic_bool cancel{false};
    TaskbarCoreTimings timings; timings.startTimeoutMs = 0; timings.readySettleMs = 0;
    timings.waitSliceMs = 1; timings.stopTimeoutMs = 20;
    timings.xamlWaitMs = 0;
    HANDLE retained = nullptr;
    {
        int launches = 0;
        TaskbarCoreProcess core(cancel, [&](bool, TaskbarCoreLaunch& launch) {
            ++launches; launch.executable = FixtureExecutable(); launch.arguments = L"--taskbar-kernel-fixture";
            return Error::None;
        }, timings, ObservedApi());
        expect(core.Start() == Error::CoreStart && core.HasProcess(), "non-graphical child is created but never ready");
        expect(memberAtCreation, "child belongs to its specific job at the instant CreateProcessW returns");
        Check(DuplicateHandle(GetCurrentProcess(), reinterpret_cast<HANDLE>(core.ExitSignal()),
            GetCurrentProcess(), &retained, SYNCHRONIZE, FALSE, 0), "retain kernel fixture wait handle");
        failObservedWait = true;
        expect(core.Start() == Error::CoreStart && launches == 1 && core.HasProcess(),
               "failed liveness wait cannot discard ownership and launch a replacement");
        expect(core.Stop(false) == Error::CoreStop && launches == 1 && core.HasProcess(),
               "failed exit wait cannot acknowledge shutdown or clear live process ownership");
        failObservedWait = false;
    }
    expect(WaitForSingleObject(retained, 3000) == WAIT_OBJECT_0, "non-graphical fixture is contained by final job close");
    CloseHandle(retained);
    const auto name = L"Local\\Lume.Taskbar.AtomicFixture." + std::to_wstring(GetCurrentProcessId()) +
        L"." + std::to_wstring(GetTickCount64());
    HANDLE mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(CrashFixtureState), name.c_str());
    Check(mapping != nullptr, "isolated crash fixture mapping");
    auto* state = static_cast<CrashFixtureState*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(CrashFixtureState)));
    Check(state != nullptr, "isolated crash fixture view"); *state = {};
    HANDLE child = nullptr;
    {
        TaskbarCoreTimings ownerTimings; ownerTimings.startTimeoutMs = 3000;
        ownerTimings.xamlWaitMs = 0;
        TaskbarCoreProcess owner(cancel, [&](bool, TaskbarCoreLaunch& launch) {
            launch.executable = FixtureExecutable(); launch.arguments = L"--taskbar-atomic-owner-crash " + name;
            return Error::None;
        }, ownerTimings);
        expect(owner.Start() == Error::CoreFailure, "fixture owner crashes immediately after suspended child creation");
        expect(state->child != 0 && state->memberAtCreation,
               "abrupt owner death cannot fall between child creation and job ownership");
        if (state->child) {
            child = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, state->child);
            if (child) {
                FILETIME birth{}, end{}, kernel{}, user{};
                Check(GetProcessTimes(child, &birth, &end, &kernel, &user), "verify crash fixture child identity");
                const bool same = birth.dwLowDateTime == state->createdLow && birth.dwHighDateTime == state->createdHigh;
                expect(!same || WaitForSingleObject(child, 1000) == WAIT_OBJECT_0,
                       "crashing owner leaves no suspended child alive");
                if (!same) { CloseHandle(child); child = nullptr; }
            } else expect(GetLastError() == ERROR_INVALID_PARAMETER, "terminated crash fixture child is absent");
        }
        // The outer test job also contains all descendants, so a red regression
        // cannot leak its deliberately orphaned suspended child into the desktop.
    }
    if (child) {
        expect(WaitForSingleObject(child, 3000) == WAIT_OBJECT_0, "outer test job also cleans up a failing crash fixture");
        CloseHandle(child);
    }
    UnmapViewOfFile(state); CloseHandle(mapping);
    return passed;
}
class Files final : public lume::settings::IFileStore {
public:
    mutable std::mutex mutex;
    std::map<std::string, std::string> data;
    bool Read(const std::string& p, std::string& out) const override {
        std::lock_guard<std::mutex> lock(mutex);
        const auto it = data.find(p);
        if (it == data.end()) return false;
        out = it->second; return true;
    }
    bool Exists(const std::string& p) const override {
        std::lock_guard<std::mutex> lock(mutex); return data.count(p) != 0;
    }
    bool Write(const std::string& p, const std::string& out) override {
        std::lock_guard<std::mutex> lock(mutex); data[p] = out; return true;
    }
    bool Rename(const std::string& from, const std::string& to) override {
        std::lock_guard<std::mutex> lock(mutex);
        if (!data.count(from)) return false;
        data[to] = data.at(from); data.erase(from); return true;
    }
    bool Remove(const std::string& p) override {
        std::lock_guard<std::mutex> lock(mutex); data.erase(p); return true;
    }
};
struct Shared {
    std::atomic_int acquired{0}, applied{0}, released{0}, active{0}, starts{0}, stops{0}, resets{0};
    std::atomic_bool autoHide{false}, blockStart{false}, failAutoHide{false}, proofApplied{false}, reloadReady{false};
    std::atomic<Error> startError{Error::None};
};
class Port final : public ITaskbarPort {
public:
    Port(Shared& state, const std::atomic_bool& cancel) : shared(state), cancel(cancel) {}
    Shared& shared;
    const std::atomic_bool& cancel;
    bool core = false;
    Error blocked = Error::None;
    Error Acquire(bool, Mode& mode) override { ++shared.acquired; mode = Mode::Windows11X64; return Error::None; }
    void Release() override { ++shared.released; }
    Error ReadAutoHide(bool& value) override { ++shared.applied; value = shared.autoHide; return Error::None; }
    Error SetAutoHide(bool value) override {
        ++shared.applied;
        if (shared.failAutoHide) return Error::ApplyAutoHide;
        shared.autoHide = value; return Error::None;
    }
    Error ReadClassic(std::vector<Appearance>&) override { Check(false, "Windows 11 never applies Win10 accent"); return Error::None; }
    Error MakeTransparent(const Appearance&) override { return Error::ApplyAppearance; }
    RestoreResult RestoreAppearance(const Appearance&) override { return RestoreResult::Failed; }
    Error StartCore() override {
        ++shared.starts; ++shared.active;
        while (shared.blockStart && !cancel) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        --shared.active;
        if (cancel) return Error::Cancelled;
        if (shared.startError != Error::None) {
            const auto error = shared.startError.load();
            if (error == Error::CoreAccessDenied || error == Error::CoreFailure || error == Error::CoreAttachTimeout)
                blocked = error;
            return error;
        }
        core = true; return Error::None;
    }
    void ResetCoreFailure() override { ++shared.resets; blocked = Error::None; }
    bool CoreAlive() const override { return core; }
    TransparencyStatus Transparency() const override {
        TransparencyStatus value;
        value.effectStatus = shared.proofApplied ? "applied" : "pending";
        value.stage = "isolated-proof-fixture";
        value.registeredTaskbars = value.backgrounds = 1;
        value.appliedTaskbars = shared.proofApplied ? 1 : 0;
        return value;
    }
    bool CoreReloadResolved() const override { return shared.reloadReady; }
    Error StopCore(bool) override { ++shared.stops; core = false; return blocked; }
};
// Win10 classic accent: Explorer can rewrite it without any event, so the
// worker must keep reapplying while transparency is running.
class ClassicPort final : public ITaskbarPort {
public:
    explicit ClassicPort(std::atomic_int& writes) : writes(writes) {}
    std::atomic_int& writes;
    bool autoHide = false;
    Error Acquire(bool, Mode& mode) override { mode = Mode::Classic; return Error::None; }
    void Release() override {}
    Error ReadAutoHide(bool& value) override { value = autoHide; return Error::None; }
    Error SetAutoHide(bool value) override { autoHide = value; return Error::None; }
    Error ReadClassic(std::vector<Appearance>& out) override {
        Appearance a; a.window = 1; a.process = 2; a.processCreated = 3; a.accent = 0;
        out = {a}; return Error::None;
    }
    Error MakeTransparent(const Appearance&) override { ++writes; return Error::None; }
    RestoreResult RestoreAppearance(const Appearance&) override { return RestoreResult::Restored; }
    Error StartCore() override { Check(false, "classic mode never starts the core"); return Error::CoreStart; }
    bool CoreAlive() const override { return false; }
    Error StopCore(bool) override { return Error::None; }
};
template<class Predicate> bool Wait(Predicate p, int milliseconds = 3000) {
    const auto start = GetTickCount64();
    while (!p()) {
        if (GetTickCount64() - start > static_cast<unsigned>(milliseconds)) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return true;
}
HWND CurrentWatchWindow() {
    HWND found = nullptr;
    EnumWindows([](HWND window, LPARAM out) -> BOOL {
        DWORD process = 0; GetWindowThreadProcessId(window, &process);
        wchar_t name[64]{}; GetClassNameW(window, name, 64);
        if (process == GetCurrentProcessId() && !std::wcscmp(name, L"LumeTaskbarWatch")) {
            *reinterpret_cast<HWND*>(out) = window; return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&found));
    return found;
}
void AppearanceEvents(HWND watch, DWORD duration) {
    for (const auto until = GetTickCount64() + duration; GetTickCount64() < until;) {
        PostMessageW(watch, WM_THEMECHANGED, 0, 0);
        Sleep(10);
    }
}
void RetryRegression(const TaskbarPaths& paths) {
    Preferences on; on.enabled = true; on.autoHideTaskbar = true;
    {
        Files files; Shared state;
        TaskbarRuntime runtime(paths, {}, &files,
            [&](const auto&, const auto& cancel) { return std::make_unique<Port>(state, cancel); });
        Check(runtime.Apply(on) && Wait([&] { return runtime.Snapshot().state.running; }), "isolated service starts with pending effect evidence");
        Check(runtime.Snapshot().transparency.effectStatus == "pending", "live service alone cannot confirm effect");
        state.proofApplied = true;
        Check(Wait([&] { return runtime.Snapshot().transparency.effectStatus == "applied"; }, 1700), "late effect evidence reaches the host without a shell event");
        state.proofApplied = false;
        Check(Wait([&] { return runtime.Snapshot().transparency.effectStatus == "pending"; }, 1700), "overwritten background revokes earlier confirmation");
        Check(runtime.Shutdown(), "effect observation fixture restores independently");
    }
    {
        Files files; Shared state; state.startError = Error::CoreExited;
        TaskbarRuntime runtime(paths, {}, &files,
            [&](const auto&, const auto& cancel) { return std::make_unique<Port>(state, cancel); });
        Check(runtime.Apply(on) && Wait([&] { return state.starts == 1 && !runtime.Snapshot().applying; }),
              "first failed core start settles");
        const auto watch = CurrentWatchWindow(); Check(watch != nullptr, "locate this fixture's watcher");
        AppearanceEvents(watch, 400);
        Check(state.starts == 1, "appearance events cannot accelerate the first failed-start retry");
        Check(Wait([&] { return state.starts == 2; }, 1800), "failed start retries after its backoff");
        AppearanceEvents(watch, 400);
        Check(state.starts == 2, "appearance events cannot reset the increasing retry delay");
        PostMessageW(watch, RegisterWindowMessageW(L"TaskbarCreated"), 0, 0);
        Check(Wait([&] { return state.starts == 3; }, 700), "Explorer restart notification permits an immediate retry");
        Check(runtime.Shutdown() && !state.autoHide, "failed startup still restores independent auto-hide ownership");
    }
    for (const auto failure : {Error::FrameworkInstall, Error::CoreAccessDenied, Error::CoreRestartRequired,
                               Error::CoreFailure, Error::CoreAttachTimeout}) {
        Files files; Shared state; state.startError = failure;
        TaskbarRuntime runtime(paths, {}, &files,
            [&](const auto&, const auto& cancel) { return std::make_unique<Port>(state, cancel); });
        Check(runtime.Apply(on) && Wait([&] { return state.starts == 1 && !runtime.Snapshot().applying; }),
              "explicit-retry failure settles");
        const auto watch = CurrentWatchWindow(); Check(watch != nullptr, "locate framework failure watcher");
        PostMessageW(watch, RegisterWindowMessageW(L"TaskbarCreated"), 0, 0);
        PostMessageW(watch, WM_DISPLAYCHANGE, 0, 0);
        AppearanceEvents(watch, 1250);
        Check(state.starts == 1 && state.resets == 1,
              "framework/access failure waits for explicit retry despite timer and shell events");
        state.autoHide = false;
        Check(Wait([&] { return !runtime.Snapshot().state.effectiveAutoHide; }, 1700) && !state.autoHide.load() && state.starts == 1,
              "periodic independent hiding yields to a native change without retrying the blocked core");
        state.startError = Error::None;
        Check(runtime.Apply(on) && Wait([&] { return runtime.Snapshot().state.running; }),
              "explicit user retry can start after the environment is repaired");
        Check(state.starts == 2 && state.resets == 2 && runtime.Shutdown() && !state.autoHide,
              "explicit retry succeeds once and retains normal shutdown recovery");
    }
    {
        Files files; Shared state; state.startError = Error::CoreRestartRequired;
        TaskbarRuntime runtime(paths, {}, &files,
            [&](const auto&, const auto& cancel) { return std::make_unique<Port>(state, cancel); });
        Check(runtime.Apply(on) && Wait([&] { return state.starts == 1 && !runtime.Snapshot().applying; }), "module reload requirement settles without retrying");
        state.startError = Error::None; state.reloadReady = true;
        Check(Wait([&] { return runtime.Snapshot().state.running; }, 1700) && state.starts == 2,
              "verified Explorer replacement permits one retry without repeated user toggles");
        Check(runtime.Shutdown(), "reloaded module retains normal restore behavior");
    }
    for (const auto failure : {Error::CoreAccessDenied, Error::CoreFailure, Error::CoreAttachTimeout}) {
        Files files; Shared state; state.startError = failure;
        TaskbarRuntime runtime(paths, {}, &files,
            [&](const auto&, const auto& cancel) { return std::make_unique<Port>(state, cancel); });
        Check(runtime.Apply(on) && Wait([&] { return state.starts == 1 && !runtime.Snapshot().applying; }),
              "synthetic terminal failure owns an independent auto-hide change");
        Check(runtime.RevealForTray(200) && Wait([&] { return !state.autoHide && !runtime.Snapshot().applying; }) &&
              Wait([&] { return state.autoHide.load(); }) && state.starts == 1,
              "tray reveal and lease expiry never restart a terminal transparency failure");
        Check(runtime.RequireAutoHide(true) && Wait([&] { return !runtime.Snapshot().applying; }) &&
              runtime.RequireAutoHide(false) && Wait([&] { return !runtime.Snapshot().applying; }) && state.starts == 1,
              "Dock hiding demand changes never unlock a terminal core failure");
        Check(runtime.Apply({}) && Wait([&] {
            const auto snapshot = runtime.Snapshot();
            return !snapshot.applying && !snapshot.state.preferences.enabled;
        }) && state.starts == 1 && state.resets == 1 && !state.autoHide,
              "disabling never clears a terminal failure or retries its initialization");
        Check(!runtime.Shutdown() && !state.autoHide && state.starts == 1,
              "blocked shutdown restores auto-hide without relaunching a failed core");
        RecordStore store(files);
        const auto journal = store.Load(paths.stateFile).record;
        Check(journal.ownsCore && !journal.ownsAutoHide && runtime.Snapshot().state.pendingRecovery,
              "unconfirmed appearance restoration retains only its own recovery journal");
    }
}
struct Resources { DWORD handles = 0, gdi = 0, user = 0, threads = 0; SIZE_T commit = 0; };
LRESULT CALLBACK RejectWatchWindow(HWND window, UINT message, WPARAM w, LPARAM l) {
    return message == WM_NCCREATE ? FALSE : DefWindowProcW(window, message, w, l);
}
Resources Sample() {
    Resources r;
    GetProcessHandleCount(GetCurrentProcess(), &r.handles);
    r.gdi = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    r.user = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    PROCESS_MEMORY_COUNTERS_EX memory{}; memory.cb = sizeof(memory);
    GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory));
    r.commit = memory.PrivateUsage;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 entry{}; entry.dwSize = sizeof(entry);
    if (snapshot != INVALID_HANDLE_VALUE) {
        for (BOOL more = Thread32First(snapshot, &entry); more; more = Thread32Next(snapshot, &entry))
            if (entry.th32OwnerProcessID == GetCurrentProcessId()) ++r.threads;
        CloseHandle(snapshot);
    }
    return r;
}
struct FixtureWindow {
    UINT closeDelay = 1;
    int exitCode = 0;
    bool closing = false;
    std::filesystem::path statusFile;
    unsigned proofTicks = 0;
};
LRESULT CALLBACK CoreFixtureWindow(HWND window, UINT message, WPARAM w, LPARAM l) {
    auto* fixture = reinterpret_cast<FixtureWindow*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        fixture = static_cast<FixtureWindow*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(fixture));
    }
    if (message == WM_CLOSE && fixture) {
        if (!fixture->closing) { fixture->closing = true; SetTimer(window, 1, fixture->closeDelay, nullptr); }
        return 0;
    }
    if (message == WM_TIMER && w == 1) { DestroyWindow(window); return 0; }
    if (message == WM_TIMER && w == 2) { PostQuitMessage(9); return 0; }
    if (message == WM_TIMER && w == 3 && fixture && !fixture->statusFile.empty()) {
        DWORD explorer = 0; GetWindowThreadProcessId(FindWindowW(L"Shell_TrayWnd", nullptr), &explorer);
        ++fixture->proofTicks;
        const bool applied = fixture->proofTicks >= 4 && explorer;
        const auto temporary = std::filesystem::path(fixture->statusFile.wstring() + L".tmp");
        {
            std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
            stream << nlohmann::json{{"schemaVersion", 1}, {"pid", GetCurrentProcessId()}, {"explorerPid", explorer},
                {"serviceReady", true}, {"effectStatus", applied ? "applied" : "pending"}, {"stage", "synthetic-fixture"},
                {"hresult", 0}, {"registeredTaskbars", 1}, {"backgrounds", 1}, {"appliedTaskbars", applied ? 1 : 0}}.dump();
        }
        MoveFileExW(temporary.c_str(), fixture->statusFile.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
        return 0;
    }
    if (message == WM_DESTROY) { PostQuitMessage(fixture ? fixture->exitCode : 0); return 0; }
    return DefWindowProcW(window, message, w, l);
}
int RunCoreFixture(bool neverReady, std::filesystem::path statusFile = {}, int exitCode = 0) {
    FixtureWindow fixture; fixture.closeDelay = 350;
    fixture.exitCode = exitCode;
    fixture.statusFile = std::move(statusFile);
    WNDCLASSEXW type{}; type.cbSize = sizeof(type); type.hInstance = GetModuleHandleW(nullptr);
    type.lpfnWndProc = CoreFixtureWindow;
    type.lpszClassName = neverReady ? L"LumeNotReadyCoreFixture" : L"TrayWindow";
    if (!RegisterClassExW(&type)) return 2;
    const auto window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, type.lpszClassName,
        L"Lume isolated lifecycle fixture", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, type.hInstance, &fixture);
    if (!window || !SetTimer(window, 2, 10000, nullptr)) return 3;
    if (!fixture.statusFile.empty() && !SetTimer(window, 3, 200, nullptr)) return 4;
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) { TranslateMessage(&message); DispatchMessageW(&message); }
    if (IsWindow(window)) DestroyWindow(window);
    return static_cast<int>(message.wParam);
}
bool PopupDialogRegression() {
    std::atomic_bool cancel{false};
    TaskbarCoreTimings timings;
    timings.startTimeoutMs = 3000; timings.readySettleMs = 0;
    timings.waitSliceMs = 10; timings.stopTimeoutMs = 1000;
    timings.xamlWaitMs = 0;
    int launches = 0;
    bool popup = true;
    TaskbarCoreProcess core(cancel, [&](bool, TaskbarCoreLaunch& launch) {
        ++launches;
        launch.executable = FixtureExecutable();
        launch.arguments = popup ? L"--taskbar-popup-fixture" : L"--taskbar-core-fixture delayed-close";
        return Error::None;
    }, timings);
    Check(core.Start() == Error::CoreFailure && launches == 1,
          "a real isolated core dialog is classified as one terminal failure");
    Check(Wait([&] { return !core.Alive(); }, 2500),
          "production dialog guard dismisses the private child's error dialog");
    Check(core.Start() == Error::CoreFailure && launches == 1,
          "a dismissed core dialog cannot trigger another start");
    Check(core.Stop(true) == Error::CoreFailure && launches == 1,
          "recovery after a dismissed core dialog does not relaunch it");
    core.ResetFailure(); popup = false;
    Check(core.Start() == Error::None && launches == 2,
          "explicit retry after the dialog failure starts a repaired fixture");
    Check(core.Stop(false) == Error::None && launches == 2,
          "repaired fixture shuts down without a replacement process");
    return true;
}
bool RunPopupRegressionOnPrivateDesktop() {
    wchar_t path[32768]{};
    Check(GetModuleFileNameW(nullptr, path, 32768) != 0, "locate popup regression executable");
    const std::wstring desktopName = L"LumeTaskbarPopupRegression." + std::to_wstring(GetCurrentProcessId());
    HDESK desktop = CreateDesktopW(desktopName.c_str(), nullptr, nullptr, 0,
        GENERIC_ALL, nullptr);
    Check(desktop != nullptr, "create private popup regression desktop");
    STARTUPINFOW startup{}; startup.cb = sizeof(startup);
    startup.lpDesktop = const_cast<LPWSTR>(desktopName.c_str());
    PROCESS_INFORMATION process{};
    std::wstring command = L"\"" + std::wstring(path) + L"\" --popup-regression-worker";
    const bool started = CreateProcessW(path, command.data(), nullptr, nullptr, FALSE,
        CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process) != FALSE;
    if (!started) {
        CloseDesktop(desktop);
        Check(false, "launch popup regression worker on private desktop");
    }
    if (started) {
        const auto result = WaitForSingleObject(process.hProcess, 15000);
        if (result != WAIT_OBJECT_0) {
            TerminateProcess(process.hProcess, 97);
            WaitForSingleObject(process.hProcess, 1000);
        }
        DWORD code = 1; GetExitCodeProcess(process.hProcess, &code);
        CloseHandle(process.hThread); CloseHandle(process.hProcess);
        CloseDesktop(desktop);
        Check(result == WAIT_OBJECT_0, "popup regression worker exits on its private desktop");
        Check(code == 0, "popup regression worker passes its isolated assertions");
    }
    return started;
}
bool ProcessLifecycleRegression() {
    wchar_t path[32768]{};
    Check(GetModuleFileNameW(nullptr, path, 32768) != 0, "locate isolated core fixture executable");
    std::atomic_bool cancel{false};
    TaskbarCoreTimings timings; timings.startTimeoutMs = 2000; timings.readySettleMs = 0;
    timings.waitSliceMs = 10; timings.stopTimeoutMs = 80;
    timings.xamlWaitMs = 0;
    bool passed = true;
    const auto expect = [&](bool value, const char* text) {
        if (!value) { passed = false; std::cerr << "FAIL: " << text << '\n'; }
    };
    expect(TaskbarCoreDialogError(L"Failed to initialize XAML Diagnostics.\r\n0x80070005: Access is denied.") == Error::CoreAccessDenied,
           "reported XAML access denial has a distinct error");
    expect(TaskbarCoreDialogError(L"Failed to initialize XAML Diagnostics.\n0X80070005: 拒绝访问。") == Error::CoreAccessDenied,
           "HRESULT classification does not depend on the Windows message language");
    expect(TaskbarCoreDialogError(L"Lume Taskbar Core 已更新。请重启 Windows 以使用最新版本。") == Error::CoreRestartRequired,
           "a loaded old module is distinct from an arbitrary process exit");
    expect(TaskbarCoreDialogError(L"Failed to initialize XAML Diagnostics. 0x80070102: The wait operation timed out.") == Error::CoreAttachTimeout,
           "upstream handshake timeout has its own diagnostic");
    for (const auto text : {L"Failed to initialize XAML Diagnostics. 0x800401E3", L"Other stage: 0x80070005",
                            L"Failed to initialize XAML Diagnostics. 0x800700050"})
        expect(TaskbarCoreDialogError(text) == Error::CoreFailure, "unknown XAML dialog failures become terminal until explicit retry");
    expect(TaskbarCoreDialogError(L"") == Error::CoreFailure,
           "an already verified core dialog with empty text still becomes terminal");
    for (const auto dialogError : {Error::CoreFailure, Error::CoreAttachTimeout,
                                  Error::CoreRestartRequired, Error::CoreAccessDenied}) {
        // The input below is synthetic test data. This child exits normally;
        // it never calls XAML Diagnostics or requests access to Explorer.
        int launches = 0;
        std::atomic<Error> failure{dialogError};
        const auto statusFile = std::filesystem::temp_directory_path() /
            (L"lume-taskbar-dialog-status-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
             std::to_wstring(static_cast<int>(dialogError)) + L".json");
        TaskbarCoreProcessApi api;
        api.readDialogFailure = [&](DWORD pid) {
            DWORD explorer = 0; GetWindowThreadProcessId(FindWindowW(L"Shell_TrayWnd", nullptr), &explorer);
            std::ofstream stream(statusFile, std::ios::binary | std::ios::trunc);
            stream << nlohmann::json{{"schemaVersion", 1}, {"pid", pid}, {"explorerPid", explorer},
                {"serviceReady", true}, {"effectStatus", "pending"}, {"stage", "synthetic-ready-after-dialog"},
                {"hresult", 0}, {"registeredTaskbars", 1}, {"backgrounds", 1}, {"appliedTaskbars", 0}}.dump();
            return failure.load();
        };
        auto failureTimings = timings; failureTimings.stopTimeoutMs = 1000;
        failureTimings.readySettleMs = 800;
        bool healthy = false;
        TaskbarCoreProcess core(cancel, [&](bool, TaskbarCoreLaunch& launch) {
            ++launches; launch.executable = path;
            launch.arguments = healthy ? L"--taskbar-core-fixture delayed-close" : L"--taskbar-synthetic-exit";
            if (!healthy) launch.diagnosticsFile = statusFile;
            return Error::None;
        }, failureTimings, api);
        expect(core.Start() == dialogError && launches == 1,
               "synthetic dialog failure is terminal");
        failure = Error::None;
        expect(core.Transparency().stage == "synthetic-ready-after-dialog" && !core.Ready(),
               "matched ready status is readable but cannot acknowledge a dialog-blocked core");
        expect(core.Start() == dialogError && launches == 1,
               "ready status and cleared source input cannot unlock a dialog failure");
        expect(core.Stop(true) == dialogError && launches == 1,
               "restoration never relaunches a core after a dialog failure");
        expect(Wait([&] { return !core.Alive(); }, 1500), "synthetic dialog child exits normally");
        expect(core.Stop(true) == dialogError && core.Start(true) == dialogError && launches == 1,
               "recovery remains blocked after the dialog child's exit");
        failure = Error::None; healthy = true; core.ResetFailure();
        expect(core.Start() == Error::None && core.Ready() && launches == 2,
               "explicit retry permits a repaired environment to start");
        expect(core.Stop(false) == Error::None && !core.HasProcess(),
               "successful explicit retry still performs normal shutdown");
        std::error_code removed; std::filesystem::remove(statusFile, removed);
    }
    {
        int launches = 0;
        TaskbarCoreProcess core(cancel, [&](bool, TaskbarCoreLaunch& launch) {
            ++launches; launch.executable = path; launch.arguments = L"--taskbar-synthetic-exit";
            return Error::None;
        }, timings);
        expect(core.Start() == Error::CoreFailure && launches == 1,
               "unreported child exit is terminal even when no dialog was sampled");
        expect(core.Start() == Error::CoreFailure && core.Stop(true) == Error::CoreFailure &&
               core.Start(true) == Error::CoreFailure && launches == 1,
               "an early manually dismissed dialog or unknown exit cannot relaunch through recovery");
    }
    {
        // Reset must retire the already exited child before forgetting its
        // failure. Otherwise Stop(true) reads that child's still-fresh failed
        // report and silently locks the explicitly requested recovery again.
        const auto statusFile = std::filesystem::temp_directory_path() /
            (L"lume-taskbar-reset-recovery-" + std::to_wstring(GetCurrentProcessId()) + L".json");
        int launches = 0; bool healthy = false;
        TaskbarCoreProcessApi api;
        api.readDialogFailure = [&](DWORD pid) {
            if (healthy) return Error::None;
            DWORD explorer = 0; GetWindowThreadProcessId(FindWindowW(L"Shell_TrayWnd", nullptr), &explorer);
            std::ofstream stream(statusFile, std::ios::binary | std::ios::trunc);
            stream << nlohmann::json{{"schemaVersion", 1}, {"pid", pid}, {"explorerPid", explorer},
                {"serviceReady", false}, {"effectStatus", "failed"}, {"stage", "synthetic-old-failure"},
                {"hresult", static_cast<std::int32_t>(0x800401E3u)},
                {"registeredTaskbars", 0}, {"backgrounds", 0}, {"appliedTaskbars", 0}}.dump();
            return Error::CoreFailure;
        };
        auto recoveryTimings = timings; recoveryTimings.stopTimeoutMs = 1000;
        TaskbarCoreProcess core(cancel, [&](bool, TaskbarCoreLaunch& launch) {
            ++launches; launch.executable = path;
            launch.arguments = healthy ? L"--taskbar-core-fixture delayed-close" : L"--taskbar-synthetic-exit";
            if (!healthy) launch.diagnosticsFile = statusFile;
            return Error::None;
        }, recoveryTimings, api);
        expect(core.Start() == Error::CoreFailure && Wait([&] { return !core.Alive(); }, 1500),
               "reset-recovery fixture leaves a fresh failed report and an exited child");
        healthy = true; core.ResetFailure();
        expect(core.Stop(true) == Error::None && launches == 2 && !core.HasProcess(),
               "explicit reset permits healthy recovery without rereading the old child's failure");
        std::error_code removed; std::filesystem::remove(statusFile, removed);
    }
    {
        std::atomic_bool attemptCancelled{false};
        int launches = 0;
        observedChildCreated = false;
        TaskbarCoreProcess core(attemptCancelled, [&](bool, TaskbarCoreLaunch& launch) {
            ++launches; launch.executable = path; launch.arguments = L"--taskbar-synthetic-exit";
            return Error::None;
        }, timings, ObservedApi());
        std::thread cancellation([&] {
            if (Wait([&] { return observedChildCreated.load(); })) attemptCancelled = true;
        });
        const auto first = core.Start(); cancellation.join();
        expect(first == Error::Cancelled && launches == 1,
               "first startup can be cancelled while its owned child is alive");
        expect(Wait([&] { return !core.Alive(); }, 1500),
               "cancelled fixture child exits before the next request");
        attemptCancelled = false;
        expect(core.Start() == Error::CoreFailure && launches == 1,
               "ordinary start after cancelled child's exit cannot discard it and launch again");
        expect(core.Stop(true) == Error::CoreFailure && launches == 1,
               "cancelled-child exit also remains locked through recovery");
    }
    for (const bool delayedExit : {false, true}) {
        int launches = 0;
        auto shutdownTimings = timings; shutdownTimings.stopTimeoutMs = delayedExit ? 80 : 1000;
        TaskbarCoreProcess core(cancel, [&](bool, TaskbarCoreLaunch& launch) {
            ++launches; launch.executable = path; launch.arguments = L"--taskbar-core-fixture fail-close";
            return Error::None;
        }, shutdownTimings);
        expect(core.Start() == Error::None && core.Ready(), "nonzero shutdown fixture first becomes ready");
        if (delayedExit) {
            expect(core.Stop(false) == Error::CoreStop,
                   "delayed nonzero shutdown first exceeds its normal stop deadline");
            expect(Wait([&] { return !core.Alive(); }, 1500), "delayed failed shutdown actually exits");
            expect(core.Start() == Error::CoreFailure && launches == 1,
                   "ordinary start cannot replace a delayed nonzero shutdown child");
        } else {
            expect(core.Stop(false) == Error::CoreFailure && launches == 1,
                   "nonzero child exit during requested shutdown becomes terminal");
        }
        expect(core.Stop(true) == Error::CoreFailure && core.Start(true) == Error::CoreFailure && launches == 1,
               "failed requested shutdown cannot restart the child through recovery");
    }
    HANDLE containedChild = nullptr;
    {
        int launches = 0;
        TaskbarCoreProcess core(cancel, [&](bool, TaskbarCoreLaunch& launch) {
            ++launches; launch.executable = path; launch.arguments = L"--taskbar-core-fixture never-ready";
            return Error::None;
        }, timings);
        expect(core.Start() == Error::CoreStart && core.Alive() && !core.Ready(),
               "real core fixture stays alive without ready window");
        expect(core.Start() == Error::CoreStart && launches == 1,
               "retry cannot report a live but never-ready core as successfully started");
        Check(DuplicateHandle(GetCurrentProcess(), reinterpret_cast<HANDLE>(core.ExitSignal()),
                              GetCurrentProcess(), &containedChild, SYNCHRONIZE, FALSE, 0) != FALSE,
              "retain only a wait handle for verifying job containment");
    }
    expect(WaitForSingleObject(containedChild, 3000) == WAIT_OBJECT_0,
           "job destruction terminates the never-ready child");
    CloseHandle(containedChild);
    {
        int launches = 0;
        TaskbarCoreProcess core(cancel, [&](bool, TaskbarCoreLaunch& launch) {
            ++launches; launch.executable = path; launch.arguments = L"--taskbar-core-fixture delayed-close";
            return Error::None;
        }, timings);
        const auto started = core.Start();
        if (started != Error::None) {
            DWORD code = 0;
            GetExitCodeProcess(reinterpret_cast<HANDLE>(core.ExitSignal()), &code);
            std::cerr << "delayed-close fixture start=" << ErrorName(started)
                      << " alive=" << core.Alive() << " exit=" << code << '\n';
            const auto child = GetProcessId(reinterpret_cast<HANDLE>(core.ExitSignal()));
            EnumWindows([](HWND window, LPARAM wanted) -> BOOL {
                DWORD owner = 0; GetWindowThreadProcessId(window, &owner);
                if (owner == static_cast<DWORD>(wanted)) {
                    wchar_t name[128]{}; GetClassNameW(window, name, 128);
                    std::wcerr << L"fixture hwnd=" << window << L" class=" << name << L'\n';
                }
                return TRUE;
            }, static_cast<LPARAM>(child));
        }
        expect(started == Error::None && core.Alive() && core.Ready(), "real core fixture exposes its own ready window");
        expect(core.Stop(false) == Error::CoreStop, "real core fixture exceeds the first normal-shutdown deadline");
        expect(!core.Ready() && core.Start() == Error::CoreStop,
               "a core already shutting down cannot acknowledge a new enable request");
        expect(WaitForSingleObject(reinterpret_cast<HANDLE>(core.ExitSignal()), 3000) == WAIT_OBJECT_0,
               "the original delayed core really exits after the first deadline");
        expect(core.Stop(false) == Error::None && launches == 1 && !core.HasProcess(),
               "completed delayed normal shutdown is acknowledged without launching another core");
    }
    return passed;
}
}
bool DiagnosticReportRegression() {
    const auto root = std::filesystem::temp_directory_path() /
        (L"lume-taskbar-effect-test-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    Check(std::filesystem::create_directory(root), "create isolated effect report directory");
    const auto file = root / L"status.json";
    nlohmann::json sample{{"schemaVersion", 1}, {"pid", 123}, {"explorerPid", 456},
        {"effectStatus", "applied"}, {"taskbarType", "xaml"}, {"serviceReady", true}, {"stage", "background-verified"},
        {"hresult", 0}, {"registeredTaskbars", 2}, {"backgrounds", 2}, {"appliedTaskbars", 2}};
    const auto write = [&](const nlohmann::json& value) { std::ofstream out(file, std::ios::binary | std::ios::trunc); out << value.dump(); };
    write(sample);
    const auto confirmed = ReadTaskbarCoreDiagnostics(file, 123, 456);
    Check(confirmed.valid && confirmed.serviceReady && confirmed.transparency.effectStatus == "applied" &&
          confirmed.transparency.appliedTaskbars == 2 && confirmed.transparency.taskbarType == "xaml", "only matched, fully applied multi-monitor effect is confirmed");
    Check(!ReadTaskbarCoreDiagnostics(file, 124, 456).valid && !ReadTaskbarCoreDiagnostics(file, 123, 457).valid,
          "old core and restarted Explorer reports are rejected");
    sample["appliedTaskbars"] = 1; write(sample);
    Check(ReadTaskbarCoreDiagnostics(file, 123, 456).transparency.effectStatus != "applied",
          "one applied monitor cannot confirm all monitors");
    sample["registeredTaskbars"] = 0; sample["backgrounds"] = 0; sample["appliedTaskbars"] = 0; write(sample);
    Check(ReadTaskbarCoreDiagnostics(file, 123, 456).transparency.effectStatus != "applied",
          "an empty XAML mapping is never success");
    sample["effectStatus"] = "failed"; sample["hresult"] = static_cast<std::int32_t>(0x80070005); write(sample);
    Check(ReadTaskbarCoreDiagnostics(file, 123, 456).error == Error::CoreAccessDenied, "structured access-denied stage survives missing dialogs");
    sample["hresult"] = static_cast<std::int32_t>(0x80070020); write(sample);
    Check(ReadTaskbarCoreDiagnostics(file, 123, 456).error == Error::CoreRestartRequired, "DLL sharing violation requests one explicit reload");
    sample["hresult"] = static_cast<std::int32_t>(0x80070102); write(sample);
    Check(ReadTaskbarCoreDiagnostics(file, 123, 456).error == Error::CoreAttachTimeout, "structured wait timeout is recognized");
    sample["serviceReady"] = false;
    for (const auto code : {0x800401E3u, 0x80004005u}) {
        sample["hresult"] = static_cast<std::int32_t>(code); write(sample);
        Check(ReadTaskbarCoreDiagnostics(file, 123, 456).error == Error::CoreFailure,
              "failed initialization without a known HRESULT requires explicit retry");
    }
    sample["serviceReady"] = true; write(sample);
    Check(ReadTaskbarCoreDiagnostics(file, 123, 456).error == Error::CoreEffectUnconfirmed,
          "a ready service's transient effect-query failure is not an initialization failure");
    sample["effectStatus"] = "pending"; sample["hresult"] = 0; write(sample);
    const auto handle = CreateFileW(file.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    Check(handle != INVALID_HANDLE_VALUE, "open own synthetic heartbeat for staleness test");
    FILETIME stale{}; GetSystemTimeAsFileTime(&stale);
    ULARGE_INTEGER time{}; time.LowPart = stale.dwLowDateTime; time.HighPart = stale.dwHighDateTime; time.QuadPart -= 100000000ULL;
    stale = {time.LowPart, time.HighPart}; Check(SetFileTime(handle, nullptr, nullptr, &stale) != FALSE, "expire own heartbeat"); CloseHandle(handle);
    Check(!ReadTaskbarCoreDiagnostics(file, 123, 456).valid, "stale success cannot outlive its status heartbeat");
    { std::ofstream out(file, std::ios::binary | std::ios::trunc); out << "{partial"; }
    Check(!ReadTaskbarCoreDiagnostics(file, 123, 456).valid, "partial report remains pending");
    write(sample);
    {
        const auto writer = CreateFileW(file.c_str(), GENERIC_WRITE, FILE_SHARE_READ,
            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        Check(writer != INVALID_HANDLE_VALUE, "hold the in-place writer open");
        Check(!ReadTaskbarCoreDiagnostics(file, 123, 456).valid,
              "a report being written is pending without reading partial JSON");
        CloseHandle(writer);
        Check(ReadTaskbarCoreDiagnostics(file, 123, 456).valid,
              "the next report read recovers after the writer closes");
    }
    {
        std::atomic_bool cancel{false};
        TaskbarCoreTimings limits; limits.startTimeoutMs = 2000; limits.readySettleMs = 0;
        limits.stopTimeoutMs = 1000; limits.waitSliceMs = 10;
        limits.xamlWaitMs = 0;
        TaskbarCoreProcess process(cancel, [&](bool, TaskbarCoreLaunch& launch) {
            launch.executable = FixtureExecutable(); launch.arguments = L"--taskbar-status-fixture";
            launch.diagnosticsFile = file; return Error::None;
        }, limits);
        Check(process.Start() == Error::None && process.Ready(), "real subprocess status handshake confirms service readiness");
        Check(process.Transparency().effectStatus != "inactive", "status channel is read instead of assuming effect from a tray window");
        DWORD explorer = 0; GetWindowThreadProcessId(FindWindowW(L"Shell_TrayWnd", nullptr), &explorer);
        if (explorer) Check(Wait([&] { return process.Transparency().effectStatus == "applied"; }, 1500), "real subprocess heartbeat updates synthetic effect evidence");
        Check(process.Stop(false) == Error::None, "status fixture exits through normal owned shutdown");
    }
    Check(std::filesystem::equivalent(root.parent_path(), std::filesystem::temp_directory_path()), "effect test cleanup boundary");
    std::filesystem::remove_all(root);
    return true;
}
int main(int count, char** args) {
    if (count == 2 && !std::strcmp(args[1], "--popup-regression-worker")) {
        wchar_t desktop[256]{}; DWORD bytes = 0;
        Check(GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_NAME,
            desktop, sizeof(desktop), &bytes) &&
            std::wstring_view(desktop).find(L"LumeTaskbarPopupRegression.") == 0,
            "real popup fixture runs only on its explicitly created private desktop");
        return PopupDialogRegression() ? 0 : 1;
    }
    if (count == 2 && !std::strcmp(args[1], "--popup-regression-only"))
        return RunPopupRegressionOnPrivateDesktop() ? 0 : 1;
    if (count == 2 && !std::strcmp(args[1], "--taskbar-popup-fixture")) {
        wchar_t desktop[256]{}; DWORD bytes = 0;
        Check(GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_NAME,
            desktop, sizeof(desktop), &bytes) &&
            std::wstring_view(desktop).find(L"LumeTaskbarPopupRegression.") == 0,
            "real core error dialog cannot be displayed on the input desktop");
        MessageBoxW(nullptr,
            L"Failed to initialize XAML Diagnostics.\n\n0x800401E3: Operation unavailable",
            L"Lume Taskbar Core - Error", MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
        return 0;
    }
    if (count == 4 && !std::strcmp(args[1], "--taskbar-status-fixture") && !std::strcmp(args[2], "--lume-status-file"))
        return RunCoreFixture(false, std::filesystem::u8path(args[3]));
    if ((count == 2 || (count == 4 && !std::strcmp(args[2], "--lume-status-file"))) &&
        !std::strcmp(args[1], "--taskbar-synthetic-exit")) { Sleep(900); return 0; }
    if (count == 2 && !std::strcmp(args[1], "--taskbar-kernel-fixture")) { Sleep(15000); return 0; }
    if (count == 3 && !std::strcmp(args[1], "--taskbar-atomic-owner-crash"))
        return CrashImmediatelyAfterChildCreation(args[2]);
    if (count == 2 && !std::strcmp(args[1], "--atomic-process-only")) {
        const bool passed = AtomicProcessRegression();
        if (passed) std::cout << "taskbar atomic non-graphical process regressions passed\n";
        return passed ? 0 : 1;
    }
    if (count == 3 && !std::strcmp(args[1], "--taskbar-core-fixture"))
        return RunCoreFixture(!std::strcmp(args[2], "never-ready"), {},
            !std::strcmp(args[2], "fail-close") ? 7 : 0);
    Check(AtomicProcessRegression(), "atomic non-graphical subprocess regressions");
    Check(ProcessLifecycleRegression(), "real subprocess lifecycle regressions");
    Check(DiagnosticReportRegression(), "structured effect report regressions");
    Check(RunPopupRegressionOnPrivateDesktop(), "real core popup regression on a private desktop");
    Files files; Shared shared; std::atomic_int notifications{0};
    TaskbarPaths paths{"taskbar.json", {}, {}};
    {
        TaskbarRuntime guarded(paths);
        Preferences enabled; enabled.enabled = true;
        Check(!guarded.Restore() && !guarded.Apply(enabled) && !guarded.Snapshot().worker &&
              guarded.Snapshot().state.error == Error::SystemEffectsDisabled,
               "verification without an explicit factory or production opt-in cannot create a system port");
    }
    {
        // Fail only this process's private listener window creation. No Explorer
        // window, registered system setting, or real taskbar port is involved.
        WNDCLASSEXW rejected{}; rejected.cbSize = sizeof(rejected);
        rejected.hInstance = GetModuleHandleW(nullptr);
        rejected.lpszClassName = L"LumeTaskbarWatch"; rejected.lpfnWndProc = RejectWatchWindow;
        Check(RegisterClassExW(&rejected) != 0, "install isolated watcher failure fixture");
        Files recoveryFiles; Shared recoveryState; recoveryState.autoHide = true;
        Record recovery; recovery.ownsAutoHide = true;
        RecordStore recoveryStore(recoveryFiles);
        Check(recoveryStore.Save("taskbar.json", recovery), "save pending recovery for failed watcher");
        TaskbarRuntime recoveryRuntime(paths, {}, &recoveryFiles,
            [&](const auto&, const auto& cancel) { return std::make_unique<Port>(recoveryState, cancel); });
        Check(recoveryRuntime.Restore() && Wait([&] { return !recoveryRuntime.Snapshot().worker; }),
              "failed watcher worker settles");
        Check(recoveryRuntime.Shutdown() && !recoveryState.autoHide &&
              !recoveryRuntime.Snapshot().state.pendingRecovery,
              "watcher startup failure cannot skip pending recovery while shutdown reports success");
        Check(recoveryStore.Save("taskbar.json", recovery), "save a second independent recovery failure");
        recoveryState.autoHide = true; recoveryState.failAutoHide = true;
        TaskbarRuntime failedRecovery(paths, {}, &recoveryFiles,
            [&](const auto&, const auto& cancel) { return std::make_unique<Port>(recoveryState, cancel); });
        Check(failedRecovery.Restore() && Wait([&] {
            const auto snapshot = failedRecovery.Snapshot();
            return snapshot.state.pendingRecovery && snapshot.state.error == Error::ApplyAutoHide && !snapshot.applying;
        }), "watch failure keeps failed recovery on its owning worker");
        Check(!failedRecovery.Shutdown() && recoveryState.autoHide &&
              failedRecovery.Snapshot().state.pendingRecovery,
              "failed final recovery returns false and preserves its durable journal");
        Check(recoveryStore.Load("taskbar.json").record.ownsAutoHide,
              "shutdown never clears an unrestored item from durable recovery");
        Check(UnregisterClassW(rejected.lpszClassName, rejected.hInstance) != 0,
              "remove isolated watcher failure fixture");
    }
    RetryRegression(paths);
    TaskbarRuntime runtime(paths, [&] { ++notifications; }, &files,
        [&](const auto&, const auto& cancel) { return std::make_unique<Port>(shared, cancel); });
    Check(runtime.Restore() && !runtime.Snapshot().worker && shared.acquired == 0, "disabled module allocates no worker or system lease");
    Preferences on; on.enabled = true;
    Resources baseline;
    for (int cycle = 0; cycle < 16; ++cycle) {
        Check(runtime.Apply(on), "request enable");
        Check(Wait([&] { return runtime.Snapshot().state.running; }), "enable resolves asynchronously");
        Preferences off = on; off.enabled = false;
        Check(runtime.Apply(off), "request disable");
        Check(Wait([&] { const auto s = runtime.Snapshot(); return !s.worker && !s.applying; }), "disable releases worker");
        Check(runtime.Restore(), "join the completed disabled worker before sampling");
        Check(!shared.autoHide && !runtime.Snapshot().state.pendingRecovery, "original state restored each cycle");
        // Start() joins the previous completed worker before starting the next.
        if (cycle == 3) baseline = Sample();
    }
    const auto final = Sample();
    std::cout << "taskbar isolated resources warm=" << baseline.handles << ',' << baseline.gdi << ','
              << baseline.user << ',' << baseline.threads << ',' << baseline.commit
              << " final=" << final.handles << ',' << final.gdi << ',' << final.user << ','
              << final.threads << ',' << final.commit << '\n';
    Check(final.handles <= baseline.handles + 1 && final.gdi <= baseline.gdi &&
          final.user <= baseline.user && final.threads <= baseline.threads &&
          final.commit <= baseline.commit + 1024 * 1024, "repeated enable/disable releases handles, GUI resources, threads and bounded memory");
    shared.blockStart = true;
    const auto begin = GetTickCount64();
    Check(runtime.Apply(on) && GetTickCount64() - begin < 100, "slow core startup never blocks requester");
    Check(Wait([&] { return shared.active == 1; }), "slow startup entered");
    Preferences off = on; off.enabled = false;
    Check(runtime.Apply(off) && Wait([&] { return !runtime.Snapshot().worker; }),
          "disable cancels unfinished startup and restores journal");
    shared.blockStart = false;
    const auto startsBeforeDemand = shared.starts.load();
    Check(runtime.RequireAutoHide(true) && Wait([&] { return shared.autoHide.load() && runtime.Snapshot().worker; }),
          "auto-hide demand hides the taskbar on a worker while the module is disabled");
    Check(shared.starts == startsBeforeDemand && !runtime.Snapshot().state.preferences.enabled,
          "demand never starts transparency or changes saved preferences");
    Check(runtime.RevealForTray(250)&&Wait([&]{return !shared.autoHide.load()&&!runtime.Snapshot().applying;}),
          "explicit tray action temporarily overrides Dock hiding asynchronously");
    Check(Wait([&]{return shared.autoHide.load();})&&shared.starts==startsBeforeDemand&&
          !runtime.Snapshot().state.preferences.enabled,
          "expired tray visibility lease restores hiding and retains disabled transparency");
    Check(runtime.RequireAutoHide(false) &&
          Wait([&] { const auto s = runtime.Snapshot(); return !shared.autoHide && !s.worker && !s.applying; }),
          "withdrawn demand restores the taskbar and releases the worker");
    Check(runtime.Apply(on) && Wait([&] { return runtime.Snapshot().state.running; }), "re-enable after cancelled start");
    Check(runtime.Shutdown() && !shared.autoHide && shared.active == 0, "shutdown restores and joins owned worker");
    Check(notifications > 0 && !runtime.Apply(on), "completion is reported and shutdown is terminal");
    {
        Files queuedFiles; Shared queuedState; queuedState.blockStart = true;
        TaskbarRuntime queued(paths, {}, &queuedFiles,
            [&](const auto&, const auto& cancel) { return std::make_unique<Port>(queuedState, cancel); });
        Check(queued.Apply(on) && Wait([&] { return queuedState.active == 1; }),
              "shutdown persistence fixture starts an in-flight apply");
        auto visible = on; visible.enabled = false; visible.transparentTaskbar = false;
        visible.autoHideTaskbar = false; visible.hideBehavior = HideBehavior::FullyHidden;
        Check(queued.Apply(visible) && queued.Shutdown(), "shutdown finishes the latest accepted preferences");
        RecordStore queuedStore(queuedFiles); const auto saved = queuedStore.Load("taskbar.json");
        Check(saved.state == LoadState::Loaded && saved.record.preferences == visible &&
              !HasRecovery(saved.record) && !queuedState.autoHide && queuedState.active == 0,
              "cancelled startup retains final unchecked settings and restores system ownership");
        TaskbarRuntime restarted(paths, {}, &queuedFiles,
            [&](const auto&, const auto& cancel) { return std::make_unique<Port>(queuedState, cancel); });
        Check(restarted.Snapshot().state.preferences == visible && restarted.Restore() &&
              !restarted.Snapshot().worker && restarted.Shutdown(), "queued false choices remain disabled next launch");
    }
    {
        Files classicFiles; std::atomic_int writes{0};
        TaskbarRuntime classic(paths, {}, &classicFiles,
            [&](const auto&, const auto&) { return std::make_unique<ClassicPort>(writes); });
        Preferences transparent; transparent.enabled = true; transparent.transparentTaskbar = true;
        transparent.autoHideTaskbar = false;
        Check(classic.Apply(transparent) && Wait([&] { return classic.Snapshot().state.running; }),
              "classic transparency starts");
        Check(Wait([&] { return writes >= 8; }, 2000),
              "classic accent is maintained without shell events");
        Check(classic.Shutdown(), "classic shutdown restores accent");
        const int stopped = writes;
        Sleep(250);
        Check(writes == stopped, "classic maintenance stops after shutdown");
    }
    std::cout << "taskbar runtime passed\n";
}
