# NCM Tweaks

[简体中文](README.md) | English

A BetterNCM plugin for lyric sync, performance, privacy, and client bug fixes.

## Features

- Keeps lyrics in sync during playback, seeking, and app restarts.
- Cuts idle CPU/GPU wakeups, startup overhead, and scroll/tab-switch stutter.
- Switches `webdb.dat` to SQLite WAL mode and caps the local request cache.
- Blocks telemetry, remote log pulls, and tracking parameters in share links.
- Stops VIP/360 popups and desktop push toasts (keeps Listen Together invites and manual checkout).
- Disables the Xunlei P2P background uploader so audio streams directly.
- Fixes BetterNCM and NCM 3.x bugs (stuck overlays, cramped headers, cover clipping, lyric double-loading, and more).
- UI tweaks (off by default): stop Now Playing bar flicker, hide promo banners, hide the pet icon, and clean up the sidebar.

See [How it works](docs/how-it-works.en.md) for the full breakdown.

## Requirements

- NetEase Cloud Music 3.1.0 to 3.1.46 on 64-bit Windows:
  - 3.1.45 to 3.1.46: full support (tested on 3.1.46.205697).
  - 3.1.0 to 3.1.44: compatibility mode, with unsupported items marked "Partial" or "Unavailable" in settings (tested on 3.1.0.203271 and 3.1.15.204255).
  - Other versions automatically disable native and bundle patches.
- [BetterNCM 1.3.4+](https://github.com/std-microblock/chromatic/releases/tag/1.3.4).

## Install

Install from BetterNCM PluginMarket, or put the `.plugin` file from [Releases](https://github.com/eepytofu/ncm-tweaks/releases) into your BetterNCM plugins folder (`C:\betterncm\plugins` by default), then restart NetEase Cloud Music.

Bug fixes apply automatically. Everything else can be toggled under BetterNCM -> NCM Tweaks.

### Build from source

Requires 64-bit MinGW-w64 `g++` (for example from [WinLibs](https://winlibs.com/)). Clone into your BetterNCM dev plugins folder (`C:\betterncm\plugins_dev\ncm-tweaks` by default), quit NetEase Cloud Music completely, and build the native module:

```powershell
cd C:\betterncm\plugins_dev\ncm-tweaks
.\native\build.ps1
```

If `g++` is not in `PATH`, pass `-Gxx "path\to\g++.exe"` or set `$env:GXX`.

## Notes

- The native module (`backend.dll`) patches NCM in memory using unique signatures and skips any patch that does not match.
- Native feature flags are stored in `HKCU\Software\NcmTweaks\disabledFeatures` (uninstalling the plugin does not remove this key).
- "Optimize cache & database" is on by default and sets `webdb.dat` to WAL with `synchronous=NORMAL`, so a sudden power loss can roll back the most recent writes. Turn it off and restart once before uninstalling to revert `webdb.dat` to `DELETE` mode.

## Contributing

Issues and pull requests are welcome. See [CONTRIBUTING.en.md](CONTRIBUTING.en.md) for setup and verification steps.

## License

[GPL-3.0](LICENSE)
