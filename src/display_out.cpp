#include "display_out.h"

#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_2.h>
#include <shellscalingapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>

using Microsoft::WRL::ComPtr;
using json = nlohmann::json;
using Clock = std::chrono::steady_clock;
namespace fs = std::filesystem;

namespace {

std::string utf8(const wchar_t* w) {
  if (!w || !*w) return {};
  int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
  std::string s(n > 0 ? n - 1 : 0, '\0');
  if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
  return s;
}
std::wstring wide(const std::string& s) {
  if (s.empty()) return {};
  int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
  std::wstring w(n > 0 ? n - 1 : 0, L'\0');
  if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
  return w;
}

// Screen coordinates in physical pixels, whatever the display scaling, for the thread that holds this.
struct DpiScope {
  DPI_AWARENESS_CONTEXT old;
  DpiScope() : old(SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {}
  ~DpiScope() {
    if (old) SetThreadDpiAwarenessContext(old);
  }
};

HMONITOR monitorOf(const MonitorInfo& m) {
  POINT c{m.x + m.w / 2, m.y + m.h / 2};
  return MonitorFromPoint(c, MONITOR_DEFAULTTONULL);
}

struct EnumCtx {
  std::map<std::wstring, std::pair<std::string, std::string>> names;  // GDI name -> (friendly name, device path)
  std::vector<MonitorInfo> out;
};

BOOL CALLBACK enumMonitor(HMONITOR hm, HDC, LPRECT, LPARAM lp) {
  auto* ctx = reinterpret_cast<EnumCtx*>(lp);
  MONITORINFOEXW mi{};
  mi.cbSize = sizeof(mi);
  if (!GetMonitorInfoW(hm, &mi)) return TRUE;
  MonitorInfo m;
  m.device = utf8(mi.szDevice);
  m.x = mi.rcMonitor.left;
  m.y = mi.rcMonitor.top;
  m.w = mi.rcMonitor.right - mi.rcMonitor.left;
  m.h = mi.rcMonitor.bottom - mi.rcMonitor.top;
  m.primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
  DEVMODEW dm{};
  dm.dmSize = sizeof(dm);
  if (EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm)) m.hz = (int)dm.dmDisplayFrequency;
  UINT dx = 96, dy = 96;
  if (SUCCEEDED(GetDpiForMonitor(hm, MDT_EFFECTIVE_DPI, &dx, &dy))) m.scale = dx / 96.f;
  const size_t p = m.device.find("DISPLAY");
  if (p != std::string::npos) m.number = std::atoi(m.device.c_str() + p + 7);
  auto it = ctx->names.find(mi.szDevice);
  if (it != ctx->names.end()) {
    m.name = it->second.first;
    m.id = it->second.second;
  }
  if (m.name.empty()) m.name = "Screen";
  if (m.id.empty()) m.id = m.device;
  ctx->out.push_back(m);
  return TRUE;
}

// ---------------------------------------------------------------------------------------------------------------
// Identify: a large number on every screen for a few seconds.

LRESULT CALLBACK identProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_PAINT) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(h, &ps);
    RECT r;
    GetClientRect(h, &r);
    HBRUSH bg = CreateSolidBrush(RGB(30, 36, 46));
    FillRect(dc, &r, bg);
    DeleteObject(bg);
    HBRUSH edge = CreateSolidBrush(RGB(61, 99, 221));
    RECT e = r;
    for (int i = 0; i < 4; i++) {  // a blue frame
      RECT b = e;
      const int t = std::max(4, (int)(r.bottom / 40));
      if (i == 0) b.bottom = b.top + t;
      if (i == 1) b.top = b.bottom - t;
      if (i == 2) b.right = b.left + t;
      if (i == 3) b.left = b.right - t;
      FillRect(dc, &b, edge);
    }
    DeleteObject(edge);
    wchar_t text[300] = {};
    GetWindowTextW(h, text, 299);
    std::wstring t(text);
    const size_t nl = t.find(L'\n');
    std::wstring big = t.substr(0, nl), sub = nl == std::wstring::npos ? L"" : t.substr(nl + 1);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    HFONT f1 = CreateFontW(-(int)(r.bottom * 0.55), 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0,
                           L"Segoe UI");
    HFONT f2 = CreateFontW(-(int)(r.bottom * 0.08), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                           CLEARTYPE_QUALITY, 0, L"Segoe UI");
    HGDIOBJ old = SelectObject(dc, f1);
    RECT rb = r;
    rb.bottom = (LONG)(r.bottom * 0.78);
    DrawTextW(dc, big.c_str(), -1, &rb, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(dc, f2);
    RECT rs = r;
    rs.top = (LONG)(r.bottom * 0.74);
    DrawTextW(dc, sub.c_str(), -1, &rs, DT_CENTER | DT_TOP | DT_WORDBREAK);
    SelectObject(dc, old);
    DeleteObject(f1);
    DeleteObject(f2);
    EndPaint(h, &ps);
    return 0;
  }
  if (msg == WM_SETCURSOR) {
    SetCursor(nullptr);
    return TRUE;
  }
  return DefWindowProcW(h, msg, wp, lp);
}

