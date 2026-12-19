# EasySwitcher 2.1.2

A bug-fix release for recording and streaming. **If you record or stream, please update: recordings and streams had no sound.**

## What's fixed

### Recordings and streams have sound again
With the ffmpeg that comes with EasySwitcher, recordings (MP4, MOV and MKV) and streams (RTMP and SRT) carried silence instead of the mix's sound. The sound is back, and it stays in step with the picture.

The sound in recordings you already made cannot be recovered, as it was never in the file.

### Stopping a recording is quick, and nothing is cut off
Stopping took about 20 seconds, and the last seconds of the recording were missing. It now takes a moment, and the file runs to the end.

### The sound stays whole on a busy PC
If the PC cannot encode fast enough, the recording or stream repeats a picture. The sound is kept complete.

## Before you update

- **Installer:** quit EasySwitcher, then install over the top. All your settings carry over.
- **Portable package:** unzip it to a new folder, then copy `switcher.json`, `app.json` and the `graphics` folder across from the old one.
- **Companion:** there is no need to update the module.

After updating, make a short test recording and play it back before a service.

## Not tested yet

- Streaming was tested with RTMP and SRT receivers on the same PC, not with YouTube or Facebook.
- Recording and streaming were tested with the x264 and Intel encoders, not with NVIDIA or AMD.
- DeckLink output is included, but has not been tried with a card since version 2.1.0.

The full list of changes is in the [changelog](https://git.whitlabs.org/whitno72/EasySwitcher/src/tag/v2.1.2/CHANGELOG.md).
