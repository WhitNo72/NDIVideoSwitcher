# Mini Switcher 3.1.0

This update makes the **Lower third** tab much easier to use, especially for a volunteer during a service. Nothing else about how the switcher works has changed, and all your settings carry over.

## What's new

### A simpler Lower third tab
The tab now walks you through three steps, and only shows the settings you need:

1. **What to show**: pick **Name and title**, **Picture (PNG)** or **Video input**.
2. **The content**:
   - For a name, type the name and title.
   - For a picture, choose it or press **Upload PNG…**.
   - For a video input, choose the input.
3. **Position**: bottom left or bottom right, and how far from the edges.

The colours are tucked away under **Colours**. **Default colours** puts them back if they get changed by mistake.

### See it before it goes on air
A **preview** on the right shows the lower third at its real size and position, even before you apply the changes. It is a guide only, not the live picture.

### Clear "on air" buttons
Each mix has its own **On air** button, which turns amber while the lower third is showing.
- If you have edited the lower third and forgotten to apply it, pressing the button applies your changes first, so the right name goes on air.
- The LT buttons on the Switcher tab and in Companion work as before.

### No more guessing whether changes are saved
After you edit something, the tab says **Changes not applied yet** until you press **Apply changes** (or Enter). **Undo changes** brings back what is on air now.

### Recent names
Every name you apply is remembered under **Recent**. Click it to put it back, ready for next week's speaker. Click × to remove a name. The list is kept in that browser, so each operator's computer has its own.

## Good to know

- **Upgrading:** install over the top. Your lower third, graphics and other settings carry over.
- **Upgrading from 2.0.x?** Also read the [3.0.1 notes](https://git.whitlabs.org/whitno72/VideoSwitcher/src/tag/V3.0.1/RELEASE_NOTES.md): they cover Dante / AES67 audio, more inputs and mixes, and ffmpeg included in the download.
- **Companion:** the module has not changed, so there is no need to reinstall it. Its version number is now 3.1.0 to match. The README now explains how to build the module package yourself.

The full list of changes is in the [changelog](https://git.whitlabs.org/whitno72/VideoSwitcher/src/tag/V3.1.0/CHANGELOG.md).
