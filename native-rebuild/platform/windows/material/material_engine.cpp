#include "material_api.h"
#include "material_diagnostics.h"
#include "context_mutex.h"
#include "../lume_window_ids.h"
#include "../widget_ui/desktop_peek.h"
#include "annular_region.h"
#include "capture_compatibility.h"
#include "capture_access.h"
#include "capture_retirement.h"
#include "presentation_recovery.h"
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <dxgi1_3.h>
#include <dcomp.h>
#include <wrl/client.h>
#include <dwmapi.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Metadata.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#include "material-shader-bytecode.h"
#include "desktop-window.h"
#include "glass-wake.h"
#include "glass-interaction.h"
#include "studio-shape.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "dcomp.lib")

using Microsoft::WRL::ComPtr;

namespace {

// Capture and owner notifications normally wake a glass worker immediately.
// These bounded waits only cover missed WinEvent hooks or a hidden owner; keep
// them long enough to avoid a timer-driven wakeup for every widget.
constexpr DWORD kIdleWakeFallbackMs = 64;
constexpr DWORD kHiddenResumeWaitMs = 250;

// Keep the native HWND fixed while moving a widget-sized composition visual.
// A full-desktop swap chain per widget wastes two desktop-sized GPU textures.
struct GlassOverlay { float x, y, width, height, radius; };

struct GlassInstance {
  std::shared_ptr<lume_glass::WakeSignal> wake = std::make_shared<lume_glass::WakeSignal>();
  HWND owner = nullptr;
  bool neutralOuterShadow = false;
  std::atomic<HWND> sceneAnchor{nullptr};
  std::atomic<HWND> surface{nullptr};
  std::atomic<bool> stop{false};
  std::atomic<int> lensX{0};
  std::atomic<int> lensY{0};
  std::atomic<int> lensWidth{1};
  std::atomic<int> lensHeight{1};
  std::atomic<int> bottomInset{0};
  std::atomic<bool> frosted{false};
  // Liquid glass (materials/liquid-glass-studio.h), tuned by the settings of its scope.
  std::atomic<bool> studio{false};
  std::atomic<uint32_t> studioScope{0};
  std::atomic<bool> panelSurface{false};
  std::atomic<float> cornerRadius{0};
  std::atomic<float> innerRadius{0};
  std::atomic<float> opacity{1};
  std::atomic<float> islandShape{1};
  std::vector<float> islandShapeTimeline; // Protected by contentMutex, shares V7 clock.
  // Optical profiles are intentionally separate from the material toggle.
  // Profile 0 is the existing music/control-bar path; profile 1 is the
  // calendar component with dynamic thickness and fluid refraction.
  std::atomic<uint32_t> opticalProfile{0};
  std::thread worker;
  unsigned retirementSlot=lume_glass::CaptureRetirementQueue::Invalid;
  winrt::handle workerExited{CreateEventW(nullptr,TRUE,FALSE,nullptr)};
  std::atomic<unsigned> frames{0};
  std::atomic<unsigned> sceneChecks{0};
  std::atomic<unsigned> sources{0};
  std::atomic<unsigned> readySources{0};
  std::atomic<unsigned> desktopIconSources{0};
  std::atomic<unsigned> desktopIconReady{0};
  std::atomic<unsigned> captureFrames{0};
  std::atomic<unsigned> deferredScenes{0};
  std::atomic<unsigned> surfaceHides{0};
  std::atomic<unsigned> scenePixels{0};
  std::atomic<unsigned> surfacePixels{0};
  std::atomic<unsigned> revision{0};
  std::atomic<std::uint64_t> displayGeneration{0};
  std::atomic<HRESULT> lastError{S_OK};
  std::atomic<bool> sampleRequested{false};
  std::atomic<unsigned> samples{0};
  std::atomic<uint32_t> sampleColor{0};
  // Internal diagnostics can sample the committed surface independently of
  // foreground controls and any windows covering it on screen.
  std::atomic<bool> outputSampleRequested{false};
  std::atomic<unsigned> outputSamples{0};
  std::atomic<uint32_t> outputSampleColor{0};
  std::atomic<bool> initialized{false};
  std::atomic<bool> frameReady{false};
  std::atomic<bool> failed{false};
  std::atomic<int> publishedState{-1};
  std::mutex discsMutex;
  std::mutex interactionMutex;
  lume_glass::InteractionInput interactionInput;
  lume_glass::GlassInteraction interaction; // Render worker owns presentation state.
  std::atomic<float> interactionPressure{0};
  std::atomic<float> interactionMotion{0};
  std::atomic<bool> readabilityEnabled{true};
  std::atomic<bool> lightForeground{true};
  std::vector<GlassOverlay> discs;
  std::vector<GlassOverlay> panels;
  // V7 explicit lens and content layer (see material_api.h). Written on the UI
  // thread under contentMutex; the worker reads them each frame.
  std::mutex contentMutex;
  bool lensOverride = false, contentEnabled = false;
  float contentOpacity = 1;  // net content opacity from a timeline, 1 otherwise
  std::atomic<int> stageWidth{0}, stageHeight{0};  // owner client px while the lens is explicit
  std::atomic<int> stageX{0}, stageY{0};  // owner client origin (screen px) while the lens is explicit
  // lensOverride 2: origin and stage fixed when the timeline is handed over
  // (under contentMutex).
  bool anchored = false;
  POINT anchor{};
  RECT anchorStage{};
  // An explicit lens in exact (sub-pixel) screen coordinates, so its edge
  // moves as smoothly as the content scaled inside it.
  std::atomic<bool> lensPrecise{false};
  std::atomic<float> lensXf{0}, lensYf{0}, lensWidthf{1}, lensHeightf{1};
  float lensRect[4]{}, contentRect[4]{};
  std::vector<uint32_t> contentPixels;
  uint32_t contentPixelWidth = 0, contentPixelHeight = 0, contentGeneration = 0;
  unsigned contentRevision = 0;
  std::vector<LumeMaterialKeyframe> timeline;
  float timelineStep = 0;
  int64_t timelineStart = 0;
  // Render thread only: the studio outline for the lens it was last built for.
  lume_studio_shape::ShaderConstants studioShape;
  float studioShapeKey[4]{};
};

struct OutputCapture {
  ComPtr<ID3D11ShaderResourceView> desktopView;
  RECT bounds = {};
};

struct GlassConstants {
  float surfaceOrigin[2];
  float surfaceSize[2];
  float outputOrigin[2];
  float outputSize[2];
  float lensOrigin[2];
  float lensSize[2];
  float effect[4];
  float sampleBoundsMin[2];
  float sampleBoundsMax[2];
  float interaction[4];
  float motion[4];
  float readability[4];
  float optical[4]; // annulus inner radius, profile, thickness scale, outer radius override
  // Read by the liquid glass shader only; the other shaders stop at `optical`.
  lume_studio_shape::ShaderConstants studio;
  lume_studio_shape::ControlConstants controls;
};
static_assert(sizeof(GlassConstants) == 2368, "HLSL cbuffer packing");

// Liquid glass draws every outline: rounded rectangle, island and annulus.
bool UsesStudioShader(const GlassInstance* glass) {
  return glass->studio.load(std::memory_order_relaxed);
}

// A rectangular or island liquid lens has its shadow around it, on a wider
// click-through surface. An annulus keeps its exact window region and has none.
bool HasWideSurface(const GlassInstance* glass) {
  return UsesStudioShader(glass) && glass->innerRadius.load(std::memory_order_relaxed) <= 0;
}

// Settings by LumeMaterialParameters::studioScope; a scope without an entry
// uses the defaults. Never held together with g_mutex.
std::mutex g_studioMutex;
std::unordered_map<uint32_t, LumeStudioSettings> g_studioSettings;

LumeStudioSettings StudioSettings(const GlassInstance* glass) {
  std::lock_guard<std::mutex> lock(g_studioMutex);
  const auto found = g_studioSettings.find(glass->studioScope.load(std::memory_order_relaxed));
  return found == g_studioSettings.end() ? LumeStudioSettingsDefaults : found->second;
}

// Physical px drawn around the lens: as far as the shadow of liquid glass
// reaches (lume_studio_shape::ShadowReach), 24 px for everything else. The
// window region, swap chain, scissor and capture all follow it.
int SurfaceExtent(const GlassInstance* glass) {
  if (!HasWideSurface(glass)) return 24;
  const float reach = lume_studio_shape::ShadowReach(StudioSettings(glass));
  return (std::max)(24, static_cast<int>(std::ceil(reach * GetDpiForWindow(glass->owner) / 96.0f)) + 2);
}

std::mutex g_mutex;
std::unordered_map<uint32_t, std::unique_ptr<GlassInstance>> g_glasses;
uint32_t g_nextId = 1;

void LogNative(const char* stage, HRESULT result = S_OK) {
  // Persist initialization/failure stages, never per-frame timing or sample data.
  if (std::strncmp(stage,"T ",2)!=0 && std::strncmp(stage,"Frames=",7)!=0)
    lume::platform::windows::material_diagnostics::Write(stage,result);
  char buffer[256] = {};
  std::snprintf(buffer, sizeof(buffer), "%s hr=0x%08lx\n", stage, static_cast<unsigned long>(result));
  OutputDebugStringA(buffer);
  char logPath[MAX_PATH]{};
  const DWORD length = GetEnvironmentVariableA("LUME_GLASS_LOG", logPath, ARRAYSIZE(logPath));
  if (length > 0 && length < ARRAYSIZE(logPath)) {
    // Frame-timing lines go to one file per worker: concurrent appends from
    // several glass workers to one file interleave and lose lines.
    if (stage[0] == 'T' && stage[1] == ' ')
      std::snprintf(logPath + length, ARRAYSIZE(logPath) - length, ".%lu", GetCurrentThreadId());
    std::ofstream file(logPath, std::ios::app);
    if (file) file << buffer;
  }
}


HWND SurfaceInsertAfter(HWND owner, HWND surface) {
  // A click-through foreground companion belongs between its owner and glass.
  // Normally it is adjacent; also handle the old owner/glass/display ordering
  // without scanning unrelated application windows on each rendered frame.
  for (HWND below = GetWindow(owner, GW_HWNDNEXT); below; below = GetWindow(below, GW_HWNDNEXT)) {
    if (below == surface || !IsWindowVisible(below)) continue;
    if (GetPropW(below, lume::window_ids::DesktopCompanionOwnerProp) == owner &&
        GetWindowThreadProcessId(below, nullptr) == GetWindowThreadProcessId(owner, nullptr)) return below;
    break;
  }
  return owner;
}

LRESULT CALLBACK SurfaceWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
  if (message == WM_NCCREATE) {
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams));
  }
  if (message==WM_DISPLAYCHANGE || message==WM_SETTINGCHANGE || message==WM_DPICHANGED ||
      (message==WM_POWERBROADCAST && (wParam==PBT_APMRESUMEAUTOMATIC || wParam==PBT_APMRESUMESUSPEND))) {
    auto* glass=reinterpret_cast<GlassInstance*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if(glass){++glass->displayGeneration;++glass->revision;glass->wake->Notify();}
  }
  if (message == lume::window_ids::GlassRestackMessage) {
    RemovePropW(hwnd, lume::window_ids::GlassRestackPendingProp);
    auto* glass = reinterpret_cast<GlassInstance*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    // A request can still reach the canvas that was just replaced; it is meant for the glass.
    if (glass && glass->surface != hwnd) hwnd = glass->surface;
    if (glass && !glass->stop && glass->frameReady && IsWindowVisible(glass->owner) && !IsIconic(glass->owner) &&
        !GetPropW(glass->owner,lume::window_ids::LayerSuppressedProp)) {
      lume::platform::windows::desktop_peek::SyncFromOwner(hwnd, glass->owner);
      SetWindowPos(hwnd, SurfaceInsertAfter(glass->owner, hwnd), 0, 0, 0, 0,
                   SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW | SWP_NOOWNERZORDER);
    } else ShowWindow(hwnd, SW_HIDE);
    return 0;
  }
  if (message == WM_NCHITTEST) return HTTRANSPARENT;
  if (message == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
  if (message == WM_ERASEBKGND) return 1;
  return DefWindowProcW(hwnd, message, wParam, lParam);
}

HMODULE MaterialModule() {
  HMODULE module=nullptr;
  GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
      reinterpret_cast<LPCWSTR>(&SurfaceWindowProc),&module);
  return module;
}
HRESULT ResolvePresentationOutput(HMONITOR monitor,ComPtr<IDXGIFactory1>& factory,ComPtr<IDXGIOutput>& output) {
  output.Reset();
  if(!factory || !factory->IsCurrent()) {
    factory.Reset();
    const auto result=CreateDXGIFactory1(IID_PPV_ARGS(factory.GetAddressOf()));
    if(FAILED(result))return result;
  }
  // The output providing the display clock can belong to a different adapter
  // from the shared rendering device, especially on hybrid/multi-GPU machines.
  for(UINT a=0;;++a){
    ComPtr<IDXGIAdapter1> adapter;
    const auto adapterResult=factory->EnumAdapters1(a,adapter.GetAddressOf());
    if(adapterResult==DXGI_ERROR_NOT_FOUND)break;
    if(FAILED(adapterResult))return adapterResult;
    for(UINT o=0;;++o){
      ComPtr<IDXGIOutput> candidate;
      const auto outputResult=adapter->EnumOutputs(o,candidate.GetAddressOf());
      if(outputResult==DXGI_ERROR_NOT_FOUND)break;
      if(FAILED(outputResult))return outputResult;
      DXGI_OUTPUT_DESC description{};
      if(SUCCEEDED(candidate->GetDesc(&description)) && description.AttachedToDesktop && description.Monitor==monitor){
        output=std::move(candidate);return S_OK;
      }
    }
  }
  return DXGI_ERROR_NOT_FOUND;
}
bool RegisterSurfaceClass() {
  WNDCLASSW windowClass{};
  windowClass.lpfnWndProc=SurfaceWindowProc;
  windowClass.hInstance=MaterialModule();
  windowClass.lpszClassName=lume::window_ids::GlassSurfaceClass;
  return RegisterClassW(&windowClass)!=0 || GetLastError()==ERROR_CLASS_ALREADY_EXISTS;
}
void NotifyStatus(GlassInstance* glass) {
  if(glass->stop)return;
  const int state=glass->failed?3:glass->frameReady?2:glass->initialized?3:1;
  if(glass->publishedState.exchange(state)!=state)
    PostMessageW(glass->owner,LumeMaterialStatusChangedMessage,0,0);
}
void SignalInitialization(GlassInstance* glass, bool succeeded) {
  glass->initialized = succeeded;
  glass->failed = !succeeded;
  if (!succeeded && SUCCEEDED(glass->lastError.load())) glass->lastError = E_FAIL;
  NotifyStatus(glass);
}

