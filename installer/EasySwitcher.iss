; Inno Setup 6 script for EasySwitcher.
;   iscc /DAppVersion=0.1.0 /DAppDir=..\dist\EasySwitcher EasySwitcher.iss
; AppDir is the folder made by "cmake --install" (package.ps1 does all of this for you).

#ifndef AppVersion
  #define AppVersion "0.1.0"
#endif
#ifndef AppDir
  #define AppDir "..\dist\EasySwitcher"
#endif
#define AppName "EasySwitcher"

[Setup]
; Never change the AppId: it is what makes Setup update an existing copy (Mini Switcher included).
AppId={{6E0B1A7C-3D52-4F0E-9A64-5B2C8D91E7A3}
AppName={#AppName}
AppVersion={#AppVersion}
AppPublisher=EasySwitcher
DefaultDirName={autopf}\{#AppName}
DefaultGroupName={#AppName}
OutputDir=..\dist
OutputBaseFilename=EasySwitcher-Setup-{#AppVersion}
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=admin
UninstallDisplayIcon={app}\switcher.exe
LicenseFile={#AppDir}\THIRD-PARTY.txt
DisableProgramGroupPage=yes
; EasySwitcher holds this mutex while it runs, so Setup can ask for it to be closed before updating it.
; The second name is the one used before 2.0.0, when the program was called Mini Switcher.
AppMutex=EasySwitcherRunning,MiniSwitcherRunning
; An update from Mini Switcher stays in its folder, but gets a Start menu group with the new name.
UsePreviousGroup=no

[Tasks]
Name: "desktopicon"; Description: "Create a desktop shortcut"; GroupDescription: "Shortcuts:"; Flags: unchecked
Name: "firewall"; Description: "Allow EasySwitcher through Windows Firewall (private and domain networks), so NDI and the web controls work from other PCs"; GroupDescription: "Network:"

[Files]
Source: "{#AppDir}\*"; DestDir: "{app}"; Flags: recursesubdirs createallsubdirs ignoreversion

[InstallDelete]
; Left by Mini Switcher (before 2.0.0).
Type: filesandordirs; Name: "{autoprograms}\Mini Switcher"
Type: files; Name: "{autodesktop}\Mini Switcher.lnk"
Type: filesandordirs; Name: "{app}\companion-module-minis-switcher"

[Icons]
Name: "{group}\EasySwitcher"; Filename: "{app}\switcher.exe"; WorkingDir: "{app}"
; Opens the control page on whatever port is set, starting EasySwitcher first if it is not running.
Name: "{group}\EasySwitcher controls (web)"; Filename: "{app}\switcher.exe"; Parameters: "--open"; WorkingDir: "{app}"
Name: "{group}\Multiview"; Filename: "{app}\launch-multiview.bat"; WorkingDir: "{app}"; IconFilename: "{app}\switcher.exe"; Flags: runminimized
Name: "{group}\Uninstall EasySwitcher"; Filename: "{uninstallexe}"
Name: "{autodesktop}\EasySwitcher"; Filename: "{app}\switcher.exe"; WorkingDir: "{app}"; Tasks: desktopicon

[Registry]
; "Start EasySwitcher when I sign in" is set from the program's window; take it away on uninstall.
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: none; ValueName: "EasySwitcher"; Flags: uninsdeletevalue dontcreatekey
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: none; ValueName: "Mini Switcher"; Flags: uninsdeletevalue dontcreatekey

[Run]
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall delete rule name=""Mini Switcher"""; Flags: runhidden; Tasks: firewall
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall delete rule name=""EasySwitcher"""; Flags: runhidden; Tasks: firewall
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall add rule name=""EasySwitcher"" dir=in action=allow program=""{app}\switcher.exe"" enable=yes profile=private,domain"; Flags: runhidden; Tasks: firewall; StatusMsg: "Allowing EasySwitcher through Windows Firewall..."
Filename: "{app}\switcher.exe"; Description: "Start EasySwitcher now"; Flags: nowait postinstall skipifsilent unchecked

[UninstallRun]
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall delete rule name=""EasySwitcher"""; Flags: runhidden; RunOnceId: "DeleteFirewallRule"