void identifyScreens(const std::vector<MonitorInfo>& mons) {
  DpiScope dpi;
  static const wchar_t* kCls = L"EasySwitcherIdentify";
  WNDCLASSW wc{};
  wc.lpfnWndProc = identProc;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = kCls;
  RegisterClassW(&wc);  // fails harmlessly when already registered
  std::vector<HWND> wins;
  for (const auto& m : mons) {
    const int w = m.w * 2 / 5, h = m.h * 2 / 5;
    std::wstring text = std::to_wstring(m.number) + L"\n" + wide(m.name) + L"  ·  " + std::to_wstring(m.w) + L" × " +
                        std::to_wstring(m.h) + (m.primary ? L"  ·  main screen" : L"");
    HWND h0 = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kCls, text.c_str(), WS_POPUP,
                              m.x + (m.w - w) / 2, m.y + (m.h - h) / 2, w, h, nullptr, nullptr, wc.hInstance, nullptr);
    if (h0) {
      ShowWindow(h0, SW_SHOWNOACTIVATE);
      UpdateWindow(h0);
      wins.push_back(h0);
    }
  }
  const auto end = Clock::now() + std::chrono::seconds(4);
  while (Clock::now() < end) {
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
    Sleep(30);
  }
  for (HWND h0 : wins) DestroyWindow(h0);
}

// Edge or Chrome, for the multiview.
std::string findBrowser() {
  std::vector<std::string> c;
  auto env = [](const char* n) {
    const char* v = std::getenv(n);
    return std::string(v ? v : "");
  };
  for (const auto& base : {env("ProgramFiles(x86)"), env("ProgramFiles")})
    if (!base.empty()) c.push_back(base + "\\Microsoft\\Edge\\Application\\msedge.exe");
  for (const auto& base : {env("ProgramFiles"), env("ProgramFiles(x86)"), env("LOCALAPPDATA")})
    if (!base.empty()) c.push_back(base + "\\Google\\Chrome\\Application\\chrome.exe");
  for (const auto& p : c) {
    std::error_code ec;
    if (fs::exists(wide(p), ec)) return p;
  }
  return {};
}

const char* kShader = R"(
Texture2D t : register(t0);
SamplerState s : register(s0);
struct V { float4 p : SV_Position; float2 uv : TEXCOORD0; };
V vs(uint id : SV_VertexID) {
  V o;
  float2 uv = float2((id << 1) & 2, id & 2);
  o.uv = uv;
  o.p = float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
  return o;
}
float4 ps(V i) : SV_Target { return float4(t.Sample(s, i.uv).rgb, 1); }
)";

}  // namespace

std::vector<MonitorInfo> listMonitors() {
  DpiScope dpi;
  EnumCtx ctx;
  UINT32 np = 0, nm = 0;
  if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &np, &nm) == ERROR_SUCCESS) {
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(np);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(nm);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &np, paths.data(), &nm, modes.data(), nullptr) == ERROR_SUCCESS) {
      paths.resize(np);
      for (const auto& p : paths) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME src{};
        src.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        src.header.size = sizeof(src);
        src.header.adapterId = p.sourceInfo.adapterId;
        src.header.id = p.sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&src.header) != ERROR_SUCCESS) continue;
        DISPLAYCONFIG_TARGET_DEVICE_NAME tgt{};
        tgt.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
        tgt.header.size = sizeof(tgt);
        tgt.header.adapterId = p.targetInfo.adapterId;
        tgt.header.id = p.targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&tgt.header) != ERROR_SUCCESS) continue;
        if (ctx.names.count(src.viewGdiDeviceName)) continue;  // a duplicated (cloned) screen: keep the first
        std::string name = utf8(tgt.monitorFriendlyDeviceName);
        const auto tech = tgt.outputTechnology;
        if (name.empty())
          name = (tech == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INTERNAL ||
                  tech == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EMBEDDED ||
                  tech == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_UDI_EMBEDDED)
                     ? "Built-in screen"
                     : "Screen";
        ctx.names[src.viewGdiDeviceName] = {name, utf8(tgt.monitorDevicePath)};
      }
    }
  }
  EnumDisplayMonitors(nullptr, nullptr, enumMonitor, (LPARAM)&ctx);
  std::sort(ctx.out.begin(), ctx.out.end(), [](const MonitorInfo& a, const MonitorInfo& b) { return a.number < b.number; });
  return ctx.out;
}

