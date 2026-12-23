# 实现原理与验证说明

- 项目：SilverPalaceLaunchBridge
- 当前版本：1.1.0
- 适用游戏：《白银之城》（Silver Palace）
- 已观察渠道/区服：国服官方启动器 `SilverPalaceLauncherCN.exe`
- 文档日期：2026-12-23

## 1. 为什么需要桥接器

《白银之城》的官方启动器负责资源检查、登录、SDK 上下文和拉起游戏本体，直接启动 `SilverPalaceClient-Win64-Shipping.exe` 无法保证这些上下文齐全。因此本桥接器不绕过启动器，也不伪造共享内存握手，而是驱动官方启动器完成正常点击流程，从而保留官方登录、资源检查和反作弊链路。

## 2. 官方启动流程与证据（2026-12-23，国服）

### 已在本机观察到的流程

| 时间 | 现象 | 证据来源 | 证据等级 |
| --- | --- | --- | --- |
| 2026-12-23 21:29:21 | v1.0.1 启动，选中官方安装根下的启动器与游戏 | 桥接器日志 `bridge.start` | 实机确认（v1.0.1） |
| 21:29:22 | 隐藏启动 `SilverPalaceLauncherCN.exe` | `launcher.started hidden=true` | 实机确认（v1.0.1） |
| 21:29:24 | 发现主窗口，类名 `Qt693QWindowOwnDCIcon`，客户区 1944×1104，保持隐藏 | `launcher.window` | 实机确认（v1.0.1） |
| 21:29:25 | UIA 读到 `GameStatusButton`，文案“开始游戏”，按钮可用 | `launcher.status`、`resource.ready` | 实机确认（v1.0.1） |
| 21:29:25 | 发送 UI 点击（第 1 次） | `launcher.triggered mode=ui_click attempt=1` | 实机确认（v1.0.1） |
| 21:29:26 | 官方启动器拉起游戏本体 `Silver Palace\SilverPalace\Binaries\Win64\SilverPalaceClient-Win64-Shipping.exe` | `game.detected` | 实机确认（v1.0.1） |
| 21:55:47–49 | 游戏退出后立即关闭本次启动的启动器及 `SilverPalaceMonitorCN.exe`，无闪窗反馈 | `launcher.close_requested immediate=true`、`launcher.closed`、`launcher.monitor_closed`、`bridge.complete` | 实机确认（v1.0.1） |

安装文件版本记录：官方启动器 ProductVersion/FileVersion 为 `1.2.8.2416`；游戏目录版本文件为 `1.0.0.36`，资源版本文件为 `1.0.0.0`。官方日志位于用户配置目录的 `SilverPalaceLauncherCN\Logs\MainApp`（加密，不读取内容）以及游戏 `Saved\Logs`（明文部分仅作人工参考，不纳入仓库）。

### 现有桥接器结论

- 官方入口：`<安装根>\<版本目录>\SilverPalaceLauncherCN.exe`
- 监控进程：同目录 `SilverPalaceMonitorCN.exe`
- 游戏本体：`<安装根>\Silver Palace\SilverPalace\Binaries\Win64\SilverPalaceClient-Win64-Shipping.exe`
- 自动触发：UI Automation 查找 `GameStatusButton`，就绪文案为“开始游戏”且按钮可用；备用相对坐标 `(0.86, 0.80)` 仅在实测版本布局下作为兜底。
- 官方启动器确实会在游戏退出时自动恢复窗口，因此 v1.0.1 采用隐藏状态下立即结束本次启动的启动器来避免闪窗。

### 推导/未验证

- 更新流程、登录弹窗流程、维护/错误弹窗的实际控件文案未在本机采集到完整样本；当前按关键词和持久时间确认处理，属于推断与自动测试确认，不是实机确认。
- 进程接力（官方入口→运行时/SDK 宿主→监控进程→本体）的完整短命进程时间线尚未用 Capture 采集；现有日志只确认了启动器 PID、监控进程 PID 和本体 PID。
- Steam 非 Steam 游戏入口下的提权等待、Steam 在线状态和游玩时长尚未实机验证。

## 3. 方案与实现

