# EasySwitcher 2.0.0

Mini Switcher has a new name: **EasySwitcher**. It is the same switcher, and your settings carry over. This release also puts Blackmagic DeckLink output back into the download.

## What's new

### A new name
The window, the control page, the shortcuts and the Companion module now say EasySwitcher. The buttons, the web address and the way you work have not changed.

### DeckLink output works again
The downloads of the last four releases (published as 3.3.0 to 3.4.1) were built without DeckLink support by mistake, so a mix set to a DeckLink card did not reach it. If you use a DeckLink card, install this release.

### New release numbers
The older releases have been renumbered as 1.0.0 to 1.8.1, so the numbers now show how big each change was. The last Mini Switcher release, 3.4.1, is now 1.8.1. This means 2.0.0 is **newer** than 3.4.1. The [changelog](https://git.whitlabs.org/whitno72/EasySwitcher/src/tag/v2.0.0/CHANGELOG.md) lists the old and new numbers.

## Before you update

- **Installer:** quit Mini Switcher, then install over the top. Settings, graphics and "start when I sign in" are brought along, and the old shortcuts are replaced. The program stays in the folder it was installed in.
- **Portable package:** unzip it to a new folder, then copy `switcher.json`, `app.json` and the `graphics` folder across from the old one.
- **NDI names:** your mixes keep the names they have now, such as `MINIS MIX 1`, so receivers stay connected. New installs use `EASYSWITCHER MIX 1`. You can change the name on the **Outputs** tab.
- **Recordings:** if you have not chosen a folder, new recordings go to `Videos\EasySwitcher`. Older ones stay in `Videos\Mini Switcher`.
- **Companion:** your current module keeps working, so there is no rush to update it. The new module has a new id. After importing it, check your connection and buttons, and add the connection again if Companion does not move it across.
