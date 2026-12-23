# 本机观察记录：2026-12-23（v1.0.1，国服）

- 渠道：国服官方启动器
- 桥接器版本：1.0.1
- 官方启动器版本：1.2.8.2416
- 游戏版本文件：1.0.0.36（资源 `version.txt` 为 1.0.0.0）
- 记录来源：桥接器单文件日志 `SilverPalaceLaunchBridge-log\SilverPalaceLaunchBridge.log`
- 证据等级：实机确认（仅针对 v1.0.1 的以下观察项；不代表 1.1.0 已验证）

## 时间线摘要

```text
21:29:21 bridge.start version=1.0.1
21:29:22 launcher.started pid=<launcher> hidden=true workingDirectory=<安装根>
21:29:24 launcher.window pid=<launcher> class=Qt693QWindowOwnDCIcon client=1944x1104 hidden=true
21:29:25 launcher.status text=开始游戏 enabled=true
21:29:25 resource.ready pid=<launcher> text=开始游戏
21:29:25 launcher.triggered mode=ui_click attempt=1
21:29:26 game.detected pid=<game> path=<安装根>\Silver Palace\SilverPalace\Binaries\Win64\SilverPalaceClient-Win64-Shipping.exe
21:55:47 launcher.close_requested immediate=true
21:55:47 launcher.closed mode=forced_immediate pid=<launcher>
21:55:47 launcher.monitor_closed pid=<monitor>/<monitor-child>
21:55:49 bridge.complete game exited; gameExitCode=1 elapsedSeconds=1587 debounceSeconds=3
```

## 已确认

1. 官方启动器可在隐藏状态下启动，UIA 能读取 `GameStatusButton` 的“开始游戏”文案与可用状态。
2. 通过向启动器窗口发送 UI 点击，官方启动器按正常流程拉起真实游戏本体。
3. 游戏退出后，在隐藏状态下结束本次启动器及监控子进程，用户反馈未再出现启动器闪窗。
4. 2026-12-22 15:20 另有同类启动/退出记录，行为一致。

## 未确认 / 下一步

- 未记录完整短命进程接力，需用 Capture 在实机复采。
- 未记录更新/登录阻挡时的真实界面文案与控件。
- 未在 1.1.0 上验证自提权等待、Steam 入口、关闭前复核与状态机行为。
- 未验证角色语音/音效、反作弊、官方图形设置、冷/热启动与 Steam 在线时长。