- 启动方式：方案 D（驱动官方启动器并触发同一实例“开始游戏”）。
- 路径发现：从 EXE 目录向上最多 10 层查找安装根；启动器只在根目录的直接版本子目录中查找，版本目录按数字段比较，要求唯一最高版本；非版本目录或多个并列最高版本直接报错。游戏本体采用有深度/条目上限的 BFS（默认深度 8、最多检查 4096 项、跳过符号链接与排除目录），命中多个候选时报错。
- 配置优先：显式 `LauncherPath` / `GameCandidates` 优先，但必须位于安装根内且文件非空。
- 提权：清单为 `asInvoker`。非管理员运行时用 `ShellExecuteExW("runas")` 重新启动自身，传递原参数并追加 `--elevation-parent=<原 PID>`，原实例等待提权子实例并返回其退出码。`InstanceLock` 在重新启动旧实例时跳过原 PID 和父 PID，避免父子互相清理。
- 状态机：
  - “开始游戏”且按钮可用 → 就绪；
  - 更新/下载/暂停/继续/修复/解压/安装/% 关键词持续 `UpdateConfirmMilliseconds`（默认 2500ms）→ 更新阻挡；
  - 登录关键词持续同样时间 → 登录阻挡；
  - 就绪文案回退或 UI 不可用会重置旧计时，拒绝旧会话状态；
  - 默认 `FallbackOnUiUnavailableSeconds=0`，不自动按坐标盲点；显式启用后超时才兜底。
- 触发：默认 `ClickRetryCount=1`。点击前重新核对窗口句柄、窗口所属 PID 在本次启动器进程集合内、按钮存在且可用、就绪文案、无更新/登录阻挡；随后点击一次并等待本体出现。点击同时记录状态文案，便于日志复盘。
- 进程跟踪：按进程名 + 完整规范路径匹配，排除启动前已存在的基线 PID；保留进程句柄读取退出码；句柄退出后若发现新的本体 PID 会接续跟踪；退出使用 `ExitDebounceSeconds`（默认 3 秒）防抖。
- 退出清理：只清理本次启动器 PID 集合，不终止进程树。每次关闭或强制结束前重新检查进程身份（路径 + 创建时间）、是否已有新游戏进程以及其他任务；不匹配则跳过并记录 `launcher.close_skipped`。
  - `CloseMode=immediate`（默认）：游戏句柄退出且当前无游戏进程时，立即在隐藏状态结束启动器并清理监控进程，防止官方启动器恢复窗口闪现。这是基于 v1.0.1 实机闪窗问题的取舍。
  - `CloseMode=graceful`（可选）：先发送正常关闭请求并等待 `GracefulCloseSeconds`，超时后在复核身份和无游戏运行的前提下强制结束；可能重新出现启动器闪窗。
- Release 构建：C++20、Win32、x64、静态运行库（`/MT`）、`/W4 /permissive- /utf-8`，无 .NET/Python/VC++ Runtime 依赖；资源内嵌多尺寸 ICO。

## 4. 配置与日志

示例配置见 `examples/SilverPalaceLaunchBridge.ini`，不含个人绝对路径。主要配置组：

- `[Paths]`：安装根、启动器路径、启动器附加参数、游戏候选、进程名。
- `[Discovery]`：搜索深度与排除目录。
- `[Launcher]`：主窗口类名/标题、状态按钮类名、就绪文案、更新/登录关键词、备用点击坐标、UI 不可用兜底秒数。
- `[Behavior]`：隐藏、窗口抑制、退出关闭与关闭模式。
- `[Timing]`：各类超时、防抖、轮询、触发延迟、重试次数、更新确认时间。

日志：EXE 同级 `<英文项目名>LaunchBridge-log\SilverPalaceLaunchBridge.log` 单文件。每行为：

```text
[2026-12-23T21:29:21+08:00] [run=0123456789ab pid=1234] [INFO] event key=value ...
```

- 时间：本地时间 ISO 8601，带 `±HH:MM` 时区偏移。
- 启动信息：`bridge.start` 记录版本、运行 ID、桥接 PID、系统版本、架构、是否提权、父 PID、安装根、实际启动器/游戏路径、配置路径、validate/Steam 尾随标记；`bridge.config` 记录全部有效配置。
- 路径与命令：`--validate` 记录本地进程检测结果；实际启动记录脱敏命令行与工作目录（未知参数的敏感值会替换为 `<redacted>`）。
- 状态变化：`launcher.status` 仅在文案/可用性变化时记录；更新/登录/就绪/回退/兜底均有独立事件。
- 进程与清理：`game.detected`、`game.reattached`、`launcher.close_requested`、`launcher.closed`、`launcher.close_skipped`、`launcher.monitor_closed`。
- 结束：`bridge.complete` 记录游戏退出码、运行时长、退出防抖与关闭模式。
- 异常：`bridge.failure` 记录异常消息与原生调用栈（`dbghelp`）。
- 保留：按条目解析时间戳，清理早于 7 天的记录；构造时及长时间运行期间每小时执行一次，不清空全部历史。

