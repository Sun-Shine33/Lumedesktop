#include "platform/windows/organizer/organizer_icon_protocol.h"
#include "platform/windows/organizer/dock_shell_menu.h"
#include "platform/windows/organizer/shell_open.h"
#include "platform/windows/windows_settings.h"
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <objbase.h>
#include <wincodec.h>
#include <algorithm>
#include <cerrno>
#include <cwchar>
#include <string_view>
#include <vector>

namespace {
using namespace lume::platform::windows::organizer_icon_ipc;
using lume::platform::windows::AppendDockShellMenu;
using lume::platform::windows::DockShellMenuAction;
using lume::platform::windows::DockShellMenuOptions;
using lume::platform::windows::ValidDockShellMenuOptions;
template<class T>struct Com {
    T* value=nullptr;
    ~Com(){if(value)value->Release();}
    T** Put(){return &value;}
    T* operator->()const{return value;}
};
struct Icon {HICON value=nullptr;~Icon(){if(value)DestroyIcon(value);}};
struct Bitmap {HBITMAP value=nullptr;~Bitmap(){if(value)DeleteObject(value);}};
HANDLE Inherited(const wchar_t* argument) {
    if(!argument||!*argument)return nullptr;
    for(auto* p=argument;*p;++p)if(*p<L'0'||*p>L'9')return nullptr;
    wchar_t* end=nullptr;
    const auto value=wcstoull(argument,&end,10);
    if(!end||*end||!value||value>UINTPTR_MAX)return nullptr;
    return reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(value));
}
bool CopyPixels(IWICImagingFactory* factory,IWICBitmapSource* source,Message& message) {
    Com<IWICFormatConverter> converted;
    UINT width=0,height=0;
    if(FAILED(source->GetSize(&width,&height))||!width||!height||width>MaxSide||height>MaxSide||
       FAILED(factory->CreateFormatConverter(converted.Put()))||
       FAILED(converted->Initialize(source,GUID_WICPixelFormat32bppPBGRA,
            WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom))||
       FAILED(converted->CopyPixels(nullptr,width*4,width*height*4,
            reinterpret_cast<BYTE*>(message.pixels))))return false;
    bool visible=false;
    for(std::size_t i=0;i<static_cast<std::size_t>(width)*height;++i) {
        const auto color=message.pixels[i],alpha=color>>24;
        if(((color>>16)&255)>alpha||((color>>8)&255)>alpha||(color&255)>alpha)return false;
        visible=visible||alpha!=0;
    }
    if(!visible)return false;
    message.width=width;message.height=height;return true;
}
bool ShellImage(IWICImagingFactory* factory,const wchar_t* path,Message& message) {
#ifdef LUME_ICON_TEST_FIXTURE
    // Exercise the native resource/target fallbacks without changing Shell
    // registrations or the user's shortcuts.
    if(std::wstring_view(path).find(L"shell-unavailable")!=std::wstring_view::npos)return false;
#endif
    Com<IShellItemImageFactory> image;Com<IWICBitmap> source;Bitmap bitmap;
    const auto attributes=GetFileAttributesW(path);
    const bool folder=attributes!=INVALID_FILE_ATTRIBUTES&&(attributes&FILE_ATTRIBUTE_DIRECTORY);
    const auto flags=folder?SIIGBF_RESIZETOFIT:SIIGBF_ICONONLY;
    // Match the original organizer: the shell item owns custom shortcut icon
    // indexes and folder artwork. SHGFI_ICON bakes in a shortcut arrow and
    // returns the system large-icon metric, which is too small for 44 DIP.
    if(FAILED(SHCreateItemFromParsingName(path,nullptr,IID_PPV_ARGS(image.Put())))||
        FAILED(image->GetImage({static_cast<LONG>(message.requestedSide),
            static_cast<LONG>(message.requestedSide)},flags,&bitmap.value))||!bitmap.value)return false;
    if(SUCCEEDED(factory->CreateBitmapFromHBITMAP(bitmap.value,nullptr,
        WICBitmapUsePremultipliedAlpha,source.Put()))&&CopyPixels(factory,source.value,message))return true;
    // Some folder thumbnail providers return straight-alpha pixels. Keep the
    // usual Shell icon bytes unchanged, but normalize that representation
    // when the premultiplied validation fails.
    Com<IWICBitmap> straightAlpha;
    return SUCCEEDED(factory->CreateBitmapFromHBITMAP(bitmap.value,nullptr,
        WICBitmapUseAlpha,straightAlpha.Put()))&&CopyPixels(factory,straightAlpha.value,message);
}
bool ResourceIcon(IWICImagingFactory* factory,const wchar_t* path,int index,Message& message,bool localOnly=false) {
    wchar_t expanded[MaxPath]{};
    const auto length=ExpandEnvironmentStringsW(path,expanded,static_cast<DWORD>(MaxPath));
    if(!length||length>MaxPath)return false;
    if(localOnly) {
        if(expanded[1]!=L':'||(expanded[2]!=L'\\'&&expanded[2]!=L'/'))return false;
        const wchar_t root[]{expanded[0],L':',L'\\',L'\0'};
        const auto type=GetDriveTypeW(root);
        if(type!=DRIVE_FIXED&&type!=DRIVE_REMOVABLE&&type!=DRIVE_CDROM&&type!=DRIVE_RAMDISK)return false;
    }
    Icon icon;Com<IWICBitmap> source;
    return SUCCEEDED(SHDefExtractIconW(expanded,index,0,&icon.value,nullptr,message.requestedSide))&&icon.value&&
        SUCCEEDED(factory->CreateBitmapFromHICON(icon.value,source.Put()))&&
        CopyPixels(factory,source.value,message);
}
bool HasExtension(const wchar_t* path,const wchar_t* extension) {
    const auto* dot=wcsrchr(path,L'.');
    return dot&&_wcsicmp(dot,extension)==0;
}
bool NativeAppIcon(const wchar_t* path) {
    return HasExtension(path,L".exe")||HasExtension(path,L".ico");
}
bool InternetShortcutIcon(IWICImagingFactory* factory,Message& message) {
    constexpr auto section=L"InternetShortcut";
    wchar_t icon[MaxPath]{};
    const auto length=GetPrivateProfileStringW(section,L"IconFile",L"",icon,static_cast<DWORD>(MaxPath),message.path);
    if(!length||length>=MaxPath-1)return false;
    wchar_t rawIndex[24]{};
    const auto indexLength=GetPrivateProfileStringW(section,L"IconIndex",L"0",rawIndex,ARRAYSIZE(rawIndex),message.path);
    if(!indexLength||indexLength>=ARRAYSIZE(rawIndex)-1)return false;
    wchar_t* end=nullptr;
    errno=0;
    const auto index=wcstol(rawIndex,&end,10);
    if(end==rawIndex||*end||errno==ERANGE)return false;
    // Steam and other Internet shortcuts can supply a real local icon.
    // Prefer that resource over the Shell image list's framed small icon.
    return ResourceIcon(factory,icon,static_cast<int>(index),message,true);
}
bool ExtractImage(IWICImagingFactory* factory,Message& message) {
    using namespace lume::platform::windows;
    if (_wcsicmp(message.path, WindowsSettingsImage().c_str()) == 0) {
        const auto app = std::wstring(L"shell:AppsFolder\\") + WindowsSettingsAppId;
        if (ShellImage(factory, app.c_str(), message)) return true;
    }
    if(HasExtension(message.path,L".lnk")) {
        Com<IShellLinkW> shortcut;Com<IPersistFile> file;
        if(SUCCEEDED(CoCreateInstance(CLSID_ShellLink,nullptr,CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(shortcut.Put())))&&
           SUCCEEDED(shortcut->QueryInterface(IID_PPV_ARGS(file.Put())))&&
           SUCCEEDED(file->Load(message.path,STGM_READ))) {
            wchar_t target[MaxPath]{};int index=0;
            const bool hasTarget=SUCCEEDED(shortcut->GetPath(target,static_cast<int>(MaxPath),nullptr,SLGP_RAWPATH))&&*target;
            wchar_t icon[MaxPath]{};
            const bool hasCustom=SUCCEEDED(shortcut->GetIconLocation(icon,static_cast<int>(MaxPath),&index))&&*icon;
            // The Shell image list can wrap undersized app icons in a faint
            // square. Read the actual resource, retaining custom icon indices.
            if(hasCustom&&ResourceIcon(factory,icon,index,message))return true;
            if(!hasCustom&&hasTarget&&NativeAppIcon(target)&&ResourceIcon(factory,target,0,message))return true;
            if(ShellImage(factory,message.path,message))return true;
            return hasTarget&&(ShellImage(factory,target,message)||ResourceIcon(factory,target,0,message));
        }
    }
    if(HasExtension(message.path,L".url")&&InternetShortcutIcon(factory,message))return true;
    if(NativeAppIcon(message.path)&&ResourceIcon(factory,message.path,0,message))return true;
    return ShellImage(factory,message.path,message)||ResourceIcon(factory,message.path,0,message);
}
void NormalizeArtwork(IWICImagingFactory* factory,Message& message) {
    const unsigned width=message.width,height=message.height,side=message.requestedSide;
    unsigned left=width,top=height,right=0,bottom=0;
    for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x) {
        if((message.pixels[y*width+x]>>24)<48)continue;
        left=std::min(left,x);top=std::min(top,y);right=std::max(right,x+1);bottom=std::max(bottom,y+1);
    }
    if(right<=left||bottom<=top)return;
    const auto artwork=std::max(right-left,bottom-top);
    const auto canvas=std::max(width,height);
    if(artwork*100>=canvas*86)return;
    // Keep a small margin for antialiasing and shadow around the visible art.
    const unsigned pad=std::max(1u,artwork/32);
    left=left>pad?left-pad:0;top=top>pad?top-pad:0;
    right=std::min(width,right+pad);bottom=std::min(height,bottom+pad);
    const unsigned cropWidth=right-left,cropHeight=bottom-top;
    const unsigned longest=std::max(cropWidth,cropHeight);
    const unsigned outWidth=std::max(1u,(cropWidth*side+longest/2)/longest);
    const unsigned outHeight=std::max(1u,(cropHeight*side+longest/2)/longest);
    Com<IWICBitmap> bitmap;Com<IWICBitmapClipper> clip;Com<IWICBitmapScaler> scaler;
    WICRect crop{static_cast<INT>(left),static_cast<INT>(top),static_cast<INT>(cropWidth),static_cast<INT>(cropHeight)};
    if(FAILED(factory->CreateBitmapFromMemory(width,height,GUID_WICPixelFormat32bppPBGRA,width*4,width*height*4,
            reinterpret_cast<BYTE*>(message.pixels),bitmap.Put()))||
       FAILED(factory->CreateBitmapClipper(clip.Put()))||FAILED(clip->Initialize(bitmap.value,&crop))||
       FAILED(factory->CreateBitmapScaler(scaler.Put()))||
       FAILED(scaler->Initialize(clip.value,outWidth,outHeight,WICBitmapInterpolationModeFant)))return;
    std::vector<std::uint32_t> pixels(static_cast<std::size_t>(outWidth)*outHeight);
    if(FAILED(scaler->CopyPixels(nullptr,outWidth*4,outWidth*outHeight*4,reinterpret_cast<BYTE*>(pixels.data()))))return;
    std::copy(pixels.begin(),pixels.end(),message.pixels);message.width=outWidth;message.height=outHeight;
}
bool Extract(Message& message) {
    Com<IWICImagingFactory> factory;
    if(FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(factory.Put())))||!ExtractImage(factory.value,message))return false;
    NormalizeArtwork(factory.value,message);
    return true;
}
constexpr UINT ShellCommandFirst=1,ShellCommandLast=0x7fff;
constexpr UINT DockCommandBase=0x8000;
constexpr wchar_t ShellMenuOwnerClass[]=L"LumeShellContextMenuOwner";
struct PidlList {
    std::vector<PIDLIST_ABSOLUTE> values;
    ~PidlList(){for(const auto item:values)CoTaskMemFree(item);}
};
LRESULT CALLBACK ShellMenuOwnerProcedure(HWND hwnd,UINT message,WPARAM w,LPARAM l) {
    auto* context=reinterpret_cast<IContextMenu*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if(context&&(message==WM_INITMENUPOPUP||message==WM_DRAWITEM||message==WM_MEASUREITEM)){
        Com<IContextMenu2> extended;
        if(SUCCEEDED(context->QueryInterface(IID_PPV_ARGS(extended.Put())))&&
           SUCCEEDED(extended->HandleMenuMsg(message,w,l)))return 0;
    }
    if(context&&message==WM_MENUCHAR){
        Com<IContextMenu3> extended;
        if(SUCCEEDED(context->QueryInterface(IID_PPV_ARGS(extended.Put())))){
            LRESULT result=0;
            if(SUCCEEDED(extended->HandleMenuMsg2(message,w,l,&result)))return result;
        }
    }
    return DefWindowProcW(hwnd,message,w,l);
}
bool ParseCoordinate(const wchar_t* text,LONG& value) {
    if(!text||!*text)return false;
    wchar_t* end=nullptr;const auto parsed=wcstol(text,&end,10);
    if(!end||*end||parsed<LONG_MIN||parsed>LONG_MAX)return false;
    value=static_cast<LONG>(parsed);return true;
}
bool ContainsMenuLabel(HMENU menu,const wchar_t* expected) {
    const auto count=GetMenuItemCount(menu);
    for(int index=0;index<count;++index){
        wchar_t label[128]{};
        if(GetMenuStringW(menu,index,label,_countof(label),MF_BYPOSITION)>0&&
           lstrcmpW(label,expected)==0)return true;
        if(const auto child=GetSubMenu(menu,index);child&&ContainsMenuLabel(child,expected))return true;
    }
    return false;
}
bool ShowShellContextMenu(HWND parent,POINT point,const std::vector<std::wstring>& paths,
                          bool probeOnly=false,DockShellMenuOptions dock={},
                          long* dockPhase=nullptr,std::uint32_t* dockSelected=nullptr) {
    if((!probeOnly&&!IsWindow(parent))||paths.empty()||paths.size()>MaxShellContextPaths)return false;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const auto initialized=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED|COINIT_DISABLE_OLE1DDE);
    if(FAILED(initialized))return false;
    struct Apartment {~Apartment(){CoUninitialize();}} apartment;

    PidlList allocated;
    std::vector<PCIDLIST_ABSOLUTE> identifiers;
    allocated.values.reserve(paths.size());identifiers.reserve(paths.size());
    for(const auto& path:paths){
        PIDLIST_ABSOLUTE identifier=nullptr;
        if(path.empty()||path.size()>=MaxPath||
           FAILED(SHParseDisplayName(path.c_str(),nullptr,&identifier,0,nullptr))||!identifier){
            return false;
        }
        allocated.values.push_back(identifier);identifiers.push_back(identifier);
    }
    Com<IShellItemArray> items;Com<IContextMenu> context;
    if(FAILED(SHCreateShellItemArrayFromIDLists(static_cast<UINT>(identifiers.size()),identifiers.data(),items.Put()))||
       FAILED(items->BindToHandler(nullptr,BHID_SFUIObject,IID_PPV_ARGS(context.Put())))){
        return false;
    }

    HMENU menu=CreatePopupMenu();
    if(!menu)return false;
    const auto queried=context->QueryContextMenu(menu,0,ShellCommandFirst,ShellCommandLast,CMF_NORMAL);
    if(FAILED(queried)||(dock.actions&&GetMenuItemCount(menu)<=0)){
        DestroyMenu(menu);
        return false;
    }
    const auto nativeCount=GetMenuItemCount(menu);
    if(dock.actions&&(!AppendMenuW(menu,MF_SEPARATOR,0,nullptr)||!AppendDockShellMenu(menu,dock,DockCommandBase))){
        DestroyMenu(menu);return false;
    }
    if(probeOnly){
        const auto child=dock.actions?GetSubMenu(menu,nativeCount+1):nullptr;
        wchar_t title[32]{};
        const auto settingsId=DockCommandBase+static_cast<UINT>(DockShellMenuAction::Settings);
        const bool dockMenu=!dock.actions||(child&&GetMenuItemCount(menu)==nativeCount+2&&
            GetMenuStringW(menu,nativeCount+1,title,_countof(title),MF_BYPOSITION)>0&&
            lstrcmpW(title,L"LumeDesktop")==0&&
            GetMenuItemCount(child)==1&&GetMenuItemID(child,0)==settingsId);
        const bool clean=dockMenu&&nativeCount>0&&!ContainsMenuLabel(menu,L"Lume 菜单")&&
            !ContainsMenuLabel(menu,L"删除设置");
        DestroyMenu(menu);return clean;
    }

    WNDCLASSEXW cls{};cls.cbSize=sizeof(cls);cls.hInstance=GetModuleHandleW(nullptr);
    cls.lpfnWndProc=ShellMenuOwnerProcedure;cls.lpszClassName=ShellMenuOwnerClass;
    if(!RegisterClassExW(&cls)&&GetLastError()!=ERROR_CLASS_ALREADY_EXISTS){DestroyMenu(menu);return false;}
    // This transparent one-pixel owner lets Shell extensions receive their
    // menu-drawing messages in the same STA that created the IContextMenu.
    HWND menuOwner=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_LAYERED,ShellMenuOwnerClass,L"",
        WS_POPUP,-32000,-32000,1,1,nullptr,nullptr,cls.hInstance,nullptr);
    if(!menuOwner){DestroyMenu(menu);return false;}
    SetLayeredWindowAttributes(menuOwner,0,0,LWA_ALPHA);
    SetWindowLongPtrW(menuOwner,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(context.value));
    ShowWindow(menuOwner,SW_SHOWNOACTIVATE);
    if(!IsWindow(parent)||(dockPhase&&InterlockedCompareExchange(dockPhase,DockShowing,DockPreparing)!=DockPreparing)||
       !SetForegroundWindow(menuOwner)||GetForegroundWindow()!=menuOwner){
        SetWindowLongPtrW(menuOwner,GWLP_USERDATA,0);
        DestroyMenu(menu);DestroyWindow(menuOwner);return false;
    }
    const UINT selected=TrackPopupMenuEx(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON,
        point.x,point.y,menuOwner,nullptr);
    if(selected>=ShellCommandFirst&&selected<=ShellCommandLast){
        CMINVOKECOMMANDINFOEX invoke{};invoke.cbSize=sizeof(invoke);invoke.fMask=CMIC_MASK_UNICODE;
        invoke.hwnd=menuOwner;invoke.lpVerb=MAKEINTRESOURCEA(selected-ShellCommandFirst);
        invoke.lpVerbW=MAKEINTRESOURCEW(selected-ShellCommandFirst);invoke.nShow=SW_SHOWNORMAL;
        context->InvokeCommand(reinterpret_cast<LPCMINVOKECOMMANDINFO>(&invoke));
    }else{
        if(dockSelected&&selected>DockCommandBase&&
           selected<=DockCommandBase+static_cast<UINT>(DockShellMenuAction::Reveal))
            *dockSelected=selected-DockCommandBase;
        if(IsWindow(parent))SetForegroundWindow(parent);
    }
    SetWindowLongPtrW(menuOwner,GWLP_USERDATA,0);
    DestroyMenu(menu);DestroyWindow(menuOwner);
    if(!dock.actions&&IsWindow(parent))PostMessageW(parent,ContextMenuFinishedMessage,0,0);
    return true;
}
bool ReadShellContextRequest(const Message& message,HWND& owner,POINT& point,
                             std::vector<std::wstring>& paths) {
    if(message.magic!=Magic||message.version!=Version||
       (message.operation!=Operation::ShellContextMenu&&message.operation!=Operation::DockContextMenu)||!message.menuOwner||
       message.menuOwner>static_cast<std::uint64_t>(UINTPTR_MAX)||
       !message.menuPathCount||message.menuPathCount>MaxShellContextPaths||
       !message.menuPathLength||message.menuPathLength>=MaxPath||
       message.menuPaths[message.menuPathLength-1]!=L'\0')return false;
    owner=reinterpret_cast<HWND>(static_cast<std::uintptr_t>(message.menuOwner));
    point={message.menuX,message.menuY};
    if(!IsWindow(owner))return false;
    paths.clear();paths.reserve(message.menuPathCount);
    std::size_t cursor=0;
    for(std::uint32_t index=0;index<message.menuPathCount;++index) {
        const auto begin=message.menuPaths+cursor;
        const auto end=std::find(begin,message.menuPaths+message.menuPathLength,L'\0');
        if(end==message.menuPaths+message.menuPathLength||end==begin)return false;
        paths.emplace_back(begin,end);
        cursor=static_cast<std::size_t>(end-message.menuPaths)+1;
    }
    return cursor==message.menuPathLength;
}
int ServeShellContextMenuRequests(HANDLE mapping,HANDLE request,HANDLE reply,HANDLE quit) {
    if(!mapping||!request||!reply||!quit)return 2;
    auto* message=static_cast<Message*>(MapViewOfFile(mapping,FILE_MAP_ALL_ACCESS,0,0,sizeof(Message)));
    if(!message)return 3;
    if(FAILED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED|COINIT_DISABLE_OLE1DDE))) {
        UnmapViewOfFile(message);return 4;
    }
    int result=0;
    const HANDLE waits[]{quit,request};
    bool running=true;
    while(running) {
        const auto status=MsgWaitForMultipleObjectsEx(2,waits,INFINITE,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
        if(status==WAIT_OBJECT_0)break;
        if(status==WAIT_OBJECT_0+1) {
            ResetEvent(reply);
            HWND owner=nullptr;POINT point{};std::vector<std::wstring> paths;
            const bool valid=ReadShellContextRequest(*message,owner,point,paths);
            const bool dock=message->operation==Operation::DockContextMenu;
            message->dockSelected=0;
            const DockShellMenuOptions options{message->dockActions,static_cast<DockShellMenuAction>(message->dockMaterial),
                                               message->dockEnglish!=0};
            bool shown=false;
            if(valid&&(!dock||(paths.size()==1&&ValidDockShellMenuOptions(options))))
                shown=ShowShellContextMenu(owner,point,paths,false,dock?options:DockShellMenuOptions{},
                    dock?&message->dockPhase:nullptr,dock?&message->dockSelected:nullptr);
            message->result=shown?Result::Ready:Result::Missing;
            if(!SetEvent(reply)){result=5;break;}
            continue;
        }
        if(status!=WAIT_OBJECT_0+2){result=6;break;}
        MSG queued{};
        while(PeekMessageW(&queued,nullptr,0,0,PM_REMOVE)) {
            if(queued.message==WM_QUIT){running=false;break;}
            TranslateMessage(&queued);DispatchMessageW(&queued);
        }
    }
    CoUninitialize();UnmapViewOfFile(message);
    CloseHandle(mapping);CloseHandle(request);CloseHandle(reply);CloseHandle(quit);
    return result;
}
}
int WINAPI wWinMain(HINSTANCE,HINSTANCE,LPWSTR,int) {
    SetErrorMode(SEM_FAILCRITICALERRORS|SEM_NOGPFAULTERRORBOX|SEM_NOOPENFILEERRORBOX);
    int count=0;auto** args=CommandLineToArgvW(GetCommandLineW(),&count);
    if(args&&count==3&&_wcsicmp(args[1],L"--open")==0) {
        // Hand the foreground right on to whatever the shell starts.
        AllowSetForegroundWindow(ASFW_ANY);
        const auto opened=lume::platform::windows::OpenShellTarget(args[2]);
        LocalFree(args);return opened?0:10;
    }
    if(args&&count>=6&&_wcsicmp(args[1],L"--context-menu")==0){
        const HWND owner=reinterpret_cast<HWND>(Inherited(args[2]));
        POINT point{};std::vector<std::wstring> paths;
        bool valid=owner&&ParseCoordinate(args[3],point.x)&&ParseCoordinate(args[4],point.y)&&
            count<=5+static_cast<int>(MaxShellContextPaths);
        for(int index=5;valid&&index<count;++index)paths.emplace_back(args[index]);
        LocalFree(args);
        if(!valid)return 2;
        return ShowShellContextMenu(owner,point,paths)?0:11;
    }
    if(args&&count==6&&_wcsicmp(args[1],L"--context-menu-server")==0) {
        const HANDLE mapping=Inherited(args[2]),request=Inherited(args[3]),
            reply=Inherited(args[4]),quit=Inherited(args[5]);
        LocalFree(args);
        return ServeShellContextMenuRequests(mapping,request,reply,quit);
    }
#ifdef LUME_ICON_TEST_FIXTURE
    if(args&&count>=3&&(_wcsicmp(args[1],L"--probe-context-menu")==0||_wcsicmp(args[1],L"--probe-dock-context-menu")==0)){
        std::vector<std::wstring> paths;
        const bool dock=_wcsicmp(args[1],L"--probe-dock-context-menu")==0;
        const bool valid=count<=2+static_cast<int>(MaxShellContextPaths);
        for(int index=2;valid&&index<count;++index)paths.emplace_back(args[index]);
        LocalFree(args);
        const DockShellMenuOptions options{lume::platform::windows::DockShellMenuBit(DockShellMenuAction::Settings),
                                           DockShellMenuAction::None,true};
        return valid&&ShowShellContextMenu(nullptr,{},paths,true,dock?options:DockShellMenuOptions{})?0:12;
    }
#endif
    if(!args||count!=5){if(args)LocalFree(args);return 2;}
    const HANDLE mapping=Inherited(args[1]),request=Inherited(args[2]),
        reply=Inherited(args[3]),quit=Inherited(args[4]);
    LocalFree(args);
    if(!mapping||!request||!reply||!quit)return 2;
    auto* message=static_cast<Message*>(MapViewOfFile(mapping,FILE_MAP_ALL_ACCESS,0,0,sizeof(Message)));
    if(!message)return 3;
    if(FAILED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED))){UnmapViewOfFile(message);return 4;}
    int result=0;const HANDLE waits[]{quit,request};
    for(;;) {
        const auto status=WaitForMultipleObjects(2,waits,FALSE,INFINITE);
        if(status==WAIT_OBJECT_0)break;
        if(status!=WAIT_OBJECT_0+1){result=5;break;}
        if(message->magic!=Magic||message->version!=Version||
           message->operation!=Operation::Extract||message->pathLength<3||
           message->pathLength>=MaxPath||message->path[message->pathLength]!=L'\0'||
           !message->requestedSide||message->requestedSide>MaxSide||
           wcslen(message->path)!=message->pathLength){result=6;break;}
#ifdef LUME_ICON_TEST_FIXTURE
        // Compiled only into the disposable fault-injection fixture.
        const std::wstring_view path(message->path);
        if(path==L"C:\\blocked")Sleep(INFINITE);
        if(path==L"C:\\crash"){result=7;break;}
        if(path==L"C:\\malformed"){
            message->width=MaxSide+1;message->height=1;message->result=Result::Ready;
            SetEvent(reply);continue;
        }
#endif
        message->result=Extract(*message)?Result::Ready:Result::Missing;
        if(!SetEvent(reply)){result=8;break;}
    }
    CoUninitialize();UnmapViewOfFile(message);
    CloseHandle(mapping);CloseHandle(request);CloseHandle(reply);CloseHandle(quit);
    return result;
}
