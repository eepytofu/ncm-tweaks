# NCM Tweaks

[简体中文](README.md) | English

A BetterNCM plugin for NetEase Cloud Music 3.x on Windows for lyric sync, performance, privacy, and UI cleanup.

![NCM Tweaks settings panel](docs/settings.webp)

## What it does

- Keeps lyrics in sync during playback, seeking, and app restarts.
- Cuts idle CPU/GPU wakeups by pausing hidden animations, restoring window occlusion throttling, deferring Now Playing until first open, and muting debug logs.
- Switches only the `webdb.dat` cache database to bounded SQLite WAL mode and caps local request cache growth.
- Blocks trackers, usage logs, ad metrics, and performance reporting; stops VIP popups, automatic renewal prompts, 360 promos, and daily/feature push toasts (keeps Listen Together invites and manual VIP checkout).
- Disables the Xunlei P2P background proxy so audio streams directly instead of using your upload bandwidth.
- Fixes BetterNCM header spacing, menu auto-close on navigation, Home layout shifts, and scroll lag; optional toggles remove Now Playing bar flicker and hide Home/Choice promo banners, the pet icon, or selected sidebar tabs and red dots.

For a technical breakdown of the underlying NCM bugs and how each fix works, see [How it works](docs/how-it-works.en.md).

## Requirements

- NetEase Cloud Music 3.1.46 on 64-bit Windows (tested on 3.1.46.205697; native patches and hijacks disable automatically on untested versions).
- [BetterNCM 1.3.4](https://github.com/std-microblock/chromatic/releases/tag/1.3.4).

## Notes

- The native module (`backend.dll`) installs in-process audio, performance, and P2P hooks/patches, gated to NCM 3.1.46.
- Native feature flags are stored in `HKCU\Software\NcmTweaks\disabledFeatures` (uninstalling the plugin does not remove this key).
- "Optimize cache & database" (enabled by default) switches `webdb.dat` to SQLite WAL mode with `synchronous=NORMAL` (trading power-loss durability on cache writes). Disable the toggle and restart once before uninstalling to revert `webdb.dat` back to `DELETE` journal mode.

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

## Contributing

Issues and pull requests are welcome. See [CONTRIBUTING.en.md](CONTRIBUTING.en.md) for setup and verification steps.

## License

[GPL-3.0](LICENSE)