## 5. 更新失效边界

官方启动器更新可能改变版本目录名、窗口类名、`GameStatusButton` 类名、按钮文案、布局位置或启动器/监控进程文件名。出现以下情况时桥接器会安全退出而不是盲点：

- 发现多个启动器/游戏候选 → 报错并提示用 INI 指定；
- 找不到主窗口或状态按钮 → 超时后恢复窗口并提示；
- 更新/登录关键词持续出现 → 恢复官方窗口并提示先手动处理；
- 点击前窗口身份或就绪状态变化 → 放弃触发并提示。

更新后需要做的：运行 `--validate` 确认路径；查看日志里的 `launcher.window`、`launcher.status`、`launcher.ui_query_error`；按实际界面更新 INI 中的类名、文案或坐标，并重新做一次实机验证。

## 6. 自动测试与实机范围

### 自动测试（GitHub Actions / 本地 `Test-Bridge.ps1`）

- Release 构建、单文件与无运行时依赖、多尺寸图标、`asInvoker` 清单。
- 标准目录、不同版本目录、不同渠道/目录固定样本、嵌套目录自动发现。
- 版本号排序、并列最高版本/非版本目录多候选报错、多个游戏候选报错、搜索深度限制、排除目录忽略。
- Steam `%command%` /尾部载荷隔离、未知参数忽略、敏感参数脱敏、示例配置无绝对路径。
- 日志位置、单文件、ISO 8601 时区/运行 ID/PID 格式、7 天保留、错误堆栈、`process.check` 本地进程检测。
- 自测构建内置状态机测试：就绪、禁用等待、更新持久确认与重置、登录持久确认与重置、UI 不可用兜底与恢复、退出防抖、基线 PID 排除、路径边界、版本比较。
- Capture 工具测试：安装范围文件与日志元信息、仅采集安装根内进程、用户名和令牌脱敏、缺少桥接 EXE 失败。

未覆盖或只能由实机确认的：真实窗口 UIA 交互全流程、UAC 在 Steam 下的完整链路、更新/登录真实弹窗、冷/热启动、角色语音/音效、反作弊、官方图形设置、进程接力短命进程、Steam 在线状态/时长、`CloseMode=graceful` 的闪窗表现。以上均标记为未验证，不以模拟测试替代。

### 实机验证记录

- v1.0.1：2026-12-23 国服本机验证隐藏启动、开始按钮点击、游戏启动与退出清理，见 `docs/evidence/2026-12-23-local-observation.md`。
- v1.1.0：尚未实机验证；本次改动包括自提权等待、状态机确认、多候选报错、单次触发复核、关闭前复核、日志字段与文档/测试补齐。

## 7. 已知问题与取舍

1. **`CloseMode` 默认 `immediate`**：按模板默认应“先正常关闭”，但 v1.0.1 实机确认官方启动器在游戏退出时会立即恢复窗口，正常关闭路径会闪窗。因此默认使用经复核后立即结束本次启动器的策略，并提供 `CloseMode=graceful` 给需要严格正常关闭的场景；该折中是已知取舍。
2. **备用相对坐标**：仅适用于实测版本布局（1.2.8.2416，客户区 1944×1104 等比例）；默认禁用自动兜底。
3. **标题/类名兜底**：窗口识别优先类名，标题兜底基于“白银之城”；官方改标题可能失效。
4. **Capture 是 PowerShell 只读快照工具**：不随正式 EXE 发布，不提供短命进程事件追踪，只能人工复采并标注缺口。
5. **未签名 EXE**：以管理员运行可能触发安全软件提示；源码公开可自行构建。
6. **多语言/渠道**：当前只针对国服目录名与中文文案；其他区服若文件名/文案不同需通过 INI 覆盖，尚未实机验证。