#include "glass-capture.h"
#include "glass-scene.h"

lume_glass::CaptureRetirementQueue& WorkerRetirement() {
  static auto* queue=new lume_glass::CaptureRetirementQueue(&GlassCaptureRegistry::PinLifetime,nullptr);
  return *queue;
}
void DestroyRetiredWorker(void* value) noexcept {
  auto* glass=static_cast<GlassInstance*>(value);
  if(glass->worker.joinable())glass->worker.join();
  delete glass;
}

RECT OwnerMonitorBounds(HWND owner, const RECT& fallback) {
  MONITORINFO info = { sizeof(MONITORINFO) };
  const HMONITOR monitor = MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST);
  if (monitor && GetMonitorInfoW(monitor, &info)) return info.rcMonitor;
  return fallback;
}

void RefreshLiveLens(GlassInstance* glass) {
  if (!glass->owner || !IsWindow(glass->owner)) return;
  RECT client = {};
  POINT origin = {0, 0};
  if (!GetClientRect(glass->owner, &client) || !ClientToScreen(glass->owner, &origin)) return;
  glass->lensPrecise.store(false, std::memory_order_relaxed);
  {
    std::lock_guard<std::mutex> lock(glass->contentMutex);
    if (!glass->lensOverride) glass->stageWidth.store(0, std::memory_order_relaxed);
    if (glass->lensOverride) {
      const float scale = GetDpiForWindow(glass->owner) / 96.0f;
      if (glass->anchored) {
        // An anchored lens is placed from the owner's origin when its timeline
        // was handed over, so a window resized and moved per frame on its own
        // thread cannot pull the glass a frame behind; its stage is the
        // timeline's whole extent.
        origin = glass->anchor;
        glass->stageWidth.store(glass->anchorStage.right - glass->anchorStage.left, std::memory_order_relaxed);
        glass->stageHeight.store(glass->anchorStage.bottom - glass->anchorStage.top, std::memory_order_relaxed);
        glass->stageX.store(glass->anchorStage.left, std::memory_order_relaxed);
        glass->stageY.store(glass->anchorStage.top, std::memory_order_relaxed);
      } else {
        glass->stageWidth.store(client.right - client.left, std::memory_order_relaxed);
        glass->stageHeight.store(client.bottom - client.top, std::memory_order_relaxed);
        glass->stageX.store(origin.x, std::memory_order_relaxed);
        glass->stageY.store(origin.y, std::memory_order_relaxed);
      }
      const auto px = [scale](float dip) { return static_cast<int>(std::lround(dip * scale)); };
      glass->lensX.store(origin.x + px(glass->lensRect[0]), std::memory_order_relaxed);
      glass->lensY.store(origin.y + px(glass->lensRect[1]), std::memory_order_relaxed);
      glass->lensWidth.store((std::max)(1, px(glass->lensRect[2])), std::memory_order_relaxed);
      glass->lensHeight.store((std::max)(1, px(glass->lensRect[3])), std::memory_order_relaxed);
      glass->lensXf.store(origin.x + glass->lensRect[0] * scale, std::memory_order_relaxed);
      glass->lensYf.store(origin.y + glass->lensRect[1] * scale, std::memory_order_relaxed);
      glass->lensWidthf.store((std::max)(1.0f, glass->lensRect[2] * scale), std::memory_order_relaxed);
      glass->lensHeightf.store((std::max)(1.0f, glass->lensRect[3] * scale), std::memory_order_relaxed);
      glass->lensPrecise.store(true, std::memory_order_relaxed);
      return;
    }
  }
  glass->lensX.store(origin.x, std::memory_order_relaxed);
  glass->lensY.store(origin.y, std::memory_order_relaxed);
  glass->lensWidth.store((std::max)(1, static_cast<int>(client.right - client.left)), std::memory_order_relaxed);
  const int inset = MulDiv(glass->bottomInset.load(std::memory_order_relaxed), GetDpiForWindow(glass->owner), 96);
  glass->lensHeight.store((std::max)(1, static_cast<int>(client.bottom - client.top) - inset), std::memory_order_relaxed);
}

RECT DockFrostedStage(const GlassInstance* glass) {
  if (!glass->frosted) return {};
  auto icons = static_cast<HWND>(GetPropW(glass->owner, lume::window_ids::DockVerticalStageProp));
  const bool vertical = icons != nullptr;
  if (!icons) icons = static_cast<HWND>(GetPropW(glass->owner, lume::window_ids::DockHorizontalStageProp));
  RECT stage{};
  if (!icons || !GetWindowRect(icons, &stage)) return {};
  if (vertical) {
    stage.left = glass->lensX;
    stage.right = stage.left + glass->lensWidth;
  } else {
    stage.top = glass->lensY;
    stage.bottom = stage.top + glass->lensHeight;
  }
  return stage;
}

RECT SurfaceCanvasBounds(GlassInstance* glass, const RECT& desktop, const RECT& dockStage,
                         const RECT* existing = nullptr) {
  RECT body{glass->lensX.load(), glass->lensY.load(),
      glass->lensX.load() + glass->lensWidth.load(), glass->lensY.load() + glass->lensHeight.load()};
  const auto include = [&body](const RECT& value) {
    if (!IsRectEmpty(&value)) UnionRect(&body, &body, &value);
  };
  // A timeline is one fixed presentation stage. Reserve its whole trajectory
  // before showing instead of resizing/moving the HWND with every spring frame.
  if (const int width = glass->stageWidth.load(); width > 0) {
    const int x = glass->stageX.load(), y = glass->stageY.load();
    include({x, y, x + width, y + glass->stageHeight.load()});
  }
  include(dockStage);
  {
    std::lock_guard<std::mutex> lock(glass->contentMutex);
    const float scale = GetDpiForWindow(glass->owner) / 96.f;
    POINT origin{};
    if (glass->anchored) origin = glass->anchor;
    else ClientToScreen(glass->owner, &origin);
    const auto rectangle = [origin, scale](float x, float y, float width, float height) {
      return RECT{origin.x + static_cast<LONG>(std::floor(x * scale)),
          origin.y + static_cast<LONG>(std::floor(y * scale)),
          origin.x + static_cast<LONG>(std::ceil((x + width) * scale)),
          origin.y + static_cast<LONG>(std::ceil((y + height) * scale))};
    };
    for (const auto& frame : glass->timeline) {
      include(rectangle(frame.lensX, frame.lensY, frame.lensWidth, frame.lensHeight));
      if (glass->contentEnabled)
        include(rectangle(frame.lensX + frame.contentX, frame.lensY + frame.contentY,
            frame.contentWidth, frame.contentHeight));
    }
    if (glass->contentEnabled) {
      const float x = glass->lensPrecise ? glass->lensXf.load() : static_cast<float>(glass->lensX.load());
      const float y = glass->lensPrecise ? glass->lensYf.load() : static_cast<float>(glass->lensY.load());
      include({static_cast<LONG>(std::floor(x + glass->contentRect[0] * scale)),
          static_cast<LONG>(std::floor(y + glass->contentRect[1] * scale)),
          static_cast<LONG>(std::ceil(x + (glass->contentRect[0] + glass->contentRect[2]) * scale)),
          static_cast<LONG>(std::ceil(y + (glass->contentRect[1] + glass->contentRect[3]) * scale))});
    }
  }
  const int extent = SurfaceExtent(glass);
  RECT envelope = body;
  InflateRect(&envelope, extent + 40, extent + 40);
  RECT clipped{};
  // A V7 foreground may extend beyond its owner and cross a monitor edge.
  // Capture sampling is monitor-local, but the composition canvas must retain
  // those foreground pixels on every display in the virtual desktop.
  if (!IntersectRect(&clipped, &envelope, &desktop))
    return {desktop.left, desktop.top, desktop.left + 1, desktop.top + 1};
  const auto covers = [](const RECT& a, const RECT& b) {
    return a.left <= b.left && a.top <= b.top && a.right >= b.right && a.bottom >= b.bottom;
  };
  // Padding alone must not turn an ordinary large widget into a fullscreen
  // canvas. A genuine monitor-filling lens still keeps all of its pixels.
  const RECT monitor = OwnerMonitorBounds(glass->owner, desktop);
  if (covers(clipped, monitor)) {
    RECT exact = body;
    InflateRect(&exact, extent, extent);
    RECT exactClipped{};
    if (!covers(exact, monitor) && IntersectRect(&exactClipped, &exact, &desktop)) clipped = exactClipped;
  }
  // Keep the window and its swap-chain origin fixed while the lens fits in
  // the padded canvas. Moving the window immediately also moves the previous
  // frame, including background pixels sampled at its old screen position.
  // A canvas cut off by a desktop edge changes size as the lens moves; it is
  // kept as long as it is no larger than the unclipped one.
  const auto sameExtent = [](LONG have, LONG now, LONG unclipped, bool atEdge) {
    return have == now || (atEdge && have <= unclipped);
  };
  if (existing && !covers(*existing, monitor) &&
      sameExtent(existing->right - existing->left, clipped.right - clipped.left, envelope.right - envelope.left,
                 existing->left == desktop.left || existing->right == desktop.right) &&
      sameExtent(existing->bottom - existing->top, clipped.bottom - clipped.top, envelope.bottom - envelope.top,
                 existing->top == desktop.top || existing->bottom == desktop.bottom)) {
    InflateRect(&body, extent, extent);
    RECT visible{};
    if (IntersectRect(&visible, &body, &desktop) && covers(*existing, visible)) return *existing;
  }
  return clipped;
}