// ---------------------------------------------------------------------------------------------------------------
// One mix, full screen on one screen. Its own thread, window, Direct3D device and swap chain; it draws the latest
// frame of the mix at every refresh of the screen, so it runs at the screen's own rate.

class MixWindow {
 public:
  MixWindow(const MonitorInfo& mon, int mix0, std::function<FramePtr(int)> src)
      : mon_(mon), mix0_(mix0), src_(std::move(src)) {
    th_ = std::thread([this] { run(); });
  }
  ~MixWindow() {
    run_ = false;
    th_.join();
  }
  bool closed() const { return closed_; }
  std::string status() {
    std::lock_guard<std::mutex> l(sm_);
    return status_;
  }

 private:
  void setStatus(const std::string& s) {
    std::lock_guard<std::mutex> l(sm_);
    status_ = s;
  }
  static LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
      SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW*)lp)->lpCreateParams);
      return DefWindowProcW(h, msg, wp, lp);
    }
    auto* self = (MixWindow*)GetWindowLongPtrW(h, GWLP_USERDATA);
    switch (msg) {
      case WM_SETCURSOR:
        SetCursor(nullptr);  // no mouse pointer on the output
        return TRUE;
      case WM_MOUSEACTIVATE:
        return MA_ACTIVATE;  // a click gives it the keyboard, so Alt+F4 can close it
      case WM_LBUTTONDOWN:
        SetForegroundWindow(h);
        return 0;
      case WM_CLOSE:  // Alt+F4 on the screen: the manager sets this screen to nothing
        if (self) self->closed_ = true;
        return 0;
      case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcW(h, msg, wp, lp);
  }

  bool initGpu(std::string& err) {
    ComPtr<IDXGIFactory2> fac;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&fac)))) {
      err = "DXGI is not available";
      return false;
    }
    // Draw on the graphics card the screen is connected to, so the picture is not copied between cards.
    ComPtr<IDXGIAdapter1> adapter;
    const HMONITOR target = monitorOf(mon_);
    for (UINT a = 0; !adapter; a++) {
      ComPtr<IDXGIAdapter1> ad;
      if (fac->EnumAdapters1(a, &ad) == DXGI_ERROR_NOT_FOUND) break;
      for (UINT o = 0;; o++) {
        ComPtr<IDXGIOutput> out;
        if (ad->EnumOutputs(o, &out) == DXGI_ERROR_NOT_FOUND) break;
        DXGI_OUTPUT_DESC d;
        if (SUCCEEDED(out->GetDesc(&d)) && d.Monitor == target) {
          adapter = ad;
          break;
        }
      }
    }
    D3D_FEATURE_LEVEL fl;
    HRESULT hr = D3D11CreateDevice(adapter.Get(), adapter ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                   D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &dev_, &fl, &ctx_);
    if (FAILED(hr)) {
      err = "the graphics card could not be opened";
      return false;
    }
    RECT rc;
    GetClientRect(hwnd_, &rc);
    cw_ = std::max(1L, rc.right - rc.left);
    ch_ = std::max(1L, rc.bottom - rc.top);
    DXGI_SWAP_CHAIN_DESC1 sd{};
    sd.Width = cw_;
    sd.Height = ch_;
    sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 2;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    sd.Scaling = DXGI_SCALING_NONE;
    ComPtr<IDXGIDevice> dxgiDev;
    ComPtr<IDXGIAdapter> devAdapter;
    ComPtr<IDXGIFactory2> devFac;
    dev_.As(&dxgiDev);
    dxgiDev->GetAdapter(&devAdapter);
    devAdapter->GetParent(IID_PPV_ARGS(&devFac));
    hr = devFac->CreateSwapChainForHwnd(dev_.Get(), hwnd_, &sd, nullptr, nullptr, &sc_);
    if (FAILED(hr)) {
      err = "the screen output could not be created";
      return false;
    }
    devFac->MakeWindowAssociation(hwnd_, DXGI_MWA_NO_ALT_ENTER);
    ComPtr<ID3D11Texture2D> bb;
    sc_->GetBuffer(0, IID_PPV_ARGS(&bb));
    dev_->CreateRenderTargetView(bb.Get(), nullptr, &rtv_);
    ComPtr<ID3DBlob> vsb, psb, eb;
    if (FAILED(D3DCompile(kShader, std::strlen(kShader), nullptr, nullptr, nullptr, "vs", "vs_4_0", 0, 0, &vsb, &eb)) ||
        FAILED(D3DCompile(kShader, std::strlen(kShader), nullptr, nullptr, nullptr, "ps", "ps_4_0", 0, 0, &psb, &eb))) {
      err = "shader compile failed";
      return false;
    }
    dev_->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs_);
    dev_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps_);
    D3D11_SAMPLER_DESC smp{};
    smp.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    smp.AddressU = smp.AddressV = smp.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    smp.MaxLOD = D3D11_FLOAT32_MAX;
    dev_->CreateSamplerState(&smp, &smp_);
    return rtv_ && vs_ && ps_ && smp_;
  }
  void releaseGpu() {
    if (ctx_) ctx_->ClearState();
    srv_.Reset();
    tex_.Reset();
    smp_.Reset();
    ps_.Reset();
    vs_.Reset();
    rtv_.Reset();
    sc_.Reset();
    ctx_.Reset();
    dev_.Reset();
    tw_ = th2_ = 0;
    lastId_ = 0;
  }
  bool upload(const Frame& f) {
    if (!tex_ || tw_ != f.w || th2_ != f.h) {
      srv_.Reset();
      tex_.Reset();
      D3D11_TEXTURE2D_DESC td{};
      td.Width = f.w;
      td.Height = f.h;
      td.MipLevels = 1;
      td.ArraySize = 1;
      td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
      td.SampleDesc.Count = 1;
      td.Usage = D3D11_USAGE_DYNAMIC;
      td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
      td.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
      if (FAILED(dev_->CreateTexture2D(&td, nullptr, &tex_))) return false;
      dev_->CreateShaderResourceView(tex_.Get(), nullptr, &srv_);
      tw_ = f.w;
      th2_ = f.h;
    }
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(ctx_->Map(tex_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return false;
    const size_t row = (size_t)f.w * 4;
    for (int y = 0; y < f.h; y++) std::memcpy((uint8_t*)m.pData + (size_t)y * m.RowPitch, f.px.data() + y * row, row);
    ctx_->Unmap(tex_.Get(), 0);
    return true;
  }

  void run() {
    DpiScope dpi;
    static const wchar_t* kCls = L"EasySwitcherScreenOut";
    WNDCLASSW wc{};
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kCls;
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    RegisterClassW(&wc);  // fails harmlessly when already registered
    const std::wstring title = L"EasySwitcher - Mix " + std::to_wstring(mix0_ + 1);
    hwnd_ = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kCls, title.c_str(), WS_POPUP, mon_.x,
                            mon_.y, mon_.w, mon_.h, nullptr, nullptr, wc.hInstance, this);
    if (!hwnd_) {
      setStatus("error: the window could not be created");
      return;
    }
    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    Clock::time_point retryAt{}, lastNew = Clock::now();
    bool hasFrame = false;
    while (run_ && !closed_) {
      MSG msg;
      while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
      }
      if (!dev_) {
        if (Clock::now() < retryAt) {
          Sleep(20);
          continue;
        }
        std::string err;
        if (!initGpu(err)) {
          releaseGpu();
          setStatus("error: " + err);
          retryAt = Clock::now() + std::chrono::seconds(2);
          continue;
        }
      }
      FramePtr f = src_(mix0_);
      if (f && f->w > 0 && f->h > 0 && f->id != lastId_) {
        if (upload(*f)) {
          lastId_ = f->id;
          hasFrame = true;
          lastNew = Clock::now();
          fw_ = f->w;
          fh_ = f->h;
        }
      } else if (!f) {
        hasFrame = false;
      }
      const bool stale = Clock::now() - lastNew > std::chrono::seconds(2);
      setStatus(!hasFrame || stale ? "waiting for Mix " + std::to_string(mix0_ + 1)
                                   : "showing Mix " + std::to_string(mix0_ + 1) + " (" + std::to_string(fw_) + " × " +
                                         std::to_string(fh_) + ")");
      const float black[4] = {0, 0, 0, 1};
      ctx_->OMSetRenderTargets(1, rtv_.GetAddressOf(), nullptr);
      ctx_->ClearRenderTargetView(rtv_.Get(), black);
      if (hasFrame && srv_) {
        const float s = std::min((float)cw_ / fw_, (float)ch_ / fh_);  // fit, keeping the shape
        D3D11_VIEWPORT vp{};
        vp.Width = std::round(fw_ * s);
        vp.Height = std::round(fh_ * s);
        vp.TopLeftX = std::floor((cw_ - vp.Width) / 2);
        vp.TopLeftY = std::floor((ch_ - vp.Height) / 2);
        vp.MaxDepth = 1;
        ctx_->RSSetViewports(1, &vp);
        ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx_->IASetInputLayout(nullptr);
        ctx_->VSSetShader(vs_.Get(), nullptr, 0);
        ctx_->PSSetShader(ps_.Get(), nullptr, 0);
        ctx_->PSSetShaderResources(0, 1, srv_.GetAddressOf());
        ctx_->PSSetSamplers(0, 1, smp_.GetAddressOf());
        ctx_->Draw(3, 0);
      }
      const HRESULT hr = sc_->Present(1, 0);  // waits for the screen's next refresh
      if (hr == DXGI_STATUS_OCCLUDED) Sleep(16);
      else if (FAILED(hr)) {  // graphics driver reset or card removed: start again
        releaseGpu();
        setStatus("error: the graphics card stopped; trying again");
        retryAt = Clock::now() + std::chrono::seconds(2);
      }
    }
    releaseGpu();
    DestroyWindow(hwnd_);
  }

  MonitorInfo mon_;
  int mix0_;
  std::function<FramePtr(int)> src_;
  std::thread th_;
  std::atomic<bool> run_{true}, closed_{false};
  std::mutex sm_;
  std::string status_ = "starting";
  HWND hwnd_ = nullptr;
  ComPtr<ID3D11Device> dev_;
  ComPtr<ID3D11DeviceContext> ctx_;
  ComPtr<IDXGISwapChain1> sc_;
  ComPtr<ID3D11RenderTargetView> rtv_;
  ComPtr<ID3D11VertexShader> vs_;
  ComPtr<ID3D11PixelShader> ps_;
  ComPtr<ID3D11SamplerState> smp_;
  ComPtr<ID3D11Texture2D> tex_;
  ComPtr<ID3D11ShaderResourceView> srv_;
  int cw_ = 1, ch_ = 1, tw_ = 0, th2_ = 0, fw_ = 1, fh_ = 1;
  uint64_t lastId_ = 0;
};

