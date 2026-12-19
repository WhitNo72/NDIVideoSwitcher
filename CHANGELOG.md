# Changelog

All notable changes to EasySwitcher are recorded here. The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/) and the project uses [semantic versioning](https://semver.org/).

EasySwitcher was called **Mini Switcher** before 2.0.0, and the entries below 2.0.0 use that name. Those releases were also renumbered when the name changed, so that the numbers follow semantic versioning:

| Now | Published as |
|---|---|
| 1.8.1 | 3.4.1 |
| 1.8.0 | 3.4.0 |
| 1.7.1 | 3.3.1 |
| 1.7.0 | 3.3.0 |
| 1.6.0 | 3.2.0 |
| 1.5.0 | 3.1.0 |
| 1.4.0 | 3.0.1 |
| 1.3.0 | 2.1.0 |
| 1.2.0 | 2.0.1 |
| 1.1.0 | 2.0.0 |
| 1.0.0 | 1.0.0 |

## [2.1.2] - 2026-12-19

### Fixed

- **Recordings and streams have sound again.** With the `ffmpeg.exe` that comes with EasySwitcher, recordings and RTMP and SRT streams carried silence instead of the mix's sound. Sound and picture now share one timeline and stay in step from the first moment.
- **Stopping a recording takes a moment, and the file is complete.** It took about 20 seconds, and the end was cut off.
- When the encoder cannot keep up, a recording or stream repeats a picture; the sound stays whole.

## [2.1.1] - 2026-12-19

### Changed

- **Less delay and less work for the graphics card.** EasyAVoIP inputs stay on the graphics card on their way into a mix, instead of going through main memory, and a mix is drawn only while something uses it: an NDI receiver, an EasyAVoIP receiver, a stream or recording, a DeckLink card, a screen or a preview. Sound and transitions run on regardless. On a laptop with four mixes this halved the work of the graphics card.
- A mix sends NDI pictures only while an NDI receiver is connected. Receivers get the first one at once, as before.

### Fixed

- EasyAVoIP outputs are sharp: pictures were blended slightly with their neighbours before encoding. Very detailed pictures no longer stop the Intel QuickSync encoder at lower bitrates. Both come with EasyAVOIP 0.1.5, which this version is built with.

## [2.1.0] - 2026-12-18

### Added

- **EasyAVoIP inputs**: any input can show an EasyAVoIP source from the network, with its sound and, if it has one, its alpha for keying. The graphics card decodes it, with no buffering. Also `POST /api/input/{n}/avoip`. Built with EasyAVOIP 0.1.3; decoders, encoders and controllers on the network should be 0.1.2 or newer.
- **EasyAVoIP outputs**: every mix is offered as an EasyAVoIP source (H.265 with the mix's sound) for decoders and other switchers, encoded by the graphics card straight from the mix, and only while something is receiving it. On by default; switch it off, set its bitrate or use multicast in the new **EasyAVoIP** panel on the Outputs tab. Also `POST /api/mix/{m}/avoip`.
- **Patching** tab: the EasyAVoIP controller, built in. Patches any EasyAVoIP source on the network to any decoder or switcher input. Also `/api/avoip/...`.
- The packages include FFmpeg's libraries for this (about 125 MB before compression). `package.ps1` needs the EasyAVOIP repository next to this one (`-EasyAvoip` to take it from elsewhere, `-EasyAvoip ''` to leave it out).

### Fixed

- **No more repeating sound when a source disappears.** The last fraction of a second of any input (NDI, EasyAVoIP, a stream, a camera, an external audio input) was played over and over until the source came back. It now goes silent, and the underrun counter counts each dropout once.

## [2.0.0] - 2026-12-13

### Changed

- **Mini Switcher is now EasySwitcher**: the program's window, web page, installer, shortcuts, firewall rule and Companion module have the new name. The program file is still `switcher.exe`, and the REST API is unchanged.
- Settings move from `%APPDATA%\MiniSwitcher` to `%APPDATA%\EasySwitcher` at the first start, and the start-at-sign-in entry is renamed. Setup updates an existing Mini Switcher in place and replaces its shortcuts and firewall rule.
- The default NDI output name is `EASYSWITCHER` (was `MINIS`). A name saved in existing settings is kept.
- Recordings go to `Videos\EasySwitcher` when no folder is set (was `Videos\Mini Switcher`). Existing recordings are not moved.
- The Companion module's id is `easyswitcher` (was `minis-switcher`, which is declared as its former id).
- The portable package has its version in the file name.

### Fixed

- **DeckLink output is back in the release packages.** It was left out of the packages of 1.7.0 to 1.8.1 by mistake. `package.ps1` now includes it by default.

## [1.8.1] - 2026-12-07

### Changed

- **AES67 timing, steadier and lower latency.** The thread that follows the network's PTP clock now runs in Windows' "Pro Audio" scheduling class, like the AES67 send and receive threads already do, so the clock readings it takes from arriving packets are steadier. The AES67 sender now checks for packets to send every 0.5 ms instead of every 1 ms, so each 1 ms packet leaves within about 0.5 ms of its last sample rather than up to 1 ms late.

## [1.8.0] - 2026-12-07

### Added

- **Sound to Dante (AES67)** on the Outputs tab: each mix's sound can be sent as an AES67 stream (stereo L24, 48 kHz, 1 ms packets, multicast, announced with SAP), which Dante devices in AES67 mode can subscribe to in Dante Controller. The RTP timestamps follow the network's PTPv2 clock (domain 0), which Dante devices in AES67 mode provide. Without a steady PTP clock it still sends, timed by the PC, and says that Dante will not play it. Default address `239.69.200.<mix>` port `5004`; name defaults to the NDI name. Saved, and started again at start-up while on. Also `POST /api/mix/{m}/aes67`.

### Changed

- The switcher's own AES67 streams are left out of the AES67 input list.

## [1.7.1] - 2026-12-07

### Added

- **Announcements (SAP)** in the External audio inputs panel: the address and port where AES67 stream announcements are listened for, `239.255.255.255` port `9875` by default (what Dante uses). For AES67 gear that announces elsewhere, such as `224.2.127.254`. It applies at once and is saved with the network settings. **Default** puts it back. Also `sapAddress` / `sapPort` in `POST /api/network`.

## [1.7.0] - 2026-12-07

### Added

- **Mini Switcher window** in place of the console window, with an icon in the notification area. It shows whether the switcher is running and the control page's address, with **Open control page**, **Open multiview** and **Copy address**, and the log (also written to `switcher.log`, the previous run's kept as `switcher.old.log`). Closing the window keeps the switcher running in the notification area; **Quit** and **Restart switcher** are in the window and the icon's menu.
- **Settings** in the window, saved in `app.json`: web page port, control from other devices on/off (off = this PC only), open the control page at start, start when signing in to Windows, DeckLink pre-roll and ffmpeg.exe. The window offers to restart when a change needs it. Command-line options still override them.
- `--tray` (start with only the notification-area icon) and `--open` (open the control page, also in a copy already running).

### Changed

- One copy runs per settings folder: starting Mini Switcher again brings the running copy's window forward.
- A port already used by another program is now reported in the window, and the outputs keep running. Before, the switcher could share the port with the other program without saying so.
- The control page's address shown for other devices prefers the adapter with a default gateway, rather than a virtual or unconnected one.
- The Start menu's **Mini Switcher controls (web)** follows the port set in the window and starts Mini Switcher if needed. Setup asks for Mini Switcher to be closed before updating it, and uninstalling removes the sign-in entry.

## [1.6.0] - 2026-12-07

### Added

- **Screens on this PC** (Outputs tab): any screen plugged into the PC's graphics card (HDMI, DisplayPort, DVI, or a laptop's own screen) can show a mix or the multiview.
  - **Mix N**: the mix full screen, drawn by the graphics card at the screen's own refresh rate, letterboxed if the shapes differ. No window frame or mouse pointer, and it does not take the keyboard focus.
  - **Multiview**: the multiview full screen in Edge or Chrome, opened and closed by the switcher. The browser closes with the switcher, even if the switcher is ended abruptly.
  - Choices are saved per screen (by the monitor's device path), come back at the next start, and come back when an unplugged screen is plugged in again.
  - **Identify screens** shows each screen's number on it. Closing an output on the screen (Alt+F4) sets that screen to nothing. The main screen asks for confirmation. A tip appears when the screen's refresh rate does not suit the mix's frame rate.
  - Screens are kept awake while they show something.
  - **Sound on the screen**: a screen showing a mix can play the mix's sound on its own HDMI / DisplayPort sound, or on any other playback device. The screen's own sound is chosen automatically when Windows names it after the screen. Small clock differences are absorbed by playing up to 0.5 % faster or slower, so the sound never drifts or clicks. It reconnects when the screen comes back.
  - API: `POST /api/display` (`show`, `sound`), `POST /api/display/identify`; `displays` in `GET /api/state`.

### Changed

- The multiview no longer needs `launch-multiview.bat` on the switcher PC: choose **Multiview** for a screen instead. The batch file is still there for other PCs.

## [1.5.0] - 2026-12-07

### Changed

- **Lower third tab redesigned** to be easier to use:
  - **What to show** is one choice: name and title, picture (PNG) or video input. Only the settings for that choice are shown.
  - Settings are grouped in numbered steps; the colours are folded away under **Colours**, with **Default colours** to reset them.
  - Changes are marked as not applied until **Apply changes** (or Enter). **Undo changes** returns to what is on air.
  - **On air** buttons for each mix, which light up while the lower third is shown and apply any pending changes first.
  - A **preview** of the strap, PNG or input at its size and position, including changes not yet applied.
  - **Recent** names: names that have been applied are listed for one-click reuse (kept in the browser).
  - PNG upload is a button next to the picture list, and reports a failed upload.

### Added

- `GET /api/graphic?name=file.png` returns an uploaded PNG graphic (used by the preview).
- README: how to build and package the Companion module from source (`npm run package`) and import it into Companion.

## [1.4.0] - 2026-12-07

### Added

- **Network adapter for AES67** (Inputs → External audio inputs): receive only on the Dante network's adapter, separately from the NDI adapter. Applies at once. API: `"aes67Adapter"` in `POST /api/network`.
- **Adjustable number of inputs and mixes**: up to 32 inputs and 8 mixes, still 8 and 2 by default.
  - Set on the Outputs tab (**Inputs and mixes**), in `switcher.json` (`"layout"`), or for one run with `--inputs` / `--mixes`. A change takes effect at the next start, and **Restart now** applies it straight away.
  - The web page, the multiview (which arranges its tiles to fit) and the Companion module follow the numbers by themselves.
  - Settings of inputs and mixes that are taken away are kept, and come back when they are added again.
  - API: `POST /api/layout`; `layout` in `GET /api/state`.
- Release packages include `ffmpeg.exe` and are built with the Spout input.

## [1.3.0] - 2026-12-07

### Added

- **AES67 audio input**: the external audio strips can receive AES67 streams straight from the network, so a Dante desk with AES67 turned on needs no Dante Virtual Soundcard.
  - Streams are found from their SAP announcements and listed with the sound devices as `AES67: <name>`. L16 and L24 audio, any rate, up to 64 channels.
  - Received on every network adapter. Lost packets are filled with silence to keep the timing. Clock drift is absorbed by the input buffer, so the PTP clock is not needed.
  - A strip reconnects by itself, and follows a stream by name if the sender restarts at a new address.

## [1.2.0] - 2026-12-05

### Added

- **Network adapter selection** (Inputs → Network adapter):
  - NDI can be limited to one network adapter, chosen from a list of connected adapters. It is applied through NDI's own settings file, keeping the PC's NDI Access Manager settings.
  - The adapter is stored by its Windows id, so it survives an address change. If it is missing at startup, NDI falls back to every adapter, with a warning.
  - **Only on this adapter**: web control (web page, REST API, Companion) and listening RTMP / SRT stream inputs can be limited to the chosen adapter. Requests from the PC itself are always accepted.
  - A **Restart now** button restarts the program with the same command line, to apply an adapter change.
  - API: `POST /api/network`, `POST /api/restart`; `network` in `GET /api/state`.

## [1.1.0] - 2026-12-05

### Added

- **Recording**: each mix can be recorded to a file (mp4, mov or mkv) with its own folder, encoder (x264, NVENC, Quick Sync, AMF) and video and audio bitrates. Files are written in fragments, so they stay playable if the PC loses power. Each mix on the Switcher tab has a REC button that shows the running time. API: `POST /api/mix/{m}/record`.
- **NDI output on/off per mix**: a mix that is only needed on DeckLink, in a stream or in a recording no longer has to be sent over NDI. Switching takes effect at once without restarting the mix. API: `"ndi"` in `POST /api/output`.
- **RTMP / SRT streaming out**: each mix can be streamed to YouTube, Facebook, Twitch or any RTMP / SRT server. It has its own encoder, bitrate, output height, keyframe interval and audio bitrate, and the stream key is stored and never shown again. API: `POST /api/mix/{m}/stream`.
- **RTMP / SRT stream inputs**: any input slot can listen for an encoder (OBS, a phone, a hardware encoder) or pull from a server, with or without its sound. API: `POST /api/input/{slot}/rtmp`.
- **Spout inputs** for video from other programs on the same PC, such as Resolume, TouchDesigner or OBS with the Spout plugin. Alpha and flip are options. This needs a build with `-DSPOUT_SDK_DIR`. API: `POST /api/input/{slot}/spout`.
- **USB camera and capture device inputs** (webcams, HDMI-to-USB dongles, Cam Link):
  - Format can be chosen or left automatic.
  - Optional sound device.
  - Live mirror (left-right flip).
  - Reconnects automatically after being unplugged.
  - API: `POST /api/input/{slot}/usb`.
- **External audio inputs**: four EXT strips that take sound from any Windows recording device, such as Dante Virtual Soundcard (WDM), a desk's USB audio, an audio interface or line-in.
  - Each strip has channel or pair select, fader, balance, mute, delay and per-mix routes.
  - "afv follows" ties a strip to a video input.
  - API: `POST /api/ext/{n}`.
- **Manual NDI discovery**: extra IP addresses and NDI groups, for devices on other subnets or networks that block automatic discovery. API: `POST /api/discovery`.
- `--ffmpeg PATH` command-line option, for when ffmpeg.exe is not next to the program.
- `--decklink-preroll N` command-line option (2 to 6 frames) to trade DeckLink output delay against safety.
- Companion module:
  - Actions for recording, NDI output, streaming out, RTMP / SRT inputs, USB camera inputs and mirror, and EXT audio mute, fader and route.
  - Matching feedbacks, variables and presets.

### Changed

- The web interface is organised into tabs, one per job:
  - **Switcher**
  - **Audio**
  - **Inputs**: every source type, scaling, EXT audio devices and NDI discovery.
  - **Outputs**: format, DeckLink card and NDI output per mix, streaming and recording.
  - **Lower third**
- The selected tab is kept in the address (for example `#output`), so it survives a reload and can be bookmarked.
- Each input card has a single **Source** menu (none, NDI, USB camera, stream, Spout). Starting one source type takes the input over from another.
- Lower latency and less processor time:
  - The mix and NDI receive threads run under Windows multimedia scheduling (MMCSS).
  - The process opts out of Windows 11 efficiency-mode throttling.
  - Frame pacing uses a high-resolution timer instead of sleeping.
  - Frame buffers are recycled instead of allocated for every frame.
  - Tightly packed frames are copied in one pass.
- The default DeckLink preroll is 3 frames (was 4), which takes one frame off the card's output delay.
- The default audio jitter buffer is 60 ms (was 100 ms), and it can now go as low as 20 ms. A value saved in an existing settings file is kept.

### Fixed

- The NDI sender is flushed before it is destroyed, so restarting a mix no longer holds on to the last frame.

## [1.0.0] - 2026-11-29

First release.

- 8 NDI inputs with video and stereo audio, and 2 independent mixes. Each mix has Program / Preview, CUT, AUTO (mix or wipe), fade to black and its own resolution, frame rate and DeckLink card.
- GPU compositing (Direct3D 11) with fit, fill, stretch and blurred-background scaling per input.
- Lower third: built-in text strap, PNG graphics or a video input. There is also a downstream key per mix.
- Audio mixer:
  - Follow-video, always-on and off routes.
  - Channel select, lip-sync delay, per-mix limiter and drift-corrected resampling.
- Multiview, web interface, REST API and a Bitfocus Companion module.
- Windows installer built with `package.ps1`.

[2.1.2]: ../../compare/v2.1.1...v2.1.2
[2.1.1]: ../../compare/v2.1.0...v2.1.1
[2.1.0]: ../../compare/v2.0.0...v2.1.0
[2.0.0]: ../../compare/v1.8.1...v2.0.0
[1.8.1]: ../../compare/v1.8.0...v1.8.1
[1.8.0]: ../../compare/v1.7.1...v1.8.0
[1.7.1]: ../../compare/v1.7.0...v1.7.1
[1.7.0]: ../../compare/v1.6.0...v1.7.0
[1.6.0]: ../../compare/v1.5.0...v1.6.0
[1.5.0]: ../../compare/v1.4.0...v1.5.0
[1.4.0]: ../../compare/v1.3.0...v1.4.0
[1.3.0]: ../../compare/v1.2.0...v1.3.0
[1.2.0]: ../../compare/v1.1.0...v1.2.0
[1.1.0]: ../../compare/v1.0.0...v1.1.0
[1.0.0]: ../../releases/tag/v1.0.0
