# Mini Switcher (Windows 11)

A small NDI video switcher in the spirit of the Vizrt Vizrt Mini S.

- 8 NDI input slots (any NDI source on the network), video **and stereo audio**
- **2 independent mix outputs**, each with Program / Preview, CUT, AUTO (dissolve or wipe), fade-to-black, and **its own resolution, frame rate and DeckLink card**
- Each mix is published as an **NDI source** (`MINIS MIX 1`, `MINIS MIX 2`, video + audio) and can also drive a **Blackmagic DeckLink Mini Monitor** with embedded audio (mix 1 on device 0, mix 2 on device 1)
- **Lower third**: the built-in two-line text strap, your own **PNG graphics** (with transparency), or **any video input** (for example an NDI graphics feed with alpha). Each mix shows or hides it independently with a slide/fade animation
- **Downstream key (DSK)** per mix from any NDI input that carries alpha. This is how you bring in animated or HTML graphics (see below)
- **Web interface** (monitors, buses, transitions, audio, key, input assignment and scaling, lower-third editor with PNG upload)
- **Bitfocus Companion module** (actions, feedbacks, variables, presets)

## What changed from the first version

| Before | Now |
|---|---|
| CPU compositing | **Direct3D 11 on the GPU** (falls back to the Windows WARP software rasteriser if there is no GPU). 1080p60 on two mixes is realistic on an ordinary GPU |
| Nearest-neighbour stretch | **Bilinear scaling with a per-input mode: fit (letterbox), fill (crop), stretch, or fit with a blurred background** |
| No audio | **Audio follow video**: the program input's audio goes out with the mix, equal-power crossfade during transitions, fades with FTB, per-input gain, per-mix volume and mute. Sent over NDI and embedded on the DeckLink output |
| Software timer for every output | A mix with a DeckLink output **runs on the card's own frame clock**, so the NDI and card outputs share it and don't beat against a timer. Mixes without a card use a 1 ms-resolution timer |
| Text-only lower thirds | Text strap **plus PNG graphics** (upload in the web UI) and an NDI-alpha **downstream key** |

## Limits that remain

- **Not compiled or run yet.** I had no NDI, DeckLink or Windows SDK available, so expect to fix a few compile errors on first build, most likely in `decklink_out.cpp`, whose signatures vary a little between DeckLink SDK versions. The HLSL shader is compiled at start-up, so a shader error is reported in the console on first run.
- **Not genlocked.** The Mini Monitor has no reference input, so two cards free-run against each other. Each mix is locked to its own card, not to an external reference. A card with a reference input (for example DeckLink Duo/Quad or an 8K Pro) would need the reference-lock calls added.
- **HTML graphics are not rendered inside the app.** Embedding a browser engine (WebView2/CEF) is a big, separate piece of work. Instead, run any HTML graphics tool that outputs NDI **with alpha** (CasparCG, OBS with the DistroAV plugin, vMix, NDI-capable HTML templates), assign it to an input slot, pick it in the **Key** menu of a mix and press **DSK**.
- Audio is stereo (multichannel sources are downmixed or you pick a channel pair, see the audio section). The limiter is a simple peak limiter with instant attack, not a look-ahead design, so an extreme sudden overload can still sound slightly harsh. Lower the faders rather than relying on it.
- Downscaling a large source far below its size (for example 4K into a small box) can alias, because the GPU path uses bilinear sampling without mipmaps. Not an issue for 1080p or 4K to 1080p.
- The GPU readback adds about one frame of latency. NDI inputs add their own latency on top.

### Using a video input as the lower third

In the **Inputs & Lower third** tab, set **Source** to the input that carries your graphics and press **Apply**. Then use **Show / Hide on Mix 1 / Mix 2** (or the LT button on each mix, or the Companion LT button) to put it on or take it off a mix. A video input is laid over the whole frame and fades in and out. If the source carries alpha (NDI BGRA, as sent by CasparCG, OBS with the DistroAV plugin, vMix and similar), only the graphic shows; a source without alpha is shown opaque, so it needs to be a key/fill feed. Audio from that input follows the lower third (set its route to `off` if you do not want it). Set Source back to **Built-in** to return to the text strap or PNG. The downstream key (DSK) is a separate layer, so you can run both at once.

## Multiview

`web/multiview.html` is a full-screen multiviewer meant for a monitor or TV on the computer's HDMI output (or any other screen). It draws on a fixed 1920x1080 canvas that scales to fit the screen, and shows:

