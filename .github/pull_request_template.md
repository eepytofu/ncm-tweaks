## 改动说明 / Summary

<!-- 改了什么、为什么改；有关联 Issue 可以顺手贴上 / What changed, why, and any related issue -->

## 验证 / Verification

- 网易云版本 / NCM build:
- BetterNCM 版本 / version:
- 检查项 / Checks:
  - [ ] `python tools/check-upgrade.py --syntax`
  - [ ] `tools/check-runtime.html` (`PASS`)
  - [ ] `.\native\build.ps1`（改了 `native/` 时勾选 / if `native/` changed）

<!-- 测了什么、实际现象是什么；运行时改动可贴 `__ncmTweaks.debug()` 输出，界面改动附前后截图 / What you tested and observed; include `__ncmTweaks.debug()` output for runtime changes or before/after screenshots for UI tweaks -->

## AI 说明 / AI Disclosure

<!-- 没用填「无」；用了就简写用在哪（代码、翻译或 PR 说明），确认自己看过 diff 并跑过实机测试 / Write "None", or note briefly where AI helped (code, translation, or PR writeup) and confirm you reviewed the diff and tested it yourself -->
