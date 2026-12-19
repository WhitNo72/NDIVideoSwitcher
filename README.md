# EasySwitcher

A small NDI video switcher for Windows 11, in the spirit of the Vizrt Mini S, controlled from a web page or Bitfocus Companion.

## Features

- **8 inputs and 2 mixes** by default, adjustable up to **32 inputs and 8 mixes**.
- **Inputs** from NDI, a **USB camera or capture device**, an **RTMP / SRT stream**, **EasyAVoIP** or **Spout**, each with video and stereo audio (Spout: video only).
- **Independent mixes**, each with:
  - program and preview, CUT, AUTO (dissolve or wipe) and fade to black;
  - its own resolution, frame rate and **Blackmagic DeckLink** card (with embedded audio);
  - an **NDI output** (`EASYSWITCHER MIX 1`, `EASYSWITCHER MIX 2`, ...);
  - an **EasyAVoIP output** (H.265, low delay) for Raspberry Pi decoders behind screens and for other switchers;
  - optional **streaming** (YouTube, Facebook, any RTMP / SRT server) and **recording** to a file;
  - optionally shown full screen, with its sound, on a **screen plugged into the PC's graphics card** (HDMI, DisplayPort).
- **EasyAVoIP patching** built into the web page: choose which source every decoder and switcher input on the network shows.
- **Lower third**: a name-and-title strap, your own PNG graphics, or any video input. Each mix shows or hides it on its own.
- **Downstream key** on each mix, from any input that carries alpha.
- **Audio mixer** with a strip for every input, audio-follow-video, lip-sync delay and a limiter on every mix.
- **4 external audio inputs** from any Windows sound device (Dante Virtual Soundcard, a desk's USB audio, an interface) or straight from an **AES67** network stream, such as a Dante desk with AES67 turned on.
- **Mixes sent back to Dante** as AES67 streams, timed by the Dante network's PTP clock.
- **Multiview** for a monitor or TV, started on any screen of the PC with one choice in the web page.
- **Bitfocus Companion module** with actions, feedbacks, variables and presets.

## Contents

- [Getting started](#getting-started)
- [Inputs](#inputs)
- [Number of inputs and mixes](#number-of-inputs-and-mixes)
- [Outputs](#outputs)
- [EasyAVoIP patching](#easyavoip-patching)
- [Lower third](#lower-third)
- [Downstream key](#downstream-key)
- [Audio mixer](#audio-mixer)
- [Network adapter](#network-adapter)
- [Multiview](#multiview)
- [Bitfocus Companion](#bitfocus-companion)
- [Command-line options](#command-line-options)
- [REST API](#rest-api)
- [Building from source](#building-from-source)

## Getting started

1. Run the installer, or unzip the portable package and run `switcher.exe`. Leave the installer's **Allow EasySwitcher through Windows Firewall** box ticked. Without it, NDI and the web page do not work from other PCs. With the portable package, allow `switcher.exe` on private networks when Windows asks.
2. Start **EasySwitcher**. Its window shows whether it is running and the address of the control page (see [The EasySwitcher window](#the-easyswitcher-window)).
3. Press **Open control page**, or open **EasySwitcher controls (web)** from the Start menu. From another device, use the address the window shows, such as `http://192.168.1.20:8080`.

The installer also adds a **Multiview** shortcut (see [Multiview](#multiview)). `ffmpeg.exe`, used for streaming, recording and stream inputs, is included.

Settings and uploaded graphics are saved in `switcher.json` and a `graphics` folder. They go next to `switcher.exe` if that folder can be written to, otherwise to `%APPDATA%\EasySwitcher` (as with the installer, which installs to Program Files). Settings are saved as you change them.

**Updating from Mini Switcher?** EasySwitcher is the new name of Mini Switcher. Install it over the top: settings, graphics and the start-at-sign-in choice are brought along, and NDI outputs keep the names they had.

### The EasySwitcher window

EasySwitcher runs in a small window of its own, with an icon in the notification area (by the clock). There is no console window.

- **At the top**: whether the switcher is running, the control page's address for other devices, and buttons to **Open control page**, **Open multiview** and **Copy address**.
- **Closing the window** (✕) does not stop the switcher: it keeps running in the notification area. Click the icon to bring the window back, or right-click it to open the control page, restart or quit.
- **Quit** stops the switcher, with every output, stream and recording. **Restart switcher** stops it and starts it again.
- **Log** shows what the switcher is doing. It is also written to `switcher.log` in the settings folder (the previous run's is kept as `switcher.old.log`). **Open log file** opens it.
- Starting EasySwitcher again while it is running brings its window forward instead of starting a second copy.

**Settings** in the window are for things the switcher needs before it starts. Press **Save**; the switcher offers to restart when a change needs it.

| Setting | Default | What it does |
|---|---|---|
| Web page port | 8080 | the port of the control page, the API and Companion. If another program already uses it, the window says so and the outputs keep running: choose another port and restart. Update Companion's connection and any bookmarks to the new port. |
| Allow control from other devices on the network | on | off: the control page works only on this PC (`http://localhost:<port>`), and Companion must run on this PC too |
| Open the control page when EasySwitcher starts | off | opens the control page in the default browser |
| Start EasySwitcher when I sign in to Windows | off | starts it with only the notification-area icon showing when you sign in to Windows. Takes effect at once. |
| DeckLink pre-roll | 3 frames | frames queued on each DeckLink card, 2 to 6. Fewer means less delay; more is safer on a busy PC. |
| ffmpeg.exe | empty | a different ffmpeg for streaming, recording and stream inputs. Leave it empty to use the one that comes with EasySwitcher. |

These settings are saved in `app.json` in the settings folder. **Open folder** opens it. A [command-line option](#command-line-options) for the same thing overrides the setting for that run, and the window shows it greyed out.

The web page has one tab per job:

| Tab | What it is for |
|---|---|
| **Switcher** | program and preview monitors, the buses, CUT / AUTO, transitions, FTB, LT, key, mute and REC for each mix |
| **Audio** | the mixing console |
| **Inputs** | what feeds each input, scaling, external audio inputs, network adapter and NDI discovery |
| **Outputs** | the format, DeckLink card and NDI output of each mix, EasyAVoIP, the number of inputs and mixes, streaming and recording |
| **Patching** | which EasyAVoIP source each decoder and switcher input shows |
| **Lower third** | setting up the lower third and putting it on air |

## Inputs

On the **Inputs** tab, each input has a card. Set its **Source** to one of these:

- **NDI**: a source on the network.
- **USB camera / capture device**: see below.
- **RTMP / SRT stream**: see below.
- **EasyAVoIP**: see below.
- **Spout**: see below.

Starting a camera, stream, EasyAVoIP source or Spout takes the input over from NDI. Choosing an NDI source again stops it. An input that carries alpha can be used as a [downstream key](#downstream-key) or as the [lower third](#lower-third).

**NDI discovery:** NDI normally finds sources on the same network by itself. If a device is missing from the lists, type its IP address in the **NDI discovery** panel (separate several with commas) and the switcher asks it directly. This also works across subnets. Leave **NDI groups** empty unless the device sends in a group other than "public".

### USB cameras and capture devices

Any webcam, HDMI or SDI to USB dongle, Elgato Cam Link, USB PTZ camera or virtual camera connected to this PC can feed an input:

- **Camera**: every video capture device Windows can see.
- **Format**: **Automatic** picks the largest size up to 1920 × 1080 at the highest frame rate offered there. You can also choose one of the camera's own formats (size, frame rate and encoding such as MJPG, YUY2 or NV12). MJPG is decoded for you; for the same size and rate an uncompressed format is preferred.
- **Mirror**: flips the picture left to right, for example for a confidence feed. It takes effect at once.
- **Sound** (optional): a recording device to use as the input's sound, such as the webcam's microphone or the dongle's HDMI audio. A device with a matching name is chosen for you if there is one. It can be changed while the camera runs.

Press **Start**. An unplugged camera is picked up again when it comes back, on any USB port. A camera that was running when the program closed starts again with it.

Windows must let desktop programs use cameras: **Settings > Privacy & security > Camera > Let desktop apps access your camera** (and the microphone setting, for its sound). Most cameras can be used by several programs at once, but some capture devices allow only one.

### RTMP / SRT stream inputs

- **Listen**: an encoder such as OBS or a phone app publishes to this PC at `rtmp://<this-pc>:<port>/<path>`. Each input listens on its own port (input 1 on 1935, input 2 on 1936, and so on, unless you change it). While it waits, the card shows the address to use.
- **Pull**: the switcher plays from a server: `rtmp://`, `rtmps://` or `srt://`.

Choose the picture size and frame rate the stream is converted to, and whether to use its sound. A listening input that was running when the program closed starts again with it.

### EasyAVoIP

EasyAVoIP sources on the network come from the EasyAVoIP encoder (a PC's screen, a program or Spout) and from the mixes of EasySwitchers. Choose one as the **EasyAVoIP source** on the input's card, or patch it on the [Patching](#easyavoip-patching) tab.

- **Delay**: the graphics card decodes each picture as soon as it has arrived, and nothing is buffered to smooth it. That suits a wired gigabit network; on Wi-Fi expect uneven motion.
- **Alpha**: if the source carries alpha, the input can be used as a [downstream key](#downstream-key) or as the [lower third](#lower-third). Untick **Alpha** to ignore it and save decoding.
- **Unicast or multicast**: chosen automatically from what the source offers.
- The choice is saved, and the input connects again by itself when the source or the program comes back.
- If the source disappears, the input does what is set for it under its settings on the Patching tab: keep the last picture, or black.

### Spout

Spout brings in video from another program on this PC, such as Resolume, TouchDesigner or OBS with the Spout plugin. Type or pick the **sender** name and press **Start**. Tick **use its alpha** to use it as a key, and **flip** if it arrives upside down. Spout carries picture only.

### Input scaling

Each input has a **Scaling** mode, used whenever its picture is not the same shape as the output. It applies on every mix that shows that input.

| Mode | What you get |
|---|---|
| Fit (letterbox) | the whole picture, with black bars where it does not fill the frame |
| Fill (crop) | the picture fills the frame and the overflow is cropped |
| Stretch | the picture is stretched to the frame and distorted |
| Fit + blurred background | the whole picture, with the bars filled by a blurred, darkened, enlarged copy of it |

The blur slider (0 to 100) sets how soft that background is. It suits 4:3 video and vertical phone feeds on a 16:9 output. The blur is made on the graphics card and costs very little; a 16:9 input in this mode behaves like Fit.

## Number of inputs and mixes

The switcher has **8 inputs and 2 mixes** unless you change it, and can have up to **32 inputs** and **8 mixes**. Set the numbers on the **Outputs** tab under **Inputs and mixes** and press **Apply**. The change is saved at once and used from the next start: press **Restart now** (the outputs stop for a few seconds) or restart the program later. The web page, the multiview and the Companion module follow the new numbers by themselves.

- **Each mix is a complete output**, with its own program and preview, transitions, audio mix, NDI output, and optionally a DeckLink card, a stream and a recording. Every extra mix costs about as much processor and graphics-card time as the first.
- **Every NDI input has to be decoded**, which is mostly processor work. 16 or 32 NDI inputs need a strong PC.
- **Try a larger layout on the actual PC before relying on it in a service.** The underrun counters on the Audio tab and the multiview's frame rate show when the PC is struggling.
- New mixes start with no DeckLink card and with NDI on. New inputs start empty.
- Settings of inputs and mixes you take away stay in `switcher.json`, and come back if you add them again.
- The Switcher tab's bus rows wrap after 8 inputs, and the audio console scrolls sideways.

The numbers are stored in `switcher.json` as `"layout": {"inputs": 16, "mixes": 4}`, so they can also be set there before the program starts. `--inputs` and `--mixes` on the command line override them for that run.

## Outputs

### Output format

Each mix has its own format on the **Outputs** tab, changed while the program runs:

- **Resolution**: 720p, 1080p, 1440p, 4K UHD or a custom even size.
- **Frame rate**: 23.976 to 60.
- **DeckLink card**: the card that drives it, or none. By default mix 1 uses card 0 and mix 2 card 1.
- **NDI output**: on or off.

For example, mix 1 can be 1080p29.97 on a DeckLink card for the main screen while mix 2 is 720p25 over NDI for a stream. **Copy Mix 1 format to the other mixes** covers the usual case of wanting them all the same. The **NDI output name** (default `EASYSWITCHER`) names every mix's NDI source.

**Apply** restarts only the mixes whose settings changed, for about a second each. The other mixes keep running, inputs stay connected, and receivers pick restarted NDI sources up again by themselves. If the graphics card cannot manage a new size, that mix returns to its previous format and the reason is shown.

- **DeckLink** supports 1280 × 720, 1920 × 1080 and 3840 × 2160 at standard frame rates, as far as the card allows (a Mini Monitor HD is HD only). At any other size the mix runs NDI-only and the card shows "not running". Each mix is clocked by its own card, so mixes with different frame rates do not interfere.
- **NDI output off** saves network bandwidth and processor time for a mix that is only needed on its DeckLink card, in a stream or in a recording. It takes effect at once without restarting the mix. The Switcher tab shows `NDI: off` for that mix.
- Command-line options (`--width`, `--height`, `--fps`, `--name`, `--decklink`) override the saved settings when given, so leave them off if you want the web page to be in control.

### EasyAVoIP output

Every mix is offered on the network as an **EasyAVoIP** source (H.265 video with the mix's sound), for EasyAVoIP decoders such as a Raspberry Pi behind a screen, and for other EasySwitchers. Use the [Patching](#easyavoip-patching) tab to choose where it is shown. The **EasyAVoIP** panel on the **Outputs** tab has, for each mix:

- **On or off**. Nothing is encoded while nobody is watching, so it can stay on.
- **Bitrate**: automatic from the size and frame rate, or a number of your own.
- **Multicast**: one copy on the network for any number of receivers. The network switches need IGMP snooping, otherwise the stream goes to every port.
- Who is receiving it, the encoder in use, and how long a picture takes from the mix to the network.

The graphics card encodes the picture straight from the mix (Intel Quick Sync, NVIDIA NVENC or AMD AMF). If it cannot, the processor does it (x265), which is much heavier.

**A higher mix frame rate means less delay**, because each stage waits for the next picture: at 60 fps that wait is half as long as at 29.97. As a guide, on a laptop with Intel graphics, a 720p60 source took about 15 ms to show as an input, 30 ms to reach the program of a 1080p60 mix, and 45 ms to come back in over EasyAVoIP as another input. A decoder and its screen add their own delay.

### Streaming

Each mix can be streamed to YouTube, Facebook, Twitch or any RTMP / SRT server, from the **Streaming** panel on the **Outputs** tab. Enter the server **Address** and **Stream key**, then choose:

- **Encoder**: x264 uses the processor; NVIDIA NVENC, Intel Quick Sync and AMD AMF use the graphics card and leave the processor free.
- **Video bitrate**, **stream height** (the mix's own, or smaller), **keyframe interval** and **audio bitrate**.

The stream is exactly the picture and sound of the mix. The stream key is stored in the settings on this PC and never shown again. Changing a mix's resolution restarts its stream. A stream does not start by itself when the program starts.

### Screens on this PC

Any screen plugged into the switcher PC's graphics card (HDMI, DisplayPort, DVI, or a laptop's own screen) can show a mix or the multiview, for example a confidence monitor for the preacher, a TV in the foyer, or a projector. No DeckLink card is needed. Make sure Windows uses the screen as an **extended** display (Win+P, **Extend**), not a duplicate.

The **Screens on this PC** panel on the **Outputs** tab lists every connected screen with its number, name, resolution and refresh rate. Choose what each one shows:

- **Mix 1**, **Mix 2**, ...: the mix full screen, drawn by the graphics card at the screen's own refresh rate, with black bars if the shapes differ. There is no window frame or mouse pointer, and it does not take the keyboard away from other programs.
- **Multiview**: the [multiview](#multiview) full screen in Edge or Chrome. It closes when you choose something else and when the switcher closes.
- **Nothing**.

**Identify screens** shows each screen's number on it for a few seconds.

- Choices are saved. They come back when the program starts, and when an unplugged screen is plugged in again. An unplugged screen stays in the list until you set it to Nothing.
- To close an output on the screen itself, click it and press **Alt+F4**. The screen is then set to Nothing.
- The **main screen** (with the taskbar) can be used too, but its output covers the whole desktop, so the panel asks first.
- Motion is smoothest when the screen's refresh rate is a multiple of the mix's frame rate: 29.97 or 59.94 fps on a 59.94 Hz screen, 25 or 50 fps on a 50 Hz screen. The panel gives a tip when they do not match.

**Sound on the screen:** a screen showing a mix can also play the mix's sound. Under the screen, **Sound** lists the PC's playback devices: a TV or monitor on HDMI or DisplayPort has its own, named after it (for example *LG TV (NVIDIA High Definition Audio)*). The first time you put a mix on a screen, its own sound device is chosen for you if Windows named it after the screen; otherwise choose it, or another device such as a USB speaker. **No sound** turns it off.

- The sound follows the mix's fader, mute, delay and fade to black, like the mix's other outputs.
- The screen's sound runs on its own clock. The switcher keeps it in step by playing imperceptibly faster or slower (at most 0.5 %), so it never drifts or clicks. It is about 40 ms behind the switcher's other outputs.
- If the screen is switched off or unplugged, the sound waits and starts again when the screen is back.
- The sound choice is remembered with the screen, also while the screen is set to Nothing.
- The screens stay awake (no screen saver or sleep) while they show something.

### Recording

Each mix can be recorded to a file from the **Recording** panel on the **Outputs** tab, or with the **REC** button on each mix on the Switcher tab (it turns red and shows the running time). The recording is exactly what the mix sends out, at its own resolution and frame rate. A mix can record and stream at the same time.

- **Folder**: where the files go. Leave it empty to use `Videos\EasySwitcher`. The folder is created if needed.
- **File type**: `mp4` plays everywhere; `mov` and `mkv` are also offered. All three stay playable up to the last few seconds if the PC loses power; `mkv` is the safest.
- **Encoder** and **bitrates**: as for streaming. The default of 12000 kbit/s video and 192 kbit/s audio suits 1080p; use more for 4K.

Files are named after the NDI output name, the mix and the start time (for example `EASYSWITCHER Mix 1 2026-12-05 18-11-54.mp4`) and are never overwritten. If a mix restarts because its format changed, the recording continues in a new file. A recording does not start by itself when the program starts.

### Sound to Dante (AES67)

Each mix's sound can be sent back onto the network as an **AES67** stream, for example to a Dante desk, amplifier or stage box. Set it up in the **Sound to Dante (AES67)** panel on the **Outputs** tab and press **Start sending**. It keeps sending, and starts again by itself when the program starts, until you press **Stop sending**.

- **What is sent**: the mix's sound after its master fader, lip-sync delay and limiter, as stereo 24-bit 48 kHz in 1 ms packets (the AES67 defaults that Dante uses).
- **Name**: what the stream is called in Dante Controller. Leave it empty to use the NDI name (`EASYSWITCHER MIX 1`).
- **Multicast address** and **port**: where the stream is sent. Each mix gets its own address, `239.69.200.1` for Mix 1, `239.69.200.2` for Mix 2 and so on, on port `5004`. Change them only if something else on the network already uses them.
- **Adapter**: the stream goes out on the **Network adapter for AES67** chosen in the External audio inputs panel. On **Automatic** it uses the adapter to your main network (the one with a default gateway).

To receive it in Dante:

1. In Dante Controller, the receiving device needs **AES67 Mode** turned on (its **AES67 Config** tab), as for receiving AES67 into the switcher.
2. The stream appears in the routing grid as a transmitter under its name, usually within a minute. Patch its two channels like any other Dante transmitter.
3. If you hear clicks, raise the receiving device's **latency** in Dante Controller (2 ms or more).

Good to know:

- **It needs the Dante network's PTP clock.** Dante devices in AES67 mode share a PTPv2 clock, and the stream is timed by it so Dante can play it. With no such device on the adapter, the switcher still sends, timed by the PC, but Dante will not play it. The panel says which clock it is following, or why it is not.
- **Use a wired connection.** Over Wi-Fi the clock cannot be followed and most packets are lost; the panel says so.
- The switcher's own AES67 streams are left out of the AES67 list on the Inputs tab, so a mix cannot be fed back into itself.
- Only the start of the PTP exchange is used (no delay measurement). On a wired network that is accurate to well under a millisecond, which is plenty for Dante's latency settings.

## EasyAVoIP patching

The **Patching** tab is the EasyAVoIP controller, built into the switcher. It finds every EasyAVoIP device on the network: encoders, decoders, and the mixes and inputs of every EasySwitcher. There is nothing to install for it, and it can be used alongside the separate EasyAVoIP controller, because the devices themselves remember their patches.

- **Grid**: sources along one side, outputs along the other. Click a crossing to patch that source to that output. The first column, **Nothing**, clears it. The list view shows the same thing as a menu for each output.
- **This switcher** marks its own two devices: *EasySwitcher mixes*, which holds the sources, and *EasySwitcher inputs*, where patching a source does the same as choosing it on the Inputs tab.
- Each output's settings, such as sound volume, mute and delay, and what it does when its source disappears, can be changed here too.
- **A device that is not found** (on another subnet, for example) can be added by its address.

**Network:** devices find each other with mDNS (UDP port 5353). The switcher's own devices use TCP ports **8792** (mixes) and **8793** (inputs), or any free port if those are taken. `switcher.exe` must be allowed through the firewall. The protocol has no password: anyone who can reach these devices, or the switcher's web page, can change the patching, so keep it on a network you trust.

**Versions:** EasyAVoIP decoders, encoders and controllers should be at version 0.1.2 or newer. Older ones leave out sources at 23.976, 29.97 and 59.94 fps, so they do not see a mix at those rates.

## Lower third

There is one lower third. Each mix shows or hides it on its own, with a slide or fade. Set it up on the **Lower third** tab in three steps:

1. **What to show**:
   - **Name and title**: the built-in two-line strap.
   - **Picture (PNG)**: your own graphic with transparency.
   - **Video input**: for example an NDI graphics feed.
2. **The content**. Only the settings for your choice are shown.
   - **Name and title**: type the name and an optional title. Names you have applied are listed under **Recent**: click one to use it again, or × to remove it. Recent names are kept in that browser. **Colours** opens the accent, background and text colours and the background opacity; **Default colours** puts them back.
   - **Picture**: choose a PNG, or press **Upload PNG…** to add one. Draw it on a 1920 × 1080 canvas with a transparent background. **Strap** slides it in at its drawn size, at the position from step 3. **Full screen** fades it in over the whole frame.
   - **Video input**: choose the input. It covers the whole frame and fades in and out. If it carries alpha (NDI BGRA, as sent by CasparCG, vMix or OBS with the DistroAV plugin; marked "alpha" in the list), only the graphic shows. A source without alpha is shown solid. Its sound follows the lower third; set its route to `off` if you do not want it.
3. **Position** (text and PNG straps): bottom left or bottom right, and the distance from the side and the bottom, in pixels on a 1920 × 1080 frame. Other output sizes scale to match.

Press **Apply changes**, or Enter in a text box. Until then, the status next to the button says the changes are not applied, and **Undo changes** brings back what is on air. The **Preview** shows the size and position from the settings, including changes not yet applied. It is a guide, not the live picture.

The **On air** buttons show or hide the lower third on each mix, and turn amber while it is shown. Changes not yet applied are applied first. The **LT** button on each mix on the Switcher tab and the Companion LT button do the same. The lower third is drawn at each mix's own resolution, so it stays sharp on every mix.

## Downstream key

Each mix has a downstream key (DSK) above the program picture, for animated or HTML graphics from programs such as CasparCG, vMix, OBS with DistroAV, or Spout with alpha. On the Switcher tab, choose the **Key** input for the mix (inputs with alpha are marked `*`) and press **DSK** to put it on or take it off. The key is a separate layer from the lower third, so both can be up at once. While the key is up, the key input's sound follows it if its route is `afv`.

## Audio mixer

Open the **Audio** tab. Every input has a channel strip, each mix has a master strip, and all have meters.

**Input strip:** fader (-inf to +10 dB), balance (double-click to centre), mute, channel select, lip-sync delay (0 to 500 ms), and a route for each mix:

- `afv` (audio follows video): heard while the input is on program, crossfaded with the preview input during a transition, while it is the key source with the key up, and while it is the lower-third input and the lower third is shown;
- `on`: always mixed in (music beds, stingers);
- `off`: never mixed in.

Input meters are before the fader, so you can see that a source is alive even when it is muted.

**Channels:** `auto` doubles mono, uses stereo as is, and downmixes 5.1 / 7.1 (dropping the LFE). `1` or `2` uses one channel on both sides, and `3-4`, `5-6`, `7-8` pick a pair from a multichannel NDI source.

**Mix strip:** master fader (up to +12 dB), mute, output delay (0 to 500 ms) to line the sound up with the video, a meter after the limiter, and a limiter light. Fade to black fades the sound too.

**Buffer:** the input jitter buffer (default 100 ms). It is latency added on purpose so drift and uneven NDI audio never cause clicks. Raise it if an input reports underruns.

### External audio inputs

Four **EXT** strips (purple, between the inputs and the mix masters) take sound without a video input. Set them up in the **External audio inputs** panel on the **Inputs** tab; a strip appears on the Audio tab once it has a device.

- **Device**: any recording device in Windows (Dante Virtual Soundcard, a desk's USB audio, an interface, line-in), or an AES67 stream (see below). `(off)` closes it. A device is remembered by its Windows id and name, so one that is unplugged, reinstalled or restarted is picked up again by itself.
- **Channels** (at the top of the strip): a pair (`Ch 1-2`, `Ch 3-4`, ...) or one channel in mono (`Ch 5 (mono)`), up to 64 channels.
- **Route**: `on` and `off` as for inputs. `afv` follows the video input chosen under **afv follows**. For example, put the lectern radio mic on an EXT strip and make it follow the lectern camera.
- Fader, balance, mute and delay work as on the input strips. Sound from a desk usually arrives before the picture, so use the delay to line it up.

Windows must let desktop programs use recording devices: **Settings > Privacy & security > Microphone > Let desktop apps access your microphone**. A device held by another program in **exclusive mode** cannot be opened at the same time.

**Dante Virtual Soundcard:**

1. In Dante Virtual Soundcard's settings choose **WDM** as the audio interface (not ASIO), set the channel count and start it.
2. In Dante Controller, route the desk's channels to the PC's receive channels.
3. Pick the device and channels on an EXT strip.

Run the Dante network at 48 kHz (other rates work but are resampled). If fewer channels show than you set, open Windows **Sound settings > More sound settings > Recording**, select the Dante device, and under **Properties > Advanced** choose a format with the channels you need.

**AES67 (Dante without Dante Virtual Soundcard):** most Dante cards and desks (Brooklyn II / 3, Broadway, HC chips, for example a Yamaha NY64-D or a Behringer WING-DANTE card) can also send their audio as AES67, which the switcher receives directly. Normal Dante routing keeps working at the same time.

1. In Dante Controller, open the desk's **Device View**. On the **AES67 Config** tab set **AES67 Mode** to **Enabled**, and reboot the device when asked. If there is no AES67 Config tab, the device or its firmware does not support AES67; a firmware update may add it.
2. Still in Device View, create a **multicast transmit flow**, tick **AES67 flow**, and pick the channels to send (up to 8 per flow).
3. In the switcher, choose the stream on an EXT strip. AES67 streams are listed after the sound devices as `AES67: <name>`. A new stream can take up to a minute to appear.

Good to know about AES67:

- The switcher does not appear in Dante Controller and there is nothing to patch to it; choose the channels on the strip.
- On a PC with its own Dante network connection, choose it under **Network adapter for AES67** in the External audio inputs panel. This is separate from the NDI adapter and applies at once. If that adapter is unplugged, the panel says so and the strips wait for it.
- The stream list comes from SAP announcements on `239.255.255.255` port `9875`, which is what Dante uses. If your AES67 gear announces elsewhere (some use `224.2.127.254`), set **Announcements (SAP)** in the same panel. It applies at once, and **Default** puts it back.
- The network switches must pass multicast (with IGMP snooping on, as a Dante network normally has). If a strip keeps waiting, check that `switcher.exe` is allowed through Windows Firewall.
- The switcher does not follow the PTP clock; the input buffer absorbs drift, as for every input.
- If the desk restarts and announces the stream at a new address, the strip follows it by name.
- To send a mix's sound back to the Dante network, see [Sound to Dante (AES67)](#sound-to-dante-aes67).

## Network adapter

On a PC with more than one network connection, for example a production network for NDI and an office or internet network, choose the one NDI uses under **Inputs → Network adapter**. All NDI traffic then goes over that adapter: the mixes sent out, the inputs received and the search for sources. **Automatic** (the default) uses every adapter.

- The adapter is remembered by its Windows id, so it keeps working if its address changes. If it is missing when the program starts, NDI uses every adapter and the panel says so.
- NDI can only be pointed at an adapter when it starts, so a change needs a restart. **Restart now** does this from the web page in a few seconds. Your NDI Access Manager settings (groups, discovery servers) are kept: the switcher writes its own copy with the adapter added, in an `ndi` folder next to `switcher.json`.
- **Only on this adapter** also limits **web control** (the web page, the REST API and Companion) and listening **stream inputs** to that adapter. Requests from this PC itself are always accepted. A stream input started after the change listens only on the adapter's address, so an encoder on this PC must send to that address rather than `localhost`.
- Streams to YouTube and other servers, and stream inputs that pull from a server, use whichever adapter Windows uses to reach that server.

## Multiview

`multiview.html` is a full-screen multiviewer for a monitor or TV, for example on the PC's HDMI output. It draws a 1920 × 1080 picture that scales to the screen and shows:

- every mix's **program** (large, with transition progress, LT / FTB / KEY / MUTE badges and a level meter) and **preview**;
- all **inputs** with their labels and source names, a **tally border** (red: on program or in a transition; green: on preview; amber: key or lower-third source), `PGM 1` / `PVW 2` badges, NO SIGNAL, and audio meters;
- a footer with the clock, the output format, the NDI names, the DeckLink state and a connection light.

With 2 mixes and up to 8 inputs it uses the usual layout; other numbers get a grid that fits everything, with programs and previews on top.

**On a screen of the switcher PC:** on the **Outputs** tab, under [Screens on this PC](#screens-on-this-pc), set the screen to **Multiview**. It opens full screen straight away, and again every time the switcher starts.

**On another PC or device:** open `http://<switcher-pc>:8080/multiview.html` and press **F** (or double-click) for full screen. The mouse pointer hides after two seconds. `launch-multiview.bat` opens it full screen in Edge or Chrome: set `MV_URL` to the switcher's address and `MV_X` to the left edge of the monitor to use (for example `1920` for a monitor to the right of a 1920-wide main screen).

Add `?quality=low|normal|high` to the address (default `normal`; `low` for a slow PC, `high` for a sharper picture) and `?meters=0` to hide the meters. The multiview works from any PC on the network (use the switcher's address instead of `localhost`). Extra screens cost the switcher very little.

## Bitfocus Companion

The module is in `companion-module-easyswitcher/`. It uses the module API 2.x and runs on **Companion 5.x** (Companion 4.3 or newer also accepts it). It follows the switcher's number of inputs and mixes by itself.

**Actions:** program, preview, CUT, AUTO, transition type and duration, fade to black, lower third show/hide, text, source and PNG graphic, downstream key, mix mute / volume / delay, input mute / fader / route, and output resolution / frame rate.
**Feedbacks:** on program, on preview, transition running, fade to black, lower third shown, key on, mix muted, input muted, input audio route, input has signal.
**Variables:** `mixN_program`, `mixN_preview`, `mixN_transition`, `mixN_duration`, `inputN_label`.

Most dropdowns can be switched to an expression in Companion 5, for example to choose the input from a variable. Lower third text fields accept variables. Companion's **Generic HTTP** module also works with the [REST API](#rest-api).

### Install from a package file

1. Build the package (see below), or use an `easyswitcher-<version>.tgz` you were given.
2. In Companion, open the **Modules** page, choose **Import module package**, and select the `.tgz` file.
3. In **Connections**, add a connection, search for **EasySwitcher**, and enter the IP address and port of the PC running the switcher (`127.0.0.1` and `8080` on the same PC). It turns green when the switcher answers.
4. On the **Buttons** page, open the **Presets** tab and drag buttons onto the grid: program and preview for each input; CUT, AUTO, FTB, LT, DSK, MUTE and a transition readout for each mix; and a mute button for every input.

### Build the package from source

You need **Node.js 22.14 or newer**. Open a terminal in `companion-module-easyswitcher` and run:

```
npm install
npm run package
```

`npm install` downloads the module library and the build tools. `npm run package` checks and bundles the module and writes `easyswitcher-<version>.tgz` in the same folder; the version comes from `package.json`, so change it there for a new release. The `.tgz` and the `pkg` folder it leaves behind are ignored by git. Build and import the package again whenever `main.js` changes.

### Run as a developer module

While changing the module, it is easier to run it straight from its folder, because Companion reloads it whenever the files change:

1. Create a **developer folder**, for example `C:\companion-dev`, and copy the `companion-module-easyswitcher` folder **into it**, so that `C:\companion-dev\companion-module-easyswitcher\companion\manifest.json` exists. The developer folder must contain the module folder, not be it.
2. In the module folder, run `npm install`. The module does not start without its `node_modules` folder.
3. In the Companion **launcher window**, click the cog (Advanced Settings). Under **Developer**, press **Select**, choose the developer folder, and switch **Enable Developer Modules** on. Then launch the Companion GUI.
4. Add the connection and presets as in steps 3 and 4 above.

If the module does not appear, open the Companion log with debug on. The usual causes are a missing `node_modules` folder and pointing Companion at the module folder instead of the developer folder.

## Command-line options

| Option | Default | Meaning |
|---|---|---|
| `--port N` | saved, else 8080 | web page and API port |
| `--tray` | | start with only the notification-area icon, no window |
| `--open` | | open the control page once started; if EasySwitcher is already running, open it there |
| `--inputs N`, `--mixes N` | saved, else 8 and 2 | number of inputs (1-32) and mixes (1-8) for this run |
| `--width N`, `--height N` | 1920 × 1080 | output size of every mix |
| `--fps F` | 29.97 | frame rate of every mix: 23.976, 24, 25, 29.97, 30, 50, 59.94, 60 |
| `--name PREFIX` | EASYSWITCHER | NDI output name: `EASYSWITCHER MIX 1`, `EASYSWITCHER MIX 2`, ... |
| `--decklink A,B,...` | 0,1 | DeckLink card for mix 1, 2, ...; `-1` = none (mixes 3 and up have none by default) |
| `--decklink-preroll N` | saved, else 3 | frames queued on the card, 2-6 (lower = less delay) |
| `--ffmpeg PATH` | saved, else next to the program, else the PATH | ffmpeg for streaming, recording and stream inputs |
| `--font FILE`, `--font-bold FILE` | Segoe UI | lower-third fonts |
| `--data DIR` | next to the program if writable, else `%APPDATA%\EasySwitcher` | folder for `switcher.json` and graphics |
| `--config FILE` | switcher.json | settings file, in the data folder |
| `--graphics DIR` | graphics | folder for PNG lower-third graphics |
| `--web DIR` | web, next to the program | folder with the web page |

Options that set formats (`--width`, `--height`, `--fps`, `--name`, `--decklink`) override the saved settings for that run. So do `--port`, `--decklink-preroll` and `--ffmpeg`, which are otherwise set in [the EasySwitcher window](#the-easyswitcher-window). `--data` also sets which copy is which: one copy runs per settings folder, so two copies with different `--data` folders (and ports) can run side by side.

## REST API

All POST bodies are JSON, and every call returns the full state. Mixes are numbered from 1 to the number of mixes, inputs from 1 to the number of inputs, and input `0` is black.

| Call | Body |
|---|---|
| `GET /api/state` | |
| `POST /api/mix/{m}/preview` | `{"input":3}` |
| `POST /api/mix/{m}/program` | `{"input":3}` (hard cut) |
| `POST /api/mix/{m}/cut`, `/auto` | |
| `POST /api/mix/{m}/transition` | `{"type":"mix"\|"wipe","durationMs":1000}` |
| `POST /api/mix/{m}/ftb`, `/lt` | `{"on":true\|false\|"toggle"}`; `{}` toggles |
| `POST /api/mix/{m}/dsk` | `{"input":5}` sets the key source; `{"on":true\|false\|"toggle"}` switches it; `{}` toggles |
| `POST /api/mix/{m}/audio` | `{"volume":0..4}`, `{"mute":true\|false\|"toggle"}`, `{"delayMs":0..500}`; `{}` toggles mute |
| `POST /api/mix/{m}/aes67` | `{"on":true\|false\|"toggle","name","address":"239.69.200.1","port":5004}`, any subset; saved, and started again at start-up while on. `name` `""` = the NDI name. Each mix in the state has `aes67` (`on`, `sendName`, `state`: `off`\|`waiting`\|`live`, `error`, `ip`, `ptp`, `gm`) |
| `POST /api/mix/{m}/avoip` | `{"on":true\|false\|"toggle","bitrateKbps":0\|500..160000,"multicast":true\|false}`, any subset; saved. `bitrateKbps` 0 = automatic. Each mix in the state has `avoip` (`state`, `encoder`, `ms`, `fps`, `receivers`, `error`, ...) |
| `POST /api/mix/{m}/record` | `{"action":"start"\|"stop"\|"toggle","folder","format":"mp4"\|"mov"\|"mkv","encoder":"x264"\|"nvenc"\|"qsv"\|"amf","bitrateKbps","audioKbps"}`. Without `action` it only saves the settings. Each mix in the state has `record` (`active`, `seconds`, `file`, `error`, ...) |
| `POST /api/mix/{m}/stream` | `{"action":"start"\|"stop"\|"toggle","url","key","encoder","bitrateKbps","height","keyintSec","audioKbps"}`, any subset; settings are remembered. The key is never returned. Each mix in the state has `stream` (`state`, `error`, ...) |
| `POST /api/lt` | `{"line1","line2","accent","bg","text","bgAlpha","position":"left"\|"right","marginX","marginBottom","graphic":"file.png","mode":"strap"\|"fullscreen","input":0..}`. `"input"` above 0 makes that video input the lower third; `"graphic":""` with `"input":0` is the text strap |
| `GET /api/graphics` | list of PNG graphics |
| `POST /api/graphic?name=lt.png` | upload: raw PNG bytes in the body |
| `GET /api/graphic?name=lt.png` | the PNG file |
| `POST /api/input/{n}` | `{"label","source","fit":"fit"\|"fill"\|"stretch"\|"blur","blur":0..100,"gain":0..4,"pan":-1..1,"mute":true\|false\|"toggle","chan":"auto"\|"1"\|"2"\|"3-4"\|"5-6"\|"7-8","delayMs":0..500,"route":{"1":"afv"\|"on"\|"off"}}` |
| `POST /api/input/{n}/usb` | `{"action":"start"\|"stop","id","width","height","fps","mirror","audioId"}`. `width` / `height` / `fps` 0 = automatic; `audioId` `""` = no sound. Cameras are listed in the state as `usbCameras`, sound devices as `audioDevices` |
| `POST /api/input/{n}/rtmp` | `{"action":"start"\|"stop","mode":"listen"\|"pull","port","path","url","width","height","fps","audio"}` |
| `POST /api/input/{n}/avoip` | `{"action":"start"\|"stop","senderId","sourceId","transport":"auto"\|"unicast"\|"multicast","alpha":true\|false}`. Sources are listed in the state as `avoip.sources`. Each input in the state has `avoip` (`state`, `ms`, `fps`, `lost`, `error`, ...) |
| `POST /api/input/{n}/spout` | `{"action":"start"\|"stop","name","alpha","flip"}` |
| `POST /api/ext/{1..4}` | external audio input: `{"label","device","chans":"1-2"\|"3","gain","pan","mute","delayMs","route":{"1":"afv"},"follow":0..}` |
| `GET /api/meters` | audio peaks: `{"inputs":[[l,r]...],"mixes":[[l,r,limiterDb]...]}`; poll about 10 times a second |
| `POST /api/audio` | `{"latencyMs":40..500}`: input jitter buffer |
| `POST /api/output` | `{"ndiPrefix":"EASYSWITCHER","mixes":[{"width":1920,"height":1080,"fps":29.97,"decklink":0,"ndi":true}, ...]}`. Any subset; a `null` entry leaves that mix alone; flat `width` / `height` / `fps` apply to every mix. Only changed mixes restart; 400 with `outputError` in the state if one fails |
| `POST /api/network` | `{"adapter":"<id>"\|"","restrict":true\|false,"aes67Adapter":"<id>"\|"","sapAddress":"239.255.255.255","sapPort":9875}`, ids from `state.network.adapters`, `""` = every adapter. The NDI adapter applies at the next start (`state.network.restartNeeded`); the others at once. `state.network.aes67Ip` is `"-"` when the chosen AES67 adapter is not connected. An invalid SAP address or port is ignored |
| `POST /api/layout` | `{"inputs":1..32,"mixes":1..8}`, used from the next start. `state.layout` has the numbers in use, the saved ones and `restartNeeded` |
| `POST /api/display` | `{"id":"<id from state.displays.screens>","show":""\|"multiview"\|"mix:1".."mix:8","sound":"<id from state.displays.soundDevices>"\|""}`: what a screen of this PC shows, and where a mix's sound plays (leave `sound` out to keep it). Each screen in the state has `number`, `name`, `width`, `height`, `hz`, `primary`, `connected`, `show`, `status`, `sound`, `soundStatus` and `suggestedSound` |
| `POST /api/display/identify` | shows each screen's number on it for a few seconds |
| `/api/avoip/...` | the EasyAVoIP controller behind the Patching tab: `GET state`, `PUT` / `DELETE` `devices/{d}/outputs/{o}/route`, and so on, the same calls as the separate controller's `/api/...`. A `POST` here must be sent as `application/json` |
| `POST /api/restart` | restarts the program with the same command line (the outputs come back after a few seconds) |
| `GET /api/thumb/{pgm\|pvw\|in}/{n}?w=320&q=60` | JPEG preview, 16:9; `w` 64-1280, `q` 20-95 |

Quick test: `curl -X POST http://localhost:8080/api/mix/1/lt` toggles the lower third on mix 1.

## Building from source

You need Visual Studio 2026 with the C++ desktop tools, CMake and the NDI 6 SDK. The DeckLink SDK and EasyAVoIP are optional.

From a **Developer PowerShell for VS** window (so `cl.exe` and `midl.exe` are on the path):

```
cmake -B build -G "Visual Studio 18 2026" -A x64 -DNDI_SDK_DIR="C:/Program Files/NDI/NDI 6 SDK" -DDECKLINK_SDK_DIR="./decklink_gen" -DSPOUT_SDK_DIR="./Spout2-master"
cmake --build build --config Release
```

- `DECKLINK_SDK_DIR`: the SDK folder that contains `DeckLinkAPI.idl`. Leave it out to build without DeckLink output.
- `SPOUT_SDK_DIR`: the Spout2 source folder; defaults to `./Spout2-master` when it exists. Without it, Spout inputs are not available.
- `EASYAVOIP_DIR`: the EasyAVOIP repository; defaults to `../EasyAVOIP` when it exists. Run its `encoder/get-ffmpeg.ps1` once first, for the FFmpeg libraries it uses. `-DEASYAVOIP_DIR=` builds without EasyAVoIP. `EASYAVOIP_FFMPEG_DIR` points to another shared FFmpeg build (with `include`, `lib` and `bin`), for example an LGPL one, which only loses encoding on the processor (x265).
- `ffmpeg.exe` in the project folder is copied next to the program.
- The program's icon is `res\app.ico`, drawn by `res\make-icon.ps1`. The window draws the same picture in code (`makeIcon` in `src\host_ui.cpp`).
- `switcher.exe` is a windowed program, so nothing is printed to the terminal it is started from: the output is in the window's log and in `switcher.log`.

The build puts the NDI runtime and the `web` folder next to `build\Release\switcher.exe`. Run it with, for example:

```
build\Release\switcher.exe --port 8080 --fps 29.97 --decklink 0,1
```

### Making a release package

```
powershell.exe -ExecutionPolicy Bypass -File "./package.ps1"
```

This builds the program and makes the installer and the portable package. They include DeckLink output (from `./decklink_gen`), the Spout input (from `./Spout2-master`), EasyAVoIP (from `../EasyAVOIP`) and `ffmpeg.exe` (from `./ffmpeg.exe`), so streaming, recording, EasyAVoIP and Spout work with nothing else to install. Use `-DeckLink`, `-Spout`, `-EasyAvoip` and `-Ffmpeg` to take them from somewhere else.

The files are `EasySwitcher-Setup-<version>.exe` and `EasySwitcher-portable-<version>.zip`, in `dist`.

To build the Companion module package, see [Build the package from source](#build-the-package-from-source).

### Release numbers

Releases are numbered `MAJOR.MINOR.PATCH` and tagged `v<version>`, for example `v2.1.2`:

- **MAJOR**: something an existing setup has to act on, such as a removed setting or a changed REST call.
- **MINOR**: new features. Existing setups carry on as they are.
- **PATCH**: fixes only.

The program, the installer and the Companion module share one number, kept in `companion-module-easyswitcher/package.json`. For a new release, change it there, add a section to `CHANGELOG.md`, write `RELEASE_NOTES.md`, run `package.ps1` and `npm run package`, and attach the installer, the portable package and the module package to the release.
