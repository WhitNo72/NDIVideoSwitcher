# EasySwitcher 2.1.0

EasySwitcher now works with **EasyAVoIP**, for low-delay video over your wired network. Use EasyAVoIP sources as inputs, send your mixes to screens on Raspberry Pi decoders, and choose what is shown where from a new **Patching** tab.

## What's new

### EasyAVoIP inputs
Any input can show an EasyAVoIP source, with its sound: a PC's screen from the EasyAVoIP encoder, or a mix from another EasySwitcher. Sources with alpha can be used as a downstream key or as the lower third. Choose **EasyAVoIP** as the input's source on the **Inputs** tab.

### EasyAVoIP outputs
Every mix is offered on the network as an EasyAVoIP source. The graphics card does the encoding, and only while something is watching. Turn it off, or set the bitrate and multicast, in the **EasyAVoIP** panel on the **Outputs** tab.

### Patching
The new **Patching** tab lists every EasyAVoIP source, decoder and switcher input on the network. Click a square in the grid to show a source on a screen. You do not need a separate controller.

### No more repeating sound
When the source of an input disappeared, the last fraction of a second of its sound was repeated until the source came back. It now goes silent. This affected every kind of input with sound, including NDI.

## Before you update

- **Installer:** quit EasySwitcher, then install over the top. All your settings carry over.
- **Portable package:** unzip it to a new folder, then copy `switcher.json`, `app.json` and the `graphics` folder across from the old one.
- **New network sources:** your mixes appear as EasyAVoIP sources by default. EasyAVoIP has no password, so keep it on a network you trust, or turn it off for each mix on the **Outputs** tab.
- **EasyAVoIP devices:** update decoders, encoders and controllers to version 0.1.2 or newer. Older ones do not show mixes running at 23.976, 29.97 or 59.94 fps.
- **Download size:** the download is about twice as big, because it includes the video libraries EasyAVoIP needs.
- **Companion:** there is no need to update the module. It has no EasyAVoIP buttons yet.

## Not tested yet

EasyAVoIP has been tested on a PC with Intel graphics, between a switcher's own outputs and inputs and with an EasyAVoIP encoder. It has not been tried with NVIDIA or AMD graphics cards, or with a mix shown on a Raspberry Pi decoder. Try it on your own equipment before relying on it in a service.

The full list of changes is in the [changelog](https://git.whitlabs.org/whitno72/EasySwitcher/src/tag/v2.1.0/CHANGELOG.md).
