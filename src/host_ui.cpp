#include <winsock2.h>
#include <ws2tcpip.h>

#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>

#include <fcntl.h>
#include <io.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <deque>
#include <fstream>
#include <future>
#include <iterator>
#include <mutex>
#include <thread>

#include <nlohmann/json.hpp>

#include "host_ui.h"

#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace fs = std::filesystem;
using json = nlohmann::json;

// ---------------------------------------------------------------------------------------------------------------
// app.json

AppSettings AppSettings::load(const fs::path& file) {
  AppSettings s;
  std::ifstream in(file);
  if (!in) return s;
  json j = json::parse(in, nullptr, false);
  if (!j.is_object()) return s;
  try {
    s.port = std::clamp(j.value("port", s.port), 1, 65535);
    s.remote = j.value("remote", s.remote);
    s.openBrowser = j.value("openBrowser", s.openBrowser);
    s.preroll = std::clamp(j.value("decklinkPreroll", s.preroll), 2, 6);
    s.ffmpeg = j.value("ffmpeg", s.ffmpeg);
  } catch (...) {
  }
  return s;
}

bool AppSettings::save(const fs::path& file, std::string& err) const {
  json j = {{"port", port}, {"remote", remote}, {"openBrowser", openBrowser}, {"decklinkPreroll", preroll},
            {"ffmpeg", ffmpeg}};
  const fs::path tmp = fs::path(file).concat(L".tmp");
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out) { err = "could not write " + tmp.u8string(); return false; }
    out << j.dump(2);
    if (!out) { err = "could not write " + tmp.u8string(); return false; }
  }
  if (!MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING)) {
    err = "could not replace " + file.u8string();
    return false;
  }
  return true;
}

