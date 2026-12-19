# EasySwitcher 2.1.1

A bug-fix release: EasyAVoIP has less delay and a sharper picture, and the graphics card has less to do.

## What's fixed

### Less delay with EasyAVoIP
EasyAVoIP inputs now stay on the graphics card all the way into a mix, instead of going through main memory. On our test laptop, with everything running on the same computer, this cut about 10 ms from screen to screen.

### Less work for the graphics card
A mix is now drawn only while something uses it: an NDI receiver, an EasyAVoIP receiver, a stream or recording, a DeckLink card, a screen or a preview. With four mixes on the same laptop, this halved the switcher's load on the graphics card. Sound and transitions carry on as before, and an NDI receiver gets its first picture as soon as it connects.

### Sharp text on EasyAVoIP outputs
Pictures were blended slightly with their neighbours before encoding, which made small text soft. They are now sent as they are.

### EasyAVoIP outputs no longer stop on detailed pictures
With Intel graphics, a very detailed picture could stop an output at a lower bitrate.

## Before you update

- **Installer:** quit EasySwitcher, then install over the top. All your settings carry over.
- **Portable package:** unzip it to a new folder, then copy `switcher.json`, `app.json` and the `graphics` folder across from the old one.
- **EasyAVoIP decoder app on Windows:** update it to [EasyAVOIP 0.1.5](https://git.whitlabs.org/whitno72/EasyAVOIP/releases/tag/v0.1.5) too. It shows pictures up to about 40 ms sooner.
- **Companion:** there is no need to update the module.

For the least delay, run the mix at the refresh rate of the screen it is shown on, and the encoder at 60 fps.

## Not tested yet

- **DeckLink output** is included, but this version has not been tried with a DeckLink card. Check it on your own equipment before relying on it in a service.
- EasyAVoIP has not been tried with NVIDIA or AMD graphics cards.

## Known issue

Stopping a recording can take up to about 25 seconds, and the end of the recording may be missing. Version 2.1.0 does this too.

The full list of changes is in the [changelog](https://git.whitlabs.org/whitno72/EasySwitcher/src/tag/v2.1.1/CHANGELOG.md).