// ---------------------------------------------------------------------------------------------------------------
// The multiview page in Edge or Chrome, full screen on one screen. The browser runs in a job object, so it closes
// with this program even if the program is ended abruptly.

class BrowserWindow {
 public:
  BrowserWindow(const MonitorInfo& mon, float primaryScale, const std::string& exe, const std::string& url,
                const std::string& profile, std::string& err) {
    std::error_code ec;
    fs::create_directories(wide(profile), ec);
    // Chromium reads --window-position in its own scaled coordinates. Aim a small window at the middle of the
    // screen; kiosk mode then makes it full screen on the screen it is on.
    const float s = primaryScale > 0 ? primaryScale : 1.f;
    const int cx = (int)std::lround((mon.x + mon.w / 2) / s) - 100, cy = (int)std::lround((mon.y + mon.h / 2) / s) - 100;
    std::string cmd = "\"" + exe + "\" --user-data-dir=\"" + profile +
                      "\" --no-first-run --no-default-browser-check --disable-session-crashed-bubble"
                      " --hide-crash-restore-bubble --autoplay-policy=no-user-gesture-required --disable-pinch"
                      " --window-position=" + std::to_string(cx) + "," + std::to_string(cy) +
                      " --window-size=200,200 --kiosk \"" + url + "\"";
    if (exe.find("msedge") != std::string::npos) cmd += " --edge-kiosk-type=fullscreen";
    job_ = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
    li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (job_) SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &li, sizeof(li));
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::wstring w = wide(cmd);
    if (!CreateProcessW(nullptr, w.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr, nullptr, &si, &pi)) {
      err = "the browser could not be started";
      if (job_) CloseHandle(job_);
      job_ = nullptr;
      return;
    }
    if (job_) AssignProcessToJobObject(job_, pi.hProcess);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    proc_ = pi.hProcess;
  }
  ~BrowserWindow() {
    if (job_) {
      TerminateJobObject(job_, 0);
      CloseHandle(job_);
    } else if (proc_) {
      TerminateProcess(proc_, 0);
    }
    if (proc_) CloseHandle(proc_);
  }
  bool ok() const { return proc_ != nullptr; }
  bool exited() {
    if (!proc_) return false;
    if (job_) {
      JOBOBJECT_BASIC_ACCOUNTING_INFORMATION ai{};
      if (QueryInformationJobObject(job_, JobObjectBasicAccountingInformation, &ai, sizeof(ai), nullptr))
        return ai.ActiveProcesses == 0;
    }
    return WaitForSingleObject(proc_, 0) == WAIT_OBJECT_0;
  }
  // Its visible main window, if it has one yet.
  HWND window() {
    struct Ctx {
      HANDLE job;
      HWND found = nullptr;
      LONG area = 0;
    } c{job_};
    EnumWindows(
        [](HWND h, LPARAM lp) -> BOOL {
          auto* c = (Ctx*)lp;
          if (!IsWindowVisible(h) || GetWindow(h, GW_OWNER)) return TRUE;
          DWORD pid = 0;
          GetWindowThreadProcessId(h, &pid);
          HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
          if (!p) return TRUE;
          BOOL in = FALSE;
          IsProcessInJob(p, c->job, &in);
          CloseHandle(p);
          RECT r;
          if (in && GetWindowRect(h, &r)) {
            const LONG a = (r.right - r.left) * (r.bottom - r.top);
            if (a > c->area) {
              c->area = a;
              c->found = h;
            }
          }
          return TRUE;
        },
        (LPARAM)&c);
    return c.found;
  }

 private:
  HANDLE job_ = nullptr, proc_ = nullptr;
};

