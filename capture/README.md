# 只读诊断采集（Capture）

`Capture-BridgeContext.ps1` 是独立的只读 PowerShell 采集工具，不随正式桥接器发布，也不会启动游戏或修改官方文件。它只采集：

- 采集时间、时区、系统版本、架构；
- 安装根目录内官方启动器、监控进程和游戏本体的文件元信息（大小、FileVersion、ProductVersion）；
- 桌面和开始菜单中名称包含 Silver / 白银 的快捷方式目标、工作目录和**脱敏后的**参数（仅保留 `--validate`、`--no-dialog` 等白名单参数，其余显示 `<redacted>`）；
- 仅位于安装根目录内的相关进程 PID、父 PID、相对路径、创建时间；安装范围外的进程不记录；
- 官方日志目录内文件元信息（名称、大小、修改时间），**不读取**官方加密日志内容；
- 可选：对指定桥接器 EXE 运行 `--validate --no-dialog --install-root <目录>` 并附带日志尾部。

用户名、个人目录、令牌、Cookie、密码、会话和未知参数值在写盘前脱敏；读取不到的字段写为 `<unknown>`，不猜测补齐。

## 使用

```powershell
pwsh ./capture/Capture-BridgeContext.ps1 `
  -InstallRoot "C:\Program Files\SilverPalaceLauncherCN" `
  -BridgeExe "C:\Program Files\SilverPalaceLauncherCN\SilverPalaceLaunchBridge.exe" `
  -OutputDirectory ".\capture-output"
```

输出 `capture-summary.md`（供人工阅读和提交脱敏证据）与 `capture-data.json`。

## 实机采集步骤

1. 先不启动游戏，运行上面的命令生成基线快照。
2. 保持脚本可再次运行，通过官方桌面快捷方式或 Steam 正常启动游戏，手动完成登录、进入可操作画面。
3. 分别记录：官方入口→运行时/SDK 宿主→监控进程→游戏本体的进程接力、从点击到本体出现的时间、开始按钮文案变化、是否弹更新/登录/错误窗口。
4. 正常退出游戏，再次运行采集命令，对比退出后官方启动器是否退出、是否闪窗。
5. 将脱敏后的 `capture-summary.md` 放入 `docs/evidence/` 并注明“实机确认 / 自动测试确认 / 推断未验证”。

## 边界

- 快照式采集可能漏掉短命进程；如需捕获短命中间进程，应在实机操作时录制并人工标注缺口。
- 不读取认证内存、不保存可复用认证材料、不扫描安装目录之外的磁盘。
- `capture/samples/redacted-sample.md` 是纯虚构固定样本，用于验证格式和脱敏规则，不能作为实机证据。
- 自动测试：`pwsh ./capture/Test-Capture.ps1`。