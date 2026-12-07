# Mini Switcher (Windows 11)

A small NDI video switcher in the spirit of the Vizrt Vizrt Mini S.

- **8 inputs and 2 mixes by default, adjustable up to 32 inputs and 8 mixes** (see [Inputs and mixes](#inputs-and-mixes))
- Input slots, each fed by an NDI source on the network, a **USB camera or capture device**, an RTMP / SRT stream or Spout, with video **and stereo audio**
- **4 external audio inputs** from any Windows sound device (Dante Virtual Soundcard, USB desks, audio interfaces) or an **AES67** network stream (Dante desks with AES67 on, no Dante Virtual Soundcard needed), with any channel or pair, and a route that can follow a chosen camera
- **Independent mix outputs**, each with Program / Preview, CUT, AUTO (dissolve or wipe), fade-to-black, and **its own resolution, frame rate and DeckLink card**
- Each mix is published as an **NDI source** (`MINIS MIX 1`, `MINIS MIX 2`, video + audio) and can also drive a **Blackmagic DeckLink Mini Monitor** with embedded audio (mix 1 on device 0, mix 2 on device 1)
- **Lower third**: the built-in two-line text strap, your own **PNG graphics** (with transparency), or **any video input** (for example an NDI graphics feed with alpha). Each mix shows or hides it independently with a slide/fade animation
- **Downstream key (DSK)** per mix from any NDI input that carries alpha. This is how you bring in animated or HTML graphics (see below)
- **Web interface** with one tab per job: **Switcher** (monitors, buses, transitions, key), **Audio** (the mixing console), **Inputs** (what feeds each input: NDI, RTMP / SRT or Spout, plus scaling, sound-card inputs and NDI discovery), **Outputs** (format, DeckLink card and NDI output of each mix, streaming and recording) and **Lower third**
- **Bitfocus Companion module** (actions, feedbacks, variables, presets)


## Lower third

There is one lower third. Each mix shows or hides it on its own, with a slide or fade. Set it up on the **Lower third** tab in three steps:

1. **What to show**:
   - **Name and title**: the built-in two-line strap.
   - **Picture (PNG)**: your own graphic with transparency.
   - **Video input**: for example an NDI graphics feed.
2. **The content**. Only the settings for your choice are shown.
   - **Name and title**: type the name and an optional title. Names you have applied are listed under **Recent**; click one to use it again, or × to remove it. Recent names are kept in that browser. **Colours** opens the accent, background and text colours and the background opacity; **Default colours** puts them back.
   - **Picture**: choose a PNG, or press **Upload PNG…** to add one. Draw it on a 1920 × 1080 canvas with a transparent background. **Strap** slides it in at its drawn size, at the position in step 3. **Full screen** fades it in over the whole frame.
   - **Video input**: choose the input. It covers the whole frame and fades in and out. If it carries alpha (NDI BGRA, as sent by CasparCG, OBS with the DistroAV plugin, vMix and similar; marked "alpha" in the list), only the graphic shows. A source without alpha is shown solid, so it needs to be a key/fill feed. Its sound follows the lower third; set its route to `off` if you do not want it.
3. **Position** (text and PNG straps): bottom left or bottom right, and the distance from the side and from the bottom, in pixels on a 1920 × 1080 frame. Smaller and larger outputs scale with it.

Press **Apply changes**, or Enter in a text box. Until you do, the status next to the button says the changes are not applied, and **Undo changes** brings back what is on air. The **Preview** on the right shows the size and position from the settings, including changes not yet applied. It is a guide, not the live picture.

The **On air** buttons show or hide the lower third on each mix and light up amber while it is shown. If there are changes not yet applied, they are applied first. The LT button on each mix on the Switcher tab and the Companion LT button do the same. The downstream key (DSK) is a separate layer, so you can run both at once.

## Multiview

`web/multiview.html` is a full-screen multiviewer meant for a monitor or TV on the computer's HDMI output (or any other screen). It draws on a fixed 1920x1080 canvas that scales to fit the screen, and shows:

- every mix **program** (large, with transition progress, LT / FTB / KEY / MUTE badges and a level meter), and every **preview**
- all **inputs** with their labels and source names, a **tally border** (red = on program, or in a transition, green = on preview, amber = key or lower-third source), badges such as `PGM 1` or `PVW 2`, a NO SIGNAL overlay, and audio meters
- a footer with the clock, the output format, the NDI names, the DeckLink card state and a connection light

Open `http://localhost:8080/multiview.html` on that screen and press **F** (or double-click) for full screen. The mouse pointer hides itself after two seconds. To start it automatically on a chosen monitor, edit `launch-multiview.bat` (set `MV_X` to the left edge of that monitor in Windows' virtual desktop, for example `1920` for a monitor to the right of a 1920-wide main screen, or `0` for the main screen) and run it; it opens Edge or Chrome in kiosk mode. Press Alt+F4 to close it. First make sure Windows is using that HDMI output as an extended display (Win+P, Extend), not duplicate.

Add options to the address: `?quality=low|normal|high` (default `normal`; use `low` on a slow PC or `high` for a sharper picture) and `?meters=0` to hide the meters. The page asks the switcher for JPEG previews, so it works from any PC on the network (use the switcher's IP address instead of `localhost`). The switcher reuses each encoded preview for every viewer, so extra screens cost very little.

## USB cameras and capture devices

Any input can take its picture from a camera connected to this PC: a webcam, an HDMI or SDI to USB capture dongle, an Elgato Cam Link, a USB PTZ camera, or a virtual camera. On the **Inputs** tab set the input's **Source** to **USB camera / capture device**, then choose:

- **Camera**: every video capture device Windows can see.
- **Format**: **Automatic** picks the largest size up to 1920 x 1080 at the highest frame rate the camera offers there, or choose one of the camera's own formats (size, frame rate and its encoding, such as MJPG, YUY2 or NV12). MJPG is decoded for you. For the same size and rate an uncompressed format is preferred, as it needs no decoding.
- **Mirror**: flips the picture left to right, for example for a camera that faces the presenter or a confidence feed. It takes effect at once, while the camera is running too.
- **Sound** (optional): a recording device to use as this input's sound, such as the webcam's own microphone or a capture dongle's HDMI audio. When you pick a camera, a sound device with a matching name is chosen for you if there is one. Its level, routing and delay are on the input's strip on the Audio tab, like any other input. It can be changed while the camera is running.

Press **Start**. The camera takes the input over from NDI, a stream or Spout, and choosing an NDI source again stops it. A camera that is unplugged is picked up again when it comes back (on another USB port too). It starts again by itself when the program starts if it was running when you closed it.

Windows must let desktop programs use cameras: **Settings > Privacy & security > Camera > Let desktop apps access your camera** (and the microphone setting for its sound). Several programs can use one camera at the same time on Windows 10 and 11, but some capture devices allow only one.

## Input scaling

Each input has a scaling mode on its card in the **Inputs** tab, used whenever its picture is not the same shape as the output:

| Mode | What you get |
|---|---|
| Fit (letterbox) | the whole picture, with black bars where it does not fill the frame |
| Fill (crop) | the picture fills the frame and the overflow is cropped |
| Stretch | the picture is stretched to the frame and distorted |
| **Fit + blurred background** | the whole picture, sharp, with the bars filled by a blurred, slightly darkened, enlarged copy of the same picture |

The blur slider (0 to 100) next to the last mode sets how soft that background is. It suits 4:3 video and, especially, vertical phone feeds on a 16:9 output. The blur is made on the GPU from the picture's mipmaps, so it costs very little, and it is only computed when the picture really does not match the output shape (a 16:9 input in this mode just behaves like Fit). Each mix applies it at its own resolution. Scaling is a setting of the input, so it applies on every mix that shows that input.

## Inputs and mixes

The switcher has **8 inputs and 2 mixes** unless you change it, and can have up to **32 inputs** and **8 mixes**. Set the numbers on the **Outputs** tab under **Inputs and mixes** and press **Apply**. The change is saved at once and used from the next start: press **Restart now** (the outputs stop for a few seconds) or restart the program later. The web page, the multiview and the Companion module all follow the new numbers by themselves.

- **Each mix is a complete output**: its own program and preview, transitions, audio mix, NDI output, and optionally a DeckLink card, a stream and a recording. Every extra mix costs about as much processor and graphics-card time as the first one.
- **Every NDI input has to be decoded**, which is mostly processor work. 16 or 32 NDI inputs need a strong PC.
- Try a larger layout on the actual PC before relying on it in a service. The Audio tab's underrun counters and the multiview's frame rate show when the PC is struggling.
- New mixes start with no DeckLink card and with NDI on. New inputs start empty.
- The settings of inputs and mixes you take away stay in `switcher.json`. They come back if you add those inputs or mixes again.
- On the multiview, 2 mixes with up to 8 inputs keep the usual layout. Other numbers get a grid that fits everything on the 1920x1080 screen, with the programs and previews on top.
- The Switcher tab's bus rows wrap after 8 inputs, and the audio console scrolls sideways.

The numbers are stored in `switcher.json` as `"layout": {"inputs": 16, "mixes": 4}`, so they can also be set there before the program starts. `--inputs` and `--mixes` on the command line override the saved numbers for that run.

## Output settings

Each mix has its own output format. Open the **Outputs** tab to change, while the program is running: for **each mix** the resolution (720p, 1080p, 1440p, 4K UHD or a custom even size), the frame rate (23.976 to 60) the DeckLink card that drives it (or none) and whether it is sent as an NDI source, and for all of them the NDI output name. For example, Mix 1 can be 1080p29.97 on a DeckLink card for the main screen while Mix 2 is 720p25 over NDI for a stream. **Copy Mix 1 format to the other mixes** is there for the usual case of wanting them the same.

**Apply** restarts only the mixes whose settings changed (about a second each); the other mixes keep running, and inputs stay connected. Receivers pick restarted NDI sources up again by themselves. If the GPU cannot allocate a new size, that mix returns to its previous format and the reason is shown. The settings are saved in `switcher.json` and used at the next start; files saved by earlier versions (one format for both mixes) still load. The lower third is drawn at each mix's own resolution, so it stays sharp on every mix.

Command-line options (`--width`, `--height`, `--fps`, `--name`, `--decklink`) override the matching saved settings when you launch with them, so leave them off if you want the web UI to be in control. `--width`, `--height` and `--fps` set every mix to the same format; use the web UI to give them different ones.

DeckLink output supports 1280x720, 1920x1080 and 3840x2160 at standard frame rates, and what a given card can really do depends on the card (a Mini Monitor HD is HD only). For any other size the mix runs NDI-only and the card shows "not running". Each mix is clocked by its own card when it has one, so mixes with different frame rates do not interfere with each other.

**NDI output** can be turned off for a mix that is only needed on its DeckLink card, in a stream or in a recording. That saves network bandwidth and processor time. Turning it on or off takes effect at once without restarting the mix (a stream or recording carries on), and the setting is saved. The mix line on the Switcher tab shows `NDI: off` while it is off.

## Recording

Each mix can be recorded to a file on this PC from the **Recording** panel on the **Outputs** tab, or with the **REC** button on each mix on the Switcher tab (it turns red and shows the running time). The recording is exactly the picture and sound the mix sends out, at the mix's own resolution and frame rate, and a mix can record and stream at the same time.

- **Folder**: where the files go. Leave it empty to use `VideosMini Switcher`. The folder is created if needed.
- **File type**: `mp4` (plays everywhere), `mov` or `mkv`. All three are written so that the file stays playable up to the last few seconds even if the PC loses power mid-recording; mkv is the safest of them.
- **Encoder** and **bitrates**: x264 uses the processor; NVENC, Quick Sync and AMF use the graphics card. The default of 12000 kbit/s video and 192 kbit/s audio suits 1080p; use more for 4K.

Files are named after the NDI output name, the mix and the start time (for example `MINIS Mix 1 2026-12-05 18-11-54.mp4`) and are never overwritten. Recording uses ffmpeg, like streaming, so `ffmpeg.exe` must be next to `switcher.exe` (or given with `--ffmpeg`). A recording does not start by itself when the program starts. If a mix restarts because its output format changed while recording, the recording continues in a new file.

## Network adapter

On a PC with more than one network connection, for example a production network for NDI and an office or internet network, choose the one NDI uses under **Inputs → Network adapter**. All NDI traffic then goes over that adapter: the mixes sent out, the inputs received and the search for sources. **Automatic** (the default) lets NDI use every adapter.

- The adapter is remembered by its Windows id, so it keeps working if its address changes. If it is missing or unplugged when the program starts, NDI uses every adapter and the panel says so.
- NDI can only be pointed at an adapter when it starts, so a change takes effect after a restart. **Restart now** does that from the web page and takes a few seconds. Your own NDI settings from NDI Access Manager (groups, discovery servers) are kept; the switcher writes its own copy of them with the adapter added, in an `ndi` folder next to `switcher.json`.
- **Only on this adapter** also limits **web control** (the web page, the REST API and Companion) and listening **RTMP / SRT stream inputs** to that adapter. Requests from this PC itself are always accepted, so a browser or Companion on the same PC keeps working. A stream input started after the change listens only on the adapter's address, so an encoder on this PC must then send to that address rather than `localhost`. Web control changes at once; a running stream input changes when it is next started.
- Streams out to YouTube and other servers, and stream inputs that pull from a server, go out on whichever adapter Windows uses to reach that server.

## Audio mixer

Open the **Audio** tab. Every input has a channel strip, each mix has a master strip, and both have meters.

**Input strip:** fader (-inf to +10 dB), balance, mute, channel select, lip-sync delay (0-500 ms), and a route for each mix:

- `afv` (follow video): the input is heard while it is on program, crossfaded (equal power) with the preview input during a transition, and while it is the key source with the key up
- `on`: always mixed into that mix (music beds, stingers, a talkback source)
- `off`: never mixed into that mix

The input meter is pre-fader, so you can see that a source is alive even when it is muted.

**Mix strip:** master fader (up to +12 dB), mute, output delay (0-500 ms) to line audio up with the video path, a peak meter after the limiter, and a limiter indicator. Fade-to-black fades the audio too.

**Channels:** `auto` duplicates mono, uses stereo as is, and downmixes 5.1/7.1 (LFE dropped). `1` or `2` picks a single channel for both sides, and `3-4`, `5-6`, `7-8` pick a channel pair from a multichannel NDI source.

**Buffer:** the input jitter buffer (default 100 ms, adjustable). It is the latency the audio path adds on purpose so drift and bursty NDI audio never cause glitches.

### External audio inputs (sound cards, Dante, AES67)

Four **EXT** strips (purple, between the inputs and the mix masters on the Audio tab) take sound from any recording device in Windows, without a video input: **Dante Virtual Soundcard**, a mixing desk's USB audio, an audio interface or line-in. They can also receive an **AES67** stream straight from the network, such as a Dante desk with AES67 turned on, with no Dante Virtual Soundcard (see below). Set them up in the **External audio inputs** panel on the **Inputs** tab; a strip appears on the Audio tab once it has a device:

- **Device**: any active recording device. Choose `(off)` to close it. The device is remembered by its Windows id and its name, so a USB device that is plugged back in (or a reinstalled Dante Virtual Soundcard) is found again, and one that disappears or restarts is reopened by itself.
- **Channels** (the menu at the top of the strip): a pair (`Ch 1-2`, `Ch 3-4`, ...) or a single channel in mono on both sides (`Ch 5 (mono)`). The menu lists every channel the device offers, up to 64.
- **Route**: `on` (the default) and `off` work as for the inputs. `afv` follows the video input chosen under **afv follows**: the sound is heard while that input is on program, crossfaded during a transition, and while it is the key or lower-third source. For example, put the lectern radio mic on an EXT strip and make it follow the lectern camera.
- Fader, balance, mute and delay work as on the input strips. Use the delay to line the sound up with the video; sound from a desk usually arrives before the picture.

**Dante Virtual Soundcard:** in Dante Virtual Soundcard's settings choose **WDM** as the audio interface (this program uses Windows audio, not ASIO), set the channel count, and start it. Its receive channels then appear in the device list. Run the Dante network at 48 kHz (other rates work, but are resampled). In Dante Controller, route the desk's channels to the PC's Dante Virtual Soundcard receive channels, then pick those channels on the strip. If the channel count shown is lower than you set in DVS, open Windows **Sound settings > More sound settings > Recording**, select the DVS device, open **Properties > Advanced** and choose the format with the channels you need.

**AES67 (Dante without Dante Virtual Soundcard):** most Dante cards and desks (Brooklyn II / 3, Broadway, HC chips, for example a Yamaha NY64-D or a Behringer WING-DANTE card) can also send their audio as AES67, an open standard this program receives directly. Normal Dante routing keeps working at the same time.

1. In Dante Controller, open the desk's **Device View**. On the **AES67 Config** tab set **AES67 Mode** to **Enabled** and reboot the device when asked. If there is no AES67 Config tab, the device (or its firmware) does not support AES67. A firmware update may add it.
2. Still in Device View, create a **multicast transmit flow**, tick **AES67 flow**, and pick the channels to send (up to 8 per flow). Run the Dante network at 48 kHz.
3. In Mini Switcher, choose the stream on an EXT strip. AES67 streams are listed after the sound devices as `AES67: <name>`, with their channel count. A stream can take up to a minute to appear after the program starts, because senders announce their streams only every so often.

By default the streams are looked for and received on every network adapter. On a PC with a separate Dante network connection, choose it under **Network adapter for AES67** in the External audio inputs panel. Streams are then only received on that adapter, which also keeps them apart from same-numbered multicast on other networks. This is separate from the NDI adapter, so Dante and NDI can be on different connections. A change applies at once: AES67 strips reconnect within a second or two, and the stream list fills again as streams are announced. If the chosen adapter is unplugged, the panel says so and the strips wait until it is back. The network switches must pass multicast (with IGMP snooping on, as a Dante network normally has). If the strip keeps waiting, allow `switcher.exe` through Windows Firewall (the installer can do this for you). The program does not follow the PTP network clock. Like every input, the stream goes through the input buffer, which absorbs drift. A strip remembers the stream's address. If the desk restarts and announces the stream at a new address, the strip follows it by its name. Receiving only: the mixes are not sent back to the Dante network.

Windows has to allow desktop programs to use recording devices: **Settings > Privacy & security > Microphone > Let desktop apps access your microphone** must be on, or the strip reports that access was refused. A device held by another program in **exclusive mode** cannot be opened at the same time. Like NDI audio, external audio goes through the input buffer, so its clock may drift from the output's without clicks or dropouts.


## Build From Source

Open "x64 Native Tools Command Prompt for VS 2026" and run:

```
cmake -B build -G "Visual Studio 18 2026" -A x64 -DNDI_SDK_DIR="C:/Program Files/NDI/NDI 6 SDK" -DDECKLINK_SDK_DIR="./decklink_gen" -DSPOUT_SDK_DIR="./Spout2-master"
cmake --build build --config Release
```

`DECKLINK_SDK_DIR` is optional; without it the app builds as NDI-only. Point it at the SDK folder that contains `DeckLinkAPI.idl`; the build runs MIDL on it to create `DeckLinkAPI_h.h` and `DeckLinkAPI_i.c`, so configure and build from a "Developer PowerShell for VS" window, where `midl.exe` and `cl.exe` are on the path. The post-build step copies the NDI runtime DLL and the `web` folder next to `build\Release\switcher.exe`.

## Run

```
build\Release\switcher.exe --port 8080 --fps 29.97 --decklink 0,1
```

Open `http://localhost:8080` (or `http://<this-pc>:8080` from another device). Allow `switcher.exe` through Windows Firewall for private networks, otherwise NDI discovery and the web UI will not be reachable from other machines.

| Option | Default | Meaning |
|---|---|---|
| `--port` | 8080 | web UI / API port |
| `--inputs`, `--mixes` | saved, else 8 and 2 | number of inputs (1-32) and mixes (1-8) for this run; overrides the saved setting |
| `--width`, `--height` | 1920x1080 | output size of every mix (give each mix its own size in the web UI) |
| `--fps` | 29.97 | frame rate of every mix: 23.976, 24, 25, 29.97, 30, 50, 59.94, 60 |
| `--name` | MINIS | NDI output prefix |
| `--decklink A,B,...` | 0,1 | DeckLink device index for mix 1, 2, ..., `-1` = off (mixes 3 and up are off by default) |
| `--font`, `--font-bold` | Segoe UI | lower-third fonts |
| `--graphics` | graphics | folder for PNG lower-third graphics |
| `--config` | switcher.json | saved input assignments, scaling, gain, transitions, volume, lower third |
| `--web` | web | folder containing `index.html` |

## Package From Source

```
powershell.exe -ExecutionPolicy Bypass -File "./package.ps1" -Version 3.1.0
```

The package always includes the Spout input (compiled from `./Spout2-master`) and `ffmpeg.exe` (copied from `./ffmpeg.exe`), so streaming, recording and Spout work with nothing else to install. Use `-Spout` and `-Ffmpeg` to take them from somewhere else.


## REST API

All POST bodies are JSON; every call returns the full state. Mixes are `1..` the number of mixes (2 by default), inputs `1..` the number of inputs (8 by default), input `0` = black. `layout` in the state has the numbers in use (`inputs`, `mixes`), the saved ones (`savedInputs`, `savedMixes`) and `restartNeeded`.

| Call | Body |
|---|---|
| `GET /api/state` | |
| `POST /api/mix/{m}/preview` | `{"input":3}` |
| `POST /api/mix/{m}/program` | `{"input":3}` (hard cut) |
| `POST /api/mix/{m}/cut` and `/auto` | |
| `POST /api/mix/{m}/transition` | `{"type":"mix"\|"wipe","durationMs":1000}` |
| `POST /api/mix/{m}/ftb` and `/lt` | `{"on":true}`, `{"on":"toggle"}` or `{}` to toggle |
| `POST /api/mix/{m}/dsk` | `{"input":5}` sets the key source, `{"on":true\|false\|"toggle"}` switches it, `{}` toggles |
| `POST /api/mix/{m}/audio` | `{"volume":0..4}`, `{"mute":true\|false\|"toggle"}`, `{"delayMs":0..500}`; `{}` toggles mute |
| `POST /api/lt` | `{"line1","line2","accent","bg","text","bgAlpha","position","marginX","marginBottom","graphic":"file.png","mode":"strap"\|"fullscreen","input":0..inputs}`. `"input"` above 0 makes that video input the lower third; `"graphic":""` with `"input":0` is the text strap |
| `POST /api/input/{slot}` | `{"label","source","fit":"fit"\|"fill"\|"stretch"\|"blur","blur":0..100,"gain":0..4,"pan":-1..1,"mute":true\|false\|"toggle","chan":"auto"\|"1"\|"2"\|"3-4"\|"5-6"\|"7-8","delayMs":0..500,"route":{"1":"afv"\|"on"\|"off","2":"afv"}}` |
| `POST /api/input/{slot}/usb` | `{"action":"start"\|"stop","id","width","height","fps","mirror","audioId"}`: USB camera (`width`/`height`/`fps` 0 = automatic, `audioId` "" = no sound). Cameras and their formats are listed in the state as `usbCameras`, sound devices as `audioDevices` |
| `GET /api/meters` | audio peaks: `{"inputs":[[l,r]...],"mixes":[[l,r,limiterDb]...]}` (poll about 10 Hz) |
| `POST /api/audio` | `{"latencyMs":40..500}` input jitter buffer |
| `POST /api/mix/{m}/record` | `{"action":"start"|"stop"|"toggle","folder","format":"mp4"|"mov"|"mkv","encoder":"x264"|"nvenc"|"qsv"|"amf","bitrateKbps","audioKbps"}`. Without `action` it only saves the settings. Each mix in the state has `record` (`active`, `seconds`, `file`, `error`, ...) |
| `POST /api/output` | `{"ndiPrefix":"MINIS","mixes":[{"width":1920,"height":1080,"fps":29.97,"decklink":0,"ndi":true},{"width":1280,"height":720,"fps":25,"decklink":-1}]}`. Any subset; a `null` entry leaves that mix alone; flat `width`/`height`/`fps` apply to every mix. `"ndi":false` turns a mix's NDI output off without restarting it. Only changed mixes restart; 400 with `outputError` in the state if one fails |
| `POST /api/network` | `{"adapter":"<id from state.network.adapters>"\|"","restrict":true\|false,"aes67Adapter":"<id>"\|""}`. `""` = every adapter. The NDI adapter takes effect at the next start (`state.network.restartNeeded`); `restrict` and `aes67Adapter` at once (`state.network.aes67Ip`: `""` = every adapter, `"-"` = the chosen one is not connected) |
| `POST /api/layout` | `{"inputs":1..32,"mixes":1..8}`. Saved, and used from the next start (`state.layout.restartNeeded`) |
| `POST /api/restart` | Closes the program and starts it again with the same command line (about a second, then the outputs come back) |
| `GET /api/graphics` | list of PNG files |
| `POST /api/graphic?name=lt.png` | raw PNG bytes in the body (upload) |
| `GET /api/graphic?name=lt.png` | the PNG file (used by the web page's preview) |
| `GET /api/thumb/{pgm\|pvw\|in}/{n}?w=320&q=60` | JPEG preview, 16:9 letterboxed; `w` 64-1280 (width), `q` 20-95 (quality) |

Quick test: `curl -X POST http://localhost:8080/api/mix/1/lt` toggles the lower third on mix 1.

## Bitfocus Companion

The module is in `companion-module-minis-switcher/`. It is written for the current module API (2.x) and runs on **Companion 5.x** (tested against the 5.1.3 API documentation; Companion 4.3 or newer also accepts it).

1. Create a **developer folder**, for example `C:\companion-dev`, and copy the `companion-module-minis-switcher` folder **into it**, so you get `C:\companion-dev\companion-module-minis-switcher\companion\manifest.json`. The developer folder must contain the module folder, not be the module folder itself.
2. Open a terminal in the module folder (`C:\companion-dev\companion-module-minis-switcher`) and run `npm install` (Node.js 22 or newer). This downloads the module library into `node_modules`; the module will not start without it.
3. In the Companion **launcher window**, click the cog (Advanced Settings). Under **Developer**, press **Select** and choose your developer folder (`C:\companion-dev`), then switch **Enable Developer Modules** on. Close the window and launch the Companion GUI. Companion restarts the module by itself whenever you replace its files.
4. In **Connections**, add a connection, search for **Mini Switcher**, and enter the IP address and port of the PC running `switcher.exe` (`127.0.0.1` and `8080` if it is the same PC). The connection turns green when the switcher answers.
5. On the **Buttons** page, open the **Presets** tab and drag buttons onto the grid: Program and Preview per input, CUT, AUTO, FTB, LT, DSK, MUTE and a transition readout for each mix, plus a mute button for every input.

If the module does not appear, open the Companion log with debug switched on. The usual causes are a missing `node_modules` folder (step 2) and pointing the developer folder at the module folder itself.

**Actions:** program, preview, CUT, AUTO, transition type/duration, fade to black, lower third show/hide, lower third text, source and PNG graphic, downstream key, mix mute/volume/delay, input mute/fader/route, and output resolution/frame rate. **Feedbacks:** on program, on preview, transition running, fade to black, lower third shown, key on, mix muted, input muted, input audio route, input has signal. **Variables:** `mixN_program`, `mixN_preview`, `mixN_transition`, `mixN_duration`, `inputN_label`.

Most dropdowns can be switched to an expression in Companion 5, for example to choose the input from a local variable. Text fields for the lower third accept variables.

Companion's **Generic HTTP** module also works against the REST endpoints above.

### Build the Companion module package from source

The steps above run the module straight from its folder. To make a single package file instead, for example to install it on another Companion machine without a developer folder:

1. Install **Node.js 22.14 or newer** (the version in `package.json` under `engines`).
2. Open a terminal in `companion-module-minis-switcher` and run:

   ```
   npm install
   npm run package
   ```

   `npm install` downloads the module library and the build tools (`@companion-module/tools`). `npm run package` checks the module, bundles it with everything it needs, and writes `minis-switcher-<version>.tgz` in the same folder. The version comes from `package.json`, so change it there before building a new release. The `pkg` folder it leaves behind is the unpacked copy; both are ignored by git.
3. In Companion, open the **Modules** page, choose **Import module package**, and select the `.tgz` file. Then add or update the **Mini Switcher** connection as in step 4 above.

Rebuild and import the package again whenever `main.js` changes. Developer modules (above) are easier while you are changing the module, because Companion reloads them by itself.