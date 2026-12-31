# NCM Tweaks

简体中文 | [English](README.en.md)

用于歌词同步、性能优化、隐私拦截与缺陷修复的 BetterNCM 插件。

## 功能

- 修复播放、拖动进度条及重启后的歌词延迟与错位。
- 降低待机 CPU/GPU 唤醒、启动开销以及滚动与切页卡顿。
- 为 `webdb.dat` 启用 SQLite WAL 模式，并限制本地接口缓存大小。
- 拦截遥测上报与远程日志拉取，去除分享链接中的追踪参数。
- 屏蔽 VIP/360 推广弹窗与桌面推荐通知（保留「一起听」邀请，不影响手动开通会员）。
- 禁用迅雷 P2P 后台上传，改为直连曲库播放。
- 修复 BetterNCM 与客户端 3.x 缺陷（如浮层卡住、顶栏图标拥挤、封面裁切、歌词二次重载等）。
- 界面微调（默认关闭）：消除播放页底栏闪烁、隐藏推广横幅、隐藏宠物图标、精简左侧边栏。

各功能的具体问题分析与实现细节见 [实现原理](docs/how-it-works.md)。

## 环境要求

- Windows 64 位网易云音乐 3.1.0〜3.1.46：
  - 3.1.45〜3.1.46：完整支持（已在 3.1.46.205697 实测）。
  - 3.1.0〜3.1.44：兼容模式，当前版本未完整适配的功能会在设置页标为「部分生效」或「暂不可用」（已在 3.1.0.203271、3.1.15.204255 实测）。
  - 其余版本会自动禁用原生补丁与前端补丁。
- [BetterNCM 1.3.4+](https://github.com/std-microblock/chromatic/releases/tag/1.3.4)。

## 安装

在 BetterNCM PluginMarket 中直接安装，或从 [Releases](https://github.com/eepytofu/ncm-tweaks/releases) 下载 `.plugin` 文件放入 BetterNCM 插件目录（默认 `C:\betterncm\plugins`），然后重启网易云音乐。

缺陷修复自动生效，其余功能可在 BetterNCM -> NCM Tweaks 中按需开关。

### 从源码编译

需要 64 位 MinGW-w64 `g++` 编译器（例如 [WinLibs](https://winlibs.com/)）。将本仓库克隆到 BetterNCM 开发插件目录（默认 `C:\betterncm\plugins_dev\ncm-tweaks`），完全退出网易云音乐后编译原生模块：

```powershell
cd C:\betterncm\plugins_dev\ncm-tweaks
.\native\build.ps1
```

若 `g++` 不在 `PATH` 中，可传入 `-Gxx "path\to\g++.exe"` 或设置 `$env:GXX`。

## 注意事项

- 原生模块（`backend.dll`）通过唯一特征码在内存中修补客户端，匹配不到时会自动跳过。
- 原生功能开关保存在注册表 `HKCU\Software\NcmTweaks\disabledFeatures`（卸载插件不会自动删除该键）。
- 「优化缓存与数据库」默认开启，会将 `webdb.dat` 设为 WAL 模式（`synchronous=NORMAL`），异常断电时可能回滚最近刚提交的写入；卸载前如需恢复默认 `DELETE` 模式，先关闭该开关并重启一次客户端即可。

## 参与贡献

欢迎提交 Issue 和 PR，详情见 [CONTRIBUTING.md](CONTRIBUTING.md)。

## 许可

[GPL-3.0](LICENSE)
