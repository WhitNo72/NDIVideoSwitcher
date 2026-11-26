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

[Tasks]
Name: "desktopicon"; Description: "Create a desktop shortcut"; GroupDescription: "Shortcuts:"; Flags: unchecked
Name: "firewall"; Description: "Allow Mini Switcher through Windows Firewall (private and domain networks), so NDI and the web controls work from other PCs"; GroupDescription: "Network:"

[Files]
Source: "{#AppDir}\*"; DestDir: "{app}"; Flags: recursesubdirs createallsubdirs ignoreversion

[Icons]
Name: "{group}\Mini Switcher"; Filename: "{app}\switcher.exe"; WorkingDir: "{app}"
Name: "{group}\Mini Switcher controls (web)"; Filename: "{cmd}"; Parameters: "/c start """" http://localhost:8080"; IconFilename: "{app}\switcher.exe"; Flags: runminimized
Name: "{group}\Multiview"; Filename: "{app}\launch-multiview.bat"; WorkingDir: "{app}"; IconFilename: "{app}\switcher.exe"; Flags: runminimized
Name: "{group}\Uninstall Mini Switcher"; Filename: "{uninstallexe}"
Name: "{autodesktop}\Mini Switcher"; Filename: "{app}\switcher.exe"; WorkingDir: "{app}"; Tasks: desktopicon

[Run]
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall delete rule name=""Mini Switcher"""; Flags: runhidden; Tasks: firewall
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall add rule name=""Mini Switcher"" dir=in action=allow program=""{app}\switcher.exe"" enable=yes profile=private,domain"; Flags: runhidden; Tasks: firewall; StatusMsg: "Allowing Mini Switcher through Windows Firewall..."
Filename: "{app}\switcher.exe"; Description: "Start Mini Switcher now"; Flags: nowait postinstall skipifsilent unchecked

[UninstallRun]
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall delete rule name=""Mini Switcher"""; Flags: runhidden
