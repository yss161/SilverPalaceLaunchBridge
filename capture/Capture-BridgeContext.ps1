<#
.SYNOPSIS
Read-only diagnostic capture for SilverPalaceLaunchBridge evidence collection.

.DESCRIPTION
Collects environment, installation, shortcut, process-chain and official-log metadata
inside the selected installation root only. It never launches the game, never reads
authentication memory, never starts processes beyond the bridge's own --validate check,
and redacts user names, credentials and unknown command-line values before writing.
#>
param(
    [Parameter(Mandatory = $true)][string] $InstallRoot,
    [string] $BridgeExe = '',
    [Parameter(Mandatory = $true)][string] $OutputDirectory
)

$ErrorActionPreference = 'Stop'
$script:AllowedArguments = @('--validate', '--no-dialog', '--no-elevate', '--help')

function Protect-Text([AllowNull()][string] $Value) {
    if ([string]::IsNullOrEmpty($Value)) { return '' }
    $text = $Value
    if ($env:USERNAME) { $text = $text.Replace($env:USERNAME, '<user>') }
    $text = [regex]::Replace($text, '(?i)C:\\Users\\[^\\]+', '<user-profile>')
    $text = [regex]::Replace($text, '(?i)(token|secret|password|passwd|session|auth|ticket|cookie|apikey|api-key|access-key|key)=([^\s"]+)', '$1=<redacted>')
    return $text
}

function Protect-Arguments([AllowNull()][string] $Value) {
    if ([string]::IsNullOrWhiteSpace($Value)) { return '<none>' }
    $kept = New-Object System.Collections.Generic.List[string]
    foreach ($token in ($Value -split '\s+')) {
        if ($script:AllowedArguments -contains $token.ToLowerInvariant()) { $kept.Add($token) }
        else { $kept.Add('<redacted>') }
    }
    return ($kept -join ' ')
}

function Get-RelativeDisplay([string] $Root, [string] $FullPath) {
    try {
        $relative = [IO.Path]::GetRelativePath($Root, $FullPath)
        if (-not $relative.StartsWith('..') -and -not [IO.Path]::IsPathRooted($relative)) { return Protect-Text $relative }
    } catch { }
    return '<outside-scope>'
}

function Test-InsideRoot([string] $Root, [string] $FullPath) {
    if ([string]::IsNullOrWhiteSpace($FullPath)) { return $false }
    try {
        $rootFull = [IO.Path]::GetFullPath($Root).TrimEnd([IO.Path]::DirectorySeparatorChar)
        $targetFull = [IO.Path]::GetFullPath($FullPath)
        return $targetFull.StartsWith($rootFull + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)
    } catch { return $false }
}

if (-not (Test-Path -LiteralPath $InstallRoot -PathType Container)) { throw "Install root does not exist: $InstallRoot" }
$root = [IO.Path]::GetFullPath($InstallRoot)
[void](New-Item -ItemType Directory -Path $OutputDirectory -Force)
$outFull = [IO.Path]::GetFullPath($OutputDirectory)

$lines = New-Object System.Collections.Generic.List[string]
$lines.Add('# Silver Palace Bridge Capture')
$lines.Add('')
$lines.Add("采集时间：$((Get-Date).ToString('yyyy-MM-dd HH:mm:ss zzz'))")
$lines.Add("时区：$([TimeZoneInfo]::Local.Id)")
$lines.Add("系统：$([Environment]::OSVersion.VersionString)（$([System.Runtime.InteropServices.RuntimeInformation]::OSArchitecture)）")
$lines.Add("安装根目录（相对或占位）：$(Protect-Text (Split-Path $root -Leaf))")
$lines.Add('')

$lines.Add('## 安装文件元信息')
$lines.Add('| 相对路径 | 大小 | ProductVersion | FileVersion |')
$lines.Add('| --- | --- | --- | --- |')
$stubFiles = @()
$allFiles = Get-ChildItem -LiteralPath $root -Recurse -File -ErrorAction SilentlyContinue |
    Where-Object { $_.Name -in @('SilverPalaceLauncherCN.exe', 'SilverPalaceMonitorCN.exe', 'SilverPalaceClient-Win64-Shipping.exe') } |
    Select-Object -First 30
foreach ($file in $allFiles) {
    if (-not (Test-InsideRoot $root $file.FullName)) { continue }
    $rel = Get-RelativeDisplay $root $file.FullName
    $product = '<unknown>'; $version = '<unknown>'
    try { $info = [Diagnostics.FileVersionInfo]::GetVersionInfo($file.FullName); $product = Protect-Text $info.ProductVersion; $version = Protect-Text $info.FileVersion } catch { }
    $lines.Add("| $rel | $($file.Length) | $product | $version |")
    $stubFiles += [ordered]@{ relativePath = $rel; bytes = $file.Length; productVersion = $product; fileVersion = $version }
}
$lines.Add('')

