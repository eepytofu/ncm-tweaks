# NCM Tweaks

[简体中文](README.md) | English

A BetterNCM plugin for NetEase Cloud Music 3.x on Windows for lyric sync, performance, privacy, and UI cleanup.

## What it does

- Keeps lyrics in sync during playback, seeking, and app restarts.
- Cuts idle CPU/GPU wakeups, startup weight, and page-switch/list stutter by pausing hidden animations, restoring window occlusion throttling, deferring Now Playing until first open, trimming redundant layout and render work, and muting routine logs.
- Switches only `webdb.dat` to bounded SQLite WAL mode and caps local request cache growth.
- Blocks trackers, usage logs, ad metrics, performance reporting, and remote log pulls, and strips tracking parameters from shared links; stops VIP popups, automatic renewal prompts, 360 promos, and daily/feature push toasts (keeps Listen Together invites and manual VIP checkout).
- Disables the Xunlei P2P background proxy so audio streams directly instead of using your upload bandwidth.
- Fixes BetterNCM and NCM 3.x UI and playback bugs (header spacing, stuck overlay on navigation, Home/Choice cover clipping and layout shifts, Now Playing lyric double-loading, comment paging glitches, expired-URL stalls, and more); optional toggles remove Now Playing bar flicker and hide Home/Choice promo banners, the pet icon, or selected sidebar tabs and red dots.

For a technical breakdown of the underlying NCM bugs and how each fix works, see [How it works](docs/how-it-works.en.md).

## Requirements

- NetEase Cloud Music 3.1.0 to 3.1.46 on 64-bit Windows:
  - 3.1.45 to 3.1.46 get full support (everything enabled; live-verified on 3.1.46.205697).
  - 3.1.0 to 3.1.44 run in compatibility mode: UI tweaks and every native patch that matches still work, and anything that needs 3.1.45+ shows as Partial or Unavailable in Settings (live-verified on 3.1.0.203271 and 3.1.15.204255).
  - Other untested versions automatically disable native patches and hijacks.
- [BetterNCM 1.3.4](https://github.com/std-microblock/chromatic/releases/tag/1.3.4).

## Notes

- The native module (`backend.dll`) installs in-process audio, performance, database, telemetry/popup, and P2P hooks/patches across NCM 3.1.0 to 3.1.46. Each patch matches a unique signature and skips cleanly if absent.
- Native feature flags are stored in `HKCU\Software\NcmTweaks\disabledFeatures` (uninstalling the plugin does not remove this key).
- "Optimize cache & database" (enabled by default) switches `webdb.dat` to SQLite WAL mode with `synchronous=NORMAL` (a sudden power loss can roll back the most recently committed writes). Disable the toggle and restart once before uninstalling to revert `webdb.dat` back to `DELETE` journal mode.

## Install

Download the `.plugin` file from [Releases](https://github.com/eepytofu/ncm-tweaks/releases), place it in your BetterNCM plugins folder (`C:\betterncm\plugins` by default), and restart NetEase Cloud Music.

Layout, navigation, and scroll fixes apply automatically; everything else can be toggled under BetterNCM -> NCM Tweaks (options that note a restart take effect on next launch).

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
