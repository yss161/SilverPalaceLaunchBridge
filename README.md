# SilverPalaceLaunchBridge

《白银之城》官方启动器桥接器（当前版本 1.1.0）：**不绕过官方启动器**，而是启动官方启动器、短暂隐藏窗口、等待界面显示“开始游戏”后自动点击，再跟踪真实游戏进程直到退出。

- 走官方启动器的正常资源检查、登录和启动流程，不修改官方 EXE、配置或反作弊组件，不注入、不伪造父进程。
- 启动器只需要短暂隐藏；需要更新、登录或出错时会恢复官方启动器窗口并给出明确中文提示。
- 游戏退出后关闭本次启动的官方启动器及监控子进程，并持续抑制窗口显示，避免退出后闪一下。
- 已核对 Steam 启动尾随参数并做隔离与脱敏，可作为 Steam 的非 Steam 游戏启动入口。
- 默认 C++20 / Win32 / x64 / 静态运行库，单文件 EXE，内置官方启动器图标。
- 需要管理员权限，但清单为 `asInvoker`：运行时会自行请求 UAC，并让原实例等待提权后的子实例，避免 Steam 提前结束跟踪。

更完整的方案、证据、边界与已知问题见 [docs/IMPLEMENTATION.md](docs/IMPLEMENTATION.md)；脱敏采集样本见 [docs/evidence](docs/evidence/README.md)。

## 使用

### 放置与双击