namespace hostui {
namespace {

// ---------------------------------------------------------------------------------------------------------------
// Text

std::wstring wide(const std::string& s) {
  if (s.empty()) return {};
  // The program prints UTF-8, but paths printed with path::string() are in the ANSI code page: accept both.
  UINT cp = CP_UTF8;
  int n = MultiByteToWideChar(cp, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), nullptr, 0);
  if (n <= 0) {
    cp = CP_ACP;
    n = MultiByteToWideChar(cp, 0, s.data(), (int)s.size(), nullptr, 0);
  }
  std::wstring w(n, L'\0');
  MultiByteToWideChar(cp, 0, s.data(), (int)s.size(), w.data(), n);
  return w;
}

std::string utf8(const std::wstring& w) {
  if (w.empty()) return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
  std::string s(n, '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
  return s;
}

std::wstring trim(std::wstring s) {
  const auto sp = [](wchar_t c) { return c == L' ' || c == L'\t' || c == L'"'; };
  while (!s.empty() && sp(s.back())) s.pop_back();
  size_t i = 0;
  while (i < s.size() && sp(s[i])) i++;
  return s.substr(i);
}

// ---------------------------------------------------------------------------------------------------------------
// Log

constexpr size_t kKeepLines = 2000;
std::mutex logMu;
std::deque<std::string> logLines;    // the last kKeepLines lines, for a window opened later
std::deque<std::string> logPending;  // lines the window has not shown yet
std::ofstream logFile;

// Window messages
constexpr UINT WM_APP_LOG = WM_APP + 1;
constexpr UINT WM_APP_STATUS = WM_APP + 2;
constexpr UINT WM_APP_QUIT = WM_APP + 3;
constexpr UINT WM_APP_SHOW = WM_APP + 4;  // wParam 1 = also open the control page (sent by a second copy)
constexpr UINT WM_APP_TRAY = WM_APP + 5;
std::atomic<HWND> hwndMain{nullptr};
std::atomic<bool> logPosted{false};

void addLine(std::string line) {
  if (!line.empty() && line.back() == '\r') line.pop_back();
  char stamp[16];
  const std::time_t t = std::time(nullptr);
  std::tm tm{};
  localtime_s(&tm, &t);
  std::strftime(stamp, sizeof stamp, "%H:%M:%S  ", &tm);
  line.insert(0, stamp);
  {
    std::lock_guard<std::mutex> l(logMu);
    if (logFile.is_open()) {
      logFile << line << "\r\n";
      logFile.flush();
    }
    logLines.push_back(line);
    if (logLines.size() > kKeepLines) logLines.pop_front();
    logPending.push_back(std::move(line));
    if (logPending.size() > kKeepLines) logPending.pop_front();
  }
  HWND h = hwndMain.load();
  if (h && !logPosted.exchange(true)) PostMessageW(h, WM_APP_LOG, 0, 0);
}

void readLog(HANDLE rd) {
  char buf[4096];
  std::string part;
  DWORD n = 0;
  while (ReadFile(rd, buf, sizeof buf, &n, nullptr) && n > 0) {
    part.append(buf, n);
    size_t p;
    while ((p = part.find('\n')) != std::string::npos) {
      addLine(part.substr(0, p));
      part.erase(0, p + 1);
    }
  }
}

// ---------------------------------------------------------------------------------------------------------------
// Window state

enum : int {
  ID_STATUS = 100, ID_DETAIL, ID_OPEN, ID_COPY, ID_MULTIVIEW,
  ID_GROUP_SET, ID_PORT_LBL, ID_PORT, ID_PORT_NOTE, ID_REMOTE, ID_OPENBROWSER, ID_AUTOSTART,
  ID_PREROLL_LBL, ID_PREROLL, ID_PREROLL_NOTE, ID_FFMPEG_LBL, ID_FFMPEG, ID_FFMPEG_BROWSE, ID_FFMPEG_NOTE,
  ID_DATA_LBL, ID_DATA, ID_DATA_OPEN, ID_SAVE_NOTE, ID_SAVE,
  ID_GROUP_LOG, ID_LOG, ID_LOG_OPEN, ID_RESTART, ID_QUIT,
  ID_MENU_SHOW = 200, ID_MENU_OPEN, ID_MENU_RESTART, ID_MENU_QUIT,
  ID_TIMER_TRAY = 300,
};

Info info;
std::thread uiThread;
HANDLE doneEvent = nullptr;  // set once the switcher has stopped (the session-end handler waits for it)

std::mutex stMu;
std::atomic<Status> status{Status::Starting};
std::string statusText = "Starting…", statusDetail, address;

std::atomic<bool> visible{false};
bool stopping = false;  // a stop was asked for from the window
bool loading = false;   // filling the controls: their change notifications are not edits
bool dirty = false;
bool trayAdded = false, trayHintShown = false;
int trayRetries = 0;
UINT wmTaskbarCreated = 0;
UINT dpi = 96;
HFONT fontUi = nullptr, fontBold = nullptr, fontMono = nullptr;
HICON iconBig = nullptr, iconSmall = nullptr;

HWND item(int id) { return GetDlgItem(hwndMain.load(), id); }
int S(int v) { return MulDiv(v, (int)dpi, 96); }

std::wstring localUrl(const std::string& page = "") {
  return L"http://localhost:" + std::to_wstring(info.running.port) + L"/" + wide(page);
}

// ---------------------------------------------------------------------------------------------------------------
// Start when I sign in: HKCU\Software\Microsoft\Windows\CurrentVersion\Run

const wchar_t* kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
const wchar_t* kRunValue = L"EasySwitcher";
const wchar_t* kOldRunValue = L"Mini Switcher";  // the program's name before 2.0.0

bool autostartOn() {
  wchar_t buf[4096];
  DWORD size = sizeof buf;
  if (RegGetValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS)
    return false;
  return _wcsicmp(buf, info.autostartCommand.c_str()) == 0;
}

bool setAutostart(bool on) {
  if (!on) {
    const LSTATUS r = RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, kRunValue);
    return r == ERROR_SUCCESS || r == ERROR_FILE_NOT_FOUND;
  }
  const std::wstring& c = info.autostartCommand;
  return RegSetKeyValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, REG_SZ, c.c_str(),
                         (DWORD)((c.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}

// Moves a sign-in entry made under the old name to the new one, if it starts this copy of the program.
void migrateAutostart() {
  wchar_t buf[4096];
  DWORD size = sizeof buf;
  if (RegGetValueW(HKEY_CURRENT_USER, kRunKey, kOldRunValue, RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS ||
      _wcsicmp(buf, info.autostartCommand.c_str()) != 0)
    return;
  if (setAutostart(true)) RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, kOldRunValue);
}

// True if nothing else is listening on this port.
bool portFree(int port, bool remote) {
  WSADATA wd;
  if (WSAStartup(MAKEWORD(2, 2), &wd) != 0) return true;
  bool ok = true;
  SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (s != INVALID_SOCKET) {
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons((u_short)port);
    a.sin_addr.s_addr = htonl(remote ? INADDR_ANY : INADDR_LOOPBACK);
    ok = bind(s, (sockaddr*)&a, sizeof a) == 0;
    closesocket(s);
  }
  WSACleanup();
  return ok;
}

// ---------------------------------------------------------------------------------------------------------------
// Icon: a dark rounded square with a red (program) and a green (preview) picture. Drawn here, so the window and
// the notification area get crisp sizes; the exe's own icon comes from app.rc.

HICON makeIcon(int size) {
  BITMAPINFO bi{};
  bi.bmiHeader.biSize = sizeof bi.bmiHeader;
  bi.bmiHeader.biWidth = size;
  bi.bmiHeader.biHeight = -size;
  bi.bmiHeader.biPlanes = 1;
  bi.bmiHeader.biBitCount = 32;
  void* bits = nullptr;
  HBITMAP color = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
  if (!color) return nullptr;
  auto* px = static_cast<uint32_t*>(bits);
  const float r = size * 0.2f;  // corner radius
  auto inRound = [&](float x, float y) {
    const float cx = std::clamp(x, r, size - r), cy = std::clamp(y, r, size - r);
    return (x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r;
  };
  auto inRect = [&](float x, float y, float x0, float y0, float x1, float y1) {
    return x >= x0 && x < x1 && y >= y0 && y < y1;
  };
  for (int y = 0; y < size; y++)
    for (int x = 0; x < size; x++) {
      // 4x4 supersampling for smooth edges
      float cover = 0, cr = 0, cg = 0, cb = 0;
      for (int sy = 0; sy < 4; sy++)
        for (int sx = 0; sx < 4; sx++) {
          const float fx = x + (sx + 0.5f) / 4, fy = y + (sy + 0.5f) / 4;
          if (!inRound(fx, fy)) continue;
          cover += 1;
          const float u = fx / size, v = fy / size;
          if (inRect(u, v, 0.14f, 0.30f, 0.48f, 0.66f)) { cr += 0xE5; cg += 0x39; cb += 0x35; }       // program
          else if (inRect(u, v, 0.52f, 0.30f, 0.86f, 0.66f)) { cr += 0x43; cg += 0xA0; cb += 0x47; }  // preview
          else if (inRect(u, v, 0.14f, 0.74f, 0.86f, 0.82f)) { cr += 0x90; cg += 0x9A; cb += 0xA8; }  // bus
          else { cr += 0x1F; cg += 0x29; cb += 0x37; }
        }
      const float a = cover / 16;
      const auto ch = [&](float c) { return (uint32_t)(c / 16 + 0.5f); };  // premultiplied
      px[y * size + x] = ((uint32_t)(a * 255 + 0.5f) << 24) | (ch(cr) << 16) | (ch(cg) << 8) | ch(cb);
    }
  HBITMAP mask = CreateBitmap(size, size, 1, 1, nullptr);
  ICONINFO ii{};
  ii.fIcon = TRUE;
  ii.hbmColor = color;
  ii.hbmMask = mask;
  HICON icon = CreateIconIndirect(&ii);
  DeleteObject(color);
  DeleteObject(mask);
  return icon;
}

// ---------------------------------------------------------------------------------------------------------------
// Fonts and layout

void makeFonts() {
  NONCLIENTMETRICSW nm{};
  nm.cbSize = sizeof nm;
  SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof nm, &nm, 0, dpi);
  for (HFONT f : {fontUi, fontBold, fontMono})
    if (f) DeleteObject(f);
  fontUi = CreateFontIndirectW(&nm.lfMessageFont);
  LOGFONTW b = nm.lfMessageFont;
  b.lfWeight = FW_SEMIBOLD;
  b.lfHeight = MulDiv(b.lfHeight, 3, 2);
  fontBold = CreateFontIndirectW(&b);
  LOGFONTW m{};
  m.lfHeight = -MulDiv(9, (int)dpi, 72);
  m.lfQuality = CLEARTYPE_QUALITY;
  wcscpy_s(m.lfFaceName, L"Consolas");
  fontMono = CreateFontIndirectW(&m);
}

void applyFonts(HWND w) {
  EnumChildWindows(w, [](HWND c, LPARAM) -> BOOL {
    const int id = GetDlgCtrlID(c);
    SendMessageW(c, WM_SETFONT, (WPARAM)(id == ID_STATUS ? fontBold : id == ID_LOG ? fontMono : fontUi), TRUE);
    return TRUE;
  }, 0);
}

void place(int id, int x, int y, int w, int h) { SetWindowPos(item(id), nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE); }

void layout(HWND w) {
  RECT rc;
  GetClientRect(w, &rc);
  const int W = rc.right, H = rc.bottom, m = S(14), row = S(24), btnH = S(28);
  int y = m;
  place(ID_STATUS, m, y, W - 2 * m, S(30));
  y += S(32);
  place(ID_DETAIL, m, y, W - 2 * m, S(36));
  y += S(40);
  place(ID_OPEN, m, y, S(150), btnH);
  place(ID_MULTIVIEW, m + S(158), y, S(130), btnH);
  place(ID_COPY, m + S(296), y, S(120), btnH);
  y += btnH + S(16);

  // Settings
  const int gx = m, gw = W - 2 * m, ix = gx + S(14), lblW = S(140), cx = ix + lblW, right = gx + gw - S(14);
  const int gy = y;
  y += S(26);
  place(ID_PORT_LBL, ix, y + S(4), lblW, row);
  place(ID_PORT, cx, y, S(80), row);
  place(ID_PORT_NOTE, cx + S(90), y + S(4), right - cx - S(90), row);
  y += S(32);
  place(ID_REMOTE, ix, y, right - ix, row);
  y += S(26);
  place(ID_OPENBROWSER, ix, y, right - ix, row);
  y += S(26);
  place(ID_AUTOSTART, ix, y, right - ix, row);
  y += S(32);
  place(ID_PREROLL_LBL, ix, y + S(4), lblW, row);
  place(ID_PREROLL, cx, y, S(150), S(200));
  place(ID_PREROLL_NOTE, cx + S(160), y + S(4), right - cx - S(160), row);
  y += S(32);
  place(ID_FFMPEG_LBL, ix, y + S(4), lblW, row);
  place(ID_FFMPEG, cx, y, right - cx - S(98), row);
  place(ID_FFMPEG_BROWSE, right - S(90), y - S(2), S(90), btnH);
  y += S(28);
  place(ID_FFMPEG_NOTE, cx, y, right - cx, S(20));
  y += S(26);
  place(ID_DATA_LBL, ix, y + S(4), lblW, row);
  place(ID_DATA, cx, y + S(4), right - cx - S(98), row);
  place(ID_DATA_OPEN, right - S(90), y - S(2), S(90), btnH);
  y += S(38);
  place(ID_SAVE_NOTE, ix, y, right - ix - S(140), S(36));
  place(ID_SAVE, right - S(130), y, S(130), btnH);
  y += S(44);
  place(ID_GROUP_SET, gx, gy, gw, y - gy);
  y += S(12);

  // Log, down to the buttons at the bottom
  const int by = H - m - btnH;
  const int ly = y, lh = std::max(S(80), by - S(12) - ly);
  place(ID_GROUP_LOG, gx, ly, gw, lh);
  place(ID_LOG, ix, ly + S(24), gw - 2 * S(14), lh - S(24) - S(12));
  place(ID_LOG_OPEN, m, by, S(130), btnH);
  place(ID_QUIT, W - m - S(110), by, S(110), btnH);
  place(ID_RESTART, W - m - S(110) - S(8) - S(150), by, S(150), btnH);
}

// ---------------------------------------------------------------------------------------------------------------
// Controls

HWND make(HWND parent, const wchar_t* cls, const wchar_t* text, DWORD style, int id, DWORD ex = 0) {
  return CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, parent, (HMENU)(INT_PTR)id,
                         GetModuleHandleW(nullptr), nullptr);
}

void createControls(HWND w) {
  make(w, L"STATIC", L"", SS_LEFT | SS_NOPREFIX, ID_STATUS);
  make(w, L"STATIC", L"", SS_LEFT | SS_NOPREFIX, ID_DETAIL);
  make(w, L"BUTTON", L"Open control page", WS_TABSTOP | BS_PUSHBUTTON, ID_OPEN);
  make(w, L"BUTTON", L"Open multiview", WS_TABSTOP | BS_PUSHBUTTON, ID_MULTIVIEW);
  make(w, L"BUTTON", L"Copy address", WS_TABSTOP | BS_PUSHBUTTON, ID_COPY);

  make(w, L"BUTTON", L"Settings", BS_GROUPBOX, ID_GROUP_SET);
  make(w, L"STATIC", L"Web page port", SS_LEFT, ID_PORT_LBL);
  make(w, L"EDIT", L"", WS_TABSTOP | ES_NUMBER | ES_AUTOHSCROLL, ID_PORT, WS_EX_CLIENTEDGE);
  SendMessageW(item(ID_PORT), EM_SETLIMITTEXT, 5, 0);
  make(w, L"STATIC", L"", SS_LEFT | SS_NOPREFIX, ID_PORT_NOTE);
  make(w, L"BUTTON", L"Allow control from other devices on the network (Companion, tablets, other PCs)",
       WS_TABSTOP | BS_AUTOCHECKBOX, ID_REMOTE);
  make(w, L"BUTTON", L"Open the control page when EasySwitcher starts", WS_TABSTOP | BS_AUTOCHECKBOX, ID_OPENBROWSER);
  make(w, L"BUTTON", L"Start EasySwitcher when I sign in to Windows (in the notification area)",
       WS_TABSTOP | BS_AUTOCHECKBOX, ID_AUTOSTART);
  make(w, L"STATIC", L"DeckLink pre-roll", SS_LEFT, ID_PREROLL_LBL);
  make(w, L"COMBOBOX", L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, ID_PREROLL);
  for (const wchar_t* t : {L"2 frames (least delay)", L"3 frames (default)", L"4 frames", L"5 frames", L"6 frames (safest)"})
    SendMessageW(item(ID_PREROLL), CB_ADDSTRING, 0, (LPARAM)t);
  make(w, L"STATIC", L"Fewer frames = less delay.", SS_LEFT | SS_NOPREFIX, ID_PREROLL_NOTE);
  make(w, L"STATIC", L"ffmpeg.exe", SS_LEFT, ID_FFMPEG_LBL);
  make(w, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, ID_FFMPEG, WS_EX_CLIENTEDGE);
  make(w, L"BUTTON", L"Browse…", WS_TABSTOP | BS_PUSHBUTTON, ID_FFMPEG_BROWSE);
  make(w, L"STATIC", L"", SS_LEFT | SS_NOPREFIX, ID_FFMPEG_NOTE);
  make(w, L"STATIC", L"Settings folder", SS_LEFT, ID_DATA_LBL);
  make(w, L"STATIC", info.dataDir.c_str(), SS_LEFT | SS_NOPREFIX | SS_PATHELLIPSIS, ID_DATA);
  make(w, L"BUTTON", L"Open folder", WS_TABSTOP | BS_PUSHBUTTON, ID_DATA_OPEN);
  make(w, L"STATIC", L"", SS_LEFT | SS_NOPREFIX, ID_SAVE_NOTE);
  make(w, L"BUTTON", L"Save", WS_TABSTOP | BS_PUSHBUTTON, ID_SAVE);

  make(w, L"BUTTON", L"Log", BS_GROUPBOX, ID_GROUP_LOG);
  make(w, L"EDIT", L"", WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, ID_LOG, WS_EX_CLIENTEDGE);
  SendMessageW(item(ID_LOG), EM_SETLIMITTEXT, 0, 0);
  make(w, L"BUTTON", L"Open log file", WS_TABSTOP | BS_PUSHBUTTON, ID_LOG_OPEN);
  make(w, L"BUTTON", L"Restart switcher", WS_TABSTOP | BS_PUSHBUTTON, ID_RESTART);
  make(w, L"BUTTON", L"Quit", WS_TABSTOP | BS_PUSHBUTTON, ID_QUIT);
}

void setText(int id, const std::wstring& t) { SetWindowTextW(item(id), t.c_str()); }
std::wstring getText(int id) {
  HWND c = item(id);
  std::wstring t(GetWindowTextLengthW(c) + 1, L'\0');
  t.resize(GetWindowTextW(c, t.data(), (int)t.size()));
  return t;
}
void setCheck(int id, bool on) { SendMessageW(item(id), BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0); }
bool checked(int id) { return SendMessageW(item(id), BM_GETCHECK, 0, 0) == BST_CHECKED; }

void setDirty(bool d) {
  dirty = d;
  EnableWindow(item(ID_SAVE), d);
}

// Settings that only take effect at the next start.
bool needsRestart(const AppSettings& s) {
  const AppSettings& r = info.running;
  return (!info.portFromCli && s.port != r.port) || s.remote != r.remote ||
         (!info.prerollFromCli && s.preroll != r.preroll) || (!info.ffmpegFromCli && s.ffmpeg != r.ffmpeg);
}

void updateSaveNote() {
  std::wstring t;
  if (needsRestart(info.saved)) t = L"Saved settings are waiting for a restart of the switcher.";
  else if (info.portFromCli || info.prerollFromCli || info.ffmpegFromCli)
    t = L"Settings given on the command line are used instead of these, and cannot be changed here.";
  else t = L"The port, network access, pre-roll and ffmpeg take effect when the switcher restarts.";
  setText(ID_SAVE_NOTE, t);
}

void fillSettings() {
  loading = true;
  const AppSettings& s = info.saved;
  setText(ID_PORT, std::to_wstring(info.portFromCli ? info.running.port : s.port));
  EnableWindow(item(ID_PORT), !info.portFromCli);
  setText(ID_PORT_NOTE, info.portFromCli ? L"set with --port on the command line" : L"default 8080");
  setCheck(ID_REMOTE, s.remote);
  setCheck(ID_OPENBROWSER, s.openBrowser);
  setCheck(ID_AUTOSTART, autostartOn());
  SendMessageW(item(ID_PREROLL), CB_SETCURSEL, std::clamp(info.prerollFromCli ? info.running.preroll : s.preroll, 2, 6) - 2, 0);
  EnableWindow(item(ID_PREROLL), !info.prerollFromCli);
  setText(ID_FFMPEG, wide(info.ffmpegFromCli ? info.running.ffmpeg : s.ffmpeg));
  EnableWindow(item(ID_FFMPEG), !info.ffmpegFromCli);
  EnableWindow(item(ID_FFMPEG_BROWSE), !info.ffmpegFromCli);
  setText(ID_FFMPEG_NOTE, info.ffmpegFromCli ? L"Set with --ffmpeg on the command line."
                                             : L"Leave empty to use the ffmpeg.exe that comes with EasySwitcher.");
  setDirty(false);
  updateSaveNote();
  loading = false;
}

void message(const std::wstring& text, UINT flags = MB_ICONWARNING) {
  MessageBoxW(hwndMain.load(), text.c_str(), L"EasySwitcher", MB_OK | flags);
}

void askStop(bool restart) {
  if (stopping || !info.requestStop) return;
  stopping = true;
  EnableWindow(item(ID_RESTART), FALSE);
  EnableWindow(item(ID_QUIT), FALSE);
  info.requestStop(restart);
}

void saveSettings() {
  AppSettings s = info.saved;
  if (!info.portFromCli) {
    const int p = _wtoi(getText(ID_PORT).c_str());
    if (p < 1 || p > 65535) {
      message(L"The port must be a number from 1 to 65535.");
      SetFocus(item(ID_PORT));
      return;
    }
    s.port = p;
  }
  s.remote = checked(ID_REMOTE);
  s.openBrowser = checked(ID_OPENBROWSER);
  if (!info.prerollFromCli) s.preroll = (int)SendMessageW(item(ID_PREROLL), CB_GETCURSEL, 0, 0) + 2;
  if (!info.ffmpegFromCli) {
    const std::wstring f = trim(getText(ID_FFMPEG));
    if (!f.empty() && !fs::is_regular_file(fs::path(f))) {
      message(L"There is no file at\n" + f + L"\n\nChoose ffmpeg.exe with Browse…, or leave the box empty.");
      SetFocus(item(ID_FFMPEG));
      return;
    }
    s.ffmpeg = utf8(f);
  }
  // A new port must be free now, or the restarted switcher could not open its control page.
  const int port = info.portFromCli ? info.running.port : s.port;
  if (port != info.running.port && !portFree(port, s.remote)) {
    message(L"Another program is already using port " + std::to_wstring(port) +
            L".\n\nChoose another port (for example 8081 or 8090).");
    SetFocus(item(ID_PORT));
    return;
  }
  const bool wantAuto = checked(ID_AUTOSTART);
  if (wantAuto != autostartOn() && !setAutostart(wantAuto))
    message(L"Windows did not allow the change to \"Start EasySwitcher when I sign in\".");

  std::string err;
  if (!s.save(info.appFile, err)) {
    message(L"The settings could not be saved: " + wide(err), MB_ICONERROR);
    return;
  }
  std::printf("Settings saved to %s\n", info.appFile.u8string().c_str());
  info.saved = s;
  fillSettings();
  if (needsRestart(s) && !stopping) {
    const bool broken = status == Status::Problem;
    const std::wstring q = broken
        ? L"Restart the switcher now to use the new settings?"
        : L"The new settings are used when the switcher restarts.\n\nRestart now? Outputs, streams and recordings "
          L"stop for a few seconds, and open control pages reconnect by themselves" +
              std::wstring(port != info.running.port ? L" only if you open the new address." : L".");
    if (MessageBoxW(hwndMain.load(), q.c_str(), L"EasySwitcher", MB_YESNO | MB_ICONQUESTION) == IDYES) askStop(true);
  }
}

void browseFfmpeg() {
  wchar_t file[MAX_PATH * 4] = L"";
  const std::wstring cur = trim(getText(ID_FFMPEG));
  wcsncpy_s(file, cur.c_str(), _TRUNCATE);
  OPENFILENAMEW of{};
  of.lStructSize = sizeof of;
  of.hwndOwner = hwndMain.load();
  of.lpstrFilter = L"ffmpeg.exe\0ffmpeg.exe\0Programs (*.exe)\0*.exe\0";
  of.lpstrFile = file;
  of.nMaxFile = (DWORD)std::size(file);
  of.lpstrTitle = L"Choose ffmpeg.exe";
  of.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
  if (GetOpenFileNameW(&of)) setText(ID_FFMPEG, file);
}

void copyAddress() {
  std::wstring a;
  {
    std::lock_guard<std::mutex> l(stMu);
    a = wide(address);
  }
  if (a.empty()) a = localUrl();
  if (!OpenClipboard(hwndMain.load())) return;
  EmptyClipboard();
  const size_t bytes = (a.size() + 1) * sizeof(wchar_t);
  if (HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
    memcpy(GlobalLock(g), a.c_str(), bytes);
    GlobalUnlock(g);
    if (!SetClipboardData(CF_UNICODETEXT, g)) GlobalFree(g);
  }
  CloseClipboard();
}

void openUrl(const std::wstring& u) { ShellExecuteW(nullptr, L"open", u.c_str(), nullptr, nullptr, SW_SHOWNORMAL); }

// ---------------------------------------------------------------------------------------------------------------
// Tray icon

void trayUpdate(DWORD op, const wchar_t* balloon = nullptr) {
  NOTIFYICONDATAW nd{};
  nd.cbSize = sizeof nd;
  nd.hWnd = hwndMain.load();
  nd.uID = 1;
  nd.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
  nd.uCallbackMessage = WM_APP_TRAY;
  nd.hIcon = iconSmall;
  std::wstring tip;
  {
    std::lock_guard<std::mutex> l(stMu);
    tip = L"EasySwitcher: " + wide(statusText);
  }
  if (status == Status::Running) tip += L" (port " + std::to_wstring(info.running.port) + L")";
  wcsncpy_s(nd.szTip, tip.c_str(), _TRUNCATE);
  if (balloon) {
    nd.uFlags |= NIF_INFO;
    wcsncpy_s(nd.szInfoTitle, L"EasySwitcher", _TRUNCATE);
    wcsncpy_s(nd.szInfo, balloon, _TRUNCATE);
    nd.dwInfoFlags = NIIF_USER | NIIF_LARGE_ICON;
    nd.hBalloonIcon = iconBig;
  }
  if (op == NIM_ADD) trayAdded = Shell_NotifyIconW(NIM_ADD, &nd) != FALSE;
  else if (trayAdded) Shell_NotifyIconW(op, &nd);
}

void trayRemove() {
  if (!trayAdded) return;
  NOTIFYICONDATAW nd{};
  nd.cbSize = sizeof nd;
  nd.hWnd = hwndMain.load();
  nd.uID = 1;
  Shell_NotifyIconW(NIM_DELETE, &nd);
  trayAdded = false;
}

void showWindow() {
  HWND w = hwndMain.load();
  ShowWindow(w, IsIconic(w) ? SW_RESTORE : SW_SHOW);
  SetForegroundWindow(w);
  visible = true;
}

void hideWindow() {
  if (!trayAdded) trayUpdate(NIM_ADD);
  if (!trayAdded) {  // no notification-area icon to come back through: minimise instead
    ShowWindow(hwndMain.load(), SW_MINIMIZE);
    return;
  }
  ShowWindow(hwndMain.load(), SW_HIDE);
  visible = false;
  if (!trayHintShown) {
    trayHintShown = true;
    trayUpdate(NIM_MODIFY, L"EasySwitcher is still running. Click its icon here to open it, or right-click it to quit.");
  }
}

void trayMenu() {
  HWND w = hwndMain.load();
  HMENU m = CreatePopupMenu();
  const bool running = status == Status::Running;
  AppendMenuW(m, MF_STRING, ID_MENU_SHOW, L"Show EasySwitcher");
  AppendMenuW(m, MF_STRING | (running ? 0 : MF_GRAYED), ID_MENU_OPEN, L"Open control page");
  AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(m, MF_STRING | (stopping ? MF_GRAYED : 0), ID_MENU_RESTART, L"Restart switcher");
  AppendMenuW(m, MF_STRING | (stopping ? MF_GRAYED : 0), ID_MENU_QUIT, L"Quit");
  SetMenuDefaultItem(m, ID_MENU_SHOW, FALSE);
  POINT p;
  GetCursorPos(&p);
  SetForegroundWindow(w);  // so the menu closes when clicking elsewhere
  const UINT flags = TPM_RIGHTBUTTON | (GetSystemMetrics(SM_MENUDROPALIGNMENT) ? TPM_RIGHTALIGN : TPM_LEFTALIGN);
  TrackPopupMenu(m, flags, p.x, p.y, 0, w, nullptr);
  PostMessageW(w, WM_NULL, 0, 0);
  DestroyMenu(m);
}

bool confirm(const wchar_t* text) {
  if (!visible) showWindow();
  return MessageBoxW(hwndMain.load(), text, L"EasySwitcher", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES;
}

void confirmQuit() {
  if (stopping) return;
  if (confirm(L"Quit EasySwitcher?\n\nAll outputs, streams and recordings stop, and the control page stops working."))
    askStop(false);
}

void confirmRestart() {
  if (stopping) return;
  if (confirm(L"Restart the switcher?\n\nOutputs, streams and recordings stop for a few seconds.")) askStop(true);
}

// ---------------------------------------------------------------------------------------------------------------
// Updates from the program

void showStatus() {
  std::wstring t, d;
  Status s;
  {
    std::lock_guard<std::mutex> l(stMu);
    s = status;
    t = wide(statusText);
    d = wide(statusDetail);
  }
  setText(ID_STATUS, L"●  " + t);
  setText(ID_DETAIL, d);
  InvalidateRect(item(ID_STATUS), nullptr, TRUE);
  const bool up = s == Status::Running;
  for (int id : {ID_OPEN, ID_MULTIVIEW, ID_COPY}) EnableWindow(item(id), up);
  if (s == Status::Stopping) {
    stopping = true;
    EnableWindow(item(ID_RESTART), FALSE);
    EnableWindow(item(ID_QUIT), FALSE);
  }
  trayUpdate(NIM_MODIFY);
  if (s == Status::Problem && !visible) showWindow();
}

void appendLog() {
  logPosted = false;
  std::wstring add;
  {
    std::lock_guard<std::mutex> l(logMu);
    for (auto& line : logPending) add += wide(line) + L"\r\n";
    logPending.clear();
  }
  if (add.empty()) return;
  HWND e = item(ID_LOG);
  int len = GetWindowTextLengthW(e);
  if (len > 400000) {  // keep the box small: drop the oldest lines
    SendMessageW(e, EM_SETSEL, 0, SendMessageW(e, EM_LINEINDEX, SendMessageW(e, EM_LINEFROMCHAR, 150000, 0) + 1, 0));
    SendMessageW(e, EM_REPLACESEL, FALSE, (LPARAM)L"");
    len = GetWindowTextLengthW(e);
  }
  SendMessageW(e, EM_SETSEL, len, len);
  SendMessageW(e, EM_REPLACESEL, FALSE, (LPARAM)add.c_str());
  SendMessageW(e, EM_SCROLLCARET, 0, 0);
}

// ---------------------------------------------------------------------------------------------------------------

LRESULT CALLBACK wndProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == wmTaskbarCreated && wmTaskbarCreated) {  // Explorer restarted: the icon has to be added again
    trayAdded = false;
    trayUpdate(NIM_ADD);
    return 0;
  }
  switch (msg) {
    case WM_CREATE: {
      hwndMain = w;
      dpi = GetDpiForWindow(w);
      makeFonts();
      createControls(w);
      applyFonts(w);
      fillSettings();
      {
        std::lock_guard<std::mutex> l(logMu);
        logPending.assign(logLines.begin(), logLines.end());
      }
      appendLog();
      showStatus();
      return 0;
    }
    case WM_SIZE:
      if (wp != SIZE_MINIMIZED) layout(w);
      return 0;
    case WM_GETMINMAXINFO: {
      auto* mm = reinterpret_cast<MINMAXINFO*>(lp);
      mm->ptMinTrackSize = {S(600), S(640)};
      return 0;
    }
    case WM_DPICHANGED: {
      dpi = HIWORD(wp);
      makeFonts();
      applyFonts(w);
      const RECT* r = reinterpret_cast<const RECT*>(lp);
      SetWindowPos(w, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
      layout(w);
      return 0;
    }
    case WM_CTLCOLORSTATIC: {
      HDC dc = reinterpret_cast<HDC>(wp);
      SetBkMode(dc, TRANSPARENT);
      const int id = GetDlgCtrlID(reinterpret_cast<HWND>(lp));
      if (id == ID_STATUS) {
        const Status s = status;
        SetTextColor(dc, s == Status::Running ? RGB(0x2E, 0x7D, 0x32) : s == Status::Problem ? RGB(0xC6, 0x28, 0x28)
                                                                                            : RGB(0xB2, 0x6A, 0x00));
      } else if (id == ID_PORT_NOTE || id == ID_PREROLL_NOTE || id == ID_FFMPEG_NOTE || id == ID_SAVE_NOTE) {
        SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
      } else if (id == ID_LOG) {
        return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
      }
      return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
    }
    case WM_COMMAND: {
      const int id = LOWORD(wp), code = HIWORD(wp);
      if (!loading && ((code == EN_CHANGE && (id == ID_PORT || id == ID_FFMPEG)) ||
                       (code == BN_CLICKED && (id == ID_REMOTE || id == ID_OPENBROWSER || id == ID_AUTOSTART)) ||
                       (code == CBN_SELCHANGE && id == ID_PREROLL))) {
        setDirty(true);
        return 0;
      }
      switch (id) {
        case ID_OPEN: case ID_MENU_OPEN: openUrl(localUrl()); break;
        case ID_MULTIVIEW: openUrl(localUrl("multiview.html")); break;
        case ID_COPY: copyAddress(); break;
        case ID_FFMPEG_BROWSE: browseFfmpeg(); break;
        case ID_DATA_OPEN: ShellExecuteW(nullptr, L"open", info.dataDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL); break;
        case ID_LOG_OPEN: {
          const fs::path f = info.dataDir / "switcher.log";
          ShellExecuteW(nullptr, L"open", f.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
          break;
        }
        case ID_SAVE: saveSettings(); break;
        case ID_RESTART: case ID_MENU_RESTART: confirmRestart(); break;
        case ID_QUIT: case ID_MENU_QUIT: confirmQuit(); break;
        case ID_MENU_SHOW: showWindow(); break;
      }
      return 0;
    }
    case WM_APP_TRAY:
      switch (LOWORD(lp)) {
        case WM_LBUTTONUP: case WM_LBUTTONDBLCLK: showWindow(); break;
        case WM_RBUTTONUP: case WM_CONTEXTMENU: trayMenu(); break;
      }
      return 0;
    case WM_TIMER:
      if (wp == ID_TIMER_TRAY) {  // signed in just now: the taskbar may not have been ready
        if (!trayAdded) trayUpdate(NIM_ADD);
        if (trayAdded || ++trayRetries > 30) {
          KillTimer(w, ID_TIMER_TRAY);
          if (!trayAdded && !visible) showWindow();  // never leave the program with no way to reach it
        }
      }
      return 0;
    case WM_APP_LOG: appendLog(); return 0;
    case WM_APP_STATUS: showStatus(); return 0;
    case WM_APP_SHOW:
      showWindow();
      if (wp && status == Status::Running) openUrl(localUrl());
      return 0;
    case WM_CLOSE:
      hideWindow();  // the switcher keeps running; Quit stops it
      return 0;
    case WM_QUERYENDSESSION:
      return TRUE;
    case WM_ENDSESSION:
      if (wp) {  // Windows is signing out or shutting down: stop the switcher properly first
        if (!stopping && info.requestStop) {
          stopping = true;
          info.requestStop(false);
        }
        WaitForSingleObject(doneEvent, 15000);
      }
      return 0;
    case WM_APP_QUIT:
      DestroyWindow(w);
      return 0;
    case WM_DESTROY:
      trayRemove();
      hwndMain = nullptr;
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(w, msg, wp, lp);
}

void uiMain(std::promise<void>* ready) {
  SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  INITCOMMONCONTROLSEX icc{sizeof icc, ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES};
  InitCommonControlsEx(&icc);
  const HINSTANCE hi = GetModuleHandleW(nullptr);
  const UINT sysDpi = GetDpiForSystem();
  iconBig = makeIcon(MulDiv(32, sysDpi, 96));
  iconSmall = makeIcon(MulDiv(16, sysDpi, 96));
  wmTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

  WNDCLASSEXW wc{sizeof wc};
  wc.lpfnWndProc = wndProc;
  wc.hInstance = hi;
  wc.hIcon = iconBig;
  wc.hIconSm = iconSmall;
  wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));  // IDC_ARROW
  wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
  wc.lpszClassName = info.windowClass.c_str();
  RegisterClassExW(&wc);

  // Size for 640 x 760 at the DPI of the main screen; WM_DPICHANGED adjusts it if it opens elsewhere.
  RECT r{0, 0, MulDiv(640, sysDpi, 96), MulDiv(760, sysDpi, 96)};
  const DWORD style = WS_OVERLAPPEDWINDOW;
  AdjustWindowRectExForDpi(&r, style, FALSE, WS_EX_CONTROLPARENT, sysDpi);
  HWND w = CreateWindowExW(WS_EX_CONTROLPARENT, info.windowClass.c_str(), L"EasySwitcher", style, CW_USEDEFAULT,
                           CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, nullptr, nullptr, hi, nullptr);
  ready->set_value();
  if (!w) return;
  trayUpdate(NIM_ADD);
  if (info.startHidden) {
    visible = false;
    if (!trayAdded) SetTimer(w, ID_TIMER_TRAY, 2000, nullptr);
  } else {
    ShowWindow(w, SW_SHOWNORMAL);
    visible = true;
  }
  MSG m;
  while (GetMessageW(&m, nullptr, 0, 0) > 0) {
    HWND top = hwndMain.load();
    if (top && IsDialogMessageW(top, &m)) continue;
    TranslateMessage(&m);
    DispatchMessageW(&m);
  }
  for (HFONT f : {fontUi, fontBold, fontMono})
    if (f) DeleteObject(f);
  DestroyIcon(iconBig);
  DestroyIcon(iconSmall);
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------

void captureOutput() {
  HANDLE rd = nullptr, wr = nullptr;
  if (!CreatePipe(&rd, &wr, nullptr, 0)) return;
  const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(wr), _O_WRONLY | _O_BINARY);
  if (fd < 0) return;
  // A windowed program's stdout and stderr are not connected to anything: give them a file first, then point that
  // file at the pipe, so printf and the like reach the log.
  FILE* f = nullptr;
  freopen_s(&f, "NUL", "w", stdout);
  freopen_s(&f, "NUL", "w", stderr);
  _dup2(fd, _fileno(stdout));
  _dup2(fd, _fileno(stderr));
  _close(fd);
  setvbuf(stdout, nullptr, _IONBF, 0);
  setvbuf(stderr, nullptr, _IONBF, 0);
  for (FILE* s : {stdout, stderr}) {
    const HANDLE h = reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(s)));
    SetHandleInformation(h, HANDLE_FLAG_INHERIT, 0);  // ffmpeg and the browser do not need it
  }
  SetStdHandle(STD_OUTPUT_HANDLE, reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(stdout))));
  SetStdHandle(STD_ERROR_HANDLE, reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(stderr))));
  std::thread(readLog, rd).detach();
}

