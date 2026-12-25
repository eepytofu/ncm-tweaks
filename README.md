# NCM Tweaks

English | [简体中文](README.zh-CN.md)

A [BetterNCM 1.3.4](https://github.com/std-microblock/chromatic/releases/tag/1.3.4) plugin for NetEase Cloud Music 3.x on Windows that fixes lyric timing, cuts idle CPU, memory, and disk bloat, blocks telemetry, promo popups, and P2P upload, and cleans up the desktop interface.

## What it does

- Keeps lyrics in sync during playback, after seeking, and after reopening the app (DirectSound playback and seeking are live-verified on 3.1.46.205697; default WASAPI verified on 3.1.45.205680).
- Cuts idle CPU/GPU wakeups and startup overhead by pausing hidden animations, restoring Chromium window occlusion throttling, deferring Now Playing until first open, trimming list/lyric work, and muting verbose JS and native debug log writes.
- Switches local databases to bounded SQLite WAL mode and caps the local API request cache so database size stays small instead of growing to hundreds of megabytes.
- Blocks web trackers, exposure observers, desktop usage logs, and network performance reporting.
- Stops desktop VIP popups, automatic in-app offers, and 360 promos without affecting manual VIP checkout.
- Drops desktop push toasts (daily song, feature, and immersive notifications) while keeping Listen Together invites.
- Disables the Xunlei P2P background proxy on next launch so audio streams directly instead of using your upload bandwidth.
- Fixes BetterNCM's header icon spacing and closes the BetterNCM menu automatically when you navigate to another page in NCM 3.x.
- Optionally removes Now Playing bar flicker, hides Home ad banners, hides the desktop pet button, and trims selected sidebar tabs and red dots.
- Includes an EN / 中文 language toggle in the plugin settings panel.

BetterNCM header and navigation, Home layout shift and carousel sizing, cached playlist startup bounce, marquee focus, boot CSS sourcemap stripping, search timer cleanup, lyric update overhead, and wheel scroll lag fixes run automatically. Preferences, latency-sensitive lyric timing, P2P, storage, and performance tradeoffs can be toggled individually under BetterNCM -> NCM Tweaks.

## Requirements

- NetEase Cloud Music 3.1.46.205697 on Windows (64-bit), live-verified. Later client updates can disable individual fixes when matching code changes.
- [BetterNCM 1.3.4](https://github.com/std-microblock/chromatic/releases/tag/1.3.4).
- A 64-bit MinGW-w64 `g++` compiler (for example from [WinLibs](https://winlibs.com/)) to build the native module.

## Install

1. Clone this repository into your BetterNCM dev plugins folder (by default `C:\betterncm\plugins_dev\ncm-tweaks`).
2. Close NetEase Cloud Music completely and build the native plugin:

```powershell
cd C:\betterncm\plugins_dev\ncm-tweaks
.\native\build.ps1
```

If `g++` is not in `PATH`, pass `-Gxx "path\to\g++.exe"` or set `$env:GXX`.

3. Launch NetEase Cloud Music and open BetterNCM -> NCM Tweaks to configure options.

Changing "Disable P2P upload", window occlusion throttling, native log muting, or SQLite WAL mode takes effect on the next launch.

## License

[MIT](LICENSE)
