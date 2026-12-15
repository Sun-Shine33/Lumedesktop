#include "platform/windows/organizer/organizer_icon_client.h"
#include "platform/windows/organizer/organizer_icon_protocol.h"
#include "platform/windows/diagnostics/runtime_log.h"
#include <objbase.h>
#include <ole2.h>
#include <oleauto.h>
#include <exdisp.h>
#include <servprov.h>
#include <shldisp.h>
#include <shlobj.h>
#include <shlguid.h>
#include <wrl/client.h>
#include <filesystem>
#include <system_error>
#include <thread>

namespace lume::platform::windows {
namespace {
using Microsoft::WRL::ComPtr;

bool DrivePath(const std::wstring& path) {
    if (path.size() < 3 || path.size() >= organizer_icon_ipc::MaxPath ||
        path.find(L'\0') != std::wstring::npos) return false;
    const wchar_t drive = path[0];
    return ((drive >= L'A' && drive <= L'Z') || (drive >= L'a' && drive <= L'z')) &&
        path[1] == L':' && (path[2] == L'\\' || path[2] == L'/') &&
        path.find(L':', 2) == std::wstring::npos;
}

bool HasExtension(const std::wstring& path, const wchar_t* extension) {
    return path.size() > 4 && _wcsicmp(path.c_str() + path.size() - 4, extension) == 0;
}

bool FixedDrive(const std::wstring& path) {
    if (!DrivePath(path)) return false;
    const wchar_t root[]{path[0], L':', L'\\', L'\0'};
    return GetDriveTypeW(root) == DRIVE_FIXED;
}

bool OrdinaryFile(const std::wstring& path) {
    if (!FixedDrive(path)) return false;
    const auto attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES &&
        !(attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE));
}

bool Eligible(const std::wstring& path) {
    if (!OrdinaryFile(path)) return false;
    if (HasExtension(path, L".exe")) return true;
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> file;
    ComPtr<IShellLinkDataList> data;
    DWORD flags = 0;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(link.GetAddressOf()))) ||
        FAILED(link.As(&file)) || FAILED(file->Load(path.c_str(), STGM_READ)) ||
        FAILED(link.As(&data)) || FAILED(data->GetFlags(&flags)) ||
        (flags & (SLDF_HAS_DARWINID | SLDF_RUNAS_USER))) return false;

    wchar_t buffer[organizer_icon_ipc::MaxPath]{};
    // Read link metadata without resolving or updating the original shortcut.
    if (link->GetPath(buffer, ARRAYSIZE(buffer), nullptr, SLGP_RAWPATH) != S_OK) return false;
    const std::wstring target(buffer);
    if (!HasExtension(target, L".exe") || !OrdinaryFile(target)) return false;
    buffer[0] = L'\0';
    return SUCCEEDED(link->GetWorkingDirectory(buffer, ARRAYSIZE(buffer))) &&
        (!buffer[0] || FixedDrive(buffer));
}

struct ProcessToken {
    HANDLE handle = nullptr;
    ~ProcessToken() { if (handle) CloseHandle(handle); }
};

bool DesktopToken(HANDLE process, LUID& logon) {
    ProcessToken token;
    if (!OpenProcessToken(process, TOKEN_QUERY, &token.handle) || IsTokenRestricted(token.handle)) return false;
    TOKEN_STATISTICS statistics{};
    alignas(TOKEN_MANDATORY_LABEL) BYTE label[sizeof(TOKEN_MANDATORY_LABEL) + SECURITY_MAX_SID_SIZE]{};
    DWORD size = 0;
    if (!GetTokenInformation(token.handle, TokenStatistics, &statistics, sizeof(statistics), &size) ||
        !GetTokenInformation(token.handle, TokenIntegrityLevel, label, sizeof(label), &size)) return false;
    const auto sid = reinterpret_cast<const TOKEN_MANDATORY_LABEL*>(label)->Label.Sid;
    if (!IsValidSid(sid) || *GetSidSubAuthorityCount(sid) != 1 ||
        *GetSidSubAuthority(sid, 0) != SECURITY_MANDATORY_MEDIUM_RID) return false;
    logon = statistics.AuthenticationId;
    return true;
}

bool SameDesktopLogon(DWORD pid) {
    LUID current{}, explorer{};
    if (!DesktopToken(GetCurrentProcess(), current)) return false;
    ProcessToken process{OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)};
    return process.handle && DesktopToken(process.handle, explorer) &&
        current.LowPart == explorer.LowPart && current.HighPart == explorer.HighPart;
}