$lines.Add('## 官方快捷方式（仅元数据）')
$shortcutDirs = @([Environment]::GetFolderPath('Desktop'), [Environment]::GetFolderPath('StartMenu'))
$wsh = New-Object -ComObject WScript.Shell
foreach ($dir in $shortcutDirs) {
    if (-not (Test-Path -LiteralPath $dir)) { continue }
    $shortcuts = Get-ChildItem -LiteralPath $dir -Recurse -Filter '*.lnk' -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -match 'Silver|白银' } | Select-Object -First 8
    foreach ($shortcut in $shortcuts) {
        try {
            $link = $wsh.CreateShortcut($shortcut.FullName)
            $target = Protect-Text $link.TargetPath
            $argsText = Protect-Arguments $link.Arguments
            $workDir = Protect-Text $link.WorkingDirectory
            $lines.Add("- $($shortcut.Name)：目标 ``$target``，参数 ``$argsText``，工作目录 ``$workDir``")
        } catch {
            $lines.Add("- $($shortcut.Name)：无法读取快捷方式（$((Protect-Text $_.Exception.Message))）")
        }
    }
}
$lines.Add('')

$lines.Add('## 本次安装范围内的相关进程')
$lines.Add('| PID | 父 PID | 进程名 | 相对路径 | 创建时间 | 是否提权 | 说明 |')
$lines.Add('| --- | --- | --- | --- | --- | --- | --- |')
$processRows = @()
try {
    $procs = Get-CimInstance Win32_Process -ErrorAction Stop
    foreach ($proc in $procs) {
        $exe = $proc.ExecutablePath
        if (-not (Test-InsideRoot $root $exe)) { continue }
        $rel = Get-RelativeDisplay $root $exe
        $created = '<unknown>'
        try { if ($proc.CreationDate) { $created = ([Management.ManagementDateTimeConverter]::ToDateTime($proc.CreationDate)).ToString('yyyy-MM-dd HH:mm:ss') } } catch { }
        $lines.Add("| $($proc.ProcessId) | $($proc.ParentProcessId) | $($proc.Name) | $rel | $created | <unknown> | 仅安装范围内进程；未读取认证内存 |")
        $processRows += [ordered]@{ pid = $proc.ProcessId; parentPid = $proc.ParentProcessId; name = $proc.Name; relativePath = $rel; created = $created }
    }
} catch {
    $lines.Add("| <unknown> | <unknown> | <unknown> | <unknown> | <unknown> | <unknown> | 进程枚举失败：$(Protect-Text $_.Exception.Message) |")
}
$lines.Add('')

$lines.Add('## 官方日志元信息（只记录文件元数据，不读取加密内容）')
$logCandidates = @(
    (Join-Path $env:APPDATA 'SilverPalaceLauncherCN\Logs'),
    (Join-Path $root 'Silver Palace\SilverPalace\Saved\Logs')
)
$logMeta = @()
foreach ($dir in $logCandidates) {
    if (-not (Test-Path -LiteralPath $dir)) { continue }
    $entries = Get-ChildItem -LiteralPath $dir -File -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending | Select-Object -First 20
    foreach ($entry in $entries) {
        $lines.Add("- ``$(Protect-Text $entry.Name)``：$($entry.Length) 字节，修改时间 $($entry.LastWriteTime.ToString('yyyy-MM-dd HH:mm:ss'))")
        $logMeta += [ordered]@{ name = (Protect-Text $entry.Name); bytes = $entry.Length; modified = $entry.LastWriteTime.ToString('o') }
    }
}
$lines.Add('')

$bridgeResult = '<not-run>'
if (-not [string]::IsNullOrWhiteSpace($BridgeExe)) {
    if (-not (Test-Path -LiteralPath $BridgeExe -PathType Leaf)) { throw "Bridge EXE does not exist: $BridgeExe" }
    $bridgeFull = [IO.Path]::GetFullPath($BridgeExe)
    & $bridgeFull '--validate' '--no-dialog' '--install-root' $root | Out-Null
    $bridgeResult = "exit=$LASTEXITCODE"
    $lines.Add('## 桥接器 --validate 结果')
    $lines.Add("- 退出码：$LASTEXITCODE")
    $bridgeLog = Join-Path (Split-Path $bridgeFull -Parent) 'SilverPalaceLaunchBridge-log\SilverPalaceLaunchBridge.log'
    if (Test-Path -LiteralPath $bridgeLog) {
        $tail = Get-Content -LiteralPath $bridgeLog -Tail 12 -ErrorAction SilentlyContinue
        $lines.Add('```text')
        foreach ($row in $tail) { $lines.Add((Protect-Text $row)) }
        $lines.Add('```')
    }
    $lines.Add('')
}

$lines.Add('## 待人工补充（实机验证）')
$lines.Add('- 官方入口→运行时/SDK 宿主→包装入口→本体的进程接力时间线（请在 Capture 运行期间通过官方入口正常启动并退出）。')
$lines.Add('- 冷启动/热启动、登录状态、角色语音/音效、反作弊、官方图形设置、游戏退出与启动器清理结果。')
$lines.Add('- 采集工具为只读快照，不保证捕获短命进程；无法读取的字段已标记为 <unknown>。')

$reportPath = Join-Path $outFull 'capture-summary.md'
Set-Content -LiteralPath $reportPath -Value ($lines -join "`r`n") -Encoding UTF8
$json = [ordered]@{
    capturedAt = (Get-Date).ToString('o')
    timeZone = [TimeZoneInfo]::Local.Id
    os = [Environment]::OSVersion.VersionString
    architecture = [string][System.Runtime.InteropServices.RuntimeInformation]::OSArchitecture
    files = $stubFiles
    processes = $processRows
    officialLogs = $logMeta
    bridgeValidate = $bridgeResult
}
Set-Content -LiteralPath (Join-Path $outFull 'capture-data.json') -Value ($json | ConvertTo-Json -Depth 6) -Encoding UTF8
Write-Host "Capture written to $reportPath"