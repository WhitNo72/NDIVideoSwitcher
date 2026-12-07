# Mini Switcher 3.2.0

This update lets the switcher PC drive screens directly. Any TV, monitor or projector plugged into the PC's graphics card can show a mix, with its sound, or the multiview. You no longer need a DeckLink card or a second computer for a confidence monitor or a foyer TV. All your settings carry over.

## What's new

### Show a mix on any screen plugged into the PC
Plug a screen into the PC's HDMI or DisplayPort (set Windows to **Extend** the desktop with Win+P). Then go to **Outputs → Screens on this PC**. Every connected screen is listed with its number, name and resolution. For each one choose:

- **Mix 1**, **Mix 2**, …: the mix full screen, with no window frame or mouse pointer.
- **Multiview**: the multiview full screen.
- **Nothing**.

Not sure which screen is which? Press **Identify screens** and each screen shows its number for a few seconds.

### Sound on the screen too
A screen showing a mix can also play the mix's sound, for example through a foyer TV's own speakers. Choose it under **Sound**, below the screen. The screen's own HDMI sound is normally picked for you the first time. The sound follows the mix's fader and mute, stays in time with the switcher, and comes back by itself if the TV is switched off and on.

### The multiview in one click
To put the multiview on a screen of the switcher PC, choose **Multiview** for that screen. There's no batch file to edit any more. It opens straight away and again every time the switcher starts, and it closes when you choose something else.

### It remembers
Your choices are saved for each screen. They come back when the switcher starts, and when a screen is unplugged and plugged back in.

## Good to know

- **Closing an output on the screen itself:** click it and press **Alt+F4**. That screen is then set to Nothing.
- **The main screen** (the one with the taskbar) can be used too. The page asks first, because the output covers the whole desktop.
- **Smooth motion:** pictures move most smoothly when the screen's refresh rate suits the mix's frame rate, for example a 29.97 fps mix on a 59.94 Hz screen. The panel shows a tip when they don't match.
- **The multiview needs Microsoft Edge or Google Chrome** on the switcher PC. Edge comes with Windows.
- **Screens stay awake:** the PC won't turn off the screens or go to sleep while they're showing something.
- **Upgrading:** install over the top. All your settings carry over. There is no need to update the Companion module.

The full list of changes is in the [changelog](https://git.whitlabs.org/whitno72/VideoSwitcher/src/tag/V3.2.0/CHANGELOG.md).
