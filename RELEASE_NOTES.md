# Mini Switcher 3.3.0

Mini Switcher now has its own window and an icon by the clock, instead of a black console window. The window shows that the switcher is running and where to find the control page. Settings that used to need the command line, such as the web port, can now be changed there. All your settings carry over.

## What's new

### A proper window
Start Mini Switcher and its window shows:

- whether it is **running**, and the control page's **address** for tablets, phones and other PCs;
- **Open control page**, **Open multiview** and **Copy address** buttons;
- a **Log** of what the switcher is doing. It is also saved to `switcher.log`, which helps when something goes wrong.

### It stays out of the way
Closing the window (✕) does **not** stop the switcher. It keeps running, with an icon in the notification area by the clock. Click the icon to bring the window back. Right-click it to open the control page, restart or quit. To stop the switcher, press **Quit**.

### Settings without the command line
Change these in the window and press **Save**:

- **Web page port**: if 8080 clashes with another program, pick another, for example 8081.
- **Allow control from other devices on the network**: turn it off to allow control only from the switcher PC itself.
- **Open the control page when Mini Switcher starts**.
- **Start Mini Switcher when I sign in to Windows**: it starts with just the icon showing, ready for the service.
- **DeckLink pre-roll** and **ffmpeg.exe**, for fine-tuning.

When a change needs the switcher to restart, the window offers to do it for you.

## Good to know

- **Changing the port:** update Bitfocus Companion's connection, bookmarks and `launch-multiview.bat` on other PCs to the new port. The Start menu's **Mini Switcher controls (web)** follows it by itself.
- **Port already in use:** if another program has the port, the window says so in red. The outputs keep running; choose another port and restart.
- **Only one copy runs.** Starting Mini Switcher again brings its window forward.
- **Upgrading:** install over the top. If Mini Switcher is running, Setup asks you to close it first. All your settings carry over. There is no need to update the Companion module.

The full list of changes is in the [changelog](https://git.whitlabs.org/whitno72/VideoSwitcher/src/tag/V3.3.0/CHANGELOG.md).
