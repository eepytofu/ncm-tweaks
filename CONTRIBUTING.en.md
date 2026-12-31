# Contributing

[简体中文](CONTRIBUTING.md) | English

I maintain this plugin in my spare time. Small, focused bug fixes are always welcome as PRs. For new features or bigger rewrites, open an issue first before spending time coding.

If a PR is unverified, huge, or hard to follow, I may close it without a full review. Paywall or DRM bypasses are out of scope. Contributions are licensed under [GPL-3.0](LICENSE).

## Language

Chinese and English are both fine in issues, PRs, and comments. I'm not a native Chinese speaker, so plain, direct wording helps a lot. You don't need to feed a short Chinese note into AI just to stretch it into a formal English essay. Please keep code comments in English.

## Dev setup and layout

- `src/` holds plain JS injected straight into NCM (no build step), loaded in the order listed in `manifest.json` under `injects.Main`.
- `manifest.json` holds metadata, supported NCM version bounds, and web-bundle replacements (`hijacks`).
- `native/backend.cpp` is the C++20 native plugin, built with `native/build.ps1`. Leave `backend.dll` and `.plugin` out of git; CI builds them on release.
- `tools/check-upgrade.py` checks `hijacks` anchors and JS syntax. `tools/check-runtime.html` runs offline checks for settings, panel copy, DOM hooks, and telemetry filters.

To test locally, clone or junction this repo into BetterNCM's dev plugins folder (`C:\betterncm\plugins_dev\ncm-tweaks` by default). If you edit `native/backend.cpp`, quit NetEase Cloud Music completely first so `backend.dll` isn't locked, then build with 64-bit MinGW-w64 `g++` (zero warnings under `-Wall -Wextra`):

```powershell
cd C:\betterncm\plugins_dev\ncm-tweaks
.\native\build.ps1
```

Pass `-Gxx "path\to\g++.exe"` or set `$env:GXX` if `g++` isn't in `PATH`.

A few codebase rules:

- One fix per PR. Skip unrelated formatting changes.
- In `src/ui.js`, stay friendly to NCM 3.x themes. Avoid `!important` unless you're overriding BetterNCM's own `!important` rules, inline styles, or wiring an opt-in hide toggle.
- In `src/telemetry.js`, never block NetEase Yidun Watchman login or security endpoints (`acstatic-dun.*`, `ac.dun.163.com`, `watchman*.js`).
- New settings need both `zh` and `en` text in `src/panel.js` and test coverage in `tools/check-runtime.html`.
- Keep `ncm-version-req`, the union of the `hijacks` ranges, and the version check in `native/backend.cpp` in sync. Only add builds you tested live to the full-support range; older builds go in the compatibility range. Don't bump the plugin version in `manifest.json` or `src/settings.js` in normal PRs.
- Use UTF-8 with LF line endings.

## Verification

"Compiles" or "works for me" isn't enough on its own. GitHub Actions CI automatically checks `manifest.json`, syntax, `tools/check-runtime.html`, and a zero-warning `backend.dll` build on every PR, while live NCM verification is still up to you. Before opening a PR:

1. Run `python tools/check-upgrade.py --syntax` (needs Python 3 and Node.js) against your installed NCM build and make sure every hijack matches uniquely with no syntax errors. It picks the matching hijack range automatically; pass `--ncm-version X.Y.Z` or `--all-ranges` to check another range.
2. Open `tools/check-runtime.html` in a browser and check that it shows `PASS`.
3. Load the plugin live from `plugins_dev` in NetEase Cloud Music and include:
   - Your exact NCM build (e.g. 3.1.46.205697) and BetterNCM version (e.g. 1.3.4).
   - What you tested and what happened.
   - Proof: `__ncmTweaks.debug()` output from DevTools or logs for runtime/native changes, or before/after screenshots for UI tweaks.

## AI usage

Using AI to help write code, translate, or draft a PR description is fine, and there's no model blocklist. Use whatever model you have access to. Just mention briefly in the PR where AI helped.

Keep PR descriptions short and concrete. Unsupervised agent PRs aren't welcome here: read every line of your diff, run the live checks yourself, and reply to review questions in your own words rather than pasting AI responses.
