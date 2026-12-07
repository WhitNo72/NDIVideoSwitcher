# Mini Switcher 3.4.0

Mini Switcher can now send a mix's sound back to your Dante network. Each mix can go out as an AES67 stream, which a Dante desk, amplifier or stage box can receive and patch in Dante Controller like any other Dante transmitter. No Dante Virtual Soundcard is needed.

## What's new

### Sound to Dante (AES67)
On the **Outputs** tab, the new **Sound to Dante (AES67)** panel has a section for each mix. Press **Start sending** and the mix's sound goes onto the network as stereo, 24-bit, 48 kHz audio. It is the same sound the mix sends everywhere else, after its master fader, lip-sync delay and limiter.

- **Name** is what the stream is called in Dante Controller. Leave it empty to use the NDI name, such as `MINIS MIX 1`.
- **Multicast address** and **port** are filled in for you: `239.69.200.1` port `5004` for Mix 1, `239.69.200.2` for Mix 2, and so on. Change them only if something else on your network already uses them.
- The stream goes out on the **Network adapter for AES67** chosen on the Inputs tab.
- Once it is sending, it keeps sending, and it starts again by itself when Mini Switcher starts, until you press **Stop sending**.

To receive it in Dante Controller:

1. Turn on **AES67 Mode** on the receiving device (its **AES67 Config** tab), and reboot it if asked.
2. The stream appears in the routing grid as a transmitter under its name, usually within a minute. Patch its two channels as usual.
3. If you hear clicks, raise the receiving device's **latency** to 2 ms or more.

## Good to know

- **The Dante network's clock is needed.** Dante devices in AES67 mode share a clock (PTP), and Mini Switcher times the stream by it so Dante can play it. The panel shows the clock it is following. If there is no such clock, it says so: the stream still goes out, but Dante will not play it.
- **Use a wired connection.** Over Wi-Fi the clock cannot be followed and most of the sound is lost. The panel warns you if this is happening.
- **Not tested on Dante hardware yet.** This release was tested against a simulated Dante clock, not a real Dante device. Please try it before relying on it in a service, and report what you find.
- Mini Switcher's own streams are left out of the AES67 list on the Inputs tab, so a mix cannot be fed back into itself.
- **Upgrading:** install over the top. If Mini Switcher is running, Setup asks you to close it first. All your settings carry over. There is no need to update the Companion module.

The full list of changes is in the [changelog](https://git.whitlabs.org/whitno72/VideoSwitcher/src/tag/V3.4.0/CHANGELOG.md).