bool DrawLens(GlassInstance* glass, ID3D11DeviceContext* context, const OutputCapture& output,
              ID3D11Buffer* constantBuffer, int surfaceLeft, int surfaceTop,
              int surfaceWidth, int surfaceHeight, const RECT& sampleBounds,
              const GlassOverlay* disc = nullptr) {
  if (!output.desktopView) return true;
  const float dpi = static_cast<float>(GetDpiForWindow(glass->owner)) / 96.0f;
  const bool precise = glass->lensPrecise.load(std::memory_order_relaxed);
  const float baseX = precise ? glass->lensXf.load(std::memory_order_relaxed) : static_cast<float>(glass->lensX.load(std::memory_order_relaxed));
  const float baseY = precise ? glass->lensYf.load(std::memory_order_relaxed) : static_cast<float>(glass->lensY.load(std::memory_order_relaxed));
  const float lensX = baseX + (disc ? disc->x * dpi : 0);
  const float lensY = baseY + (disc ? disc->y * dpi : 0);
  const float lensWidth = disc ? disc->width * dpi : precise ? glass->lensWidthf.load(std::memory_order_relaxed)
      : static_cast<float>((std::max)(1, glass->lensWidth.load(std::memory_order_relaxed)));
  const float lensHeight = disc ? disc->height * dpi : precise ? glass->lensHeightf.load(std::memory_order_relaxed)
      : static_cast<float>((std::max)(1, glass->lensHeight.load(std::memory_order_relaxed)));
  const int padding = !disc && HasWideSurface(glass) ? (std::max)(34, SurfaceExtent(glass)) : 34;
  RECT scissor = {
    (std::max)(static_cast<int>(output.bounds.left), static_cast<int>(std::floor(lensX)) - padding) - surfaceLeft,
    (std::max)(static_cast<int>(output.bounds.top), static_cast<int>(std::floor(lensY)) - padding) - surfaceTop,
    (std::min)(static_cast<int>(output.bounds.right), static_cast<int>(std::ceil(lensX + lensWidth)) + padding) - surfaceLeft,
    (std::min)(static_cast<int>(output.bounds.bottom), static_cast<int>(std::ceil(lensY + lensHeight)) + padding) - surfaceTop,
  };
  if (scissor.left >= scissor.right || scissor.top >= scissor.bottom) return true;
  GlassConstants values = {};
  values.surfaceOrigin[0] = static_cast<float>(surfaceLeft);
  values.surfaceOrigin[1] = static_cast<float>(surfaceTop);
  values.surfaceSize[0] = static_cast<float>(surfaceWidth);
  values.surfaceSize[1] = static_cast<float>(surfaceHeight);
  values.outputOrigin[0] = static_cast<float>(output.bounds.left);
  values.outputOrigin[1] = static_cast<float>(output.bounds.top);
  values.outputSize[0] = static_cast<float>(output.bounds.right - output.bounds.left);
  values.outputSize[1] = static_cast<float>(output.bounds.bottom - output.bounds.top);
  values.lensOrigin[0] = static_cast<float>(lensX);
  values.lensOrigin[1] = static_cast<float>(lensY);
  values.lensSize[0] = static_cast<float>(lensWidth);
  values.lensSize[1] = static_cast<float>(lensHeight);
  values.effect[0] = 0.69f;
  values.effect[1] = 0.18f;
  values.effect[2] = disc && disc->radius >= 0 ? -(std::max)(0.001f, disc->radius * dpi) : 1.10f;
  if (!disc && glass->frosted) {
    // Detached editor/picker HWNDs retain the original overlay shader profile.
    // The whole-widget profile (-1) has different tint and blur parameters.
    values.effect[0] = glass->panelSurface ? 0.69f : -1.0f;
    const float radius=glass->cornerRadius.load(std::memory_order_relaxed);
    values.effect[2] = -(radius>0?radius:22.0f) * dpi;
  }
  values.effect[3] = dpi;
  values.sampleBoundsMin[0] = static_cast<float>(sampleBounds.left);
  values.sampleBoundsMin[1] = static_cast<float>(sampleBounds.top);
  values.sampleBoundsMax[0] = static_cast<float>(sampleBounds.right - 1);
  values.sampleBoundsMax[1] = static_cast<float>(sampleBounds.bottom - 1);
  if (!disc && !glass->frosted) {
    const auto& state = glass->interaction;
    values.interaction[0] = state.pressure.value;
    values.interaction[1] = state.x.value;
    values.interaction[2] = state.y.value;
    values.interaction[3] = state.light;
    values.motion[0] = state.motionX.value;
    values.motion[1] = state.motionY.value;
    values.motion[2] = state.lightX.value;
    values.motion[3] = state.lightY.value;
  values.readability[0] = glass->readabilityEnabled ? 1.0f : 0.0f;
    values.readability[1] = glass->lightForeground ? 1.0f : 0.0f;
  }
  if (glass->frosted && !glass->panelSurface) {
    // 磨砂玻璃 has no motion; its shader reads its three controls here. The
    // overlays of a liquid glass and the frosted panel of the update notice
    // (frosted 2) leave them zero and keep the earlier frost.
    const auto frost = StudioSettings(glass);
    values.motion[0] = frost.frostTint / 100.0f;
    values.motion[1] = frost.frostBlur / 100.0f;
    values.motion[2] = frost.frostBrightness / 100.0f;
    values.motion[3] = 1.0f;
  }
  values.optical[0] = disc ? 0 : glass->innerRadius.load(std::memory_order_relaxed) * dpi;
  const auto requestedProfile=glass->opticalProfile.load(std::memory_order_relaxed);
  const auto profile=requestedProfile==6 && (disc || glass->frosted) ? 1u : requestedProfile;
  // A negative shader marker keeps island geometry independent of Dock optics.
  values.optical[1] = profile==5?-(1.f+glass->islandShape.load(std::memory_order_relaxed)):static_cast<float>(profile);
  values.optical[2] = profile==5||profile==6?1.f:values.optical[1] > 2.5f ? 0.55f : values.optical[1] > 1.5f ? 0.92f : values.optical[1] > 0.5f ? 1.0f : 0.0f;
  values.optical[3] = glass->cornerRadius.load(std::memory_order_relaxed) * dpi;
  if (!disc && UsesStudioShader(glass)) {
    const float radius = lume_studio_shape::LensRadius(lensWidth, lensHeight,
        glass->cornerRadius.load(std::memory_order_relaxed), dpi);
    // The island and the annulus have outline functions of their own in the
    // shader; they take the radius and no contour.
    if (profile == 5 || values.optical[0] > 0) {
      values.studio.contourInfo[1] = radius;
    } else {
      const float key[4] = {lensWidth, lensHeight, radius, dpi};
      if (std::memcmp(key, glass->studioShapeKey, sizeof(key)) != 0) {
        glass->studioShape = lume_studio_shape::BuildShaderConstants(lensWidth, lensHeight, radius, dpi);
        std::memcpy(glass->studioShapeKey, key, sizeof(key));
      }
      values.studio = glass->studioShape;
    }
    values.controls = lume_studio_shape::BuildControlConstants(StudioSettings(glass));
    values.controls.edge2[3] = glass->neutralOuterShadow ? 1.f : 0.f;
    if (!HasWideSurface(glass)) values.controls.blur[2] = values.controls.blur[3] = 0;  // no room for a shadow
  }
  D3D11_MAPPED_SUBRESOURCE mapped = {};
  if (FAILED(context->Map(constantBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
  std::memcpy(mapped.pData, &values, sizeof(values));
  context->Unmap(constantBuffer, 0);
  context->RSSetScissorRects(1, &scissor);
  context->PSSetShaderResources(0, 1, output.desktopView.GetAddressOf());
  context->Draw(3, 0);
  ID3D11ShaderResourceView* empty = nullptr;
  context->PSSetShaderResources(0, 1, &empty);
  return true;
}

uint32_t SampleTexturePixel(ID3D11Device* device, ID3D11DeviceContext* context,
                            ID3D11Texture2D* source, int x, int y) {
  if (!device || !context || !source || x < 0 || y < 0) return 0;
  D3D11_TEXTURE2D_DESC sourceDesc{};
  source->GetDesc(&sourceDesc);
  if (static_cast<UINT>(x) >= sourceDesc.Width || static_cast<UINT>(y) >= sourceDesc.Height ||
      sourceDesc.Format != DXGI_FORMAT_B8G8R8A8_UNORM) return 0;
  D3D11_TEXTURE2D_DESC stagingDesc = {};
  stagingDesc.Width = stagingDesc.Height = stagingDesc.ArraySize = stagingDesc.MipLevels = 1;
  stagingDesc.Format = sourceDesc.Format;
  stagingDesc.SampleDesc.Count = 1;
  stagingDesc.Usage = D3D11_USAGE_STAGING;
  stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  ComPtr<ID3D11Texture2D> staging;
  if (FAILED(device->CreateTexture2D(&stagingDesc, nullptr, staging.GetAddressOf()))) return 0;
  const D3D11_BOX region = {static_cast<UINT>(x), static_cast<UINT>(y), 0,
      static_cast<UINT>(x + 1), static_cast<UINT>(y + 1), 1};
  context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, source, 0, &region);
  D3D11_MAPPED_SUBRESOURCE mapped{};
  if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return 0;
  const auto* pixel = static_cast<const uint8_t*>(mapped.pData);
  const uint32_t color = static_cast<uint32_t>(pixel[2]) << 16 |
      static_cast<uint32_t>(pixel[1]) << 8 | pixel[0] |
      static_cast<uint32_t>(pixel[3]) << 24;
  context->Unmap(staging.Get(), 0);
  return color;
}

struct GlassCanvas {
  HWND window = nullptr;
  ComPtr<IDXGISwapChain3> swapChain;
  ComPtr<IDCompositionTarget> target;
  ComPtr<IDCompositionVisual> visual;
  ComPtr<IDCompositionEffectGroup> opacityEffect;
  winrt::handle latency;
  int width = 0, height = 0;
  ComPtr<ID3D11Texture2D> backbuffer, feedTexture;
  ComPtr<ID3D11RenderTargetView> renderTarget;
  ComPtr<ID3D11ShaderResourceView> feedView;
  bool fixedOrigin = false;
  bool clickThrough = false;

  // WS_EX_TRANSPARENT and HTTRANSPARENT only pass the mouse to windows of this
  // thread: a click on the drawn margin never reaches the desktop below. A
  // layered window is skipped by hit testing in every process, which the wide
  // studio shadow needs. The composition content is unaffected.
  void SetClickThrough(bool enabled) {
    if (clickThrough == enabled) return;
    const LONG_PTR style = GetWindowLongPtrW(window, GWL_EXSTYLE);
    SetWindowLongPtrW(window, GWL_EXSTYLE, enabled ? style | WS_EX_LAYERED : style & ~static_cast<LONG_PTR>(WS_EX_LAYERED));
    if (enabled) SetLayeredWindowAttributes(window, 0, 255, LWA_ALPHA);
    clickThrough = enabled;
  }

  ~GlassCanvas() {
    if (window) {
      g_glassCaptureRegistry.UnregisterSurface(window);
      DestroyWindow(window);
    }
  }

  bool Place(const RECT& bounds) const {
    return SetWindowPos(window, nullptr, bounds.left, bounds.top, bounds.right - bounds.left,
        bounds.bottom - bounds.top, SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOOWNERZORDER) != FALSE;
  }
  void Register(HWND owner) const {
    SetPropW(window, lume::window_ids::GlassSurfaceOwnerProp, owner);
    g_glassCaptureRegistry.RegisterSurface(window, owner);
  }
  void Unregister() const {
    RemovePropW(window, lume::window_ids::GlassSurfaceOwnerProp);
    g_glassCaptureRegistry.UnregisterSurface(window);
  }

  HRESULT PrepareBuffers(ID3D11Device* device, int w, int h) {
    const bool resize = width != w || height != h;
    if (!resize && renderTarget && feedView) return S_OK;
    renderTarget.Reset();
    backbuffer.Reset();
    feedView.Reset();
    feedTexture.Reset();
    HRESULT hr = resize ? swapChain->ResizeBuffers(2, w, h, DXGI_FORMAT_UNKNOWN,
        DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT) : S_OK;
    // D3D11 rotates buffer zero after Present, so this view stays bound to
    // the current back buffer without requesting a new view for every frame.
    if (SUCCEEDED(hr)) hr = swapChain->GetBuffer(0, IID_PPV_ARGS(backbuffer.GetAddressOf()));
    if (SUCCEEDED(hr)) hr = device->CreateRenderTargetView(backbuffer.Get(), nullptr, renderTarget.GetAddressOf());
    D3D11_TEXTURE2D_DESC description{};
    description.Width = w;
    description.Height = h;
    description.ArraySize = description.MipLevels = 1;
    description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    description.SampleDesc.Count = 1;
    description.Usage = D3D11_USAGE_DEFAULT;
    description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (SUCCEEDED(hr)) hr = device->CreateTexture2D(&description, nullptr, feedTexture.GetAddressOf());
    if (SUCCEEDED(hr)) hr = device->CreateShaderResourceView(feedTexture.Get(), nullptr, feedView.GetAddressOf());
    if (SUCCEEDED(hr)) { width = w; height = h; }
    return hr;
  }

  HRESULT Initialize(GlassInstance* glass, const RECT& bounds, IDXGIFactory2* factory,
                     ID3D11Device* device, IDCompositionDevice* composition, int w, int h) {
    const bool topmost = (GetWindowLongPtrW(glass->owner, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
    window = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT |
        WS_EX_TOOLWINDOW | (topmost ? WS_EX_TOPMOST : 0), lume::window_ids::GlassSurfaceClass,
        L"Lume Liquid Glass", WS_POPUP, bounds.left, bounds.top, bounds.right - bounds.left,
        bounds.bottom - bounds.top, nullptr, nullptr, MaterialModule(), glass);
    if (!window) return E_FAIL;
    if (!SetPropW(window, L"NonRudeHWND", reinterpret_cast<HANDLE>(TRUE)) ||
        !lume::platform::windows::PublishRegion(window, CreateRectRgn(0, 0, 0, 0))) return E_FAIL;
    lume::platform::windows::desktop_peek::SyncFromOwner(window, glass->owner);
    SetWindowDisplayAffinity(window, WDA_NONE);
    DXGI_SWAP_CHAIN_DESC1 description{};
    description.Width = w;
    description.Height = h;
    description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    description.SampleDesc.Count = 1;
    description.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    description.BufferCount = 2;
    description.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    description.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    description.Scaling = DXGI_SCALING_STRETCH;
    description.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
    ComPtr<IDXGISwapChain1> chain;
    HRESULT hr = factory->CreateSwapChainForComposition(device, &description, nullptr, chain.GetAddressOf());
    if (SUCCEEDED(hr)) hr = chain.As(&swapChain);
    if (SUCCEEDED(hr)) hr = swapChain->SetMaximumFrameLatency(1);
    if (SUCCEEDED(hr)) hr = composition->CreateTargetForHwnd(window, TRUE, target.GetAddressOf());
    if (SUCCEEDED(hr)) hr = composition->CreateVisual(visual.GetAddressOf());
    if (SUCCEEDED(hr)) hr = composition->CreateEffectGroup(opacityEffect.GetAddressOf());
    if (SUCCEEDED(hr)) hr = visual->SetContent(swapChain.Get());
    if (SUCCEEDED(hr)) hr = target->SetRoot(visual.Get());
    if (FAILED(hr)) return hr;
    const HANDLE event = swapChain->GetFrameLatencyWaitableObject();
    if (!event || event == INVALID_HANDLE_VALUE) return E_FAIL;
    latency.attach(event);
    width = w;
    height = h;
    return PrepareBuffers(device, w, h);
  }
};

bool InitializeAndRun(GlassInstance* glass) {
  SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  LogNative("InitializeAndRun");
  try {
    lume_glass::ResetMaterialCaptureAccess();
    lume_glass::RequireMaterialCaptureAccess(true);
    // Windows 10 supports WGC but cannot disable its notification border.
    // Reject that path before creating a surface, GPU device or capture pool.
    lume_glass::RequireCaptureBorderControl([] {
      return winrt::Windows::Foundation::Metadata::ApiInformation::IsPropertyPresent(
          L"Windows.Graphics.Capture.GraphicsCaptureSession", L"IsBorderRequired");
    }, [] { return static_cast<HRESULT>(winrt::to_hresult()); });
  } catch (const lume_glass::CaptureCompatibilityFailure& error) {
    LogNative("CaptureBorderControlUnavailable", error.error);
    throw;
  }
  // Probe capture before acquiring the GPU resources for the glass scene.
  try {
    if (!winrt::Windows::Graphics::Capture::GraphicsCaptureSession::IsSupported()) {
      LogNative("SceneInitialize", E_FAIL);
      SignalInitialization(glass, false);
      return false;
    }
  } catch (const winrt::hresult_error& error) {
    lume_glass::StopOnPersistentCaptureFailure(error.code());
    LogNative("SceneInit", error.code());
    throw;
  }
  const int surfaceLeft = GetSystemMetrics(SM_XVIRTUALSCREEN);
  const int surfaceTop = GetSystemMetrics(SM_YVIRTUALSCREEN);
  const int surfaceWidth = (std::max)(1, GetSystemMetrics(SM_CXVIRTUALSCREEN));
  const int surfaceHeight = (std::max)(1, GetSystemMetrics(SM_CYVIRTUALSCREEN));
  const RECT desktopBounds{surfaceLeft, surfaceTop, surfaceLeft + surfaceWidth, surfaceTop + surfaceHeight};
  RefreshLiveLens(glass);
  const RECT initialDockStage = DockFrostedStage(glass);
  const bool initialDockFixed = !IsRectEmpty(&initialDockStage);
  RECT surfaceCanvas = SurfaceCanvasBounds(glass, desktopBounds, initialDockStage);
  lume_glass::WindowEvents windowEvents(glass->wake);
  // Capture lower widget surfaces in Z-order, never the current lens itself.
  ComPtr<IDXGIFactory1> factory;
  ComPtr<IDXGIAdapter> adapter;
  HRESULT factoryResult = CreateDXGIFactory1(IID_PPV_ARGS(factory.GetAddressOf()));
  if (FAILED(factoryResult)) { LogNative("CreateDXGIFactory1", factoryResult); SignalInitialization(glass, false); return false; }
  HRESULT adapterResult = factory->EnumAdapters(0, adapter.GetAddressOf());
  if (FAILED(adapterResult)) { LogNative("EnumAdapters", adapterResult); SignalInitialization(glass, false); return false; }
  LogNative("FactoryAndAdapter");
  DXGI_ADAPTER_DESC adapterDescription{};
  if(SUCCEEDED(adapter->GetDesc(&adapterDescription))) {
    char details[128]{};
    std::snprintf(details,sizeof(details),"vendor=0x%04x device=0x%04x luid=%08lx:%08lx",
        adapterDescription.VendorId,adapterDescription.DeviceId,
        static_cast<unsigned long>(adapterDescription.AdapterLuid.HighPart),adapterDescription.AdapterLuid.LowPart);
    lume::platform::windows::material_diagnostics::Write("GraphicsAdapter",S_OK,details);
  }
  std::shared_ptr<GlassCaptureRegistry::Graphics> graphics;
  try { graphics = g_glassCaptureRegistry.AcquireGraphics(adapter.Get()); }
  catch (const winrt::hresult_error& error) {
    LogNative("D3D11CreateDevice", error.code()); SignalInitialization(glass, false); return false;
  }
  LogNative("D3D11CreateDevice");
  ComPtr<ID3D11Device> device = graphics->device;
  ComPtr<ID3D11DeviceContext> context = graphics->context;
  GlassScene scene;
  if (!scene.Initialize(graphics, glass->wake, surfaceLeft, surfaceTop, surfaceWidth, surfaceHeight)) {
    LogNative("SceneInitialize",E_FAIL);
    SignalInitialization(glass, false); return false;
  }
  OutputCapture output;
  output.desktopView = scene.View();
  output.bounds = {surfaceLeft, surfaceTop, surfaceLeft + surfaceWidth, surfaceTop + surfaceHeight};
  ComPtr<IDXGIDevice> dxgiDevice;
  ComPtr<IDXGIFactory2> factory2;
  HRESULT dxgiResult = device.As(&dxgiDevice);
  HRESULT factory2Result = factory.As(&factory2);
  if (FAILED(dxgiResult) || FAILED(factory2Result)) { LogNative("QueryDCompInterfaces", FAILED(dxgiResult) ? dxgiResult : factory2Result); SignalInitialization(glass, false); return false; }
  RefreshLiveLens(glass);
  int surfaceExtent = SurfaceExtent(glass);
  const auto bufferSize = [&surfaceExtent](int lens, int canvas = 0) {
    return (((std::max)(lens + 2 * surfaceExtent, canvas) + 63) / 64) * 64;
  };
  int bufferWidth = initialDockFixed ? bufferSize(0, surfaceCanvas.right - surfaceCanvas.left) : bufferSize(glass->lensWidth);
  int bufferHeight = initialDockFixed ? bufferSize(0, surfaceCanvas.bottom - surfaceCanvas.top) : bufferSize(glass->lensHeight);
  ComPtr<IDCompositionDevice> compositionDevice;
  auto activeCanvas = std::make_unique<GlassCanvas>();
  std::unique_ptr<GlassCanvas> standbyCanvas;
  HRESULT compositionResult = DCompositionCreateDevice(dxgiDevice.Get(), IID_PPV_ARGS(compositionDevice.GetAddressOf()));
  if (SUCCEEDED(compositionResult)) compositionResult = activeCanvas->Initialize(glass, surfaceCanvas,
      factory2.Get(), device.Get(), compositionDevice.Get(), bufferWidth, bufferHeight);
  if (SUCCEEDED(compositionResult)) compositionResult = compositionDevice->Commit();
  if (FAILED(compositionResult)) {
    LogNative("DCompInit", compositionResult);
    SignalInitialization(glass, false); return false;
  }
  activeCanvas->Register(glass->owner);
  glass->surface = activeCanvas->window;
  struct ResetCanvasHandle {
    GlassInstance* glass;
    ~ResetCanvasHandle() { glass->surface = nullptr; }
  } resetCanvasHandle{glass};
  LogNative("DCompInit");
  ComPtr<ID3D11VertexShader> vertexShader;
  ComPtr<ID3D11PixelShader> pixelShader;
  ComPtr<ID3D11PixelShader> frostedShader;
  ComPtr<ID3D11PixelShader> studioShader;
  ComPtr<ID3D11BlendState> overlayBlend;
  // V7 content layer resources (render worker only).
  ComPtr<ID3D11PixelShader> contentShader;
  ComPtr<ID3D11Buffer> contentConstants;  // b1: x = content alpha multiplier
  ComPtr<ID3D11Texture2D> contentTexture;
  ComPtr<ID3D11ShaderResourceView> contentView;
  unsigned contentTextureWidth = 0, contentTextureHeight = 0;
  unsigned contentUploaded = ~0u;
  ComPtr<ID3D11Buffer> constantBuffer;
  ComPtr<ID3D11SamplerState> sampler;
  ComPtr<ID3D11RasterizerState> rasterizer;
  namespace shaders = lume_material_bytecode;
  if (FAILED(graphics->VertexProgram(shaders::vertex, vertexShader.GetAddressOf())) ||
      FAILED(graphics->PixelProgram(graphics->Liquid, shaders::liquid, pixelShader.GetAddressOf()))) {
    LogNative("ShaderInit", E_FAIL); SignalInitialization(glass, false); return false;
  }
  D3D11_BLEND_DESC blendDescription{};
  auto& blend = blendDescription.RenderTarget[0];
  blend.BlendEnable = TRUE;
  blend.SrcBlend = blend.SrcBlendAlpha = D3D11_BLEND_ONE;
  blend.DestBlend = blend.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
  blend.BlendOp = blend.BlendOpAlpha = D3D11_BLEND_OP_ADD;
  blend.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
  if (FAILED(graphics->PixelProgram(graphics->Frosted, shaders::frosted, frostedShader.GetAddressOf())) ||
      FAILED(graphics->PixelProgram(graphics->Studio, shaders::liquidStudio, studioShader.GetAddressOf())) ||
      FAILED(graphics->PixelProgram(graphics->Content, shaders::contentBlit, contentShader.GetAddressOf())) ||
      FAILED(device->CreateBlendState(&blendDescription, overlayBlend.GetAddressOf()))) {
    LogNative("FrostedShaderInit", E_FAIL); SignalInitialization(glass, false); return false;
  }
  LogNative("ShaderInit");
  D3D11_BUFFER_DESC constantDescription = {};
  constantDescription.ByteWidth = sizeof(GlassConstants);
  constantDescription.Usage = D3D11_USAGE_DYNAMIC;
  constantDescription.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
  constantDescription.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
  D3D11_SAMPLER_DESC samplerDescription = {};
  samplerDescription.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
  samplerDescription.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
  samplerDescription.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
  samplerDescription.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
  samplerDescription.MaxLOD = D3D11_FLOAT32_MAX;
  D3D11_RASTERIZER_DESC rasterizerDescription = {};
  rasterizerDescription.FillMode = D3D11_FILL_SOLID;
  rasterizerDescription.CullMode = D3D11_CULL_NONE;
  rasterizerDescription.ScissorEnable = TRUE;
  rasterizerDescription.DepthClipEnable = TRUE;
  const HRESULT bufferResult = device->CreateBuffer(&constantDescription, nullptr, constantBuffer.GetAddressOf());
  const HRESULT samplerResult = device->CreateSamplerState(&samplerDescription, sampler.GetAddressOf());
  const HRESULT rasterResult = device->CreateRasterizerState(&rasterizerDescription, rasterizer.GetAddressOf());
  if (FAILED(bufferResult) || FAILED(samplerResult) || FAILED(rasterResult)) {
    LogNative("PipelineResources", FAILED(bufferResult) ? bufferResult : FAILED(samplerResult) ? samplerResult : rasterResult);
    SignalInitialization(glass, false); return false;
  }
  LogNative("ResourceInit");
  RefreshLiveLens(glass);
  SignalInitialization(glass, true);
  RECT previousRegion{}, previousScreenRegion{}, publishedRegion{};
  bool keepCanvasOrigin = initialDockFixed;
  bool keepMovedLensOrigin = false;
  bool regionExact = false;
  float previousInnerRadius=-1;
  POINT presentedOrigin{}, renderOrigin{};
  float presentedOpacity = -1;
  unsigned presentedFrames = 0;
  unsigned renderedRevision = 0;
  bool wasVisible = false;
  const ULONGLONG hiddenWarmupUntil = GetTickCount64() + 2000;
  ULONGLONG motionUntil = 0;
  ComPtr<IDXGIFactory1> presentationFactory=factory;
  ComPtr<IDXGIOutput> presentationOutput;
  lume_glass::DisplayTimingRefresh displayTiming;
  lume_glass::FrameLatencyRecovery frameRecovery;
  auto interactionTime = std::chrono::steady_clock::now();
  int interactionX = glass->lensX, interactionY = glass->lensY;
  bool interactionDirty = false;
  // LUME_GLASS_TIMING (with LUME_GLASS_LOG): one line per presented frame, for
  // frame-interval probes (launchpad_open_probe, island_expand_probe).
  const bool frameTiming = GetEnvironmentVariableA("LUME_GLASS_TIMING", nullptr, 0) > 0;
  // Frame sync with the owner (see the loop top).
  bool syncPending = false;
  LARGE_INTEGER qpcFrequency{};
  QueryPerformanceFrequency(&qpcFrequency);
  int64_t vblankQpc = 0;
  const HANDLE syncTimer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
  struct SyncTimerLease { HANDLE value; ~SyncTimerLease() { if (value) CloseHandle(value); } } syncTimerLease{syncTimer};
  unsigned revisionAtVblank = 0;
  double refreshMs = 1000.0 / 60;
  auto vblankAt = std::chrono::steady_clock::now();
  while (!glass->stop.load(std::memory_order_relaxed)) {
    // No prompt and at most one ordinary permission RPC per second. A revoked
    // grant retires this scene instead of continuing a now-bordered capture.
    lume_glass::RequireMaterialCaptureAccess();
    ++glass->sceneChecks;
    const HRESULT deviceState=device->GetDeviceRemovedReason();
    if (FAILED(deviceState)) {glass->lastError=deviceState;glass->failed=true;break;}
    if (!IsWindow(glass->owner)) { glass->stop = true; break; }
    const bool ownerVisible = IsWindowVisible(glass->owner) && !IsIconic(glass->owner) &&
        !GetPropW(glass->owner,lume::window_ids::LayerSuppressedProp);
    if (ownerVisible) wasVisible = true;
    else if (wasVisible) break;
    if (GetSystemMetrics(SM_XVIRTUALSCREEN) != surfaceLeft || GetSystemMetrics(SM_YVIRTUALSCREEN) != surfaceTop ||
        GetSystemMetrics(SM_CXVIRTUALSCREEN) != surfaceWidth || GetSystemMetrics(SM_CYVIRTUALSCREEN) != surfaceHeight) break;
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
      TranslateMessage(&message); DispatchMessageW(&message);
    }
    // Keep the last committed pixels and capture leases across ordinary
    // application coverage. Recreating WGC/our surface here made restoring
    // the desktop flash and repeatedly allocated capture-service buffers.
    // Ignore capture-frame wakes while covered: no scene/dequeue/Present work
    // is useful until the foreground observer uncovers this desktop pane.
    if(GetPropW(glass->owner,lume::window_ids::ContentOccludedProp)) {
      MsgWaitForMultipleObjectsEx(0,nullptr,kHiddenResumeWaitMs,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
      interactionTime=std::chrono::steady_clock::now();syncPending=false;continue;
    }
    // A launchpad is prepared with a hidden owner and opacity zero. Keep its
    // first two frames warm and await a captured scene, then retain the
    // resources without processing backdrop frames or submitting invisible
    // GPU work. Otherwise activity elsewhere on this display kept that large
    // hidden panel rendering continuously for the lifetime of the Dock.
    // Explicit parameter updates may still prepare new content before Show.
    // Bound warmup for an unavailable source; showing the owner always resumes it.
    if (!ownerVisible && presentedFrames >= 2 &&
        (glass->frameReady || GetTickCount64() >= hiddenWarmupUntil) &&
        glass->revision.load() == renderedRevision) {
      const HANDLE wakeEvent = glass->wake->Handle();
      MsgWaitForMultipleObjectsEx(1, &wakeEvent, kHiddenResumeWaitMs,
          QS_ALLINPUT, MWMO_INPUTAVAILABLE);
      interactionTime = std::chrono::steady_clock::now();
      syncPending = false;
      continue;
    }
    // Resolve the display clock before using it to predict a timeline frame.
    // Same-monitor refresh-rate/HDR changes do not necessarily change HMONITOR.
    const auto monitor=MonitorFromWindow(glass->owner,MONITOR_DEFAULTTONEAREST);
    const auto monitorKey=reinterpret_cast<std::uintptr_t>(monitor);
    const auto displayGeneration=glass->displayGeneration.load();
    const auto timingNow=GetTickCount64();
    if(displayTiming.Due(monitorKey,displayGeneration,timingNow)){
      const bool rebind=!presentationOutput || displayTiming.NeedsRebind(monitorKey,displayGeneration,
          presentationFactory && presentationFactory->IsCurrent());
      HRESULT result=S_OK;
      if(rebind){
        vblankQpc=0;syncPending=false;
        result=ResolvePresentationOutput(monitor,presentationFactory,presentationOutput);
      }
      DXGI_OUTPUT_DESC description{};
      if(SUCCEEDED(result))result=presentationOutput?presentationOutput->GetDesc(&description):DXGI_ERROR_NOT_FOUND;
      if(SUCCEEDED(result) && (!description.AttachedToDesktop || description.Monitor!=monitor))result=DXGI_ERROR_NOT_FOUND;
      if(SUCCEEDED(result)){
        DEVMODEW mode{};mode.dmSize=sizeof(mode);
        const double period=EnumDisplaySettingsW(description.DeviceName,ENUM_CURRENT_SETTINGS,&mode) && mode.dmDisplayFrequency>1
            ?1000.0/mode.dmDisplayFrequency:1000.0/60;
        const bool changed=std::abs(period-refreshMs)>.0001;
        if(changed){refreshMs=period;vblankQpc=0;syncPending=false;}
        if(rebind||changed){
          char detail[128]{};
          std::snprintf(detail,sizeof(detail),"generation=%llu refreshHz=%.2f rebind=%u",
              static_cast<unsigned long long>(displayGeneration),1000.0/refreshMs,rebind?1u:0u);
          lume::platform::windows::material_diagnostics::Write("DisplayTimingReady",S_OK,detail);
        }
      }else{
        presentationOutput.Reset();presentationFactory.Reset();vblankQpc=0;syncPending=false;
        LogNative("DisplayTimingResolve",result);
      }
      displayTiming.Checked(monitorKey,displayGeneration,timingNow,SUCCEEDED(result));
    }
    // V7 timeline: place this frame where the owner's motion is at the moment
    // the frame reaches the screen (the next refresh), whatever its thread does.
    bool timelineActive = false;
    {
      std::lock_guard<std::mutex> lock(glass->contentMutex);
      if (!glass->timeline.empty() && glass->timelineStep > 0) {
        LARGE_INTEGER nowQpc{};
        QueryPerformanceCounter(&nowQpc);
        const double ticksPerMs = static_cast<double>(qpcFrequency.QuadPart) / 1000.0;
        double display = static_cast<double>(nowQpc.QuadPart);
        if (vblankQpc) {
          const double period = refreshMs * ticksPerMs;
          const double since = display - static_cast<double>(vblankQpc);
          display = static_cast<double>(vblankQpc) + period * (std::max)(1.0, std::ceil(since / period));
        }
        const double t = (display - static_cast<double>(glass->timelineStart)) / ticksPerMs / glass->timelineStep;
        const size_t last = glass->timeline.size() - 1;
        const double clamped = (std::max)(0.0, (std::min)(static_cast<double>(last), t));
        const size_t index = static_cast<size_t>(clamped);
        const auto& a = glass->timeline[index];
        const auto& b = glass->timeline[(std::min)(last, index + 1)];
        const float f = static_cast<float>(clamped - static_cast<double>(index));
        const auto mix = [f](float x, float y) { return x + (y - x) * f; };
        glass->lensOverride = true;
        glass->lensRect[0] = mix(a.lensX, b.lensX); glass->lensRect[1] = mix(a.lensY, b.lensY);
        glass->lensRect[2] = mix(a.lensWidth, b.lensWidth); glass->lensRect[3] = mix(a.lensHeight, b.lensHeight);
        glass->contentRect[0] = mix(a.contentX, b.contentX); glass->contentRect[1] = mix(a.contentY, b.contentY);
        glass->contentRect[2] = mix(a.contentWidth, b.contentWidth); glass->contentRect[3] = mix(a.contentHeight, b.contentHeight);
        glass->opacity = mix(a.opacity, b.opacity);
        glass->contentOpacity = mix(a.contentOpacity, b.contentOpacity);
        glass->cornerRadius = mix(a.cornerRadius, b.cornerRadius);
        if(glass->islandShapeTimeline.size()==glass->timeline.size())
          glass->islandShape=mix(glass->islandShapeTimeline[index],glass->islandShapeTimeline[(std::min)(last,index+1)]);
        {
          std::lock_guard<std::mutex> panelsLock(glass->discsMutex);
          glass->panels.clear();
          for (uint32_t i = 0; i < a.panelCount && i < b.panelCount; ++i) {
            const auto& p = a.panels[i];
            const auto& q = b.panels[i];
            glass->panels.push_back({mix(p.x, q.x), mix(p.y, q.y), mix(p.width, q.width), mix(p.height, q.height),
                p.radius < 0 ? p.radius : mix(p.radius, q.radius)});
          }
        }
        // Keep presenting every refresh until a refresh past the last frame.
        timelineActive = t <= static_cast<double>(last) + 1.0 / glass->timelineStep * refreshMs + 1;
      }
    }
    if (timelineActive) { motionUntil = GetTickCount64() + 120; interactionDirty = true; syncPending = false; }
    // While the owner animates it resizes its window and then submits the
    // material, once per refresh. Wait (at most half a refresh) for this
    // frame's submission before reading the lens, so glass and foreground
    // reach the screen on the same refresh instead of drifting by one.
    if (syncPending && !keepCanvasOrigin && GetTickCount64() < motionUntil) {
      const auto deadline = vblankAt + std::chrono::duration<double, std::milli>(refreshMs / 2);
      for (auto now = std::chrono::steady_clock::now();
           glass->revision.load() == revisionAtVblank && now < deadline; now = std::chrono::steady_clock::now()) {
        const auto left = std::chrono::duration<double, std::milli>(deadline - now).count();
        // A sub-millisecond timer: a plain wait rounds up to the 15.6 ms system
        // tick and would miss the very frame this wait is meant to keep.
        LARGE_INTEGER due{};
        due.QuadPart = -static_cast<LONGLONG>(left * 10000);
        if (syncTimer && SetWaitableTimer(syncTimer, &due, 0, nullptr, nullptr, FALSE)) {
          const HANDLE handles[2] = {glass->wake->Handle(), syncTimer};
          WaitForMultipleObjects(2, handles, FALSE, 50);
        } else {
          Sleep(0);
        }
      }
    }
    syncPending = false;
    RefreshLiveLens(glass);
    const int stageWidth = glass->stageWidth.load(std::memory_order_relaxed);
    const float innerRadius = glass->innerRadius.load(std::memory_order_relaxed);
    surfaceExtent = SurfaceExtent(glass);
    const RECT currentRegion = {glass->lensX - surfaceLeft - surfaceExtent, glass->lensY - surfaceTop - surfaceExtent,
        glass->lensX + glass->lensWidth - surfaceLeft + surfaceExtent, glass->lensY + glass->lensHeight - surfaceTop + surfaceExtent};
    const bool translated = !IsRectEmpty(&previousScreenRegion) &&
        (currentRegion.left != previousScreenRegion.left || currentRegion.top != previousScreenRegion.top);
    // The icon HWND spans the magnification range, so the frosted frame can
    // follow the bar without moving or switching canvases on every hover frame.
    const RECT dockStage = DockFrostedStage(glass);
    const bool dockFixed = !IsRectEmpty(&dockStage);
    keepMovedLensOrigin = stageWidth == 0 && innerRadius <= 0 && (keepMovedLensOrigin || translated);
    keepCanvasOrigin = dockFixed || keepMovedLensOrigin;
    const RECT nextCanvas = SurfaceCanvasBounds(glass, desktopBounds, dockStage, keepCanvasOrigin ? &surfaceCanvas : nullptr);
    const int canvasWidth = keepCanvasOrigin ? nextCanvas.right - nextCanvas.left : 0;
    const int canvasHeight = keepCanvasOrigin ? nextCanvas.bottom - nextCanvas.top : 0;
    const bool boundsChanged = !EqualRect(&surfaceCanvas, &nextCanvas);
    const bool replacingCanvas = keepCanvasOrigin && (boundsChanged || !activeCanvas->fixedOrigin) &&
        IsWindowVisible(activeCanvas->window);
    GlassCanvas* frameCanvas = activeCanvas.get();
    if (replacingCanvas) {
      if (!standbyCanvas) {
        standbyCanvas = std::make_unique<GlassCanvas>();
        const auto hr = standbyCanvas->Initialize(glass, nextCanvas, factory2.Get(), device.Get(), compositionDevice.Get(),
            bufferSize(dockFixed ? 0 : glass->lensWidth.load(), canvasWidth),
            bufferSize(dockFixed ? 0 : glass->lensHeight.load(), canvasHeight));
        if (FAILED(hr)) { glass->lastError = hr; break; }
      } else if (!standbyCanvas->Place(nextCanvas)) {
        glass->lastError = E_FAIL; break;
      }
      frameCanvas = standbyCanvas.get();
    } else if (boundsChanged) {
      if (!activeCanvas->Place(nextCanvas)) { glass->lastError = E_FAIL; break; }
      surfaceCanvas = nextCanvas;
    }
    frameCanvas->SetClickThrough(HasWideSurface(glass));
    const auto lensRead = std::chrono::steady_clock::now();
    const auto interactionNow = std::chrono::steady_clock::now();
    lume_glass::InteractionInput input;
    {
      std::lock_guard<std::mutex> lock(glass->interactionMutex);
      input = glass->interactionInput;
    }
    if (glass->frosted) input = {};
    const int nextInteractionX = glass->lensX, nextInteractionY = glass->lensY;
    interactionDirty |= glass->interaction.Step(input, std::chrono::duration<float>(interactionNow - interactionTime).count(),
        static_cast<float>(nextInteractionX - interactionX), static_cast<float>(nextInteractionY - interactionY),
        GetDpiForWindow(glass->owner) / 96.f);
    interactionTime = interactionNow; interactionX = nextInteractionX; interactionY = nextInteractionY;
    glass->interactionPressure = glass->interaction.pressure.value;
    glass->interactionMotion = std::hypot(glass->interaction.motionX.value, glass->interaction.motionY.value);
    RECT localRegion = currentRegion;
    OffsetRect(&localRegion, surfaceLeft - nextCanvas.left, surfaceTop - nextCanvas.top);
    const bool geometryChanged = !EqualRect(&localRegion, &previousRegion) || innerRadius!=previousInnerRadius;
    if (!EqualRect(&currentRegion, &previousScreenRegion) || geometryChanged) motionUntil = GetTickCount64() + 120;
    previousScreenRegion = currentRegion;
    // A plain lens publishes its window region exactly only at rest. While it
    // moves or resizes the region only grows (with headroom): a new region
    // every frame cost 1-5 ms and made the glass miss vblanks. Outside the
    // lens the swap chain is transparent, so a larger region shows nothing.
    const bool plain = innerRadius <= 0;
    RECT regionTarget = localRegion;
    bool publish = false;
    if (replacingCanvas) {
      publish = true;
    } else if (!plain) {
      publish = geometryChanged;
    } else if (geometryChanged && presentedFrames > 0 && !IsRectEmpty(&publishedRegion)) {
      RECT grown{};
      UnionRect(&grown, &publishedRegion, &localRegion);
      if (!EqualRect(&grown, &publishedRegion)) {
        InflateRect(&grown, (localRegion.right - localRegion.left) / 8, (localRegion.bottom - localRegion.top) / 8);
        regionTarget = grown;
        publish = true;
      }
    } else if (geometryChanged) {
      publish = true;  // first frame
    } else if (!regionExact && GetTickCount64() >= motionUntil) {
      publish = true;  // settled: the exact region again
    }
    if (publish) {
      HRGN region = CreateRectRgn(regionTarget.left, regionTarget.top, regionTarget.right, regionTarget.bottom);
      if(!plain){
        DeleteObject(region);
        const float ownerDpi=GetDpiForWindow(glass->owner)/96.0f;
        const int left=glass->lensX-surfaceCanvas.left,top=glass->lensY-surfaceCanvas.top;
        const int width=glass->lensWidth,height=glass->lensHeight;
        const int edge=static_cast<int>(std::lround(8*ownerDpi));
        const int hole=static_cast<int>(std::lround(innerRadius*ownerDpi));
        region=lume::platform::windows::CreateAnnularRegion(
            {left+edge,top+edge,left+width-edge,top+height-edge},
            {left+width/2-hole,top+height/2-hole,left+width/2+hole,top+height/2+hole});
      }
      if (!lume::platform::windows::PublishRegion(frameCanvas->window,region)) {
        glass->lastError=E_FAIL;glass->frameReady=false;
        ShowWindow(glass->surface,SW_HIDE);break;
      }
      publishedRegion = regionTarget;
      regionExact = EqualRect(&regionTarget, &localRegion) != FALSE;
    }
    if (geometryChanged) {
      previousRegion = localRegion;
      previousInnerRadius = innerRadius;
    }
    std::unique_lock<lume::material::ContextMutex> contextLock(graphics->contextMutex, std::defer_lock);
    lume::material::LockDispatching(contextLock, lume::window_ids::GlassRestackMessage);
    // Clear bound resources on early exits too. The shared context must not
    // retain this scene's swap-chain targets after its worker releases them.
    struct ClearBindingsOnExit {
      ID3D11DeviceContext* context;
      std::unique_lock<lume::material::ContextMutex>& lock;
      ~ClearBindingsOnExit() { if (lock.owns_lock()) context->ClearState(); }
    } clearBindings{context.Get(), contextLock};
    // Buffers follow the lens exactly only at rest. While it moves they only
    // grow, with headroom, so a resizing lens (an opening launchpad, a
    // spreading island) does not reallocate the swap chain every 64 px.
    const bool lensMoving = GetTickCount64() < motionUntil;
    const auto nextSize = [&](int lens, int current, int limit, int canvas) {
      const int exact = bufferSize(lens, canvas);
      if (exact > current) return lensMoving ? (std::min)((std::max)(exact, bufferSize(lens + lens / 4)), bufferSize(limit)) : exact;
      return lensMoving ? current : exact;
    };
    // An explicit lens moves within its owner (with overshoot): size the
    // buffers for that whole stage at once rather than growing mid-motion.
    const int stageHeight = glass->stageHeight.load(std::memory_order_relaxed);
    const int nextWidth = dockFixed ? bufferSize(0, canvasWidth) : stageWidth
        ? (std::max)(bufferWidth, bufferSize(stageWidth + stageWidth / 5)) : nextSize(glass->lensWidth, bufferWidth, surfaceWidth, canvasWidth);
    const int nextHeight = dockFixed ? bufferSize(0, canvasHeight) : stageWidth
        ? (std::max)(bufferHeight, bufferSize(stageHeight + stageHeight / 5)) : nextSize(glass->lensHeight, bufferHeight, surfaceHeight, canvasHeight);
    auto* swapChain = frameCanvas->swapChain.Get();
    const bool resized = nextWidth != frameCanvas->width || nextHeight != frameCanvas->height;
    if (resized) context->OMSetRenderTargets(0, nullptr, nullptr);
    const HRESULT buffers = frameCanvas->PrepareBuffers(device.Get(), nextWidth, nextHeight);
    if (FAILED(buffers)) { glass->lastError = buffers; break; }
    bufferWidth = nextWidth;
    bufferHeight = nextHeight;
    if (resized && !replacingCanvas) presentedFrames = 0;
    glass->surfacePixels = bufferWidth * bufferHeight;
    // The image (Present) and the visual offset (Commit) reach DWM as two
    // separate updates. Moving the origin with the lens every frame let DWM show
    // a new image at the old offset now and then: the whole glass jolted by that
    // frame's motion and back. An explicit lens draws on a fixed origin centred
    // on its stage, so the offset holds still through the motion.
    renderOrigin = {currentRegion.left, currentRegion.top};
    if (keepCanvasOrigin) {
      renderOrigin = {nextCanvas.left - surfaceLeft, nextCanvas.top - surfaceTop};
    } else if (stageWidth) {
      const POINT stage{glass->stageX.load(std::memory_order_relaxed) - surfaceLeft - (bufferWidth - stageWidth) / 2,
                        glass->stageY.load(std::memory_order_relaxed) - surfaceTop - (bufferHeight - stageHeight) / 2};
      if (currentRegion.left >= stage.x && currentRegion.top >= stage.y &&
          currentRegion.right <= stage.x + bufferWidth && currentRegion.bottom <= stage.y + bufferHeight)
        renderOrigin = stage;  // otherwise (outside its stage) follow the lens
    }
    const int renderLeft = surfaceLeft + renderOrigin.x;
    const int renderTop = surfaceTop + renderOrigin.y;
    ID3D11RenderTargetView* target = frameCanvas->renderTarget.Get();
    D3D11_VIEWPORT viewport = {0, 0, static_cast<float>(bufferWidth), static_cast<float>(bufferHeight), 0, 1};
    const auto bindPipeline = [&] {
      context->OMSetRenderTargets(1, &target, nullptr);
      context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
      context->RSSetState(rasterizer.Get());
      context->RSSetViewports(1, &viewport);
      context->IASetInputLayout(nullptr);
      context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
      context->VSSetShader(vertexShader.Get(), nullptr, 0);
      context->PSSetShader(pixelShader.Get(), nullptr, 0);
      context->VSSetConstantBuffers(0, 1, constantBuffer.GetAddressOf());
      context->PSSetConstantBuffers(0, 1, constantBuffer.GetAddressOf());
      context->PSSetSamplers(0, 1, sampler.GetAddressOf());
    };
    bindPipeline();
    const float dpi = GetDpiForWindow(glass->owner) / 96.0f;
    const float materialZoom = (std::max)(1.0f, (std::min)(glass->lensWidth / (340.0f * dpi), glass->lensHeight / (360.0f * dpi)));
    // The reflection reaches 24px beyond the rim with a 7.41px blur footprint.
    // The shadow of liquid glass is subtracted from the captured desktop as far as it is drawn.
    const int captureMargin = (std::max)(static_cast<int>(std::ceil(32.0f * dpi * materialZoom)) + 1,
        HasWideSurface(glass) ? surfaceExtent + 2 : 0);
    RECT region = {glass->lensX.load() - captureMargin, glass->lensY.load() - captureMargin,
        glass->lensX.load() + glass->lensWidth.load() + captureMargin,
        glass->lensY.load() + glass->lensHeight.load() + captureMargin};
    // An anchored timeline already contains the complete owner trajectory.
    // Re-reading the growing owner HWND here made the capture region change
    // every animation frame, forcing GlassScene to rescan/rebuild its WGC scene
    // while the island expanded. Use the fixed timeline envelope instead; the
    // shader still follows the exact per-frame lens keyframe inside it.
    bool anchoredStage = false;
    if (std::lock_guard<std::mutex> lock(glass->contentMutex); glass->lensOverride) {
      if (glass->anchored && !IsRectEmpty(&glass->anchorStage)) {
        RECT stage = glass->anchorStage;
        InflateRect(&stage, captureMargin, captureMargin);
        UnionRect(&region, &region, &stage);
        anchoredStage = true;
      }
      if (!anchoredStage) {
        RECT client{};
        POINT origin{};
        if (GetClientRect(glass->owner, &client) && ClientToScreen(glass->owner, &origin)) {
          const int width = client.right - client.left, height = client.bottom - client.top;
          const float zoom = (std::max)(1.0f, (std::min)(width / (340.0f * dpi), height / (360.0f * dpi)));
          const int margin = static_cast<int>(std::ceil(32.0f * dpi * zoom)) + 1;
          const RECT stage = {origin.x - width / 10 - margin, origin.y - height / 10 - margin,
              origin.x + width + width / 10 + margin, origin.y + height + height / 10 + margin};
          UnionRect(&region, &region, &stage);
        }
      }
    }
    const RECT sampleBounds = OwnerMonitorBounds(glass->owner,
        {surfaceLeft, surfaceTop, surfaceLeft + surfaceWidth, surfaceTop + surfaceHeight});
    RECT monitorRegion{};
    bool sceneChanged = false;
    const HWND anchor=glass->sceneAnchor.load(std::memory_order_relaxed);
    // Only the reserved wide-blur profile 4 uses the reduced backdrop; every
    // other profile (including the liquid path) needs the full-resolution scene.
    scene.SetBackdropScale(glass->opticalProfile.load(std::memory_order_relaxed) == 4 ? 4 : 1);
    if (IntersectRect(&monitorRegion, &region, &sampleBounds))
      sceneChanged = scene.Render(anchor&&IsWindow(anchor)?anchor:glass->owner,
          glass->surface, monitorRegion, device.Get(), context.Get(),contextLock,bindPipeline);
    output.desktopView = scene.View();
    output.bounds = scene.PresentationBounds(monitorRegion);
    glass->scenePixels = scene.Pixels();
    glass->sources = scene.sourceCount;
    glass->readySources = scene.readyCount;
    glass->desktopIconSources = scene.desktopIconSources;
    glass->desktopIconReady = scene.desktopIconReady;
    glass->captureFrames = scene.captureFrames;
    glass->deferredScenes = scene.deferredScenes;
    if (glass->sampleRequested.exchange(false)) {
      glass->sampleColor = scene.Sample(device.Get(), context.Get(), glass->lensX + glass->lensWidth / 2,
          glass->lensY + glass->lensHeight / 2);
      ++glass->samples;
    }
    // The shared immediate context is only held while issuing GPU work. Frame
    // pacing and message waits must leave it available to other glass scenes.
    context->ClearState();
    contextLock.unlock();
    if(glass->stop)break;
    if (replacingCanvas && !scene.Presentable()) {
      WaitForSingleObject(glass->wake->Handle(), 16);
      continue;
    }
    if (!replacingCanvas && GetTickCount64() >= motionUntil) standbyCanvas.reset();
    const unsigned revision = glass->revision.load();
    if (presentedFrames >= 2 && GetTickCount64() >= motionUntil && !sceneChanged && !interactionDirty && revision == renderedRevision) {
      // Capture frames and window events wake each consumer independently.
      // Keep a bounded fallback for missed shell events and capture retries.
      // Do not consume the swap-chain semaphore until a frame is needed.
      const HANDLE wakeEvent = glass->wake->Handle();
      MsgWaitForMultipleObjectsEx(1, &wakeEvent, windowEvents.Available() ? 250 : kIdleWakeFallbackMs,
          QS_ALLINPUT, MWMO_INPUTAVAILABLE);
      // A new press after an idle wait starts now, not 250ms in the past.
      interactionTime = std::chrono::steady_clock::now() - std::chrono::milliseconds(8);
      continue;
    }
    // Messages (window events from anything on the desktop, the owner's own
    // moves) arrive several times per frame. Handle them and keep waiting for
    // the frame slot: restarting the loop on each one made the glass miss
    // frames whenever something else on the desktop was animating.
    const ULONGLONG waitEnd = GetTickCount64() + 1000;
    const HANDLE frameLatencyWaitableObject = frameCanvas->latency.get();
    DWORD wait = WAIT_TIMEOUT;
    for (;;) {
      const ULONGLONG now = GetTickCount64();
      wait = now >= waitEnd ? WAIT_TIMEOUT : MsgWaitForMultipleObjectsEx(1, &frameLatencyWaitableObject,
          static_cast<DWORD>(waitEnd - now), QS_ALLINPUT, MWMO_INPUTAVAILABLE);
      if (wait != WAIT_OBJECT_0 + 1) break;
      MSG pending{};
      while (PeekMessageW(&pending, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&pending); DispatchMessageW(&pending); }
      if (glass->stop.load(std::memory_order_relaxed)) break;
    }
    const DWORD waitError=wait==WAIT_FAILED?GetLastError():ERROR_SUCCESS;
    if (glass->stop.load(std::memory_order_relaxed)) break;
    const bool activeOwner=IsWindowVisible(glass->owner) && !IsIconic(glass->owner) &&
        !GetPropW(glass->owner,lume::window_ids::LayerSuppressedProp);
    if(!IsWindow(glass->owner) || (wasVisible && !activeOwner))break;
    if (wait == WAIT_TIMEOUT) {
      if (replacingCanvas) { glass->lastError = HRESULT_FROM_WIN32(ERROR_TIMEOUT); break; }
      ++glass->revision;
      if(frameRecovery.TimedOut(activeOwner)){
        const HRESULT error=HRESULT_FROM_WIN32(ERROR_TIMEOUT);
        glass->lastError=error;glass->failed=true;glass->frameReady=false;
        char detail[96]{};std::snprintf(detail,sizeof(detail),"consecutive=%u waitMs=1000",frameRecovery.Timeouts());
        lume::platform::windows::material_diagnostics::Write("FrameLatencyRecovery",error,detail);
        // Run retires this scene and waits its existing two-second cooldown.
        break;
      }
      continue;
    }
    if (wait != WAIT_OBJECT_0) {
      glass->lastError=HRESULT_FROM_WIN32(waitError?waitError:ERROR_GEN_FAILURE);
      glass->failed=true;glass->frameReady=false;
      LogNative("FrameLatencyWait",glass->lastError.load());break;
    }
    frameRecovery.Ready();
    lume::material::LockDispatching(contextLock, lume::window_ids::GlassRestackMessage);
    // Other workers can bind their own constant buffers, samplers and shaders
    // while this worker waits. Restore the entire pipeline, not only its target.
    bindPipeline();
    const float transparent[4] = {};
    context->ClearRenderTargetView(target, transparent);
    context->PSSetShader(UsesStudioShader(glass) ? studioShader.Get() :
        glass->frosted ? frostedShader.Get() : pixelShader.Get(), nullptr, 0);
    if (!DrawLens(glass, context.Get(), output, constantBuffer.Get(), renderLeft, renderTop, bufferWidth, bufferHeight,
                  sampleBounds)) break;
    std::vector<GlassOverlay> discs;
    {
      std::lock_guard<std::mutex> lock(glass->discsMutex);
      discs = glass->discs;
      discs.insert(discs.end(), glass->panels.begin(), glass->panels.end());
    }
    context->PSSetShader(frostedShader.Get(), nullptr, 0);
    context->OMSetBlendState(overlayBlend.Get(), nullptr, 0xffffffff);
    bool discsDrawn = true;
    for (const auto& disc : discs) {
      if (!DrawLens(glass, context.Get(), output, constantBuffer.Get(), renderLeft, renderTop, bufferWidth, bufferHeight,
                    sampleBounds, &disc)) {
        discsDrawn = false; break;
      }
    }
    context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    if (!discsDrawn) break;
    // V7 content layer: the owner's foreground drawn over the glass in this
    // same present, scaled on the GPU (mipmapped, so a shrunken panel stays
    // smooth instead of shimmering).
    {
      std::unique_lock<std::mutex> contentLock(glass->contentMutex);
      if (glass->contentEnabled && glass->contentPixelWidth && glass->contentPixelHeight) {
        if (!contentView || glass->contentRevision != contentUploaded) {
          if (!contentView || contentTextureWidth != glass->contentPixelWidth ||
              contentTextureHeight != glass->contentPixelHeight) {
            contentView.Reset();
            contentTexture.Reset();
            D3D11_TEXTURE2D_DESC contentDesc{};
            contentDesc.Width = glass->contentPixelWidth;
            contentDesc.Height = glass->contentPixelHeight;
            contentDesc.MipLevels = 0;
            contentDesc.ArraySize = 1;
            contentDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            contentDesc.SampleDesc.Count = 1;
            contentDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
            contentDesc.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
            if (SUCCEEDED(device->CreateTexture2D(&contentDesc, nullptr, contentTexture.GetAddressOf())) &&
                SUCCEEDED(device->CreateShaderResourceView(contentTexture.Get(), nullptr, contentView.GetAddressOf()))) {
              contentTextureWidth = contentDesc.Width;
              contentTextureHeight = contentDesc.Height;
            } else {
              contentView.Reset();
              contentTexture.Reset();
            }
          }
          if (contentView) {
            context->UpdateSubresource(contentTexture.Get(), 0, nullptr, glass->contentPixels.data(),
                glass->contentPixelWidth * 4, 0);
            context->GenerateMips(contentView.Get());
            contentUploaded = glass->contentRevision;
          }
        }
        const float contentScale = GetDpiForWindow(glass->owner) / 96.0f;
        const bool precise = glass->lensPrecise.load();
        const float contentLeft = (precise ? glass->lensXf.load() : static_cast<float>(glass->lensX.load())) +
            glass->contentRect[0] * contentScale - renderLeft;
        const float contentTop = (precise ? glass->lensYf.load() : static_cast<float>(glass->lensY.load())) +
            glass->contentRect[1] * contentScale - renderTop;
        const float contentWidth = glass->contentRect[2] * contentScale;
        const float contentHeight = glass->contentRect[3] * contentScale;
        // The visual's opacity scales the whole frame; the content's own
        // opacity is net, so divide that back out.
        const float frameOpacity = glass->opacity.load();
        const float contentAlpha = frameOpacity > .001f ? (std::min)(1.f, glass->contentOpacity / frameOpacity) : 0.f;
        contentLock.unlock();
        if (!contentConstants) {
          D3D11_BUFFER_DESC description = {};
          description.ByteWidth = 16;
          description.Usage = D3D11_USAGE_DYNAMIC;
          description.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
          description.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
          device->CreateBuffer(&description, nullptr, contentConstants.GetAddressOf());
        }
        D3D11_MAPPED_SUBRESOURCE mapped{};
        const bool alphaSet = contentConstants && SUCCEEDED(context->Map(contentConstants.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped));
        if (alphaSet) {
          const float values[4] = {contentAlpha, 0, 0, 0};
          std::memcpy(mapped.pData, values, sizeof(values));
          context->Unmap(contentConstants.Get(), 0);
        }
        if (alphaSet && contentAlpha > 0 && contentView && contentWidth >= 1 && contentHeight >= 1) {
          const D3D11_VIEWPORT contentViewport = {contentLeft, contentTop, contentWidth, contentHeight, 0, 1};
          const D3D11_RECT contentScissor = {0, 0, bufferWidth, bufferHeight};
          context->RSSetViewports(1, &contentViewport);
          context->RSSetScissorRects(1, &contentScissor);
          context->OMSetBlendState(overlayBlend.Get(), nullptr, 0xffffffff);
          context->PSSetShader(contentShader.Get(), nullptr, 0);
          context->PSSetConstantBuffers(1, 1, contentConstants.GetAddressOf());
          context->PSSetShaderResources(0, 1, contentView.GetAddressOf());
          context->Draw(3, 0);
          ID3D11ShaderResourceView* none = nullptr;
          context->PSSetShaderResources(0, 1, &none);
          context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
          context->RSSetViewports(1, &viewport);
        }
      } else if (contentView) {
        contentView.Reset();
        contentTexture.Reset();
      }
    }
    const RECT feedBounds = {renderLeft, renderTop, renderLeft + bufferWidth, renderTop + bufferHeight};
    context->OMSetRenderTargets(0, nullptr, nullptr);
    context->CopyResource(frameCanvas->feedTexture.Get(), frameCanvas->backbuffer.Get());
    if (!replacingCanvas) g_glassCaptureRegistry.PublishSurface(frameCanvas->window, feedBounds, frameCanvas->feedView.Get());
    if (glass->outputSampleRequested.exchange(false)) {
      // Sample the shader output rather than the input backdrop.
      const int sampleX = (std::max)(0, (std::min)(bufferWidth - 1,
          glass->lensX.load() - renderLeft + glass->lensWidth.load() / 2));
      const int sampleY = (std::max)(0, (std::min)(bufferHeight - 1,
          glass->lensY.load() - renderTop + glass->lensHeight.load() / 2));
      glass->outputSampleColor = SampleTexturePixel(device.Get(), context.Get(), frameCanvas->backbuffer.Get(), sampleX, sampleY);
      ++glass->outputSamples;
    }
    glass->sources = scene.sourceCount;
    glass->readySources = scene.readyCount;
    glass->desktopIconSources = scene.desktopIconSources;
    glass->desktopIconReady = scene.desktopIconReady;
    glass->captureFrames = scene.captureFrames;
    // Submit without a per-chain vblank interval, then wait for the output below.
    // Multiple synchronized chains on one device otherwise halve the cadence.
    const HRESULT presented = swapChain->Present(0, 0);
    glass->lastError = presented;
    if (FAILED(presented)) break;
    const float opacity = glass->opacity.load();
    const POINT visualOrigin{renderLeft - nextCanvas.left, renderTop - nextCanvas.top};
    if (replacingCanvas || visualOrigin.x != presentedOrigin.x || visualOrigin.y != presentedOrigin.y || presentedFrames == 0 || opacity != presentedOpacity) {
      frameCanvas->visual->SetOffsetX(static_cast<float>(visualOrigin.x));
      frameCanvas->visual->SetOffsetY(static_cast<float>(visualOrigin.y));
      frameCanvas->opacityEffect->SetOpacity(opacity);
      frameCanvas->visual->SetEffect(opacity < 1.f ? frameCanvas->opacityEffect.Get() : nullptr);
      const HRESULT committed = compositionDevice->Commit();
      if (FAILED(committed)) { glass->lastError = committed; break; }
      presentedOrigin = visualOrigin;
      presentedOpacity = opacity;
    }
    ++presentedFrames;
    frameCanvas->fixedOrigin = keepCanvasOrigin;
    interactionDirty = false;
    renderedRevision = revision;
    glass->frameReady = scene.Presentable();
    context->ClearState();
    contextLock.unlock();
    if (replacingCanvas) {
      // The old window stays in screen coordinates while the replacement's
      // first frame reaches DWM. Switch visibility in one Win32 batch.
      lume::material::DispatchQueued(lume::window_ids::GlassRestackMessage);  // The wait below can last a display frame.
      const HRESULT ready = compositionDevice->WaitForCommitCompletion();
      if (FAILED(ready)) { glass->lastError = ready; break; }
      if (glass->stop || !IsWindowVisible(glass->owner) || IsIconic(glass->owner) ||
          GetPropW(glass->owner, lume::window_ids::LayerSuppressedProp)) break;
      const HWND anchor = SurfaceInsertAfter(glass->owner, activeCanvas->window);
      lume::platform::windows::desktop_peek::SyncFromOwner(frameCanvas->window, glass->owner);
      constexpr UINT flags = SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_NOOWNERZORDER;
      // The standby window is still hidden wherever it was last used, which can be
      // above the owner. Order it first: once registered it counts as the owner's glass.
      SetWindowPos(frameCanvas->window, anchor, 0, 0, 0, 0, flags);
      auto batch = BeginDeferWindowPos(2);
      if (batch) batch = DeferWindowPos(batch, activeCanvas->window, nullptr, 0, 0, 0, 0,
          flags | SWP_HIDEWINDOW | SWP_NOZORDER);
      if (batch) batch = DeferWindowPos(batch, frameCanvas->window, anchor, 0, 0, 0, 0, flags | SWP_SHOWWINDOW);
      frameCanvas->Register(glass->owner);
      g_glassCaptureRegistry.PublishSurface(frameCanvas->window, feedBounds, frameCanvas->feedView.Get());
      if (!batch || !EndDeferWindowPos(batch)) { glass->lastError = E_FAIL; break; }
      activeCanvas->Unregister();
      glass->surface = frameCanvas->window;
      activeCanvas.swap(standbyCanvas);
      surfaceCanvas = nextCanvas;
    }
    // Present(0)'s latency handle can signal immediately for discarded frames.
    // Wait on the owner's display outside the shared lock to bound submissions
    // to its real refresh rate, including when the widget changes monitors.
    const HRESULT vblankResult=presentationOutput?presentationOutput->WaitForVBlank():E_PENDING;
    if(SUCCEEDED(vblankResult)){
      vblankAt=std::chrono::steady_clock::now();
      LARGE_INTEGER at{};QueryPerformanceCounter(&at);vblankQpc=at.QuadPart;
      revisionAtVblank=glass->revision.load();syncPending=true;
    }else{
      if(presentationOutput){
        LogNative("DisplayVBlankFailed",vblankResult);
        presentationOutput.Reset();presentationFactory.Reset();
        displayTiming.WaitFailed(GetTickCount64());
      }
      // A fallback sleep is not a vblank observation. Discard the prediction
      // anchor and retry the output on a bounded schedule, even on the same screen.
      vblankQpc=0;syncPending=false;Sleep(16);
    }
    if (frameTiming) {
      // Absolute steady-clock milliseconds, comparable with a probe's own samples.
      const auto absolute = [](std::chrono::steady_clock::time_point at) {
        return std::chrono::duration<double, std::milli>(at.time_since_epoch()).count();
      };
      char line[128]{};
      bool content = false; unsigned contentRev = 0;
      { std::lock_guard<std::mutex> lock(glass->contentMutex); content = glass->contentEnabled; contentRev = glass->contentRevision; }
      std::snprintf(line, sizeof(line), "T t=%.2f read=%.2f lens=%dx%d at=%d,%d content=%d rev=%u opacity=%.2f", absolute(std::chrono::steady_clock::now()),
          absolute(lensRead), glass->lensWidth.load(), glass->lensHeight.load(), glass->lensX.load(), glass->lensY.load(), content ? 1 : 0, contentRev, opacity);
      LogNative(line);
    }
    if (!glass->stop && glass->frameReady && IsWindowVisible(glass->owner) && !IsIconic(glass->owner) &&
        !GetPropW(glass->owner,lume::window_ids::LayerSuppressedProp)) {
      lume::platform::windows::desktop_peek::SyncFromOwner(glass->surface, glass->owner);
      const HWND anchor = SurfaceInsertAfter(glass->owner, glass->surface);
      if (!IsWindowVisible(glass->surface) || GetWindow(anchor, GW_HWNDNEXT) != glass->surface)
        SetWindowPos(glass->surface, anchor, 0, 0, 0, 0,
                     SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW | SWP_NOOWNERZORDER);
    } else if (IsWindowVisible(glass->surface)) {
      ++glass->surfaceHides;
      ShowWindow(glass->surface, SW_HIDE);
    }
    if (++glass->frames == 120) {
      char stage[128]{};
      std::snprintf(stage, sizeof(stage), "Frames=120 Sources=%u Ready=%u DesktopIcons=%u/%u",
          scene.sourceCount, scene.readyCount, scene.desktopIconReady, scene.desktopIconSources);
      LogNative(stage);
    }
    // Publish only after the frame counter and visible surface are committed;
    // the UI reads Status immediately in response to this asynchronous message.
    NotifyStatus(glass);
  }
  return true;
}


bool Valid(const LumeMaterialParameters* p) {
  return p && (p->size==LumeMaterialParametersV1Size || p->size==LumeMaterialParametersV2Size ||
              p->size==LumeMaterialParametersV3Size || p->size==LumeMaterialParametersV4Size ||
              p->size==LumeMaterialParametersV5Size || p->size==LumeMaterialParametersV6Size ||
              p->size==((LumeMaterialParametersV6Size+7)&~7u) || p->size==LumeMaterialParametersV7Size ||
              p->size==LumeMaterialParametersV8Size || p->size==sizeof(*p))
      && p->owner && IsWindow(p->owner) && p->opticalProfile<=6 && p->panelCount<=8
      && (p->size==LumeMaterialParametersV1Size || (std::isfinite(p->cornerRadius) && p->cornerRadius>=0))
      && (p->size<LumeMaterialParametersV3Size || !p->sceneAnchor || IsWindow(p->sceneAnchor))
      && (p->size<LumeMaterialParametersV4Size || p->bottomInset<=4096)
      && (p->size<LumeMaterialParametersV5Size || (std::isfinite(p->innerRadius) && p->innerRadius>=0 && p->innerRadius<=4096))
      && (p->size<LumeMaterialParametersV6Size || !p->opacityEnabled || (std::isfinite(p->opacity) && p->opacity>=0 && p->opacity<=1))
      && (p->size<LumeMaterialParametersV7Size || !p->lensOverride || (std::isfinite(p->lensX) && std::isfinite(p->lensY) &&
          std::isfinite(p->lensWidth) && std::isfinite(p->lensHeight) && p->lensWidth>=1 && p->lensHeight>=1 &&
          p->lensWidth<=32768 && p->lensHeight<=32768))
      && (p->size<LumeMaterialParametersV7Size || !p->contentEnabled || (p->contentPixels && p->contentPixelWidth>0 && p->contentPixelHeight>0 &&
          p->contentPixelWidth<=8192 && p->contentPixelHeight<=8192 && std::isfinite(p->contentX) && std::isfinite(p->contentY) &&
          std::isfinite(p->contentWidth) && std::isfinite(p->contentHeight) && p->contentWidth>=0 && p->contentHeight>=0))
      && (p->size<LumeMaterialParametersV7Size || !p->timelineCount || (p->timeline && p->timelineCount<=8192 &&
          std::isfinite(p->timelineStepMs) && p->timelineStepMs>=.5f && p->timelineStepMs<=100))
      && (p->size<LumeMaterialParametersV8Size || (std::isfinite(p->islandShape)&&p->islandShape>=0&&p->islandShape<=1));
}
// lensOverride 2: fixes the owner origin the timeline is relative to, and its
// whole extent in screen pixels as the stage (caller holds contentMutex).
void AnchorStage(GlassInstance& g) {
  POINT origin{0, 0};
  ClientToScreen(g.owner, &origin);
  const float scale = GetDpiForWindow(g.owner) / 96.0f;
  float left = 1e9f, top = 1e9f, right = -1e9f, bottom = -1e9f;
  for (const auto& k : g.timeline) {
    left = (std::min)(left, k.lensX); top = (std::min)(top, k.lensY);
    right = (std::max)(right, k.lensX + k.lensWidth); bottom = (std::max)(bottom, k.lensY + k.lensHeight);
  }
  g.anchor = origin;
  g.anchorStage = {origin.x + static_cast<LONG>(std::floor(left * scale)), origin.y + static_cast<LONG>(std::floor(top * scale)),
                   origin.x + static_cast<LONG>(std::ceil(right * scale)), origin.y + static_cast<LONG>(std::ceil(bottom * scale))};
}
void Configure(GlassInstance& g,const LumeMaterialParameters& p) {
  // A running timeline drives the lens, content rect, opacity, radius and
  // panels per frame; a call made meanwhile (a hover repaint, the pointer
  // moving) must not reset them to its first frame, which blanked the panel.
  const bool timed=p.size>=LumeMaterialParametersV7Size&&p.timelineCount>0;
  const bool v8=p.size>=LumeMaterialParametersV8Size;
  // frosted 4, the retired classic liquid shader, is what is left when neither flag is set.
  g.studio=p.frosted==0||p.frosted==3;g.studioScope=p.size==sizeof(p)?p.studioScope:0u;
  g.frosted=p.frosted==1||p.frosted==2;g.panelSurface=p.frosted==2;g.opticalProfile=p.opticalProfile;g.lightForeground=p.lightForeground!=0;
  if(!timed)g.cornerRadius=p.size==LumeMaterialParametersV1Size?0:p.cornerRadius;
  g.sceneAnchor=p.size>=LumeMaterialParametersV3Size?p.sceneAnchor:nullptr;
  g.bottomInset=p.size>=LumeMaterialParametersV4Size?static_cast<int>(p.bottomInset):0;
  g.innerRadius=p.size>=LumeMaterialParametersV5Size?static_cast<float>(p.innerRadius):0;
  if(!timed)g.opacity=p.size>=LumeMaterialParametersV6Size&&p.opacityEnabled?p.opacity:1.f;
  if(!timed)g.islandShape=v8?p.islandShape:1.f;
  {std::lock_guard<std::mutex> lock(g.contentMutex);
   const bool v7=p.size>=LumeMaterialParametersV7Size;
   g.lensOverride=v7&&p.lensOverride!=0;
   if(g.lensOverride&&!timed){g.lensRect[0]=p.lensX;g.lensRect[1]=p.lensY;g.lensRect[2]=p.lensWidth;g.lensRect[3]=p.lensHeight;}
   g.contentEnabled=v7&&p.contentEnabled!=0;
   if(!timed)g.contentOpacity=1;
   if(g.contentEnabled){
     if(!timed){g.contentRect[0]=p.contentX;g.contentRect[1]=p.contentY;g.contentRect[2]=p.contentWidth;g.contentRect[3]=p.contentHeight;}
     if(p.contentGeneration!=g.contentGeneration||p.contentPixelWidth!=g.contentPixelWidth||p.contentPixelHeight!=g.contentPixelHeight){
       g.contentPixels.assign(p.contentPixels,p.contentPixels+static_cast<size_t>(p.contentPixelWidth)*p.contentPixelHeight);
       g.contentPixelWidth=p.contentPixelWidth;g.contentPixelHeight=p.contentPixelHeight;g.contentGeneration=p.contentGeneration;
       ++g.contentRevision;
     }
   }
   if(v7&&p.timelineCount){
     if(p.timelineStart!=g.timelineStart||p.timelineCount!=g.timeline.size()){
       g.timeline.assign(p.timeline,p.timeline+p.timelineCount);
       if(v8&&p.islandShapeTimeline)
         g.islandShapeTimeline.assign(p.islandShapeTimeline,p.islandShapeTimeline+p.timelineCount);
       else g.islandShapeTimeline.assign(p.timelineCount,v8?p.islandShape:1.f);
       for(auto& frame:g.timeline)frame.panelCount=(std::min)(frame.panelCount,8u);
       g.timelineStep=p.timelineStepMs;g.timelineStart=p.timelineStart;
       if(p.lensOverride==2)AnchorStage(g);
       // The worker can place the lens before it next samples the timeline.
       // Start on the first frame: what the previous motion left behind,
       // measured from the new origin, showed the capsule somewhere else for
       // one refresh.
       const auto& first=g.timeline.front();
       g.lensRect[0]=first.lensX;g.lensRect[1]=first.lensY;g.lensRect[2]=first.lensWidth;g.lensRect[3]=first.lensHeight;
       g.contentRect[0]=first.contentX;g.contentRect[1]=first.contentY;g.contentRect[2]=first.contentWidth;g.contentRect[3]=first.contentHeight;
       g.opacity=first.opacity;g.contentOpacity=first.contentOpacity;g.cornerRadius=first.cornerRadius;
       g.islandShape=g.islandShapeTimeline.front();
       std::lock_guard<std::mutex> panelsLock(g.discsMutex);
       g.panels.clear();
       for(uint32_t i=0;i<first.panelCount;++i){const auto& r=first.panels[i];g.panels.push_back({r.x,r.y,r.width,r.height,r.radius});}
     }
   }else{g.timeline.clear();g.islandShapeTimeline.clear();g.timelineStart=0;}
   g.anchored=v7&&p.lensOverride==2&&!g.timeline.empty();}
  {std::lock_guard<std::mutex> lock(g.interactionMutex);
   g.interactionInput.pressed=p.pressed!=0;g.interactionInput.reducedMotion=p.reducedMotion!=0;
   g.interactionInput.x=p.contactX;g.interactionInput.y=p.contactY;}
  if(!timed){std::lock_guard<std::mutex> lock(g.discsMutex);g.panels.clear();
   for(uint32_t i=0;i<p.panelCount;++i){const auto& r=p.panels[i];g.panels.push_back({r.x,r.y,r.width,r.height,r.radius});}}
  ++g.revision;g.wake->Notify();
}
// The DLL can stay loaded while the last material worker closes and another
// starts later. Release WinRT's cached activation factories before the last
// apartment shuts down, or a subsequent scene can call an unloaded vtable.
std::mutex g_apartmentMutex;
unsigned g_apartmentUsers = 0;
struct MaterialApartment {
  MaterialApartment() {
    std::lock_guard<std::mutex> lock(g_apartmentMutex);
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    ++g_apartmentUsers;
  }
  ~MaterialApartment() {
    std::lock_guard<std::mutex> lock(g_apartmentMutex);
    if (--g_apartmentUsers == 0) winrt::clear_factory_cache();
    winrt::uninit_apartment();
  }
};
bool InitializeCaptureCleanupApartment() noexcept {
  try {
    // One cleanup thread lasts until process exit, including when a system
    // capture Close never returns. Keep its apartment counted and initialized.
    static thread_local auto* apartment = new MaterialApartment;
    (void)apartment;
    return true;
  } catch (...) { return false; }
}
void Run(GlassInstance* raw) {
  try {
    MaterialApartment apartment;
    while(!raw->stop) {
      bool retryAllowed=true;
      raw->readySources=0;raw->desktopIconSources=0;raw->desktopIconReady=0;
      raw->initialized=false;raw->frameReady=false;raw->lastError=S_OK;
      try {InitializeAndRun(raw);}
      catch(const lume_glass::CaptureCompatibilityFailure& e){raw->lastError=e.error;SignalInitialization(raw,false);retryAllowed=false;}
      catch(const winrt::hresult_error& e){raw->lastError=e.code();SignalInitialization(raw,false);}
      catch(...){raw->lastError=E_FAIL;SignalInitialization(raw,false);}
      const auto captureError = raw->lastError.load();
      const auto* persistentFailure = lume_glass::PersistentCaptureFailureDetails(captureError);
      raw->initialized=false;
      raw->scenePixels=0;raw->surfacePixels=0;raw->frameReady=false;
      raw->sources=0;raw->readySources=0;raw->desktopIconSources=0;raw->desktopIconReady=0;
      if (persistentFailure) {
        lume::platform::windows::material_diagnostics::Write("CaptureUnavailable", captureError, persistentFailure);
        NotifyStatus(raw);
        break;
      }
      if(!retryAllowed){
        NotifyStatus(raw);
        // A packaged process must have its consent prompt answered once.
        if(lume_glass::AwaitMaterialCaptureAccess([raw]{return raw->stop.load();},
            [raw]{WaitForSingleObject(raw->wake->Handle(),200);}))continue;
        break;
      }
      if(raw->failed || FAILED(raw->lastError.load())) {
        raw->failed=true;
        NotifyStatus(raw);
        // Release the failed scene before retrying, and bound retry frequency
        // even if input/capture events keep waking the signal. Detach interrupts.
        const ULONGLONG retryAt=GetTickCount64()+2000;
        while(!raw->stop && GetTickCount64()<retryAt)
          WaitForSingleObject(raw->wake->Handle(),100);
      }
      NotifyStatus(raw);
      while(!raw->stop && IsWindow(raw->owner) && (!IsWindowVisible(raw->owner)||IsIconic(raw->owner)||
          GetPropW(raw->owner,lume::window_ids::LayerSuppressedProp)||
          GetPropW(raw->owner,lume::window_ids::ContentOccludedProp)))
        WaitForSingleObject(raw->wake->Handle(),kHiddenResumeWaitMs);
      if(!IsWindow(raw->owner))raw->stop=true;
    }
  }catch(...){raw->lastError=E_FAIL;SignalInitialization(raw,false);}
  SetEvent(raw->workerExited.get());
}
} // namespace

extern "C" __declspec(dllexport) LumeMaterialHandle __cdecl LumeMaterialAttach(const LumeMaterialParameters* p) {
  try {
    if(!Valid(p))return 0;
    std::lock_guard<std::mutex> lock(g_mutex);
    if(GetPropW(p->owner,lume::window_ids::GlassOwnerProp) || !RegisterSurfaceClass())return 0;
    auto g=std::make_unique<GlassInstance>();if(!g->workerExited)return 0;
    const auto slot=WorkerRetirement().Reserve(nullptr);
    if(slot==lume_glass::CaptureRetirementQueue::Invalid){LogNative("MaterialWorkerRetirementLimit",HRESULT_FROM_WIN32(ERROR_BUSY));return 0;}
    struct Reservation {unsigned slot;bool transferred=false;~Reservation(){if(!transferred)WorkerRetirement().Abandon(slot);}} reservation{slot};
    g->retirementSlot=slot;
    g->owner=p->owner;
    wchar_t ownerClass[64]{};
    if (GetClassNameW(p->owner, ownerClass, ARRAYSIZE(ownerClass))) {
      g->neutralOuterShadow=wcscmp(ownerClass,lume::window_ids::DockBarClass)==0;
    }
    Configure(*g,*p);RefreshLiveLens(g.get());
    const auto id=g_nextId++;
    // Allocate the map entry before starting a worker, so a failed allocation cannot destroy a joinable thread.
    auto inserted=g_glasses.emplace(id,std::move(g));auto* raw=inserted.first->second.get();
    SetPropW(raw->owner,lume::window_ids::GlassOwnerProp,reinterpret_cast<HANDLE>(raw));
    try {raw->worker=std::thread(Run,raw);}catch(...){RemovePropW(raw->owner,lume::window_ids::GlassOwnerProp);g_glasses.erase(id);throw;}
    reservation.transferred=true;
    return id;
  }catch(...){return 0;}
}
extern "C" __declspec(dllexport) int __cdecl LumeMaterialUpdate(LumeMaterialHandle id,const LumeMaterialParameters* p) {
  try {if(!Valid(p))return 0;std::lock_guard<std::mutex> lock(g_mutex);auto i=g_glasses.find(static_cast<uint32_t>(id));
    if(i==g_glasses.end()||i->second->owner!=p->owner)return 0;Configure(*i->second,*p);return 1;
  }catch(...){return 0;}
}
extern "C" __declspec(dllexport) void __cdecl LumeMaterialDetach(LumeMaterialHandle id) {
  std::unique_ptr<GlassInstance> g;
  {std::lock_guard<std::mutex> lock(g_mutex);auto i=g_glasses.find(static_cast<uint32_t>(id));if(i==g_glasses.end())return;g=std::move(i->second);g_glasses.erase(i);}
  g->stop=true;g->wake->Notify();
  if(GetPropW(g->owner,lume::window_ids::GlassOwnerProp)==reinterpret_cast<HANDLE>(g.get()))
    RemovePropW(g->owner,lume::window_ids::GlassOwnerProp);
  if(const auto surface=g->surface.load()){
    ShowWindowAsync(surface,SW_HIDE);PostMessageW(surface,WM_NULL,0,0);
  }
  // Reserve before Attach, so even a permanently blocked driver admits at
  // most Capacity workers. Detach only transfers ownership; it never falls
  // back to an unbounded UI join. The DLL is pinned before workers start.
  const auto slot=g->retirementSlot;
  WorkerRetirement().Retire(slot,g.release(),&DestroyRetiredWorker);
}
extern "C" __declspec(dllexport) int __cdecl LumeMaterialInspect(LumeMaterialHandle id,LumeMaterialStatus* s) {
  if(!s||s->size!=sizeof(*s))return 0;
  std::lock_guard<std::mutex> lock(g_mutex);auto i=g_glasses.find(static_cast<uint32_t>(id));if(i==g_glasses.end())return 0;
  const auto& g=*i->second;s->initialized=g.initialized;s->frameReady=g.frameReady;s->failed=g.failed;s->frames=g.frames;
  s->lastError=g.lastError;s->sources=g.sources;s->readySources=g.readySources;s->scenePixels=g.scenePixels;s->surfacePixels=g.surfacePixels;return 1;
}
extern "C" __declspec(dllexport) int __cdecl LumeMaterialStatistics(LumeMaterialStatisticsData* s) {
  if(!s||s->size!=sizeof(*s))return 0;
  std::lock_guard<std::mutex> lock(g_mutex);s->users=static_cast<uint32_t>(g_glasses.size());
  s->devices=g_glassCaptureRegistry.DeviceCount();s->captures=g_glassCaptureRegistry.CaptureCount();return 1;
}
extern "C" __declspec(dllexport) int __cdecl LumeMaterialSetStudioSettings(uint32_t scope,const LumeStudioSettings* s) {
  try {
    if(s&&s->size!=sizeof(*s))return 0;
    {std::lock_guard<std::mutex> lock(g_studioMutex);
     if(!s){if(!g_studioSettings.erase(scope))return 1;}
     else{
       const auto next=lume_studio_shape::Sanitized(*s);auto& current=g_studioSettings[scope];
       if(std::memcmp(&current,&next,sizeof(next))==0)return 1;
       current=next;
     }}
    std::lock_guard<std::mutex> lock(g_mutex);
    for(auto& entry:g_glasses)if(entry.second->studioScope==scope){++entry.second->revision;entry.second->wake->Notify();}
    return 1;
  }catch(...){return 0;}
}
