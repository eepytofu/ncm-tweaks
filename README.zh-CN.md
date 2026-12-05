# NCM Tweaks

[English](README.md) | 简体中文

适用于 Windows 版网易云音乐 3.x 的 [BetterNCM 1.3.4](https://github.com/std-microblock/chromatic/releases/tag/1.3.4) 插件，修复歌词同步偏移、降低待机 CPU/内存与磁盘开销、拦截遥测与推广弹窗、禁用 P2P 后台上传，并精简客户端界面。

## 功能

- 修复播放、拖动进度条及重启后的歌词延迟与错位（DirectSound 已实测验证，WASAPI 修复已包含但尚未实机验证）。
- 通过暂停隐藏待机动画、恢复窗口遮挡休眠、延迟挂载播放页、精简列表与歌词更新以及静音冗余日志写入，降低待机 CPU/GPU 唤醒与启动开销。
- 为本地数据库启用 SQLite WAL 模式并限制本地接口缓存上限，防止数据库体积膨胀到数百 MB。
- 拦截网页追踪脚本、页面曝光监听、客户端使用日志与网络性能上报。
- 屏蔽桌面 VIP 弹窗、自动弹出的收银台与 360 推广，不影响手动开通会员。
- 屏蔽日推、功能推荐与沉浸推送等桌面通知弹窗，保留「一起听」邀请。
- 禁用迅雷 P2P 后台代理，重启后改为直连曲库，不再占用上传带宽。
- 修复 BetterNCM 顶部图标间距，并在 NCM 3.x 切换页面时自动关闭 BetterNCM 设置界面。
- 可选关闭播放页底栏毛玻璃闪烁、隐藏首页「精选活动」横幅、隐藏顶部桌面宠物按钮，以及按项隐藏左侧边栏入口与红点。
- 设置面板内置 EN / 中文切换。

除 BetterNCM 顶栏与页面跳转修复外，其余选项均可在 BetterNCM -> NCM Tweaks 中单独开关。

## 环境要求

- Windows 64 位网易云音乐 `3.1.44.205670`。原生挂钩依赖该版本的特征与偏移，其他版本若特征不匹配会自动跳过对应项。
- [BetterNCM 1.3.4](https://github.com/std-microblock/chromatic/releases/tag/1.3.4)。
- 64 位 MinGW-w64 `g++` 编译器（例如 [WinLibs](https://winlibs.com/)），用于编译原生模块。

## 安装

1. 将本仓库克隆到 BetterNCM 的开发插件目录（默认为 `C:\betterncm\plugins_dev\ncm-tweaks`）。
2. 完全退出网易云音乐后，编译原生模块：

```powershell
cd C:\betterncm\plugins_dev\ncm-tweaks
.\native\build.ps1
```

若 `g++` 不在 `PATH` 中，可传入 `-Gxx "path\to\g++.exe"` 或设置 `$env:GXX`。

3. 重新启动网易云音乐，在 BetterNCM -> NCM Tweaks 中按需调整开关。

「禁用 P2P 后台上传」、窗口遮挡休眠以及 SQLite WAL 模式在下次启动客户端后生效。

## 许可

[MIT](LICENSE)