// ---------------------------------------------------------------------------------------------------------------

DisplayManager::DisplayManager(std::function<FramePtr(int)> mixFrame,
                               std::function<std::shared_ptr<AudioTap>(int)> mixSound, std::string multiviewUrl,
                               std::string profileDir, const json& saved, std::function<void()> onChange)
    : mixFrame_(std::move(mixFrame)),
      mixSound_(std::move(mixSound)),
      url_(std::move(multiviewUrl)),
      profileDir_(std::move(profileDir)),
      onChange_(std::move(onChange)) {
  browserExe_ = findBrowser();
  if (saved.is_array())
    for (const auto& e : saved)
      if (e.is_object()) {
        Assign a{e.value("id", std::string()), e.value("device", std::string()), e.value("name", std::string()),
                 e.value("show", std::string()), e.value("sound", std::string()), e.value("soundName", std::string()),
                 e.value("soundSet", false)};
        if (!a.id.empty() && (!a.show.empty() || a.soundSet)) assigns_.push_back(a);
      }
  monitors_ = listMonitors();
  th_ = std::thread([this] { loop(); });
}

DisplayManager::~DisplayManager() {
  run_ = false;
  {
    std::lock_guard<std::mutex> l(mu_);
    wake_ = true;
  }
  cv_.notify_all();
  if (th_.joinable()) th_.join();
  if (identTh_.joinable()) identTh_.join();
}

