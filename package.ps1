<#
  Builds EasySwitcher in Release and packages it:

    dist\EasySwitcher\                       a complete, ready-to-run copy
    dist\EasySwitcher-portable-<version>.zip that folder, zipped
    dist\EasySwitcher-Setup-<version>.exe    the installer (only if Inno Setup 6 or 7 is installed)

  Run it from an x64 developer shell: "x64 Native Tools Command Prompt for VS" (then type powershell), or
  a PowerShell window where you ran Launch-VsDevShell.ps1 -Arch amd64 -HostArch amd64.

  Examples:
    .\package.ps1
    .\package.ps1 -DeckLink "C:/path/to/DeckLink SDK/Win/Include" -Clean

  The version number is read from companion-module-easyswitcher\package.json (-Version overrides it).

  DeckLink output is compiled in from .\decklink_gen (-DeckLink '' leaves it out), the Spout input from
  .\Spout2-master, EasyAVoIP from ..\EasyAVOIP (-EasyAvoip '' leaves it out), and .\ffmpeg.exe is shipped
  next to switcher.exe (use -Spout / -EasyAvoip / -Ffmpeg to point somewhere else).
#>
param(
  [string]$Ndi = 'C:/Program Files/NDI/NDI 6 SDK',
  [string]$DeckLink = (Join-Path $PSScriptRoot 'decklink_gen'),
  [string]$Spout = (Join-Path $PSScriptRoot 'Spout2-master'),
  [string]$EasyAvoip = (Join-Path $PSScriptRoot '..\EasyAVOIP'),
  [string]$Ffmpeg = (Join-Path $PSScriptRoot 'ffmpeg.exe'),
  [string]$Version = '',
  [string]$Build = (Join-Path $PSScriptRoot 'build-release'),
  [string]$Out = (Join-Path $PSScriptRoot 'dist'),
  [switch]$Clean
)
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot

# One version number for everything: the Companion module's package.json holds it.
if (-not $Version) { $Version = (Get-Content 'companion-module-easyswitcher\package.json' -Raw | ConvertFrom-Json).version }

if ($env:VSCMD_ARG_TGT_ARCH -ne 'x64') {
  throw 'This needs an x64 developer shell (a 64-bit build). Open "x64 Native Tools Command Prompt for VS", or run: & "C:\Program Files\Microsoft Visual Studio\18\Community\Common7\Tools\Launch-VsDevShell.ps1" -Arch amd64 -HostArch amd64'
}
function Run([string]$exe, [string[]]$a) {
  # Tools print warnings on stderr, which 'Stop' would turn into a failure: judge by the exit code instead.
  $ErrorActionPreference = 'Continue'
  & $exe @a 2>&1 | ForEach-Object { "$_" }
  if ($LASTEXITCODE -ne 0) { throw "$exe failed (exit code $LASTEXITCODE)" }
}

if (-not (Test-Path (Join-Path $Spout 'SPOUTSDK\SpoutDirectX\SpoutDX\SpoutDX.cpp'))) {
  throw "The Spout2 SDK was not found at '$Spout'. Pass -Spout with the folder that contains SPOUTSDK\."
}
if (-not (Test-Path $Ffmpeg -PathType Leaf)) {
  throw "ffmpeg.exe was not found at '$Ffmpeg'. Pass -Ffmpeg with the path to ffmpeg.exe."
}
$Spout = (Resolve-Path $Spout).Path -replace '\\', '/'
$Ffmpeg = (Resolve-Path $Ffmpeg).Path -replace '\\', '/'

if ($Clean -and (Test-Path $Build)) { Remove-Item -Recurse -Force $Build }

$cfg = @('-S', $PSScriptRoot, '-B', $Build, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release', "-DNDI_SDK_DIR=$Ndi",
         "-DSPOUT_SDK_DIR=$Spout", "-DFFMPEG_EXE=$Ffmpeg")
if ($DeckLink) {
  if (-not (Test-Path $DeckLink)) { throw "The DeckLink SDK was not found at '$DeckLink'. Pass -DeckLink with its Win\Include folder, or -DeckLink '' to build without DeckLink output." }
  $cfg += "-DDECKLINK_SDK_DIR=$((Resolve-Path $DeckLink).Path -replace '\\', '/')"
} else {
  $cfg += '-DDECKLINK_SDK_DIR='
  Write-Host 'Building without DeckLink output.' -ForegroundColor Yellow
}
if ($EasyAvoip) {
  if (-not (Test-Path (Join-Path $EasyAvoip 'lib\CMakeLists.txt'))) { throw "EasyAVOIP was not found at '$EasyAvoip'. Pass -EasyAvoip with the folder of its repository, or -EasyAvoip '' to build without EasyAVoIP." }
  $cfg += "-DEASYAVOIP_DIR=$((Resolve-Path $EasyAvoip).Path -replace '\\', '/')"
} else {
  $cfg += '-DEASYAVOIP_DIR='
  Write-Host 'Building without EasyAVoIP.' -ForegroundColor Yellow
}
Write-Host '== Configuring' -ForegroundColor Cyan
Run 'cmake' $cfg
Write-Host '== Building' -ForegroundColor Cyan
Run 'cmake' @('--build', $Build)

$app = Join-Path $Out 'EasySwitcher'
if (Test-Path $app) { Remove-Item -Recurse -Force $app }
Write-Host "== Collecting files into $app" -ForegroundColor Cyan
Run 'cmake' @('--install', $Build, '--prefix', $app)

$zip = Join-Path $Out "EasySwitcher-portable-$Version.zip"
Write-Host "== Zipping to $zip" -ForegroundColor Cyan
Compress-Archive -Path $app -DestinationPath $zip -Force

$iscc = $null
$cmd = Get-Command 'iscc.exe' -ErrorAction SilentlyContinue
if ($cmd) { $iscc = $cmd.Source }
else {
  $tries = foreach ($v in 7, 6) {
    "$env:ProgramFiles\Inno Setup $v\ISCC.exe"; "${env:ProgramFiles(x86)}\Inno Setup $v\ISCC.exe"; "$env:LOCALAPPDATA\Programs\Inno Setup $v\ISCC.exe"
  }
  foreach ($p in $tries) {
    if (Test-Path $p) { $iscc = $p; break }
  }
}
if ($iscc) {
  Write-Host '== Building the installer' -ForegroundColor Cyan
  Run $iscc @("/DAppVersion=$Version", "/DAppDir=$app", "/O$Out", (Join-Path $PSScriptRoot 'installer\EasySwitcher.iss'))
} else {
  Write-Host 'Inno Setup (6 or 7) was not found, so no installer was built (the folder and the zip are done). Get it from https://jrsoftware.org/isinfo.php' -ForegroundColor Yellow
}

Write-Host ''
Write-Host 'Done:' -ForegroundColor Green
Get-ChildItem $Out | Where-Object { $_.Name -like 'EasySwitcher*' } | ForEach-Object { Write-Host "  $($_.FullName)" }