void setLogFile(const fs::path& file) {
  std::error_code ec;
  fs::path old = file;
  old.replace_extension(L".old.log");
  if (fs::exists(file, ec)) fs::rename(file, old, ec);
  std::lock_guard<std::mutex> l(logMu);
  logFile.open(file, std::ios::binary | std::ios::trunc);
  if (!logFile) return;
  for (auto& line : logLines) logFile << line << "\r\n";
  logFile.flush();
}

void start(Info i) {
  info = std::move(i);
  migrateAutostart();
  doneEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  std::promise<void> ready;
  auto done = ready.get_future();
  uiThread = std::thread(uiMain, &ready);
  done.wait();
}

void setStatus(Status s, const std::string& text, const std::string& detail) {
  {
    std::lock_guard<std::mutex> l(stMu);
    status = s;
    statusText = text;
    statusDetail = detail;
  }
  if (HWND h = hwndMain.load()) PostMessageW(h, WM_APP_STATUS, 0, 0);
}

void setAddress(const std::string& url) {
  std::lock_guard<std::mutex> l(stMu);
  address = url;
}

void fatal(const std::string& text) {
  std::fprintf(stderr, "%s\n", text.c_str());
  setStatus(Status::Problem, "Stopped", text);
  MessageBoxW(nullptr, wide(text).c_str(), L"EasySwitcher", MB_OK | MB_ICONERROR | MB_SETFOREGROUND | MB_TOPMOST);
}

void openControlPage() { openUrl(localUrl()); }

bool windowVisible() { return visible; }

void shutdown() {
  if (doneEvent) SetEvent(doneEvent);
  if (HWND h = hwndMain.load()) PostMessageW(h, WM_APP_QUIT, 0, 0);
  if (uiThread.joinable()) uiThread.join();
}

bool signalRunningCopy(const std::wstring& windowClass, bool open) {
  for (int i = 0; i < 50; i++) {  // it may still be starting up
    if (HWND h = FindWindowW(windowClass.c_str(), nullptr)) {
      DWORD pid = 0;
      GetWindowThreadProcessId(h, &pid);
      AllowSetForegroundWindow(pid);
      PostMessageW(h, WM_APP_SHOW, open ? 1 : 0, 0);
      return true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  return false;
}

}  // namespace hostui
