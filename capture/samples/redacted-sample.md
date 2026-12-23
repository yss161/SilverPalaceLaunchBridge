# Silver Palace Bridge Capture（脱敏固定样本）

> 本样本仅用于验证采集格式与脱敏规则，全部路径、PID、时间和账号均为虚构值，不代表任何实机验证结论。

- 采集时间：2026-01-01 12:00:00 +08:00
- 时区：Asia/Shanghai（示例）
- 系统：Windows 10.0.26100（X64）
- 渠道：示例渠道 / 未验证
- 安装根目录：`<install-root>`（已脱敏为占位符，不记录个人绝对路径）

## 安装文件元信息

| 相对路径 | 大小 | ProductVersion | FileVersion |
| --- | --- | --- | --- |
| `1.2.8.2416\SilverPalaceLauncherCN.exe` | 123456 | 1.2.8.2416 | 1.2.8.2416 |
| `1.2.8.2416\SilverPalaceMonitorCN.exe` | 23456 | 1.2.8.2416 | 1.2.8.2416 |
| `Silver Palace\SilverPalace\Binaries\Win64\SilverPalaceClient-Win64-Shipping.exe` | 222284664 | 1.0.0.36 | 1.0.0.36 |

## 官方快捷方式（仅元数据）

- `白银之城.lnk`：目标 `<install-root>\SilverPalaceLauncherCN.exe`，参数 `<none>`，工作目录 `<install-root>`

## 相关进程（仅安装范围内）

| PID | 父 PID | 进程名 | 相对路径 | 创建时间 | 是否提权 | 说明 |
| --- | --- | --- | --- | --- | --- | --- |
| 1000 | 900 | SilverPalaceLauncherCN.exe | `1.2.8.2416\SilverPalaceLauncherCN.exe` | 2026-01-01 12:00:01 | `<unknown>` | 虚构样本 |
| 1010 | 1000 | SilverPalaceMonitorCN.exe | `1.2.8.2416\SilverPalaceMonitorCN.exe` | 2026-01-01 12:00:02 | `<unknown>` | 虚构样本 |
| 1020 | 1000 | SilverPalaceClient-Win64-Shipping.exe | `Silver Palace\SilverPalace\Binaries\Win64\SilverPalaceClient-Win64-Shipping.exe` | 2026-01-01 12:00:03 | `<unknown>` | 虚构样本 |

## 脱敏规则检查

- 账号：`<user>`，昵称：`<redacted>`
- 命令行：`SilverPalaceLauncherCN.exe <redacted>`
- 令牌：`access-token=<redacted>`
- 原始认证材料、Cookie、密码和票据不读取、不保存。

## 证据分级

- 实机确认：无（本样本不是实机记录）。
- 自动测试确认：采集脚本字段与脱敏规则。
- 推断/未验证：官方启动器与游戏版本行为。