bool DesktopShell(DWORD pid, ComPtr<IShellDispatch2>& shell) {
    ComPtr<IShellWindows> windows;
    if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER,
        IID_PPV_ARGS(windows.GetAddressOf())))) return false;
    VARIANT location{}, empty{};
    location.vt = VT_I4;
    location.lVal = CSIDL_DESKTOP;
    long window = 0;
    ComPtr<IDispatch> desktop;
    if (windows->FindWindowSW(&location, &empty, SWC_DESKTOP, &window, SWFO_NEEDDISPATCH,
        desktop.GetAddressOf()) != S_OK || !desktop) return false;
    DWORD desktopPid = 0;
    GetWindowThreadProcessId(reinterpret_cast<HWND>(static_cast<INT_PTR>(window)), &desktopPid);
    if (desktopPid != pid) return false;
    ComPtr<IServiceProvider> service;
    ComPtr<IShellBrowser> browser;
    ComPtr<IShellView> view;
    ComPtr<IDispatch> background, application;
    ComPtr<IShellFolderViewDual> folder;
    return SUCCEEDED(desktop.As(&service)) &&
        SUCCEEDED(service->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(browser.GetAddressOf()))) &&
        SUCCEEDED(browser->QueryActiveShellView(view.GetAddressOf())) &&
        SUCCEEDED(view->GetItemObject(SVGIO_BACKGROUND, IID_PPV_ARGS(background.GetAddressOf()))) &&
        SUCCEEDED(background.As(&folder)) && SUCCEEDED(folder->get_Application(application.GetAddressOf())) &&
        application && SUCCEEDED(application.As(&shell));
}

// False means nothing was sent to Explorer, so an isolated host can still
// handle the request. A call that reached Explorer is never repeated.
bool DispatchThroughDesktop(const std::wstring& target) {
    const auto initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (FAILED(initialized)) return false;
    struct Apartment { ~Apartment() { CoUninitialize(); } } apartment;
    DWORD desktopPid = 0;
    GetWindowThreadProcessId(GetShellWindow(), &desktopPid);
    if (!desktopPid || !SameDesktopLogon(desktopPid) || !Eligible(target)) return false;

    ComPtr<IShellDispatch2> shell;
    if (!DesktopShell(desktopPid, shell)) return false;
    auto workingDirectory = std::filesystem::path(target).parent_path().wstring();
    using Bstr = std::unique_ptr<wchar_t, decltype(&SysFreeString)>;
    const Bstr file(SysAllocString(target.c_str()), SysFreeString);
    const Bstr directory(SysAllocString(workingDirectory.c_str()), SysFreeString);
    const Bstr open(SysAllocString(L"open"), SysFreeString);
    if (!file || !directory || !open) return false;

    VARIANT args{}, cwd{}, verb{}, show{};
    cwd.vt = VT_BSTR;
    cwd.bstrVal = directory.get();
    verb.vt = VT_BSTR;
    verb.bstrVal = open.get();
    show.vt = VT_I4;
    show.lVal = SW_SHOWNORMAL;
    CoAllowSetForegroundWindow(shell.Get(), nullptr);
    const auto result = shell->ShellExecute(file.get(), args, cwd, verb, show);
    if (FAILED(result))
        diag::Log("organizer", "Desktop launch request failed, HRESULT " + std::to_string(result));
    return true;
}

// A blocked desktop Shell can hold a worker. Bound concurrent automation and
// use the isolated path once all slots are busy.
constexpr unsigned maxDesktopLaunches = 4;
std::atomic_uint desktopLaunches{0};
}  // namespace

bool OpenDesktopApplication(const std::wstring& target) {
    if (!DrivePath(target) || (!HasExtension(target, L".exe") && !HasExtension(target, L".lnk")))
        return OpenOrganizerTarget(target);

    if (desktopLaunches.fetch_add(1) >= maxDesktopLaunches) {
        --desktopLaunches;
        return OpenOrganizerTarget(target);
    }
    try {
        std::thread([target] {
            struct LaunchSlot { ~LaunchSlot() { --desktopLaunches; } } slot;
            try {
                if (!DispatchThroughDesktop(target)) OpenOrganizerTarget(target);
            } catch (...) {
                // An unexpected error may have occurred after dispatch.
                diag::Log("organizer", "Desktop launch worker failed");
            }
        }).detach();
        return true;
    } catch (const std::system_error&) {
        --desktopLaunches;
    } catch (const std::bad_alloc&) {
        --desktopLaunches;
    }
    return OpenOrganizerTarget(target);
}
}  // namespace lume::platform::windows