- both mix **programs** (large, with transition progress, LT / FTB / KEY / MUTE badges and a level meter), and both **previews**
- all **8 inputs** with their labels and source names, a **tally border** (red = on program, or in a transition, green = on preview, amber = key or lower-third source), badges such as `PGM 1` or `PVW 2`, a NO SIGNAL overlay, and audio meters
- a footer with the clock, the output format, the NDI names, the DeckLink card state and a connection light

Open `http://localhost:8080/multiview.html` on that screen and press **F** (or double-click) for full screen. The mouse pointer hides itself after two seconds. To start it automatically on a chosen monitor, edit `launch-multiview.bat` (set `MV_X` to the left edge of that monitor in Windows' virtual desktop, for example `1920` for a monitor to the right of a 1920-wide main screen, or `0` for the main screen) and run it; it opens Edge or Chrome in kiosk mode. Press Alt+F4 to close it. First make sure Windows is using that HDMI output as an extended display (Win+P, Extend), not duplicate.

Add options to the address: `?quality=low|normal|high` (default `normal`; use `low` on a slow PC or `high` for a sharper picture) and `?meters=0` to hide the meters. The page asks the switcher for JPEG previews, so it works from any PC on the network (use the switcher's IP address instead of `localhost`). The switcher reuses each encoded preview for every viewer, so extra screens cost very little.

## Input scaling

Each input has a scaling mode in the **Inputs & Lower third** tab, used whenever its picture is not the same shape as the output:

| Mode | What you get |
|---|---|
| Fit (letterbox) | the whole picture, with black bars where it does not fill the frame |
| Fill (crop) | the picture fills the frame and the overflow is cropped |
| Stretch | the picture is stretched to the frame and distorted |
| **Fit + blurred background** | the whole picture, sharp, with the bars filled by a blurred, slightly darkened, enlarged copy of the same picture |

The blur slider (0 to 100) next to the last mode sets how soft that background is. It suits 4:3 video and, especially, vertical phone feeds on a 16:9 output. The blur is made on the GPU from the picture's mipmaps, so it costs very little, and it is only computed when the picture really does not match the output shape (a 16:9 input in this mode just behaves like Fit). Each mix applies it at its own resolution. Scaling is a setting of the input, so it applies on every mix that shows that input.

## Output settings

Each mix has its own output format. Open the **Output** tab to change, while the program is running: for **each mix** the resolution (720p, 1080p, 1440p, 4K UHD or a custom even size), the frame rate (23.976 to 60) and the DeckLink card that drives it (or none), and for both the NDI output name. For example, Mix 1 can be 1080p29.97 on a DeckLink card for the main screen while Mix 2 is 720p25 over NDI for a stream. **Copy Mix 1 format to Mix 2** is there for the usual case of wanting them the same.

**Apply** restarts only the mixes whose settings changed (about a second each); the other mix keeps running, and inputs stay connected. Receivers pick restarted NDI sources up again by themselves. If the GPU cannot allocate a new size, that mix returns to its previous format and the reason is shown. The settings are saved in `switcher.json` and used at the next start; files saved by earlier versions (one format for both mixes) still load. The lower third is drawn at each mix's own resolution, so it stays sharp on both.

Command-line options (`--width`, `--height`, `--fps`, `--name`, `--decklink`) override the matching saved settings when you launch with them, so leave them off if you want the web UI to be in control. `--width`, `--height` and `--fps` set both mixes to the same format; use the web UI to give them different ones.

DeckLink output supports 1280x720, 1920x1080 and 3840x2160 at standard frame rates, and what a given card can really do depends on the card (a Mini Monitor HD is HD only). For any other size the mix runs NDI-only and the card shows "not running". Each mix is clocked by its own card when it has one, so mixes with different frame rates do not interfere with each other.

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

### What was fixed in the audio path

| Problem | Fix |
|---|---|
| Clock drift between an NDI sender and this PC caused periodic skips | A single continuous cubic resampler per input trims its speed by up to 0.4 % to hold the buffer at its target, so drift is absorbed inaudibly |
| Resampling 44.1 kHz and other rates was done chunk by chunk and could click | The same resampler converts any source rate to 48 kHz with no chunk boundaries |
| Only the first two channels were used, and 5.1 sources lost their centre channel | Proper downmix, plus per-input channel/pair select |
| Hard clipping when inputs were summed | Peak limiter on each mix with a gain-reduction indicator |
| Clicks on cuts, mutes and fader moves | Every gain change is ramped across the audio block |
| The key source's audio was never heard | Follows the key (or set its route to `on`) |
| No way to line audio up with video | Per-input and per-mix delay |
| Silent failures | Per-input underrun counters and a DeckLink underrun counter in the UI |

## What you need

| Item | Where |
|---|---|
| Windows 10/11 x64, Visual Studio 2022 (Desktop C++ workload) and CMake 3.16+ | |
| NDI SDK (v5 or v6) | https://ndi.video/for-developers/ndi-sdk/ |
| Blackmagic Desktop Video (driver) and the DeckLink SDK, only for card output. The SDK ships `DeckLinkAPI.idl`; the build runs MIDL on it for you | https://www.blackmagicdesign.com/developer/ |
| `httplib.h` (cpp-httplib) | https://github.com/yhirose/cpp-httplib, put in `third_party/` |
| `nlohmann/json.hpp` | https://github.com/nlohmann/json (single header), put in `third_party/nlohmann/` |
| `stb_truetype.h`, `stb_image.h`, `stb_image_write.h` | https://github.com/nothings/stb, put in `third_party/` |

No font download is needed: the lower third uses Segoe UI from `C:\Windows\Fonts` (override with `--font` and `--font-bold`).

## Build

Open "x64 Native Tools Command Prompt for VS 2026" and run:

```
cmake -B build -G "Visual Studio 18 2026" -A x64 -DNDI_SDK_DIR="C:/Program Files/NDI/NDI 6 SDK" -DDECKLINK_SDK_DIR="./decklink_gen"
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
| `--width`, `--height` | 1920x1080 | output size of both mixes (give each mix its own size in the web UI) |
| `--fps` | 29.97 | frame rate of both mixes: 23.976, 24, 25, 29.97, 30, 50, 59.94, 60 |
| `--name` | MINIS | NDI output prefix |
| `--decklink A,B` | 0,1 | DeckLink device index for mix 1 and 2, `-1` = off |
| `--font`, `--font-bold` | Segoe UI | lower-third fonts |
| `--graphics` | graphics | folder for PNG lower-third graphics |
| `--config` | switcher.json | saved input assignments, scaling, gain, transitions, volume, lower third |
| `--web` | web | folder containing `index.html` |

## Package

```
powershell.exe -ExecutionPolicy Bypass -File "./package.ps1"
```


## REST API

All POST bodies are JSON; every call returns the full state. Mixes are `1..2`, inputs `1..8`, input `0` = black.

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
| `POST /api/lt` | `{"line1","line2","accent","bg","text","bgAlpha","position","marginX","marginBottom","graphic":"file.png","mode":"strap"\|"fullscreen","input":0..8}` |
| `POST /api/input/{slot}` | `{"label","source","fit":"fit"\|"fill"\|"stretch"\|"blur","blur":0..100,"gain":0..4,"pan":-1..1,"mute":true\|false\|"toggle","chan":"auto"\|"1"\|"2"\|"3-4"\|"5-6"\|"7-8","delayMs":0..500,"route":{"1":"afv"\|"on"\|"off","2":"afv"}}` |
| `GET /api/meters` | audio peaks: `{"inputs":[[l,r]...],"mixes":[[l,r,limiterDb]...]}` (poll about 10 Hz) |
| `POST /api/audio` | `{"latencyMs":40..500}` input jitter buffer |
| `POST /api/output` | `{"ndiPrefix":"MINIS","mixes":[{"width":1920,"height":1080,"fps":29.97,"decklink":0},{"width":1280,"height":720,"fps":25,"decklink":-1}]}`. Any subset; a `null` entry leaves that mix alone; flat `width`/`height`/`fps` apply to both mixes. Only changed mixes restart; 400 with `outputError` in the state if one fails |
| `GET /api/graphics` | list of PNG files |
| `POST /api/graphic?name=lt.png` | raw PNG bytes in the body (upload) |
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

## Layout

```
src/gpu.*           Direct3D 11 compositor: scaling, dissolve/wipe, DSK, lower third, FTB
src/ndi_io.*        NDI finder, receiver (video + audio), sender
src/audio.h         per-input drift-correcting resampling ring, delay line, limiter, per-mix FIFO
src/decklink_out.*  DeckLink scheduled video + audio output, card-driven clock (stub without SDK)
src/lowerthird.*    text strap (stb_truetype) and PNG graphics
src/mixer.*         switcher engine: buses, transitions, audio mix, state, thumbnails, config
src/main.cpp        arguments + REST server
web/index.html      control UI
companion-module-minis-switcher/   Bitfocus Companion module
```