const MonitorInfo* DisplayManager::match(const std::vector<MonitorInfo>& mons, const Assign& a) const {
  for (const auto& m : mons)
    if (m.id == a.id) return &m;
  for (const auto& m : mons)  // same output and same monitor name, but Windows gave it a new device path
    if (!a.device.empty() && m.device == a.device && m.name == a.name) return &m;
  return nullptr;
}

std::string DisplayManager::suggestSound(const MonitorInfo& m, const std::vector<AudioDeviceInfo>& devs) {
  if (m.name.empty() || m.name == "Screen" || m.name == "Built-in screen") return {};
  auto low = [](std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
  };
  const std::string n = low(m.name);
  for (const auto& d : devs)  // HDMI / DisplayPort sound is named after the screen, e.g. "LG TV (NVIDIA High Def...)"
    if (low(d.name).find(n) != std::string::npos) return d.id;
  return {};
}

bool DisplayManager::set(const std::string& id, const std::string& show, const std::string* sound, std::string& err) {
  if (!show.empty() && show != "multiview") {
    int n = 0;
    if (show.rfind("mix:", 0) == 0) n = std::atoi(show.c_str() + 4);
    if (n < 1 || n > kMaxMixes) {
      err = "show must be \"\", \"multiview\" or \"mix:1\" to \"mix:" + std::to_string(kMaxMixes) + "\"";
      return false;
    }
  }
  {
    std::lock_guard<std::mutex> l(mu_);
    const MonitorInfo* m = nullptr;
    for (const auto& x : monitors_)
      if (x.id == id) m = &x;
    auto it = std::find_if(assigns_.begin(), assigns_.end(), [&](const Assign& a) { return a.id == id; });
    if (!m && it == assigns_.end()) {
      err = "no such screen";
      return false;
    }
    if (it == assigns_.end()) it = assigns_.insert(assigns_.end(), Assign{id, m->device, m->name});
    if (m) {
      it->device = m->device;
      it->name = m->name;
    }
    it->show = show;
    auto nameOf = [&](const std::string& sid) {
      for (const auto& d : sounds_)
        if (d.id == sid) return d.name;
      return std::string();
    };
    if (sound) {
      if (!sound->empty() && nameOf(*sound).empty()) {
        err = "no such sound device";
        return false;
      }
      it->soundId = *sound;
      it->soundName = nameOf(*sound);
      it->soundSet = true;
    } else if (!it->soundSet && m && show.rfind("mix:", 0) == 0) {  // first mix on this screen: its own sound
      it->soundId = suggestSound(*m, sounds_);
      it->soundName = nameOf(it->soundId);
      it->soundSet = true;
    }
    if (show.empty() && !m) assigns_.erase(it);  // forget a screen that is gone and set to nothing
    soundStatus_.erase(id);
    status_.erase(id);
    wake_ = true;
  }
  cv_.notify_all();
  return true;
}

