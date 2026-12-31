# How NCM Tweaks works

[简体中文](how-it-works.md) | English

Technical breakdown of the bugs and overhead in NetEase Cloud Music 3.x and how NCM Tweaks fixes them. For install steps and a summary, see [README.en.md](../README.en.md).

> [!NOTE]
> Details below target NCM 3.1.45 to 3.1.46 (tested on 3.1.46.205697) with BetterNCM 1.3.4+. Native hooks ([backend.dll](../native/backend.cpp)) and bundle patches ([manifest.json](../manifest.json)) match unique signatures and are tiered by version:
> - 3.1.45 to 3.1.46: full support.
> - 3.1.0 to 3.1.44: compatibility mode. Matching native and bundle patches stay on, and settings marks the rest "Partial" or "Unavailable" (tested on 3.1.0.203271 with 18/25 and 3.1.15.204255 with 19/25 native patches, including all 10 audio timing fixes).
> - Other versions: native and bundle patches turn off automatically.

## Contents

- [Lyric timing and audio sync](#lyric-timing-and-audio-sync)
- [Idle wakeups, startup weight, and render churn](#idle-wakeups-startup-weight-and-render-churn)
- [Cache and database growth](#cache-and-database-growth)
- [Telemetry, promos, and push notifications](#telemetry-promos-and-push-notifications)
- [Background P2P upload](#background-p2p-upload)
- [NCM 3.x and BetterNCM bugs](#ncm-3x-and-betterncm-bugs)

## Lyric timing and audio sync

*Toggle: Fix lyric timing (on by default, live-toggleable).*

Lyrics drifting behind playback, jumping off after a seek, or landing in the wrong spot after reopening NCM (restoring your saved position triggers a seek on startup) come from five separate bugs stacked across the playback pipeline:

```mermaid
flowchart TD
    B["2. Audio decoder: divides seek target by 1000 twice"]
    C["3. Stream decode loop: skips post-seek PTS resync on streamed tracks"]
    D["4. DirectSound: stale ring-buffer cursors and write-thread race"]
    E["5. WASAPI: stale position on reset, ignores IAudioClock"]
    A["1. Lyric UI: RxJS auditTime(500) adds up to 500 ms of lag"]
    B --> C
    C --> D
    C --> E
    D --> A
    E --> A
```

### 1. A 500 ms throttle in the lyric UI

Both the main lyric view and the mini lyric view pipe playback progress through RxJS `auditTime(500)`. That drops intermediate ticks and adds up to half a second of lag before the UI even tries to move.

Two patches in [manifest.json](../manifest.json) replace those calls with a toggleable pass-through (`window.__ncmTweaksAudit`). When the fix is enabled, progress updates go straight through; turning it off restores a 500 ms throttle.

### 2. Dividing the seek target by 1000 twice

When you seek, the audio decoder skips decoded frames until it reaches the target timestamp. That target is already in seconds, yet the frame-read routine divides it by 1000.0 a second time:

```c
// seek_target is already in seconds, yet NCM divides by 1000.0 again:
while (frame_pts < seek_target / 1000.0) { // 120.0 -> 0.12, exits immediately
    skip_frame();
}
```

Because the skip loop exits right away, playback resumes from wherever the coarse seek landed instead of trimming down to the exact target timestamp. `backend.dll` NOPs that 8-byte floating-point divide instruction, and swaps the original bytes back on the decoder thread if you switch the toggle off.

### 3. Skipping timestamp resync on streamed tracks

After a seek, a conditional branch in the stream decode loop skips resyncing the presentation timestamp (PTS) base for cached and streamed audio sources, leaving reported playback time anchored to an old base. `backend.dll` NOPs that 2-byte jump so the PTS base always resyncs.

### 4. DirectSound cursor bugs and a render-thread race

On seek under DirectSound, NCM's reset zeroes `position_us` but leaves the internal ring-buffer cursors, wrap count, and played/written byte totals behind. Reset also runs without blocking the device write thread, which can hand DirectSound a stale pre-seek PCM buffer right after reset.

`backend.dll` hooks stream seek/check alongside DirectSound reset, wait, and write, serializing reset and write under one lock:

- `Reset` stops the buffer if it was playing, runs NCM's reset, and clears every cursor and byte counter.
- `WaitPlay` returns immediately while the buffer sits stopped and empty waiting for fresh post-seek audio, instead of blocking.
- `Write` drops stale pre-seek PCM chunks until the decoder confirms the seek (capped at 1.5 s so playback cannot stall).
- On the first fresh write, `Write` rewinds the hardware buffer position to 0, writes the new audio, re-reads the buffer pointer in case `DSERR_BUFFERLOST` recreated it, and restarts looping playback if it was playing before and has not been paused or stopped.

### 5. WASAPI stale position and missing hardware clock

Stock WASAPI reset only resets `IAudioClient` when playing or paused, and forgets to zero `position_us` and `bytes_written`. On top of that, `GetPosition` never reads WASAPI's `IAudioClock`, so the position reported to the UI drifts from what the audio hardware is actually playing.

Calling `IAudioClock` COM methods from arbitrary caller threads would risk races during device changes, so `backend.dll` splits the work across three hooks:

- `Reset` zeroes `position_us` and `bytes_written` (when the reset succeeded from playing or paused state) and marks the clock state to re-anchor.
- `Write` samples `IAudioClock::GetFrequency` and `GetPosition` on the audio render thread where the clock lives, scales deltas by the current playback speed so non-1x speeds stay accurate, writes the corrected time back into NCM's `position_us`, and re-anchors without jumping when an output endpoint hot-switches (like Bluetooth reconnecting).
- `GetPosition` reads that snapshot and, while playing, extrapolates forward between writes with `QueryPerformanceCounter`, clamped at 200 ms so a stalled render thread cannot run away.

## Idle wakeups, startup weight, and render churn

*Toggle: Reduce CPU & render overhead (on by default; startup hooks apply on restart).*

NCM 3.x runs on CEF 91 and leaves a surprising amount of Chromium, CSS, and React work running even when the window is covered or playback is paused.

### Chromium flags

- At launch, NCM appends `CalculateNativeWinOcclusion` to Chromium's disabled features list, telling CEF to keep compositing and firing timers at full speed even when the window is buried behind other apps. `backend.dll` NOPs out that append at startup so Chromium throttles occluded windows again.
- `backend.dll` hooks `OnBeforeCommandLineProcessing` to append `--num-raster-threads=2` (unless already passed on the command line), pinning Chromium's renderer raster pool at two threads instead of letting it scale up to four on many-core CPUs.

### Idle animations and backdrop blur

- The three waiting dots inside Listen Together covers and headers run infinite 2-second opacity animations that keep Chromium compositing frames even when hidden and idle. [src/ui.js](../src/ui.js) pauses them unless a waiting class is active.
- Song-title marquees pass `windowFocus: false` to NCM's animation visibility helper so they keep scrolling out of focus, and keep moving while playback is paused. A bundle patch flips `windowFocus` to `true`, and `src/ui.js` subscribes to NCM's Redux playback state (failing open if unbound) to pause marquees whenever music is paused.
- NCM applies `backdrop-filter` blur to tiny tags, duration badges, buttons on opaque backgrounds, and card hover masks that sit at `opacity: 0` at rest (forcing compositor readbacks for invisible layers), plus no-op `filter: brightness(1)` rules on resting card cover buttons. CSS strips those blurs and resting filters, enabling card mask blur only on `:hover`.

### Startup weight

- NCM's packaged stylesheets under `/pub/styles/` ship with inline base64 `/*# sourceMappingURL=data:... */` comments: over 3 MB across the 4 startup stylesheets, and over 14 MB across 122 of the 123 stylesheets in 3.1.46. `backend.dll` hooks the internal resource loader and strips those comments in-place from NCM's `/pub/styles/*.css` files before CEF parses them.
- On boot, NCM mounts the entire hidden Now Playing (vinyl) view even if you never open it, and BetterNCM eagerly mounts PluginMarket (triggering its React render and network fetches) while its settings overlay is closed. Two patches in [manifest.json](../manifest.json) defer mounting the vinyl body until first open, and [src/main.js](../src/main.js) wraps PluginMarket's `_getConfigElement` to return a lightweight placeholder until the BetterNCM manager actually opens.

### React and logging overhead

- `Typography` creates an unused `ResizeObserver` on mount (never calling `observe()`) and triggers extra `setState` / `forceUpdate` cycles even when native CSS ellipsis (`text-overflow: ellipsis` or `-webkit-line-clamp`) already handles truncation. When `canUseCSSEllipsis()` is true, mount and update patches skip the observer and extra re-renders, and `getDerivedStateFromProps` starts `isTruncated` at `false`.
- Every track row subscribes to playback state streams and schedules `setTimeout` plus `requestIdleCallback` on every playback or track update, even when that row's own active or playing state did not change. Patches skip unchanged states and cancel superseded timers and idle callbacks.
- The Listen Together store pipes every playback progress event through a 50 ms `throttleTime` before checking whether you are in a room. Gating on room state first keeps the throttle idle during solo playback.
- Home (Discover), Choice, and Choice VIP sit inside `react-activation` `KeepAlive` caches. Leaving a tab records every overflowing element even when its scroll offset is 0, then writes `scrollLeft` and `scrollTop` back on return, forcing a synchronous full-tree layout inside React's commit. A patch narrows that check to elements with a non-zero scroll offset.
- Across Home and Choice Vertical Zones (pages whose carousel container refs sit on the outer list), [src/ui.js](../src/ui.js) uses an `IntersectionObserver` to set `content-visibility: hidden` with measured heights on sections more than 400 px off-screen. Visible sections stay free of paint containment so carousel arrows and theme shadows do not clip, while cached tab returns skip off-screen style and layout work.
- Track lists default to `overscanRowCount: 10` (mounting around 23 rows synchronously) and eagerly render 4 hidden hover-only action buttons (download, favorite, comment, more) with large inline SVGs on every row. Patches cut default overscan to 3 rows and defer mounting each row's action buttons until hover, focus, or right-click.
- During scrolling, `XVirtualizedList` reads `offsetWidth` synchronously inside its render prop, `react-virtualized`'s `Grid` reads `_scrollingContainer.scrollLeft` even when unchanged at 0, and `AutoSizer`/`WindowScroller` rely on legacy `.resize-triggers` scroll sensors. Patches reuse `WindowScroller`'s cached width, skip no-op zero-scroll `Grid` reads, and swap `.resize-triggers` for native `ResizeObserver` (ignoring `display: none` collapses so cached lists stay mounted).
- Closed modals, image previews, `<Select>` dropdowns, and `<Tooltip>`/`<Popover>` instances force synchronous `getScrollbarWidth()`, `getBoundingClientRect()`, and `getComputedStyle()` reads while hidden. Patches defer those measurements until open.
- Audio Effects video cards attach capture-phase `window` scroll listeners calling `getBoundingClientRect()` on every scroll event despite already having an `IntersectionObserver`. A patch replaces the redundant scroll and resize listeners with a viewport `IntersectionObserver`.
- Vinyl's comment panel mounts dozens of unvirtualized `CommentCardWrapper` cards at once. [src/ui.js](../src/ui.js) applies `content-visibility: auto` strictly to those cards, leaving `CellMeasurer`-virtualized comment pages untouched.
- The mini-bar volume slider permanently holds a non-passive `document` `wheel` listener even while the volume popup is closed, forcing Chromium's compositor to wait on the main thread for every wheel scroll app-wide. A patch binds that listener only while the volume popup is open.
- Renderer `app.log` IPC calls return immediately, a 60-second heap-stats `crashCollect` interval is skipped, and `backend.dll` raises Chromium's `g_min_log_level` to `LOG_FATAL` (3) and intercepts its setter so routine `INFO`, `WARNING`, and `ERROR` chatter stops writing to `cloudmusic.elog`.

## Cache and database growth

*Toggle: Optimize cache & database (on by default; database mode changes on restart).*

### SQLite WAL mode for `webdb.dat`

NCM's `webdb.dat` database (which stores local API cache alongside recent play history and persisted UI state) runs in SQLite's default `DELETE` rollback journal mode, causing heavy full-file sync churn on frequent writes. `backend.dll` resolves NCM's internal `sqlite3_exec` and hooks NCM's database open routine, acting only on files named `webdb.dat` and leaving every other SQLite database untouched.

After saving the original `busy_timeout`, the hook switches journal mode and only applies the WAL tuning pragmas once SQLite confirms WAL is active, then puts the original `busy_timeout` back:

```sql
-- Wait out locks from other connections, then switch journal mode
PRAGMA busy_timeout=5000;
PRAGMA journal_mode=WAL;

-- Applied only after journal_mode confirms "wal"
PRAGMA synchronous=NORMAL;
PRAGMA journal_size_limit=4194304;
PRAGMA wal_autocheckpoint=200;
```

> [!NOTE]
> `synchronous=NORMAL` in WAL mode is safe across normal app crashes, though a sudden power loss can roll back the most recently committed writes to `webdb.dat`. Disable this toggle and restart NCM once to revert cleanly back to `DELETE` mode; the hook detects WAL mode and switches it back.

### Capping the 5,000-entry request cache

NCM's `preload#requestFallback` config defaults `maxCacheCountInLocal` to 5,000 cached API responses, letting the cache table balloon over time. Two patches in [manifest.json](../manifest.json) clamp that cap to at most 40 entries during flush and invalidation, and a third prunes an oversized cache 5 seconds after startup.

## Telemetry, promos, and push notifications

*Toggles: Block telemetry, Block promo popups, and Block desktop push toasts (all on by default; startup and native init hooks take full effect on restart).*

Blocking requests only in JavaScript misses a big slice of traffic because NCM splits reporting and popups across web scripts, renderer IPC, and native SDKs.

### Telemetry

- Early script and network filters ([manifest.json](../manifest.json), [src/telemetry.js](../src/telemetry.js)): a `<head>` hook drops NetEase tracking scripts (`musicapm`, `desktopApmSdk`, `music-corona`) before boot and dispatches a synthetic `load` event so loaders do not hang. `fetch` and `XMLHttpRequest` calls to telemetry hosts (`apm.music.163.com`, `clientlog*.music.163.com`, and similar) or beacon paths get a synthetic 200 `{}` response, and `navigator.sendBeacon` returns `true`.
- Renderer bundle patches: skip loading Dawn, `intervalLogStack`, and wAPM boot chunks, and short-circuit `app.statis`, `app.sendStatis`, `app.statisV2`, and `app.perfReport` IPC calls along with ad impression/click monitors, desktop activity reports, device-name uploads, Moyi silent remote log-pull RPCs, and top-toast click feedback.
- Share-link cleanup: strips `&uct2=`, `&userid=`, and `&from=` tracking parameters from NCM's share URL builder across Copy Link, WeChat QR, QQ, Qzone, and Weibo.
- Native hooks ([native/backend.cpp](../native/backend.cpp)): `backend.dll` drops native analytics (BI) batches before queueing, skips legacy `Log\Upload\bilog.zip.*` storage init, and makes the BI upload callback return success (`0`) so already-queued batches are discarded instead of retried forever. It also skips the native performance monitor and native APM wrapper init (so APM never opens its own SQLite database), and IAT-hooks the bundled network APM library's perf report and trigger calls.

### Promo popups and desktop push toasts

- For promo popups, renderer patches block auto-opened VIP cashiers (`iosCashierPopWindow`), ad-triggered send-VIP modals (`exposureCode`), and automatic renewal modals. They also return empty responses for ad SDK and popup RPCs (home global popup, cashier popup, and non-VIP listen-count popup). Native hooks drop VIP upsell system hints (type 1) and return `-1` from the 360 partner promo SDK loader, taking its missing-DLL path so the SDK never loads.
- For desktop push toasts, a renderer patch gates NCM's 30-minute recommendation push scheduler (live-toggleable), and the native system-hint hook drops hint types 2 (daily song recommendation), 3 (feature promo), and 4 (immersive push).

### Left untouched

- Yidun Watchman security checks (`acstatic-dun.*`, `ac.dun.163.com`, `watchman*.js`) stay unblocked. NCM wires them across its login and risk-control flows, so leaving them alone avoids breaking logins or captchas.
- Listen Together invites (native hint type 0) pass through normally.
- Manual VIP checkout still works because only automatic promo triggers are intercepted.

## Background P2P upload

*Toggle: Disable P2P upload (on by default; takes effect on restart).*

NCM bundles a Xunlei P2P streaming SDK that turns desktop clients into background peer uploaders. Before loading it, NCM checks whether the machine has at least 4 CPU cores. `backend.dll` hooks that check and returns `false`, sending NCM down its own built-in fallback path to stream audio straight from CDN without starting the P2P proxy or using your upload bandwidth.

## NCM 3.x and BetterNCM bugs

*Always active.*

### Stuck BetterNCM overlay and cramped header icons

- BetterNCM only listens to `hashchange`, whereas NCM 3.x navigates with React Router's `createMemoryHistory` and History API (`pushState`, `replaceState`, `popstate`). Clicking back, using mouse/keyboard back shortcuts, or switching sidebar tabs leaves the BetterNCM settings overlay stuck over the page. [src/ui.js](../src/ui.js) subscribes directly to NCM's router `history.listen(...)` (plus History API and back/sidebar click hooks) to close the overlay and restore the main view.
- BetterNCM injects its settings button into NCM's top-right icon bar with an `!important` 5 px gap that cramps the icons and shifts badges. Because CEF 91 predates CSS `:has()`, `src/ui.js` attaches a narrow `MutationObserver` scoped to `IconBar_` (so playback and lyric updates never wake it) to tag the BetterNCM wrapper, then CSS restores clean spacing and adds a subtle divider before the window controls.

### Home and Choice cover clipping and layout jumps

Home and Choice have four separate visual quirks:

1. Under `.new-home-style`, three-row song cards shrink `.cover-img` to 50 px with `overflow: hidden` while leaving the inner `<img>` at 64 px, slicing 14 px off the right and bottom of every cover (and leaving `.cover-mask` at an 8 px radius instead of 6 px). Podcast cards (`VoiceCardWrapper`) shrink to 72 px with a 6 px radius while leaving `.tapable` at 84 px and `.cover-mask` at 8 px, and audiobook cards resize 64x80 art to 56x62.5 without `object-fit: cover`. `src/ui.js` aligns those dimensions, radii, and `object-fit: cover`.
2. The featured recommendations block mounts as `null` while loading instead of rendering placeholders (and the daily card omits its `loading` prop). NCM Tweaks keeps the block mounted with 6 skeleton cards while loading and forwards `loading`.
3. The three-row track carousel's skeleton rows are shorter than the 84 px loaded cards, so CSS pins their row height to 84 px.
4. Across 8 view chunks, carousel width logic reads `document.querySelector(".right-container").offsetWidth`, which can grab a hidden `.remove-scroll` container and compute the wrong card count. The patches exclude `.remove-scroll` and fall back to the outer `RightContainer_` width minus padding.

### Now Playing lyric double-load, comment paging, and URL refresh stalls

1. The `async:lyric` model's `fetchLyric` checks `if (t === j) return` to avoid refetching the current song, but its assignment at the bottom (`U && (j = E)`) only runs for local files and never records online track IDs. Hovering the mini-bar cover triggers the first fetch with `j` still empty, and clicking to open Now Playing fires a second fetch when its 400 ms open animation finishes (`opened`), resetting `isLoading` to `true` (flashing a spinner) and hitting the lyric API again. NCM Tweaks sets `j = t` for online tracks, keeps confirmed 200 no-lyric responses cached while leaving failures clear for retry, and drops late responses if `playing.onlineResourceId` has moved on.
2. On songs without translations or scrolling, the contribute-tip wrapper (`LyricContribuleTipContainer`) returns a `React.Fragment` while sliding open and switches its root element to a `<div>` once opened, forcing React to unmount and remount the entire `ul.lyric` tree. The patch keeps a stable `<div>` wrapper and toggles only its class and tip child.
3. Now Playing's comment feed `IntersectionObserver` has no in-flight lock and no `.catch()`, so bouncing near the bottom fires duplicate requests at the same offset (appending duplicate comments) and any failed page leaves the spinner stuck forever; the initial fetch also lacks a stale-`threadId` check when switching tracks. The patch adds an in-flight lock, error reset, and cleanup guard.
4. When native audio hits an expired or 403 CDN URL, it asks JS via `subScribeRequestRefreshSongUrl` and waits up to 3 seconds for `setRefreshSongUrlResult`, but the `catch` block only logs without replying (and empty responses throw while destructuring `t`). The patch replies with an empty URL result on error or empty data so playback recovers immediately.

### Lyric `style.cssText` growth and leaked search timer

On every lyric line update, NCM appends the new custom properties onto the end of the existing inline style string instead of updating them in place, so the attribute grows indefinitely:

```js
// Stock NCM (grows on every line change)
el.style.cssText = `${el.style.cssText};--top: ${top}px;--bottom: ${bottom}px;`;

// Patched
el.style.setProperty("--top", top + "px");
el.style.setProperty("--bottom", bottom + "px");
```

Separately, the search bar's rotating placeholder creates a `setInterval` that never gets cleared on unmount, and can even respawn if an in-flight promise settles after cleanup. NCM Tweaks clears the interval on cleanup and guards the async respawn.

### Sidebar boot flash, blocking wheel scroll, and wrapper allocations

- During auto-login on startup, NCM clears `starPlaylistId`, `favPlaylist`, and `favPlaylistIdsMap` right before fetching them again, making your playlists disappear and pop back in. NCM Tweaks skips that wipe when restoring an existing session.
- Five `wheel` listeners that never call `preventDefault()` (two `stopPropagation` wrappers, Vinyl's comment scroller, the main scroll-recovery listener, and Discover's dropdown close listener on `document`) run without `{ passive: true }`, forcing Chromium to wait on the main thread before scrolling. The patches mark all five passive.
- `react-activation`'s `React.createElement` wrapper allocates three temporary arrays per call across the entire app. The patch forwards `arguments` directly with zero allocations.
- The mini-bar's `minibar-shown` `useEffect` depends on the current track object (`[y]` / `[m]`) even though it only reads `!!y` / `!!m`, so every track change removes and re-adds the `minibar-shown` class on `<html>` and forces a full-document style recalculation. Narrowing the dependency to `[!!y]` / `[!!m]` keeps the class untouched across song switches.
