; Inno Setup 6 script for Mini Switcher.
;   iscc /DAppVersion=0.1.0 /DAppDir=..\dist\MiniSwitcher MiniSwitcher.iss
; AppDir is the folder made by "cmake --install" (package.ps1 does all of this for you).

#ifndef AppVersion
  #define AppVersion "0.1.0"
#endif
#ifndef AppDir
  #define AppDir "..\dist\MiniSwitcher"
#endif
#define AppName "Mini Switcher"

[Setup]
AppId={{6E0B1A7C-3D52-4F0E-9A64-5B2C8D91E7A3}
AppName={#AppName}
AppVersion={#AppVersion}
AppPublisher=Mini Switcher
DefaultDirName={autopf}\{#AppName}
DefaultGroupName={#AppName}
OutputDir=..\dist
OutputBaseFilename=MiniSwitcher-Setup-{#AppVersion}
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=admin
UninstallDisplayIcon={app}\switcher.exe
LicenseFile={#AppDir}\THIRD-PARTY.txt
DisableProgramGroupPage=yes
; Mini Switcher holds this mutex while it runs, so Setup can ask for it to be closed before updating it.
AppMutex=MiniSwitcherRunning

[Tasks]
Name: "desktopicon"; Description: "Create a desktop shortcut"; GroupDescription: "Shortcuts:"; Flags: unchecked
Name: "firewall"; Description: "Allow Mini Switcher through Windows Firewall (private and domain networks), so NDI and the web controls work from other PCs"; GroupDescription: "Network:"

[Files]
Source: "{#AppDir}\*"; DestDir: "{app}"; Flags: recursesubdirs createallsubdirs ignoreversion

[Icons]
Name: "{group}\Mini Switcher"; Filename: "{app}\switcher.exe"; WorkingDir: "{app}"
; Opens the control page on whatever port is set, starting Mini Switcher first if it is not running.
Name: "{group}\Mini Switcher controls (web)"; Filename: "{app}\switcher.exe"; Parameters: "--open"; WorkingDir: "{app}"
Name: "{group}\Multiview"; Filename: "{app}\launch-multiview.bat"; WorkingDir: "{app}"; IconFilename: "{app}\switcher.exe"; Flags: runminimized
Name: "{group}\Uninstall Mini Switcher"; Filename: "{uninstallexe}"
Name: "{autodesktop}\Mini Switcher"; Filename: "{app}\switcher.exe"; WorkingDir: "{app}"; Tasks: desktopicon

[Registry]
; "Start Mini Switcher when I sign in" is set from the program's window; take it away on uninstall.
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: none; ValueName: "Mini Switcher"; Flags: uninsdeletevalue dontcreatekey

[Run]
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall delete rule name=""Mini Switcher"""; Flags: runhidden; Tasks: firewall
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall add rule name=""Mini Switcher"" dir=in action=allow program=""{app}\switcher.exe"" enable=yes profile=private,domain"; Flags: runhidden; Tasks: firewall; StatusMsg: "Allowing Mini Switcher through Windows Firewall..."
Filename: "{app}\switcher.exe"; Description: "Start Mini Switcher now"; Flags: nowait postinstall skipifsilent unchecked

[UninstallRun]
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall delete rule name=""Mini Switcher"""; Flags: runhidden; RunOnceId: "DeleteFirewallRule"
