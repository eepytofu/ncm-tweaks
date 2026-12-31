# 实现原理

简体中文 | [English](how-it-works.en.md)

本文记录 Windows 版网易云音乐 3.x 在播放同步、后台开销、缓存、遥测与界面上的实际问题，以及 NCM Tweaks 对应的修复方式。安装步骤与功能概览见 [README.md](../README.md)。

> [!NOTE]
> 以下完整细节均对应网易云音乐 3.1.45〜3.1.46（已在 3.1.46.205697 实测）与 BetterNCM 1.3.4。原生补丁（[backend.dll](../native/backend.cpp)）与前端替换规则（[manifest.json](../manifest.json)）均按唯一特征码匹配，并按客户端版本分层生效：
> - 3.1.45〜3.1.46：全部启用。
> - 3.1.0〜3.1.44：兼容模式。命中唯一特征码的原生补丁及仍然匹配的前端规则照常生效，其余功能在设置页标为「部分生效」或「暂不可用」（已在 3.1.0.203271 实测命中 18/25 项、3.1.15.204255 实测命中 19/25 项原生补丁，均含全部 10 项音频时钟修复）。
> - 其他版本（3.1.0 以前或尚未验证的新版）：自动停用原生补丁与劫持规则。

## 目录

- [歌词同步与音频时钟](#歌词同步与音频时钟)
- [待机开销与渲染性能](#待机开销与渲染性能)
- [缓存与数据库优化](#缓存与数据库优化)
- [遥测与推广通知拦截](#遥测与推广通知拦截)
- [P2P 后台上传](#p2p-后台上传)
- [客户端与 BetterNCM 兼容修复](#客户端与-betterncm-兼容修复)

---

## 歌词同步与音频时钟

*对应开关：修复歌词同步偏移（默认开启，可实时切换）。*

播放时歌词落后、拖动进度条后错位，或者重启客户端恢复上次进度时歌词跑偏（启动恢复进度本身就会触发一次 seek），背后是从解码器、输出后端到前端界面层层叠加的五个 bug：

```mermaid
flowchart TD
    B["2. 音频解码器：拖动进度目标被重复除以 1000"]
    C["3. 流式解码循环：seek 后跳过时间戳基准同步"]
    D["4. DirectSound：重置漏清游标且与写入线程竞态"]
    E["5. WASAPI：重置漏清位置且未读取硬件时钟"]
    A["1. 歌词界面：RxJS auditTime(500) 额外引入最高 500 ms 延迟"]
    B --> C
    C --> D
    C --> E
    D --> A
    E --> A
```

### 1. 歌词界面人为限流 500 ms

主歌词页和迷你歌词页都将播放进度流经过 RxJS 的 `auditTime(500)` 处理，直接丢弃中间的进度推送，界面还没动就先多出最多半秒延迟。

[manifest.json](../manifest.json) 中的两处替换把它们换成了可动态开关的直通操作符（`window.__ncmTweaksAudit`）：开启时进度更新直接透传，关闭时恢复 500 ms 节流。

### 2. 解码器把 seek 目标除以了两次 1000

拖动进度条后，解码器会持续跳过解码出的音频帧，直到时间戳追上目标位置。目标时间戳本来就已经是秒，但读帧逻辑又把它除以了一次 1000.0：

```c
// seek_target 本身单位就是秒，客户端却又除了一次 1000.0：
while (frame_pts < seek_target / 1000.0) { // 120.0 -> 0.12，循环立刻退出
    skip_frame();
}
```

跳过循环瞬间退出后，音频会直接从粗定位的位置开始播放，而不是精准对齐到目标时间。`backend.dll` 将这条 8 字节浮点除法指令替换为 NOP；若关闭开关，会在解码线程上安全还原原始字节。

### 3. 在线与缓存曲目跳过 seek 后时间戳基准同步

拖动进度条后，流式解码循环里有一个条件跳转，会跳过在线与缓存音频源的 PTS 基准重新同步，导致上报的播放时间仍锚定在旧基准上。`backend.dll` 将这 2 字节跳转 NOP 掉，确保每次 seek 后都重新对齐 PTS 基准。

### 4. DirectSound 漏清游标与写入线程竞态

在 DirectSound 后端下触发 seek 时，客户端的重置函数只清零了 `position_us`，却忘了清理内部环形缓冲区的读写游标、回绕计数以及已播放/已写入字节统计。同时，重置操作没有与音频输出写入线程互斥，写入线程可能在重置刚完成时又把一块旧的 seek 前 PCM 数据塞进缓冲区。

`backend.dll` 同时挂钩了音频流的 seek/检查函数以及 DirectSound 的重置、等待与写入接口，用同一把锁串行化重置与写入：

- `Reset` 若缓冲区正在播放则先停止，调用原重置逻辑后彻底清零所有游标和字节计数器。
- `WaitPlay` 当缓冲区为等待 seek 后新数据而主动处于停止空置状态时直接返回，不再空等。
- `Write` 在解码器确认 seek 完成前丢弃残留的旧 PCM 数据（附带 1.5 s 超时保护，避免异常情况下卡死播放）。
- 收到 seek 后的首次新数据时，`Write` 将硬件缓冲区位置归零，写入新音频，重新读取缓冲区指针（防止 `DSERR_BUFFERLOST` 重建对象后使用悬空指针），并在原本处于播放且当前未暂停/停止时恢复循环播放。

### 5. WASAPI 位置残留与缺少硬件时钟

原版 WASAPI 的重置函数只会在播放或暂停状态下重置 `IAudioClient`，并且漏掉了清零 `position_us` 和 `bytes_written`。更关键的是，`GetPosition` 从未查询 WASAPI 的 `IAudioClock`，导致前端拿到的时间逐渐偏离声卡实际输出进度。

直接在任意调用线程访问 `IAudioClock` COM 接口会在切换音频设备时带来竞态风险，因此 `backend.dll` 把逻辑拆到三个钩子里：

- `Reset` 在播放或暂停状态重置成功后，补清 `position_us` 和 `bytes_written`，并标记时钟状态需要重新锚定。
- `Write` 仅在持有时钟对象的音频渲染线程内读取 `IAudioClock::GetFrequency` 与 `GetPosition`，按当前倍速累计时间增量（保证非 1x 倍速同样准确），把修正后的位置回写到客户端的 `position_us`，并在蓝牙重连等输出设备热切换时无跳变重新锚定。
- `GetPosition` 读取渲染线程保存的快照；播放状态下使用 `QueryPerformanceCounter` 在两次写入之间平滑外推（上限 200 ms，避免渲染线程卡顿导致进度跑飞）。

---

## 待机开销与渲染性能

*对应开关：降低后台与渲染开销（默认开启，部分启动期钩子需重启生效）。*

网易云音乐 3.x 基于 CEF 91，即使窗口被遮挡或处于暂停状态，仍有不少 Chromium、CSS 和 React 任务在后台空转。

### Chromium 启动参数

- 启动时客户端主动往 Chromium 的禁用特性列表里追加了 `CalculateNativeWinOcclusion`，导致窗口被其他应用完全挡住时 CEF 依然照常合成和跑定时器。`backend.dll` 在启动期 NOP 掉这处追加，恢复 Chromium 原生的窗口遮挡节流。
- `backend.dll` 挂钩 `OnBeforeCommandLineProcessing`，在命令行未显式指定时追加 `--num-raster-threads=2`，将渲染器光栅化线程池固定在 2 个线程，避免多核 CPU 上默认拉到 4 个线程。

### 无效动画与多余模糊

- 一起听封面与头像里的三个呼吸点使用无限循环的 2 秒透明度动画，即使元素不可见、也未处于等待状态，依然会驱动 Chromium 持续合成画面。[src/ui.js](../src/ui.js) 在非等待状态下将其动画暂停。
- 歌名滚动跑马灯向动画控制逻辑传了 `windowFocus: false`，导致窗口切到后台后仍在滚动，且暂停播放时也不会停下。前端补丁把 `windowFocus` 改为 `true`，`src/ui.js` 同时订阅客户端 Redux 的播放状态（未绑定时默认放行），暂停播放时自动停掉跑马灯动画。
- 客户端给大量小标签、时长角标、不透明底色按钮以及静置时 `opacity: 0` 的卡片悬停遮罩加了 `backdrop-filter` 毛玻璃模糊（强迫合成器对不可见图层做读回），同时还给静止状态下的卡片封面按钮写了无实际效果的 `filter: brightness(1)`。CSS 移除了这些多余模糊与静置滤镜，仅在 `:hover` 时才启用卡片遮罩模糊。

### 启动体积与延迟挂载

- 网易云在生产环境的 `/pub/styles/` 样式表里直接打包进了巨大的 base64 `/*# sourceMappingURL=data:... */` 注释：3.1.46 中启动时加载的 4 份样式表就超过 3 MB，全部 122 份打包样式表合计超过 14 MB。`backend.dll` 挂钩内部资源加载器，仅针对客户端自身的 `/pub/styles/*.css`，在交给 CEF 解析前原地剥离这些注释。
- 客户端启动时会立刻挂载完整的播放页（黑胶页）DOM，哪怕你根本没打开它；BetterNCM 也会在插件管理浮层关闭时抢先渲染 PluginMarket 并拉取网络数据。[manifest.json](../manifest.json) 中的两处补丁将黑胶页主体推迟到首次打开时再挂载，[src/main.js](../src/main.js) 则包装了 PluginMarket 的 `_getConfigElement`，先返回轻量占位节点，直到真正打开 BetterNCM 管理面板再渲染真实内容。

### React 与日志开销

- 客户端的 `Typography` 组件即使在原生 CSS 截断（单行 `text-overflow: ellipsis` 或多行 `-webkit-line-clamp`）即可胜任时（无需复制、展开、自定义 `expandText` 或后缀的普通末尾省略号），仍会在挂载时创建一个从未调用过 `observe()` 的 `ResizeObserver`，并在挂载与文本更新时触发多余的 `setState` / `forceUpdate` 重渲染。挂载与更新补丁在 `canUseCSSEllipsis()` 为真时直接跳过创建观察器与这些冗余重渲染，`getDerivedStateFromProps` 补丁内联了同样判断，让 `isTruncated` 初始即为 `false`，无需依赖 `getEllipsisState()` 事后重置。
- 每条歌曲行都订阅了播放状态流，每次播放状态或曲目切换都会安排 `setTimeout` 加 `requestIdleCallback`，即使该行自身的当前曲目或播放状态完全没变。NCM Tweaks 过滤掉未变化的状态，并取消被覆盖的旧定时器与空闲回调。
- 一起听模块先把所有播放进度事件送进 50 ms `throttleTime`，之后才检查当前有没有加入一起听房间。在 `throttleTime` 之前先判断房间状态后，单人听歌时只做一次轻量检查，不会再反复启停节流计时器。
- 推荐、精选与黑胶专区包在 `react-activation` 的 `KeepAlive` 里，离开页面时会遍历全树并把所有存在溢出尺寸的元素记入滚动位置列表（即使滚动偏移全是 0），切回时再逐个回写 `scrollLeft` / `scrollTop`，在 React 提交阶段强行触发整页重算与布局。补丁将滚动记录收窄到真正滚过（`scrollLeft` 或 `scrollTop` 非 0）的容器；同时 [src/ui.js](../src/ui.js) 用 `IntersectionObserver` 为推荐与专区子页（轮播容器 ref 位于外层列表节点上的多分区页）中位于视口外超过 400 px 的分区设置 `content-visibility: hidden` 和实测高度，保持可见分区不加任何容器裁剪（不裁切轮播左右箭头与第三方主题阴影），切回缓存页时不再对屏外分区重做样式与布局。
- 歌单虚拟列表默认多渲染 10 行屏外缓冲区（`overscanRowCount: 10`，默认窗口高度下约 23 行高开销曲目 DOM），且每行都会在未悬停时预先挂载 4 个隐藏的操作按钮（下载、收藏、评论、更多）及其大段内联 SVG（默认 `display: none`）。滚动过程中，`XVirtualizedList` 会在渲染函数里同步读取滚动容器的 `offsetWidth`，`react-virtualized` 的 `Grid` 会在挂载和每次纵向滚动更新时于 `scrollLeft` 为 0 的情况下读取 `_scrollingContainer.scrollLeft`，`AutoSizer` 与 `WindowScroller` 则依赖旧式 `.resize-triggers` 滚动探测元素做连续读写回流。补丁将默认缓冲区收紧到 3 行、把曲目行悬停按钮推迟到悬停/聚焦/右键时再挂载、复用 `WindowScroller` 缓存的宽度、跳过 `Grid` 挂载与更新中为 0 且未变化的滚动读取，并将 `.resize-triggers` 替换为原生 `ResizeObserver`（忽略 `display: none` 引起的 0 尺寸回调，避免缓存页里的虚拟列表被误卸载）。
- 隐藏状态的弹窗、图片预览、下拉框（`Select`）与气泡提示（`Tooltip`/`Popover`）会在挂载或更新时同步触发 `getScrollbarWidth()`、`getBoundingClientRect()` 与 `getComputedStyle()` 测量；音效页视频卡片在已有 `IntersectionObserver` 的情况下仍额外挂载了 `window` 捕获阶段 `scroll` 监听并在每次滚动时同步调用 `getBoundingClientRect()`；播放页评论区会一次性挂载数十张未虚拟化的 `CommentCardWrapper` 卡片。补丁将隐藏弹窗、下拉框与气泡提示的测量推迟到打开前，将音效页卡片冗余的滚动/缩放监听替换为视口 `IntersectionObserver`；[src/ui.js](../src/ui.js) 也仅为播放页内未虚拟化的 `CommentCardWrapper` 启用 `content-visibility: auto`，保留使用 `CellMeasurer` 的独立评论页不受影响。
- 底部播放栏音量条在浮层关闭时仍常驻非 passive 的 `document` `wheel` 监听，迫使整个客户端每次滚轮都等待主线程。补丁将其改为仅在音量浮层打开时挂载。
- 开启性能优化后，前端 `app.log` IPC 调用直接短路返回、跳过每 60 秒轮询上报堆内存的 `crashCollect` 定时器；原生侧 `backend.dll` 将 Chromium 的 `g_min_log_level` 提高到 `LOG_FATAL`（3）并拦截修改入口，阻止常规 `INFO`、`WARNING`、`ERROR` 日志不断刷盘写入 `cloudmusic.elog`。

---

## 缓存与数据库优化

*对应开关：优化缓存与数据库（默认开启，数据库模式变更需重启生效）。*

### 对 `webdb.dat` 启用有界 SQLite WAL 模式

网易云的 `webdb.dat` 数据库（存放本地接口缓存、近期播放记录以及持久化的界面状态）默认使用 SQLite 的 `DELETE` 回滚日志模式，高频写入时容易产生大量整文件同步开销。`backend.dll` 解析客户端内置的 `sqlite3_exec` 并挂钩数据库打开入口，但仅对文件名为 `webdb.dat` 的数据库生效，不碰其他任何 SQLite 数据库。

钩子会先保存原有的 `busy_timeout`，切完日志模式并确认 SQLite 确实进入 WAL 后再应用写入优化参数，最后还原原来的 `busy_timeout`：

```sql
-- 临时拉长锁等待时间，切换日志模式为 WAL
PRAGMA busy_timeout=5000;
PRAGMA journal_mode=WAL;

-- 仅在 journal_mode 确认返回 "wal" 后执行
PRAGMA synchronous=NORMAL;
PRAGMA journal_size_limit=4194304;
PRAGMA wal_autocheckpoint=200;
```

> [!NOTE]
> WAL 模式下开启 `synchronous=NORMAL` 在程序普通崩溃时是安全的，但遇到系统突然断电可能会回滚 `webdb.dat` 中最近刚提交的写入。如需恢复默认 `DELETE` 模式，关闭该开关并重启一次网易云即可，钩子检测到 WAL 后会自动切回。

### 限制 5,000 条本地接口缓存上限

客户端的 `preload#requestFallback` 配置默认把 `maxCacheCountInLocal` 设成 5,000 条，长期使用会让缓存表不断膨胀。[manifest.json](../manifest.json) 中的两处补丁在落盘与清理阶段将上限压到不超过 40 条，第三处补丁在开关启用且已有缓存超过 40 条时，于启动 5 秒后触发一次清理。

---

## 遥测与推广通知拦截

*对应开关：拦截遥测上报、拦截推广弹窗、拦截桌面推荐通知（均默认开启，启动期与原生初始化钩子需重启后完全生效）。*

只在网页层拦请求会漏掉大量上报，因为网易云的埋点与弹窗同时分散在前端脚本、渲染进程 IPC 和原生 SDK 中。

### 遥测拦截

- 前端层（[manifest.json](../manifest.json)、[src/telemetry.js](../src/telemetry.js)）在 `app.html` `<head>` 阶段抢先拦截脚本插入，阻止网易系追踪脚本（`musicapm`、`desktopApmSdk`、`music-corona`）加载并派发合成的 `load` 事件防止调用方卡住。对已知遥测域名（如 `apm.music.163.com`、`clientlog*.music.163.com` 等）与埋点路径，`fetch` 和 `XMLHttpRequest` 返回伪造的 200 `{}` 响应，`navigator.sendBeacon` 直接返回 `true`。前端补丁同时跳过 Dawn、`intervalLogStack` 和 wAPM 启动 chunk，短路 `app.statis`、`app.sendStatis`、`app.statisV2` 与 `app.perfReport` IPC 以及广告曝光/点击监控、桌面活动上报、设备名上传、Moyi 远程静默捞日志接口与首页顶部提示点击回传，并在分享链接构造处去除复制链接、微信二维码、QQ、QQ 空间与微博链接中的 `&uct2=`、`&userid=` 和 `&from=` 追踪参数。
- 原生层（[native/backend.cpp](../native/backend.cpp)）由 `backend.dll` 在入队前丢弃网易原生分析（BI）日志批次，短路旧版 `Log\Upload\bilog.zip.*` 存储初始化，让 BI 上传回调直接返回成功（`0`）以便抛弃历史积压批次而不是无限重试；同时跳过原生性能监控器和原生 APM 封装初始化（避免其打开独立 SQLite 库），并通过 IAT 钩子拦下内置网络 APM 库的性能上报与触发接口。

### 推广弹窗与桌面推荐通知

- 推广弹窗方面，前端补丁拦截自动弹出的 VIP 收银台（`iosCashierPopWindow`）、广告触发的赠会员弹窗（`exposureCode`）及自动续费弹窗，并对广告 SDK 与弹窗接口（首页全局弹窗、收银台弹窗、非会员听歌数弹窗）返回空数据。原生钩子丢弃 VIP 推销系统提示（类型 1），并让 360 合作推广 SDK 加载器直接返回 `-1`（走客户端自身的缺 DLL 分支，根本不加载合作 SDK）。
- 桌面推荐通知方面，前端补丁接管每 30 分钟运行一次的推荐推送定时器（支持实时开关），原生系统提示钩子丢弃每日推荐（类型 2）、功能推广（类型 3）与沉浸式推送（类型 4）。

### 刻意保留不拦截的部分

- 网易易盾（Yidun Watchman）风控与安全校验域名及脚本（`acstatic-dun.*`、`ac.dun.163.com`、`watchman*.js`）保留放行。客户端在登录和账号风控链路里多处引用了易盾，不拦是为了保守避免登录失败或验证码死循环。
- 「一起听」邀请（原生提示类型 0）正常放行。
- 手动开通会员不受影响，插件只拦截自动触发的推广弹窗。

---

## P2P 后台上传

*对应开关：禁用 P2P 后台上传（默认开启，需重启生效）。*

网易云内置了迅雷 P2P 流媒体 SDK，会在后台把桌面客户端当作上传节点。加载 SDK 之前，客户端会先检查本机是否至少有 4 个 CPU 核心。`backend.dll` 挂钩这项检查并返回 `false`，让客户端走自带的降级逻辑，直接从 CDN 拉流播放，不再启动 P2P 代理或占用上行带宽。

---

## 客户端与 BetterNCM 兼容修复

*默认自动生效（设置面板里的界面隐藏与底栏模糊等可选开关含义直观，这里不展开）。*

### BetterNCM 面板卡住与顶栏图标拥挤

- BetterNCM 只监听了 `hashchange`，而网易云 3.x 改用了 React Router 的 `createMemoryHistory` 与 History API（`pushState`、`replaceState`、`popstate`），导致点击返回、触发鼠标/快捷键后退或切换侧边栏时 BetterNCM 设置浮层仍盖在页面上。[src/ui.js](../src/ui.js) 直接订阅客户端路由的 `history.listen(...)`（并辅以 History API 与返回/侧边栏点击监听），自动关闭浮层并恢复主内容区。
- BetterNCM 注入按钮时附带了带 `!important` 的 5 px 间距规则，把右上角图标挤成一团并顶偏红点角标。由于 CEF 91 尚不支持 CSS `:has()`，`src/ui.js` 在顶栏 `IconBar_` 上挂了一个范围极窄的 `MutationObserver`（播放和切词不会触发它）给 BetterNCM 容器打标记，再用 CSS 恢复正常间距并在窗口控制按钮前补回分隔线。

### 首页与精选页封面裁切与布局跳动

打开或滚动首页和精选页时存在几处视觉问题：

1. 新版首页样式（`.new-home-style`）把三行歌曲卡片的外层 `.cover-img` 缩到了 50 px 且开启 `overflow: hidden`，却漏掉了内层带 64 px 行内尺寸的 `<img>`，导致每张歌曲封面右、下边缘各被裁掉 14 px（悬停播放遮罩的圆角也仍停留在 8 px）；同样式下的播客卡片（`VoiceCardWrapper`）把卡片缩到了 72 px / 6 px 圆角，却把 `.tapable` 悬停容器和遮罩留在 84 px / 8 px；有声书卡片则将 64x80 的封面强行压进 56x62.5 而未设置 `object-fit: cover`。`src/ui.js` 补齐了这几处尺寸、圆角与 `object-fit: cover`。
2. 精选推荐区块在数据返回前直接渲染为 `null`，日推卡片也漏传了 `loading` 属性。补丁在加载期保持区块挂载并显示 6 张骨架卡片，同时透传 `loading` 状态。
3. 三行歌曲轮播的骨架行高小于加载后 84 px 的卡片高度，CSS 将骨架行高固定为 84 px 以消除回流抖动。
4. 8 个视图 chunk 里的轮播宽度逻辑直接读取 `document.querySelector(".right-container").offsetWidth`，容易取到带 `.remove-scroll` 的隐藏容器导致算错每页卡片数。补丁排除了 `.remove-scroll` 容器，并回退到外层 `RightContainer_` 宽度减去内边距。

### 打开播放页歌词二次重载、评论分页与过期链接卡顿

1. `async:lyric` 模型的 `fetchLyric` 虽然写了 `if (t === j) return` 防止重复拉取同一首歌，但结尾只对本地音乐执行了 `U && (j = E)`，在线曲目从未记录 `j`。鼠标移到迷你栏封面触发的预拉取结束后，`j` 仍然是空串；400 ms 后动画完成触发 `opened` 再次调用 `fetchLyric` 时，就会再次把 `isLoading` 置为 `true`（卸载整棵歌词树并闪出加载圆圈）再重拉一次。补丁在在线拉取开始时记录 `j = t`（确认无歌词的 200 响应同样记录，网络失败则保持清空以保留手动重试），并在拉取完成时校验当前曲目 ID，丢弃快速切歌后晚到的旧歌词响应。
2. 无翻译或不可滚动歌曲的提示栏包装组件（`LyricContribuleTipContainer`）在展开动画期间返回 `React.Fragment`，动画结束后切换成外层 `<div>`。根元素类型变化会导致 React 卸载并重建整个歌词列表（`ul.lyric`）。补丁改为始终使用稳定的外层 `<div>`，仅按需切换类名和提示条子节点，避免重挂载。
3. 播放页评论区的触底加载 `IntersectionObserver` 缺少请求中状态锁与 `.catch()`，在底部反复滚动会用相同 `offset` 重复拉取并插入重复评论，请求失败后底部加载动画也会永久卡住；切歌时的首屏拉取也未校验旧 `threadId`，慢响应可能覆盖新歌评论。补丁补齐了并发锁、失败复位与失效请求丢弃。
4. 原生播放器在音频链接过期或 403 时会通过 `subScribeRequestRefreshSongUrl` 向前端请求新地址并阻塞等待最多 3 秒，但前端的 `catch` 分支只打了日志却未调用 `setRefreshSongUrlResult`（接口返回空对象时解构也会直接掉进该分支）。补丁在失败或空响应时立即回传空结果，避免白等超时。

### 歌词 `style.cssText` 无限拼接与搜索定时器泄漏

每切一行歌词，客户端都会把新的 CSS 变量直接拼在原有行内样式字符串末尾，而不是原地更新属性，导致 DOM 上的 `style` 属性越滚越长：

```js
// 原版逻辑（每切一行歌词都会越拼越长）
el.style.cssText = `${el.style.cssText};--top: ${top}px;--bottom: ${bottom}px;`;

// 修复后
el.style.setProperty("--top", top + "px");
el.style.setProperty("--bottom", bottom + "px");
```

另外，搜索框轮播占位词创建的 `setInterval` 在组件卸载时从未清理，在途异步请求结束后甚至可能重新拉起新的定时器。补丁在卸载时清除定时器，并拦截清理后的异步重启。

### 启动侧边栏闪动、阻塞滚轮与包装分配

- 启动自动登录时，客户端会在重新拉取前先把 `starPlaylistId`、`favPlaylist` 和 `favPlaylistIdsMap` 置空，导致侧边栏歌单先消失再弹回来。补丁在恢复已有登录态时跳过这步清空。
- 五处从不调用 `preventDefault()` 的 `wheel` 监听（两处 `stopPropagation` 包装、黑胶评论区滚动、主滚动容器恢复位置，以及推荐页挂在 `document` 上的下拉关闭监听）未声明 `{ passive: true }`，迫使 Chromium 在滚动前等待主线程响应。补丁将这五处全部改为 passive 监听。
- `react-activation` 包装 `React.createElement` 时在全站每次创建元素都会额外分配三个临时数组。补丁将其改为零分配透传 `arguments`。
- 底部播放栏维护 `minibar-shown` 类名的 `useEffect` 依赖了整个当前曲目对象（`[y]` / `[m]`），但内部只用到了布尔值 `!!y` / `!!m`，导致每次切歌都会先从 `<html>` 移除再立刻加回 `minibar-shown`，触发全文档样式重算。补丁把依赖收窄为 `[!!y]` / `[!!m]`，切歌时不再反复改写根元素类名。
