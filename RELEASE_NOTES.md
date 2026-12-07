# Mini Switcher 3.4.1

A small update for AES67. Mini Switcher's AES67 streams are timed more steadily, and the sound it sends to Dante leaves sooner.

## What's new

### Steadier, lower-latency AES67
- **Sending to Dante:** each packet of sound now goes out within about half a millisecond of being ready, instead of up to a millisecond later. Packets arrive more evenly, so a receiving Dante device is less likely to click at low latency settings.
- **The Dante clock:** Mini Switcher now gives the part that follows the network's clock (PTP) the same high priority Windows gives to professional audio, so a busy PC is less likely to throw its timing off.

Nothing changes in the panels, and there is nothing to set.

## Good to know

- **Upgrading:** install over the top. If Mini Switcher is running, Setup asks you to close it first. All your settings carry over. There is no need to update the Companion module.

The full list of changes is in the [changelog](https://git.whitlabs.org/whitno72/VideoSwitcher/src/tag/V3.4.1/CHANGELOG.md).