void DisplayManager::identify() {
  if (identifying_.exchange(true)) return;
  if (identTh_.joinable()) identTh_.join();
  std::vector<MonitorInfo> mons;
  {
    std::lock_guard<std::mutex> l(mu_);
    mons = monitors_;
  }
  identTh_ = std::thread([this, mons] {
    identifyScreens(mons);
    identifying_ = false;
  });
}

json DisplayManager::state() {
  std::lock_guard<std::mutex> l(mu_);
  json list = json::array();
  for (const auto& m : monitors_) {
    const Assign* as = nullptr;
    for (const auto& a : assigns_)
      if (match({m}, a)) as = &a;
    auto st = status_.find(m.id);
    auto ss = soundStatus_.find(m.id);
    list.push_back({{"id", m.id}, {"number", m.number}, {"name", m.name}, {"width", m.w}, {"height", m.h},
                    {"hz", m.hz}, {"x", m.x}, {"y", m.y}, {"primary", m.primary}, {"scale", m.scale},
                    {"connected", true}, {"show", as ? as->show : ""}, {"status", st != status_.end() ? st->second : ""},
                    {"sound", as ? as->soundId : ""}, {"soundName", as ? as->soundName : ""},
                    {"soundStatus", ss != soundStatus_.end() ? ss->second : ""},
                    {"suggestedSound", suggestSound(m, sounds_)}});
  }
  for (const auto& a : assigns_)  // chosen screens that are not connected now
    if (!a.show.empty() && !match(monitors_, a))
      list.push_back({{"id", a.id}, {"number", 0}, {"name", a.name}, {"connected", false}, {"show", a.show},
                      {"status", "not connected"}, {"sound", a.soundId}, {"soundName", a.soundName},
                      {"soundStatus", ""}, {"suggestedSound", ""}});
  json snd = json::array();
  for (const auto& d : sounds_) snd.push_back({{"id", d.id}, {"name", d.name}});
  return {{"screens", list}, {"browser", !browserExe_.empty()}, {"soundDevices", snd}};
}

json DisplayManager::saveJson() {
  std::lock_guard<std::mutex> l(mu_);
  json a = json::array();
  for (const auto& x : assigns_)
    if (!x.show.empty() || x.soundSet)  // a screen set to nothing still remembers its sound
      a.push_back({{"id", x.id}, {"device", x.device}, {"name", x.name}, {"show", x.show}, {"sound", x.soundId},
                   {"soundName", x.soundName}, {"soundSet", x.soundSet}});
  return a;
}

