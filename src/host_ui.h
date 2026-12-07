#pragma once
// The program's own window on the switcher PC: status, the address of the control page, the settings that have to
// be known before the switcher starts (web port, ...), the log, and an icon in the notification area. Replaces the
// console window: everything the program prints goes to the log in this window and to switcher.log.
#include <filesystem>
#include <functional>
#include <string>

// Settings of the program itself, kept in app.json next to switcher.json. Command-line options override them.
struct AppSettings {
  int port = 8080;           // web page and API port
  bool remote = true;        // false: the web page and API answer only on this PC (127.0.0.1)
  bool openBrowser = false;  // open the control page when the program starts
  int preroll = 3;           // DeckLink frames queued on the card, 2..6
  std::string ffmpeg;        // ffmpeg.exe; empty = the one next to the program, else the PATH

  static AppSettings load(const std::filesystem::path& file);
  bool save(const std::filesystem::path& file, std::string& err) const;
};

namespace hostui {

// Sends everything the program writes to stdout / stderr to the log. Call first thing in main().
void captureOutput();
// Also write the log to this file (the lines so far included). The previous file is kept as <name>.old.log.
void setLogFile(const std::filesystem::path& file);

enum class Status { Starting, Running, Problem, Stopping };

struct Info {
  std::wstring windowClass;            // unique per data folder: a second copy finds the first one by it
  std::filesystem::path dataDir;       // switcher.json, app.json, graphics, switcher.log
  std::filesystem::path appFile;       // app.json
  AppSettings saved;                   // as in app.json
  AppSettings running;                 // what this run uses (saved + command line)
  bool portFromCli = false, prerollFromCli = false, ffmpegFromCli = false;
  std::wstring autostartCommand;       // command line put in HKCU\...\Run for "start when I sign in"
  bool startHidden = false;            // started with --tray: only the notification-area icon
  // Asked from the window: stop the switcher (restart = start it again afterwards).
  std::function<void(bool restart)> requestStop;
};

// Opens the window (unless startHidden) and the tray icon, on a thread of their own.
void start(Info info);
void setStatus(Status s, const std::string& text, const std::string& detail = "");
// The control page's address as other devices reach it (for "Copy address"), once the web server is listening.
void setAddress(const std::string& url);
// Shows a message box over the window (blocks until it is closed). For errors that end the program.
void fatal(const std::string& text);
void openControlPage();
bool windowVisible();
// Closes the window and the tray icon. Call last, after the switcher has stopped.
void shutdown();

// Asks a copy already running for this data folder to show its window (open = also open the control page).
// Returns false if there is none.
bool signalRunningCopy(const std::wstring& windowClass, bool open);

}  // namespace hostui
