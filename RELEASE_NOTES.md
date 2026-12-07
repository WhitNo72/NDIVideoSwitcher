# Mini Switcher 3.0.1

This update brings three things:
- Sound from a Dante desk straight over the network, without Dante Virtual Soundcard.
- More inputs and mixes when you need them.
- A download that has everything included.

Everything else works as before, and a new install still starts with 8 inputs and 2 mixes.

## What's new

### Dante audio without Dante Virtual Soundcard (AES67)
Most Dante desks and cards can also send their audio as **AES67**, an open standard that the switcher can now receive directly. This includes a Yamaha desk with an NY64-D card and a Behringer Wing with a WING-DANTE card.

1. In Dante Controller, open the desk's **Device View**. On the **AES67 Config** tab, set **AES67 Mode** to **Enabled**, then reboot the desk when asked. If there is no AES67 Config tab, the desk does not support AES67.
2. Still in Device View, create a **multicast transmit flow**, tick **AES67 flow**, and choose the channels to send. A flow holds up to 8 channels.
3. In the switcher, go to **Inputs → External audio inputs** and pick the stream for an EXT strip. AES67 streams are listed after the sound cards as **AES67: …**. A new stream can take up to a minute to appear.

- The desk's normal Dante routing keeps working at the same time.
- The switcher does not appear in Dante Controller, and there is nothing to patch to it there. You choose the channel or pair on the strip, like a sound card.
- If the desk restarts, the strip reconnects by itself.
- This only receives sound. The mixes are not sent back onto the Dante network.

### Choose the network for Dante / AES67
If the Dante network has its own network connection on the switcher PC, choose it under **Network adapter for AES67** in the same panel. The switcher then only listens for AES67 on that connection. This is separate from the NDI network setting, so Dante and NDI can be on different connections. The change works at once, with no restart.

### More inputs and mixes
The switcher can now have up to **32 inputs** and **8 mixes**. Set the numbers on **Outputs → Inputs and mixes**, press **Apply**, then **Restart now**. The outputs stop for a few seconds.

- The web page, the multiview and Companion all adjust to the new numbers by themselves.
- If you go back to fewer inputs or mixes, their settings are kept and return when you add them again.
- Each extra mix is a complete output and adds about as much work for the PC as the first one. Each NDI input also has to be decoded. **Try a bigger setup on the church PC before using it in a service**, and watch the underrun counters on the Audio tab.

### Everything included in the download
The installer and the portable zip now include **ffmpeg**, so streaming, recording and RTMP / SRT stream inputs work straight away. **Spout** inputs are also built in. There is nothing extra to download.

## Good to know

- **Upgrading from 2.0.x:** install over the top. All your settings carry over, and you keep 8 inputs and 2 mixes until you change them.
- **ffmpeg:** if you had put your own `ffmpeg.exe` next to the switcher, the installer replaces it with the included one.
- **Companion:** install the updated Companion module too, so its buttons and presets follow the number of inputs and mixes.
- **The included ffmpeg** is licensed under the GPL. Its licence and source details are in `THIRD-PARTY.txt`.

The full list of changes is in the [changelog](https://git.whitlabs.org/whitno72/VideoSwitcher/src/tag/V3.0.1/CHANGELOG.md).