void DisplayManager::loop() {
  DpiScope dpi;
  const auto t0 = Clock::now();
  bool awake = false;
  while (run_) {
    const auto mons = listMonitors();
    const auto sounds = audioRenderDevices();
    float primaryScale = 1.f;
    for (const auto& m : mons)
      if (m.primary) primaryScale = m.scale;
    std::vector<Assign> as;
    {
      std::lock_guard<std::mutex> l(mu_);
      monitors_ = mons;
      sounds_ = sounds;
      as = assigns_;
    }
    // What each connected screen should show.
    std::map<std::string, std::pair<std::string, MonitorInfo>> want;
    for (const auto& a : as) {
      if (a.show.empty()) continue;
      if (const MonitorInfo* m = match(mons, a)) want[m->id] = {a.show, *m};
    }
    // Stop what is no longer wanted, or whose screen moved or changed size.
    for (auto it = live_.begin(); it != live_.end();) {
      auto w = want.find(it->first);
      const MonitorInfo& o = it->second.mon;
      const bool same = w != want.end() && w->second.first == it->second.show && w->second.second.x == o.x &&
                        w->second.second.y == o.y && w->second.second.w == o.w && w->second.second.h == o.h;
      it = same ? std::next(it) : live_.erase(it);
    }
    // Start what is new.
    for (const auto& [id, sm] : want) {
      if (live_.count(id)) continue;
      Live L;
      L.show = sm.first;
      L.mon = sm.second;
      L.started = Clock::now();
      if (L.show == "multiview") {
        if (Clock::now() - t0 < std::chrono::seconds(2)) continue;  // let the web server start first
        if (browserExe_.empty()) L.error = "Microsoft Edge or Google Chrome is needed for the multiview";
        else {
          std::string safe = sm.second.device;
          for (char& c : safe)
            if (!std::isalnum((unsigned char)c)) c = '_';
          L.browser = std::make_unique<BrowserWindow>(sm.second, primaryScale, browserExe_, url_,
                                                      profileDir_ + "\\" + safe, L.error);
          if (!L.browser->ok()) L.browser.reset();
        }
      } else {
        L.win = std::make_unique<MixWindow>(sm.second, std::atoi(L.show.c_str() + 4) - 1, mixFrame_);
      }
      live_.emplace(id, std::move(L));
    }
    // The mix's sound on the chosen playback device (restarted only when the device changes).
    std::map<std::string, std::string> soundStatus;
    for (auto& [id, L] : live_) {
      std::string sid, sname;
      if (L.win)
        for (const auto& a : as)
          if (const MonitorInfo* m = match(mons, a); m && m->id == id) {
            sid = a.soundId;
            sname = a.soundName;
          }
      if (sid != L.soundId || (!sid.empty() && !L.sound)) {
        L.sound.reset();
        L.soundId = sid;
        if (!sid.empty()) L.sound = std::make_unique<AudioRender>(sid, sname, mixSound_(std::atoi(L.show.c_str() + 4) - 1));
      }
      if (L.sound) {
        const StreamStatus st = L.sound->status();
        soundStatus[id] = st.state == "live" ? "playing" : st.state + (st.error.empty() ? "" : ": " + st.error);
      }
    }
    // Closed on the screen itself (Alt+F4, or the browser was closed): that screen is set to nothing.
    std::vector<std::string> closed;
    for (auto& [id, L] : live_)
      if ((L.win && L.win->closed()) || (L.browser && L.browser->exited())) closed.push_back(id);
    for (const auto& id : closed) live_.erase(id);
    if (!closed.empty()) {
      {
        std::lock_guard<std::mutex> l(mu_);
        for (auto& a : assigns_)
          for (const auto& id : closed)
            if (const MonitorInfo* m = match(mons, a); m && m->id == id) a.show.clear();
      }
      if (onChange_) onChange_();
    }
    // Check that each multiview opened on its screen, and move it there if it did not.
    std::map<std::string, std::string> status;
    for (auto& [id, L] : live_) {
      if (L.win) {
        std::string s = L.win->status();
        const int n = std::atoi(L.show.c_str() + 4);
        if (n > nMixes) s = "Mix " + std::to_string(n) + " is not in use (the switcher has " + std::to_string(nMixes) +
                            " mixes)";
        status[id] = s;
      } else if (L.browser) {
        const auto age = Clock::now() - L.started;
        if (!L.placed && age > std::chrono::seconds(3 + 3 * L.placeTries)) {
          HWND h = L.browser->window();
          if (h) {
            if (MonitorFromWindow(h, MONITOR_DEFAULTTONULL) == monitorOf(L.mon)) L.placed = true;
            else if (L.placeTries < 3) {
              SetWindowPos(h, nullptr, L.mon.x, L.mon.y, L.mon.w, L.mon.h, SWP_NOZORDER | SWP_NOACTIVATE);
              L.placeTries++;
            } else {
              L.placed = true;
              L.error = "the multiview opened on another screen";
            }
          } else if (age > std::chrono::seconds(20)) {
            L.placed = true;  // no window found to check; leave it
          }
        }
        status[id] = !L.error.empty() ? "error: " + L.error : (L.placed ? "showing the multiview" : "opening the multiview");
      } else {
        status[id] = "error: " + L.error;
      }
    }
    // Keep the screens (and the PC) awake while something is shown on them.
    const bool showing = !live_.empty();
    if (showing != awake) {
      SetThreadExecutionState(showing ? (ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED) : ES_CONTINUOUS);
      awake = showing;
    }
    {
      std::unique_lock<std::mutex> l(mu_);
      status_ = std::move(status);
      soundStatus_ = std::move(soundStatus);
      cv_.wait_for(l, std::chrono::seconds(1), [this] { return wake_ || !run_; });
      wake_ = false;
    }
  }
  live_.clear();
  if (awake) SetThreadExecutionState(ES_CONTINUOUS);
}
