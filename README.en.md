# NCM Tweaks

[简体中文](README.md) | English

A BetterNCM plugin for NetEase Cloud Music 3.x on Windows for lyric sync, performance, privacy, and UI cleanup.

![NCM Tweaks settings panel](docs/settings.webp)

## What it does

- Keeps lyrics in sync during playback, seeking, and app restarts.
- Cuts idle CPU/GPU wakeups by pausing hidden animations, restoring window occlusion throttling, deferring Now Playing until first open, and muting debug logs.
- Keeps local database size small with bounded SQLite WAL mode and a capped local API cache.
- Blocks trackers, usage logs, ad metrics, and performance reporting; stops VIP popups, automatic renewal prompts, 360 promos, and daily/feature push toasts (keeps Listen Together invites and manual VIP checkout).
- Disables the Xunlei P2P background proxy so audio streams directly instead of using your upload bandwidth.
- Fixes BetterNCM header spacing, menu auto-close on navigation, Home layout shifts, and scroll lag; optional toggles remove Now Playing bar flicker and hide Home promo banners, the pet icon, or selected sidebar tabs and red dots.

## Requirements

- NetEase Cloud Music 3.1.45+ on 64-bit Windows (tested on 3.1.46.205697; future client updates disable individual fixes when patched code changes).
- [BetterNCM 1.3.4](https://github.com/std-microblock/chromatic/releases/tag/1.3.4).

## Install

Download the `.plugin` file from [Releases](https://github.com/eepytofu/ncm-tweaks/releases), place it in your BetterNCM plugins folder (`C:\betterncm\plugins` by default), and restart NetEase Cloud Music.

Layout, navigation, and scroll fixes apply automatically; everything else can be toggled under BetterNCM -> NCM Tweaks (options marked "on restart" apply on next launch).

### Build from source

Requires a 64-bit MinGW-w64 `g++` compiler (for example from [WinLibs](https://winlibs.com/)).

1. Clone this repository into your BetterNCM dev plugins folder (`C:\betterncm\plugins_dev\ncm-tweaks` by default).
2. Close NetEase Cloud Music completely and build the native module:

```powershell
cd C:\betterncm\plugins_dev\ncm-tweaks
.\native\build.ps1
```

If `g++` is not in `PATH`, pass `-Gxx "path\to\g++.exe"` or set `$env:GXX`.

3. Launch NetEase Cloud Music.

## License

[GPL-3.0](LICENSE)
