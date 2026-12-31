# NCM Tweaks

简体中文 | [English](README.en.md)

适用于 Windows 版网易云音乐 3.x 的 BetterNCM 插件，专注歌词同步、性能优化、隐私拦截与界面精简。

## 功能

- 修复播放、拖动进度条及重启后的歌词延迟与错位。
- 暂停不可见的待机动画、恢复窗口遮挡休眠、延迟加载播放页并减轻切页与列表滚动卡顿、屏蔽冗余日志，降低待机与渲染开销。
- 仅对 `webdb.dat` 数据库启用 SQLite WAL 模式并限制 WAL 日志与本地接口缓存大小，防止数据库膨胀。
- 拦截网页追踪、使用统计、广告埋点、性能上报与远程日志拉取，并去除分享链接中的追踪参数；屏蔽 VIP 弹窗、自动续费页、360 推广及日推等桌面推荐通知（保留「一起听」邀请，不影响手动开通会员）。
- 禁用迅雷 P2P 后台代理，改为直连曲库，不再占用上传带宽。
- 修复多项 BetterNCM 与客户端 3.x 界面及播放缺陷（如顶栏间距、页面跳转后浮层卡住、首页封面裁切与跳动、打开播放页歌词二次重载、评论重复加载及过期链接刷新卡顿等）；可选关闭播放页底栏闪烁、隐藏首页与精选页推广横幅、顶部宠物入口及左侧边栏入口与红点。

各功能的具体问题分析与实现细节见 [实现原理](docs/how-it-works.md)。

## 环境要求

- Windows 64 位网易云音乐 3.1.0〜3.1.46：
  - 3.1.45〜3.1.46 为完整支持（全部功能生效，已在 3.1.46.205697 实测）。
  - 3.1.0〜3.1.44 自动进入兼容模式：界面调整和能匹配上的原生补丁照常生效，需要 3.1.45+ 的功能会在设置页标为「部分生效」或「暂不可用」（已在 3.1.0.203271、3.1.15.204255 实测）。
  - 其余未验证版本会自动禁用原生补丁与劫持规则。
- [BetterNCM 1.3.4](https://github.com/std-microblock/chromatic/releases/tag/1.3.4)。

## 注意事项

- 原生模块（`backend.dll`）会在网易云进程内安装音频、性能、数据库、遥测/弹窗与 P2P 钩子/补丁，适用于 3.1.0〜3.1.46；每个补丁都按唯一特征码匹配，匹配不到就直接跳过。
- 原生功能开关保存在注册表 `HKCU\Software\NcmTweaks\disabledFeatures`（卸载插件不会自动删除该键）。
- 默认开启的「优化缓存与数据库」会将 `webdb.dat` 设为 SQLite WAL 模式（`synchronous=NORMAL`，异常断电时可能回滚最近刚提交的写入）；卸载前如需恢复默认 `DELETE` 日志模式，先关闭该开关并重启一次客户端即可。

## 安装

从 [Releases](https://github.com/eepytofu/ncm-tweaks/releases) 下载 `.plugin` 文件，放入 BetterNCM 插件目录（默认 `C:\betterncm\plugins`）后重启网易云音乐。

界面布局、页面跳转与滚动修复自动生效，其余功能在 BetterNCM -> NCM Tweaks 中按需开关（注明重启生效的选项在下次启动后生效）。

### 从源码编译

需要 64 位 MinGW-w64 `g++` 编译器（例如 [WinLibs](https://winlibs.com/)）。

1. 将本仓库克隆到 BetterNCM 开发插件目录（默认 `C:\betterncm\plugins_dev\ncm-tweaks`）。
2. 完全退出网易云音乐后编译原生模块：

```powershell
cd C:\betterncm\plugins_dev\ncm-tweaks
.\native\build.ps1
```

若 `g++` 不在 `PATH` 中，可传入 `-Gxx "path\to\g++.exe"` 或设置 `$env:GXX`。

3. 重新启动网易云音乐。

## 参与贡献

欢迎提交 Issue 和 PR，详情见 [CONTRIBUTING.md](CONTRIBUTING.md)。

## 许可

[GPL-3.0](LICENSE)
