@echo off
rem Opens the EasySwitcher multiview full screen on a chosen monitor (Edge or Chrome, kiosk mode).
rem
rem MV_X / MV_Y = top-left corner of the monitor you want it on, in Windows' virtual desktop.
rem   Main monitor ................... 0 / 0
rem   Monitor to the RIGHT of a 1920-wide main monitor ..... 1920 / 0
rem   Monitor to the LEFT of the main monitor .............. -1920 / 0
rem MV_URL = address of the switcher. Use its IP address if the switcher runs on another PC, and the port shown
rem   in the EasySwitcher window if it is not 8080.
rem Add ?quality=low (slow PC) or ?quality=high, and ?meters=0 to hide the meters.
rem Close the multiview with Alt+F4.
rem On the switcher PC itself it is easier to use the web page: Outputs > Screens on this PC > Multiview.
setlocal
set MV_X=1920
set MV_Y=0
set MV_URL=http://localhost:8080/multiview.html

set "EDGE=%ProgramFiles(x86)%\Microsoft\Edge\Application\msedge.exe"
set "CHROME=%ProgramFiles%\Google\Chrome\Application\chrome.exe"
if exist "%EDGE%" goto edge
if exist "%CHROME%" goto chrome
echo Neither Microsoft Edge nor Google Chrome was found.
echo Open %MV_URL% in a browser on the target screen and press F.
pause
exit /b 1

:edge
start "" "%EDGE%" --user-data-dir="%TEMP%\easyswitcher-multiview" --window-position=%MV_X%,%MV_Y% --kiosk "%MV_URL%" --edge-kiosk-type=fullscreen --no-first-run
exit /b 0

:chrome
start "" "%CHROME%" --user-data-dir="%TEMP%\easyswitcher-multiview" --window-position=%MV_X%,%MV_Y% --kiosk "%MV_URL%" --no-first-run
exit /b 0
