# SilverPalaceLaunchBridge

《白银之城》官方启动器桥接器：和 [NevernessToEvernessLaunchBridge](https://github.com/yss161/NevernessToEvernessLaunchBridge) 一样的原理，**不绕过官方启动器**，而是启动官方启动器、自动隐藏窗口、等待界面显示“开始游戏”后点击，再跟踪游戏进程直到退出。

- 走官方启动器的正常资源检查、登录和启动流程，不伪造共享内存握手，也不修改任何游戏文件。
- 启动器只需要短暂隐藏，窗口恢复/出错时会把官方启动器窗口重新显示出来。
- 检测到官方启动器需要或正在更新时，会恢复窗口并提示你先完成更新，不会一直卡住。
- 游戏退出时立即关闭本次启动的官方启动器（包括它的监控子进程），不会在退出后闪出启动器窗口。
- 单文件 EXE，无需安装运行库；内置官方启动器图标；需要管理员权限（官方启动器本身要求管理员）。

## 使用

1. 从本仓库的 [Releases](https://github.com/yss161/SilverPalaceLaunchBridge/releases) 下载 `SilverPalaceLaunchBridge.exe`（也可以自行运行 `build.ps1` 编译）。
2. 把 EXE 放到官方启动器安装目录，例如：

   ```text
   C:\Program Files\SilverPalaceLauncherCN\
   ```

   放在安装目录的任意子目录也可以，程序会自动向上查找安装根目录；也可以放在其他位置并用 `--install-root` 指定。
3. 双击 `SilverPalaceLaunchBridge.exe`，同意 UAC 提示即可。之后它会自动完成启动流程，不需要手动打开官方启动器。

> 因为是驱动官方启动器，所以和异环桥接器一样需要管理员权限：官方启动器 `SilverPalaceLauncherCN.exe` 的清单要求管理员权限，桥接器需要以同等权限操作它的窗口。

如果官方启动器已经打开着也没有关系，桥接器会附着到正在运行的启动器窗口；这种情况下游戏退出后不会关闭用户自己开的启动器。

### 命令行参数

```text
SilverPalaceLaunchBridge.exe [--install-root <目录>] [--config <ini>] [--no-dialog]
SilverPalaceLaunchBridge.exe --validate [--install-root <目录>] [--config <ini>] [--no-dialog]
```

- `--install-root <目录>`：手动指定白银之城启动器安装根目录（例如 `C:\Program Files\SilverPalaceLauncherCN`）。
- `--config <ini>`：指定配置文件路径；默认读取 EXE 同目录的 `SilverPalaceLaunchBridge.ini`（存在时）。
- `--validate`：只检查配置、安装目录、启动器和游戏路径并写日志，不启动任何窗口；用于排查路径问题。
- `--no-dialog`：失败时不弹窗。
- 未知参数以及 Steam 风格的“游戏 exe + 参数”尾部会被忽略，并在日志里做脱敏记录，方便作为 Steam 启动选项使用而不影响其他程序。

## 工作原理

1. 从 EXE 所在目录向上查找安装根目录（包含版本目录与 `Silver Palace` 游戏目录），选择版本号最高的 `*\SilverPalaceLauncherCN.exe` 作为官方启动器。
2. 以隐藏方式启动官方启动器，并用 WinEvent 钩子 + 后台轮询持续抑制主窗口（Win32 类名 `Qt693QWindowOwnDCIcon`，也会匹配 `Qt*QWindowOwnDC*` 以及标题“白银之城”）显示。
3. 通过 Windows UI Automation 读取开始按钮控件（类名 `GameStatusButton`）的状态：
   - 文案为“开始游戏”且按钮可用：向启动器窗口发送鼠标消息点击按钮。
   - 文案包含更新/下载/暂停/校验等关键词并持续约 2.5 秒：恢复启动器窗口，提示先在官方启动器中完成更新，然后退出。
   - 超时仍未就绪：停止隐藏并恢复启动器窗口，弹出错误提示。
4. 等待官方启动器按正常流程拉起 `SilverPalaceClient-Win64-Shipping.exe`，跟踪该进程；游戏进程退出时立即在隐藏状态下结束本次启动的官方启动器（避免启动器自动弹回窗口时闪现），随后清理 `SilverPalaceMonitorCN.exe` 子进程并退出。

全程不注入游戏进程、不读写游戏内存、不修改游戏文件，也不访问网络。日志只写入 EXE 同目录的 `SilverPalaceLaunchBridge-log\SilverPalaceLaunchBridge.log`（保留 7 天）。

## 配置文件

可选的 `SilverPalaceLaunchBridge.ini` 与 EXE 放在同一目录即可，所有配置项都有默认值。完整示例见 [examples/SilverPalaceLaunchBridge.ini](examples/SilverPalaceLaunchBridge.ini)，常用项：

- `[Paths] InstallRoot` / `LauncherPath` / `GameCandidates`：覆盖自动发现的路径。
- `[Launcher] ReadyButtonTexts` / `UpdateKeywords` / `FallbackClickXRatio` / `FallbackClickYRatio`：界面文案或按钮位置变化时调整。
- `[Timing] ReadyTimeoutSeconds`：等待启动器就绪的超时时间（默认 120 秒）。
- `[Behavior] StartHidden` / `SuppressWindow` / `CloseAfterGame`：是否隐藏窗口、是否在游戏退出后关闭本次启动的启动器。

## 常见问题

- **关闭游戏后启动器会闪一下**：v1.0.1 已修复。官方启动器会在游戏进程退出时自动恢复窗口；现在桥接器会等游戏进程句柄退出后立即结束隐藏中的启动器，并用 WinEvent 钩子 + 5ms 轮询抑制窗口显示。
- **界面/日志提示需要更新**：桥接器会恢复官方启动器窗口并退出，请在官方启动器中完成更新后重新运行桥接器。
- **提示找不到安装目录**：确认启动器是国服安装版并包含 `1.2.x.x\SilverPalaceLauncherCN.exe` 和 `Silver Palace\SilverPalace\Binaries\Win64\SilverPalaceClient-Win64-Shipping.exe`，或用 `--install-root` 指定安装根目录。
- **官方启动器改了 UI 或类名**：可在 INI 中调整 `WindowClassName` / `StatusButtonClassName` / `ReadyButtonTexts` / `UpdateKeywords`，并查看日志里的 `launcher.status` 记录。
- **杀毒软件拦截**：本程序是未签名的静态编译 EXE，并以管理员权限运行；源码完全公开，可自行审查后用 `build.ps1` 编译。
- **和 `SilverPalaceQuickLaunch` 的区别**：那个项目直接复现共享内存握手绕过启动器；本项目通过官方启动器启动游戏，账号/反作弊链路与官方一致，但需要管理员权限且依赖启动器界面。

## 构建

需要 Windows + Visual Studio 2022（MSVC v143）和 CMake：

```powershell
.\build.ps1
.\tests\Test-Bridge.ps1
```

GitHub Actions 会在 Windows runner 上自动编译并运行测试，产物为 `Release\SilverPalaceLaunchBridge.exe`。

## 免责声明

本项目为非官方辅助工具，与《白银之城》开发/发行方无关。它只自动化官方启动器的正常点击流程，但使用第三方自动化工具仍可能受游戏用户协议约束，请自行评估风险。