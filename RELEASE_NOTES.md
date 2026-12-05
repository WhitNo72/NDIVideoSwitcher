# Mini Switcher 2.0

Version 2 adds three things the switcher could not do before:

- It can record a service.
- It can stream it straight to YouTube or Facebook.
- It can take pictures and sound from things other than NDI: USB cameras, stream encoders, other programs on the PC, and sound cards including Dante.

The web page has also been reorganised so each kind of setting is in one place.

## What's new

### Record each mix to a file
Press **REC** on a mix on the Switcher tab to start recording. The button turns red and shows the running time. Folder, file type and quality are set under **Outputs → Recording**. Without a folder set, files go to `Videos\Mini Switcher`, named with the mix and the start time, so nothing is ever overwritten. If the PC loses power, the file still plays up to the last few seconds.

### Stream to YouTube, Facebook and others
Under **Outputs → Streaming**, enter the server address and stream key for a mix and press **Start streaming**. A mix can stream and record at the same time. Encoding can be moved to the graphics card (NVIDIA, Intel or AMD) so the processor stays free for the switcher.

### Turn NDI output off
Under **Outputs**, untick **NDI output** for a mix that only feeds a screen, a stream or a recording. This saves network bandwidth and processor time, and the mix keeps running while you change it.

### More kinds of inputs
Each input on the **Inputs** tab now has a **Source** menu:

- **NDI**, as before.
- **USB camera**: webcams, HDMI-to-USB capture dongles and Cam Link. You can add a sound device to go with the camera and flip the picture with **Mirror**. A camera that is unplugged is picked up again when it is plugged back in.
- **RTMP / SRT stream**: OBS, a phone app or a hardware encoder can send to the switcher, or the switcher can pull from a server.
- **Spout**: video from another program on the same PC, such as Resolume or TouchDesigner.

### Sound from a desk or Dante
Four new **EXT** strips on the Audio tab take sound from any Windows recording device: Dante Virtual Soundcard, a mixing desk's USB audio, an audio interface or line-in. Choose the device under **Inputs → External audio inputs**. An EXT strip can follow a camera, so for example a lectern mic is only heard while the lectern camera is on air.

### NDI devices that don't show up
If a device such as a ZowieBox is missing from the NDI lists, type its IP address under **Inputs → NDI network**. This also works across subnets.

### Tidier web page
The settings are now on five tabs: **Switcher**, **Audio**, **Inputs**, **Outputs** and **Lower third**.

### Lower delay
The switcher now gets priority from Windows even while it is behind other windows. The DeckLink card holds one frame less, and the default audio buffer is shorter. Together these take a noticeable amount of delay off the outputs.

### Companion
The Companion module has new buttons:

- Record and NDI on/off for each mix.
- Stream start/stop.
- Stream, USB camera and Spout inputs.
- Camera mirror.
- Mute, fader and routing for the EXT sound inputs.

Ready-made presets are under the **Streaming** section.

## Before you upgrade

- **ffmpeg is needed for recording, streaming and stream inputs.** It is not included. Download a "release essentials" build from gyan.dev and put `ffmpeg.exe` in the same folder as `switcher.exe`. Until then the Outputs tab shows a warning and these features will not start.
- **Install the new Companion module** alongside the new switcher; the old one does not have the new buttons.
- **Your settings carry over.** Inputs, formats, lower third and audio settings from version 1 load as they were.
- **Dante Virtual Soundcard** must be set to **WDM** (not ASIO) and run at 48 kHz.

## Known limitations

- The **NDI Webcam** virtual camera only sends pictures while the NDI Webcam app is running.
- **Spout** inputs only work in builds made with the Spout SDK. Without it, the Spout option shows a notice.
- Recordings and streams do not start by themselves when the program starts.

The full list of changes is in [CHANGELOG.md](CHANGELOG.md).
