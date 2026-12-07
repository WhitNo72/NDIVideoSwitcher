# Mini Switcher 3.3.1

A small update for AES67. You can now choose where Mini Switcher listens for AES67 stream announcements, so streams from gear that doesn't announce the way Dante does can show up in the list.

## What's new

### AES67 announcement address and port
On the **Inputs** tab, the **External audio inputs** panel has a new **Announcements (SAP)** row with an address and a port.

- The default is `239.255.255.255` port `9875`. This is what Dante uses, so most setups don't need to change anything.
- If your AES67 gear announces somewhere else (some devices use `224.2.127.254`), enter that and press **Apply**.
- The change applies at once. The stream list empties and fills again as streams are announced, which can take up to a minute. Strips that are already playing carry on.
- **Default** puts it back to `239.255.255.255` port `9875`.

## Good to know

- **Upgrading:** install over the top. If Mini Switcher is running, Setup asks you to close it first. All your settings carry over. There is no need to update the Companion module.

The full list of changes is in the [changelog](https://git.whitlabs.org/whitno72/VideoSwitcher/src/tag/V3.3.1/CHANGELOG.md).
