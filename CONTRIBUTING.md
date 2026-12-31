# 参与贡献

简体中文 | [English](CONTRIBUTING.en.md)

这个插件是我业余时间维护的。小 Bug 修复可以直接提 PR；新功能或大改请先开 Issue 聊一下，免得白花时间。

没做实机验证、改动太杂或者说不清来龙去脉的 PR，我可能会直接关闭，不做完整审查。不接受绕过会员、付费墙或 DRM 限制的改动。提交的代码默认按 [GPL-3.0](LICENSE) 许可发布。

## 语言

Issue、PR 和评论用中文或英文都可以。我不是中文母语者，直接用清晰、直白的中文写就行，没必要把几句话扔给 AI 扩写成很长的英文。代码注释请用英文。

## 项目结构与本地调试

- `src/` 是直接注入网易云前端的纯 JS（没有打包步骤），按 `manifest.json` 里 `injects.Main` 的顺序加载。
- `manifest.json` 放插件信息、支持的客户端版本范围，以及前端资源替换规则（`hijacks`）。
- `native/backend.cpp` 是 C++20 原生模块，用 `native/build.ps1` 编译。`backend.dll` 和 `.plugin` 不要提交进仓库，发版时由 CI 自动构建。
- `tools/check-upgrade.py` 用来校验 `hijacks` 锚点和 JS 语法，`tools/check-runtime.html` 用来跑设置、面板、界面和拦截规则的离线测试。

本地开发直接把仓库克隆或软链到 BetterNCM 的开发插件目录（默认 `C:\betterncm\plugins_dev\ncm-tweaks`）。如果改了 `native/backend.cpp`，先彻底退出网易云音乐避免文件被占用，再用 64 位 MinGW-w64 `g++` 编译（脚本开了 `-Wall -Wextra`，别留编译警告）：

```powershell
cd C:\betterncm\plugins_dev\ncm-tweaks
.\native\build.ps1
```

如果 `g++` 不在 `PATH` 里，可以传 `-Gxx "path\to\g++.exe"` 或者设置 `$env:GXX`。

改动约定：

- 一个 PR 只修一件事，别顺手改无关代码的格式。
- `src/ui.js` 要尽量兼容 3.x 主题，除了覆盖 BetterNCM 自身的 `!important`、行内样式或用户主动开的隐藏开关，少用 `!important`。
- `src/telemetry.js` 不要拦截网易易盾登录/安全校验相关的域名和脚本（`acstatic-dun.*`、`ac.dun.163.com`、`watchman*.js`）。
- 新增或改动设置项时，顺手把 `src/panel.js` 的中英文文案和 `tools/check-runtime.html` 的检查一起补上。
- `ncm-version-req`、`hijacks` 各版本范围的并集和 `native/backend.cpp` 里的版本判断要保持一致；完整支持档只填实测过的版本，旧版本归入兼容范围。普通 PR 不用改 `manifest.json` 和 `src/settings.js` 里的插件版本号。
- 文件统一用 UTF-8 编码、LF 换行。

## 验证

只写「能编译」或「我这边正常」不够。提 PR 后 GitHub Actions 会自动检查 `manifest.json`、语法、`tools/check-runtime.html` 和 `backend.dll` 零警告编译，但真机验证仍需要你自己完成并把结果贴在 PR 里：

1. 跑一遍 `python tools/check-upgrade.py --syntax`（需要 Python 3 和 Node.js），确认每条替换规则都唯一匹配且没有语法报错。脚本会自动按当前安装的网易云版本挑选对应的劫持范围，也可用 `--ncm-version X.Y.Z` 或 `--all-ranges` 指定。
2. 用浏览器打开 `tools/check-runtime.html`，确认最后显示 `PASS`。
3. 把插件放到 `plugins_dev` 在真实网易云音乐里跑一遍，在 PR 里写清楚：
   - 网易云具体版本号（比如 3.1.46.205697）和 BetterNCM 版本（比如 1.3.4）。
   - 具体测了什么操作，看到了什么结果。
   - 截图或日志：运行时或原生补丁改动贴 DevTools 里 `__ncmTweaks.debug()` 的输出或日志，界面改动贴修改前后截图。

## AI 辅助

写代码、翻译或起草 PR 说明都可以用 AI，没有模型限制，用你手头顺手的模型就行。在 PR 里顺带提一句哪部分用到了 AI 即可。

PR 说明尽量写短、写实。不收无人审查、直接让 Agent 自动提交的 PR：diff 必须自己逐行看过，验证自己跑过，Review 里的讨论和追问也要由你本人用自己的话回复。
