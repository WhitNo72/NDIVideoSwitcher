# Mini Switcher 2.0.1

This update adds one setting: you can choose which network connection the switcher uses for NDI. Everything from 2.0 (recording, streaming, USB cameras, sound cards and Dante, the new tabs) is unchanged.

## What's new

### Choose the network for NDI
This is for PCs with more than one network connection, for example a production network for cameras and screens plus the church office or internet network. Go to **Inputs → Network adapter** and choose the connection NDI should use. All NDI pictures and sound then stay on that network: the mixes sent out, the cameras received and the search for sources. **Automatic** (the default) uses every connection, as before.

- Changing the adapter needs a restart. Press **Restart now** on the same panel; the outputs stop for a few seconds and the page reconnects by itself.
- Your settings from NDI Access Manager, such as groups and discovery servers, are kept.
- The choice is remembered even if the connection's address changes. If the connection is unplugged when the switcher starts, NDI uses every connection until the next restart, and the panel shows a warning.

### Keep control on the production network (optional)
Tick **Only on this adapter** so that the web page, Companion and RTMP / SRT stream inputs only answer on the chosen network.

- A browser or Companion on the switcher PC itself always keeps working.
- An encoder on the same PC (for example OBS) must then send to the adapter's address instead of `localhost`.
- If you are using the web page through another network when you turn this on, it asks you to confirm first, because the page will stop responding there.

## Good to know

- Streams out to YouTube and other servers go out on whichever connection Windows uses to reach the internet. This setting doesn't change that.
- Upgrading from 2.0.0: install over the top. All your settings carry over, and NDI keeps using every connection until you choose one.
- Upgrading from 1.x: also read the [2.0.0 release notes](https://git.whitlabs.org/whitno72/VideoSwitcher/releases/tag/V2.0.0). Recording, streaming and stream inputs need `ffmpeg.exe` next to `switcher.exe`.

The full list of changes is in the [changelog](https://git.whitlabs.org/whitno72/VideoSwitcher/src/tag/V2.0.1/CHANGELOG.md).
