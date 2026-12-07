# Mini Switcher

Controls the Mini Switcher NDI video switcher (the `switcher.exe` program) over its web API.

## Configuration

- **Switcher IP / host name**: the PC running `switcher.exe` (use `127.0.0.1` if Companion runs on the same PC).
- **Port**: the web port of the switcher, `8080` by default. It is shown, and can be changed, in the Mini Switcher window on the switcher PC.
- **Poll interval**: how often the module reads the switcher state, in milliseconds.

The module offers as many mixes and inputs as the switcher has (2 and 8 unless it has been set up with more, up to 8 and 32), and adjusts its actions, feedbacks and presets by itself when that changes. The connection turns green when the switcher answers. Allow `switcher.exe` through Windows Firewall if Companion runs on another machine.

## Actions

Mixes are 1 and 2. Inputs are 1 to 8, and "Black" is input 0.

- **Program / Preview / CUT / AUTO** for each mix, and **Set transition type / duration** (mix or wipe).
- **Fade to black**, **Lower third show / hide**, **Downstream key** (an NDI input with alpha laid over the mix).
- **Lower third**: set the text (variables are allowed), the PNG graphic and mode, and the source (a video input or the built-in strap).
- **Input scaling**: fit, fill, stretch or fit with a blurred background (with a blur amount).
- **Audio**: mix mute, volume and delay; input mute, fader and route to a mix (follow video, always on, off); the same mute, fader and route for the four external (sound card / Dante) audio inputs.
- **Output resolution / frame rate**: for one mix or every mix. Only the mixes you change restart (about a second).
- **Stream a mix out (RTMP / SRT)** on, off or toggle, and **RTMP / SRT input** start / stop. The address, key and encoder are set in the switcher's Streaming tab (ffmpeg.exe must be next to `switcher.exe`).
- **Record a mix to a file** on, off or toggle. The folder, file type and encoder are set in the switcher's Outputs tab.
- **NDI output of a mix** on, off or toggle, without restarting the mix.

Most dropdowns can also be switched to an expression, for example to pick the input from a local variable.

## Feedbacks

Input on program or preview, transition running, fade to black, lower third shown, key on, mix muted, input muted, input audio route, external audio muted, external audio route, input has signal, mix is streaming, mix is recording, mix NDI output is on, RTMP input is receiving, USB camera input is receiving.

## Variables

`mixN_program`, `mixN_preview`, `mixN_transition`, `mixN_duration` and `inputN_label` (the label of each input as set in the switcher's web interface), `mixN_stream` (LIVE / Connecting / Error / Off), `mixN_stream_kbps`, `mixN_record` (REC / Starting / Error / Off), `mixN_record_time` (running time), `mixN_ndi` (On / Off) and `inputN_rtmp` (LIVE / Waiting / Off).

## Presets

Program and preview buttons for every input on every mix, CUT, AUTO, FTB, LT, DSK, MUTE and a transition readout for each mix, a mute button per input and per external audio input, and a Streaming section with a record button (showing the running time) and an NDI output on / off button for each mix, a start / stop button for each mix's stream and each RTMP input and USB camera input.