1. 从 [Releases](https://github.com/yss161/SilverPalaceLaunchBridge/releases) 下载 `SilverPalaceLaunchBridge.exe`（或自行运行 `build.ps1` 编译）。
2. 把 EXE 放到官方启动器安装根目录，例如 `C:\Program Files\SilverPalaceLauncherCN\`；也可以放到安装目录任意子目录，程序会向上查找安装根。放到其他位置时用 `--install-root` 指定目录。
3. 双击 `SilverPalaceLaunchBridge.exe`，同意 UAC 提示即可自动完成启动流程。

官方启动器本身要求管理员权限，桥接器需要以同等权限操作它的窗口。若官方启动器已在运行，桥接器会附着到该实例，且游戏退出后不会关闭用户自己打开的启动器。

### Steam 用法

在 Steam 中添加非 Steam 游戏：

- 目标：`SilverPalaceLaunchBridge.exe` 的完整路径；
- 起始位置：桥接器所在目录（或安装根目录）；
- 启动选项：

```text
--install-root "C:\Program Files\SilverPalaceLauncherCN" --no-dialog %command%
```

`%command%` 后面的 Steam 载荷（包括游戏 exe 路径和未知参数）不会透传给官方启动器或游戏，只会在桥接器日志中脱敏记录。桥接器提权时会保留原参数并等待提权子实例，Steam 可以继续跟踪到游戏退出。Steam 覆盖层、在线状态和游玩时长属于独立实机验证项，见下文“已验证范围”。

### 命令行参数

```text
SilverPalaceLaunchBridge.exe [--install-root <目录>] [--config <ini>] [--no-dialog] [--no-elevate]
SilverPalaceLaunchBridge.exe --validate [--install-root <目录>] [--config <ini>] [--no-dialog]
```

- `--install-root <目录>`：手动指定官方启动器安装根目录。
- `--config <ini>`：指定配置文件；默认读取 EXE 同目录的 `SilverPalaceLaunchBridge.ini`（存在时）。
- `--validate`：只检查配置、路径、本地进程检测并写日志，不启动任何窗口；用于排查路径问题。
- `--no-dialog`：失败或 UAC 取消时不弹窗，仅返回退出码并写日志。
- `--no-elevate`：跳过自动提权（供调试或以已有管理员权限运行时使用）。
- 未知参数以及 Steam 风格的尾部载荷会被忽略并脱敏记录，不透传给启动器或游戏。

## 工作原理（简要）

1. 从 EXE 所在目录向上查找安装根目录（有限深度、条目数和排除目录）；多个启动器或游戏候选冲突时明确报错，不猜测。版本目录按数字版本号比较，只选择唯一最高版本。
2. 隐藏启动官方启动器，用 WinEvent 钩子与轮询抑制其主窗口显示。
3. 用 UI Automation 读取 `GameStatusButton` 状态机：就绪且按钮可用才进入触发；更新/下载/暂停/修复/百分比等文案需持续确认后判定为需要更新；登录关键词需持续确认后判定为需要登录；就绪文案回退会重置旧状态。
4. 触发前重新核对窗口身份、按钮可用、就绪文案、无更新/登录阻挡；默认只点击一次并等待本体出现；存在 `GameProcessName` + 完整路径双重校验、进程接力和退出防抖。
5. 游戏退出后清理本次启动的官方启动器及监控子进程。默认 `CloseMode=immediate` 是为了避免旧版实测的退出闪窗；强制结束前会再次核对进程身份、创建时间以及是否已有游戏重启。需要严格“先正常关闭”时可将 `CloseMode` 改为 `graceful`（可能重新出现启动器闪窗，这是已知取舍）。

全程不注入游戏进程、不读写游戏内存、不修改游戏文件，也不访问网络。日志只写入 EXE 同级的 `SilverPalaceLaunchBridge-log\SilverPalaceLaunchBridge.log` 单文件，按条目保留 7 天，并在长时间运行期间定期清理。

## 配置文件

可选的 `SilverPalaceLaunchBridge.ini` 与 EXE 放在同一目录即可，所有配置项都有默认值。完整示例见 [examples/SilverPalaceLaunchBridge.ini](examples/SilverPalaceLaunchBridge.ini)，常用项：

- `[Paths] InstallRoot` / `LauncherPath` / `LauncherArguments` / `GameCandidates`：路径与附加启动参数。
- `[Discovery] SearchDepth` / `ExcludedDirectories`：有限路径发现范围。
- `[Launcher] ReadyButtonTexts` / `UpdateKeywords` / `LoginKeywords` / `FallbackClickXRatio` / `FallbackClickYRatio`：界面文案或按钮位置变化时调整。
- `[Behavior] StartHidden` / `SuppressWindow` / `CloseAfterGame` / `CloseMode`：窗口隐藏、退出关闭策略（`immediate` 或 `graceful`）。
- `[Timing] ReadyTimeoutSeconds` / `ExitDebounceSeconds` / `ClickRetryCount` / `UpdateConfirmMilliseconds`：超时、防抖与单次触发。

## 故障诊断

- **查看日志**：`SilverPalaceLaunchBridge-log\SilverPalaceLaunchBridge.log`。每行包含 ISO 8601 带时区时间、运行 ID、PID、级别、事件和字段，例如 `bridge.start`、`bridge.config`、`process.check`、`launcher.status`、`launcher.update_required`、`launcher.login_required`、`game.detected`、`launcher.close_skipped`、`bridge.complete`。
- **先跑只读检查**：`SilverPalaceLaunchBridge.exe --validate --no-dialog --install-root "<安装根>"`，确认选中的启动器/游戏路径和预期一致。
- **更新后失效**：若官方启动器更新改变了窗口类名、按钮类名或文案，桥接器可能提示找不到开始按钮或等待超时；请附上日志中的 `launcher.status` / `launcher.ui_query_error`，在 INI 中调整对应项。
- **日志提示需要更新/登录**：桥接器会恢复官方启动器窗口并退出；请在官方启动器中完成更新或登录后重新运行。
- **提示找不到安装目录或多个候选**：确认安装结构，清理多余副本，或用 `--install-root` / `LauncherPath` / `GameCandidates` 明确指定。
- **杀毒软件拦截**：本程序是未签名的静态编译 EXE，并以管理员权限运行；源码完全公开，可自行审查后用 `build.ps1` 编译。

## 已验证范围

- **自动测试确认**：Release 构建、单文件依赖、图标、有限路径与多候选报错、版本排序、Steam 尾随隔离与脱敏、日志位置/格式/7 天保留、错误堆栈、状态机（就绪、禁用、更新/登录持久确认、状态回退、UI 不可用兜底）、单次触发、退出防抖、进程基线排除、Capture 采集边界与脱敏。
- **已有本机观察记录（v1.0.1，2026-12-23）**：国服安装目录下官方启动器隐藏启动、UIA 读到“开始游戏”、点击后检测到游戏本体、退出后立即关闭启动器并抑制闪窗。详见 [docs/evidence/2026-12-23-local-observation.md](docs/evidence/2026-12-23-local-observation.md)。
- **尚未在 1.1.0 上完成实机验证**：自提权等待子实例的 Steam 全链路、更新/登录阻挡的实际弹窗流程、冷/热启动、角色语音/音效、反作弊、官方图形设置、进程接力、`CloseMode=graceful`、Steam 在线状态与时长。不要把这些未验证项当作已完成结论。

## 构建与测试

需要 Windows + Visual Studio 2022（MSVC v143）和 CMake：

```powershell
.\build.ps1
.\tests\Test-Bridge.ps1
.\capture\Test-Capture.ps1
```

GitHub Actions 会在 Windows runner 上自动编译并运行桥接器测试与 Capture 测试，产物为 `Release\SilverPalaceLaunchBridge.exe`。

## 免责声明

本项目为非官方辅助工具，与《白银之城》开发/发行方无关。它只自动化官方启动器的正常点击流程，但使用第三方自动化工具仍可能受游戏用户协议约束，请自行评估风险。