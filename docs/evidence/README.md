# 证据目录说明

本目录只保存脱敏后的桥接器运行证据与采集说明，不保存官方加密日志原文、账号/令牌/Cookie/密码/票据或可复用认证材料。

- `2026-12-23-local-observation.md`：v1.0.1 在国服本机的一次桥接器日志观察记录（路径已脱敏为安装根占位）。
- 固定样本：`capture/samples/redacted-sample.md`（纯虚构，仅验证格式与脱敏）。
- 后续实机证据：使用 `capture/Capture-BridgeContext.ps1` 采集后，将脱敏后的 `capture-summary.md` 复制到本目录，并注明采集日期、渠道、官方版本以及证据等级（实机确认 / 自动测试确认 / 推断未验证）。

当前缺口：1.1.0 的真实 UAC/Steam 链路、更新/登录弹窗、进程接力和退出后窗口行为尚未采集，需按 `capture/README.md` 的步骤在实机上补充。