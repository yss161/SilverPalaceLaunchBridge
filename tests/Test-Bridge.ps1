param([string] $ProjectRoot = (Split-Path $PSScriptRoot -Parent))

$ErrorActionPreference = 'Stop'
$bridgeName = 'SilverPalaceLaunchBridge'
$bridgeExe = Join-Path $ProjectRoot "Release\$bridgeName.exe"
$testHost = Join-Path $ProjectRoot "build\native-x64\Release\${bridgeName}TestHost.exe"
$testRoot = Join-Path ([IO.Path]::GetTempPath()) ("spl-bridge-test-" + [Guid]::NewGuid().ToString('N'))
$resolvedTemp = [IO.Path]::GetFullPath([IO.Path]::GetTempPath())
$resolvedTest = [IO.Path]::GetFullPath($testRoot)
if (-not $resolvedTest.StartsWith(($resolvedTemp.TrimEnd([IO.Path]::DirectorySeparatorChar) + [IO.Path]::DirectorySeparatorChar), [StringComparison]::OrdinalIgnoreCase) -or
    -not (Split-Path $resolvedTest -Leaf).StartsWith('spl-bridge-test-', [StringComparison]::Ordinal)) {
    throw "Test directory is outside the system temporary directory: $resolvedTest"
}

function New-Stub([string] $Path) {
    [void](New-Item -ItemType Directory -Path (Split-Path $Path -Parent) -Force)
    [IO.File]::WriteAllBytes($Path, [byte[]](1, 2, 3))
}

function Assert-True([bool] $Condition, [string] $Message) {
    if (-not $Condition) { throw $Message }
}

function Invoke-Bridge([string[]] $Arguments) {
    return Invoke-BridgeExecutable -Executable $testHost -Arguments $Arguments
}

function Invoke-BridgeExecutable([string] $Executable, [string[]] $Arguments) {
    $process = Start-Process -FilePath $Executable -ArgumentList $Arguments -Wait -PassThru
    return $process.ExitCode
}

$logFile = Join-Path (Split-Path $testHost -Parent) "$bridgeName-log\$bridgeName.log"
$logDir = Split-Path $logFile -Parent

try {
    if (-not (Test-Path -LiteralPath $bridgeExe)) { throw "Production bridge was not built: $bridgeExe" }
    if (-not (Test-Path -LiteralPath $testHost)) { throw "Test host was not built: $testHost" }
    if (Test-Path -LiteralPath $logDir) { Remove-Item -LiteralPath $logDir -Recurse -Force }

    # State machine, process identity, path boundary, version ordering and self-test build guard.
    Assert-True ((Invoke-Bridge @('--self-test', '--no-dialog')) -eq 0) 'Bridge self-test failed.'
    $log = [IO.File]::ReadAllText($logFile)
    Assert-True ($log -match 'selftest\.passed' -and $log -match 'checks=\d+') 'Self-test pass event was not logged.'
    Assert-True ($log -match '\[\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}[+-]\d{2}:\d{2}\] \[run=[0-9a-f]{12} pid=\d+\] \[INFO\]') 'Log timestamp/run/pid prefix is not ISO 8601 with timezone.'

    [void](New-Item -ItemType Directory -Path $testRoot)
    $standard = Join-Path $testRoot 'standard'
    New-Stub (Join-Path $standard 'Launcher.exe')
    New-Stub (Join-Path $standard '1.2.8.2416\SilverPalaceLauncherCN.exe')
    New-Stub (Join-Path $standard '1.2.8.2416\SilverPalaceMonitorCN.exe')
    New-Stub (Join-Path $standard '1.2.10.0\SilverPalaceLauncherCN.exe')
    New-Stub (Join-Path $standard '1.2.10.0\SilverPalaceMonitorCN.exe')
    New-Stub (Join-Path $standard 'Silver Palace\SilverPalaceClient.exe')
    New-Stub (Join-Path $standard 'Silver Palace\SilverPalace\Binaries\Win64\SilverPalaceClient-Win64-Shipping.exe')

    Assert-True ((Invoke-Bridge @('--validate', '--no-dialog', '--install-root', $standard)) -eq 0) 'Standard installation discovery failed.'
    $log = [IO.File]::ReadAllText($logFile)
    Assert-True ($log -match 'launcher=.*1\.2\.10\.0\\SilverPalaceLauncherCN\.exe') 'Highest launcher version was not selected.'
    Assert-True ($log -match 'game=.*Silver Palace\\SilverPalace\\Binaries\\Win64\\SilverPalaceClient-Win64-Shipping\.exe') 'Game path discovery failed.'
    Assert-True ($log -match 'bridge\.config' -and $log -match 'clickRetryCount=1' -and $log -match 'closeMode=immediate') 'Effective configuration was not logged.'
    Assert-True ($log -match 'process\.check' -and $log -match 'existingGameCount=0') 'Local process detection was not logged.'

    Assert-True ((Invoke-Bridge @('--validate', '--no-dialog', '--install-root', $standard, (Join-Path $standard 'SilverPalaceClient.exe'), '-steam-flag', 'steam-value')) -eq 0) 'Steam command tail isolation failed.'
    $log = [IO.File]::ReadAllText($logFile)
    Assert-True ($log -match 'steamCommandTailIgnored=true' -and $log -match 'arguments\.ignored') 'Steam command tail was not logged as ignored.'
    Assert-True ((Invoke-Bridge @('--validate', '--no-dialog', '--install-root', $standard, '--', (Join-Path $standard 'SilverPalaceClient.exe'), '--steam-owned-option')) -eq 0) 'Explicit Steam command separator handling failed.'
    Assert-True ((Invoke-Bridge @('--unknown-bridge-option', '--custom-value=visible', '--access-token=secret', '--session', 'private-session', '--validate', '--no-dialog', '--install-root', $standard)) -eq 0) 'Unknown bridge options must be ignored.'
    $log = [IO.File]::ReadAllText($logFile)
    Assert-True ($log -match 'arguments\.ignored' -and $log -match '--unknown-bridge-option' -and $log -match 'custom-value=visible') 'Ignored arguments were not logged.'
    Assert-True ($log -match 'access-token=<redacted>' -and $log -notmatch 'access-token=secret' -and $log -notmatch 'private-session') 'Sensitive argument redaction failed.'

    $nestedBridgeDirectory = Join-Path $standard 'Silver Palace\Tools\Steam\Nested\Bridge'
    [void](New-Item -ItemType Directory -Path $nestedBridgeDirectory -Force)
    $nestedBridge = Join-Path $nestedBridgeDirectory (Split-Path $testHost -Leaf)
    Copy-Item -LiteralPath $testHost -Destination $nestedBridge
    Assert-True ((Invoke-BridgeExecutable -Executable $nestedBridge -Arguments @('--validate', '--no-dialog')) -eq 0) 'Discovery from an arbitrary nested installation directory failed.'
    $nestedLog = Join-Path $nestedBridgeDirectory "$bridgeName-log\$bridgeName.log"
    Assert-True ((Test-Path -LiteralPath $nestedLog) -and ([IO.File]::ReadAllText($nestedLog) -match 'bridge\.validate_success')) 'Nested installation log was not written next to the nested EXE.'

    # Fixed sample with a different channel/version directory and relative config.
    $channel = Join-Path $testRoot 'channel-b'
    New-Stub (Join-Path $channel '2.0.1\SilverPalaceLauncherCN.exe')
    New-Stub (Join-Path $channel 'Silver Palace\SilverPalace\Binaries\Win64\SilverPalaceClient-Win64-Shipping.exe')
    $channelConfig = Join-Path $testRoot 'channel.ini'
    [IO.File]::WriteAllText($channelConfig, "[Paths]`r`nLauncherArguments=--channel=test`r`n[Behavior]`r`nCloseMode=graceful`r`n")
    Assert-True ((Invoke-Bridge @('--validate', '--no-dialog', '--install-root', $channel, '--config', $channelConfig)) -eq 0) 'Alternate channel sample validation failed.'
    $log = [IO.File]::ReadAllText($logFile)
    Assert-True ($log -match 'launcher=.*2\.0\.1\\SilverPalaceLauncherCN\.exe' -and $log -match 'launcherArguments=--channel=test' -and $log -match 'closeMode=graceful') 'Alternate channel or configured launcher arguments were not applied.'

    $exampleConfig = Join-Path $ProjectRoot 'examples\SilverPalaceLaunchBridge.ini'
    Assert-True ((Invoke-Bridge @('--validate', '--no-dialog', '--install-root', $standard, '--config', $exampleConfig)) -eq 0) 'Example configuration validation failed.'
    $exampleText = [IO.File]::ReadAllText($exampleConfig)
    Assert-True ($exampleText -notmatch '[A-Za-z]:\\' -and $exampleText -notmatch 'Users\\') 'Example configuration contains an absolute user path.'

    $custom = Join-Path $testRoot 'custom'
    New-Stub (Join-Path $custom 'Launchers\CustomLauncher.exe')
    New-Stub (Join-Path $custom 'Games\Deep\CustomGame.exe')
    $config = Join-Path $testRoot 'custom.ini'
    [IO.File]::WriteAllText($config, "[Paths]`r`nLauncherPath=Launchers\CustomLauncher.exe`r`nGameCandidates=Games\Deep\CustomGame.exe`r`nGameProcessName=CustomGame.exe`r`n")
    Assert-True ((Invoke-Bridge @('--validate', '--no-dialog', '--install-root', $custom, '--config', $config)) -eq 0) 'Config override validation failed.'
    $log = [IO.File]::ReadAllText($logFile)
    Assert-True ($log -match 'launcher=.*Launchers\\CustomLauncher\.exe' -and $log -match 'game=.*Games\\Deep\\CustomGame\.exe') 'Configured paths were not selected.'

    $badConfig = Join-Path $testRoot 'bad.ini'
    [IO.File]::WriteAllText($badConfig, "[Launcher]`r`nFallbackClickXRatio=1.5`r`n")
    Assert-True ((Invoke-Bridge @('--validate', '--no-dialog', '--install-root', $standard, '--config', $badConfig)) -ne 0) 'Invalid configuration value must fail.'
    $log = [IO.File]::ReadAllText($logFile)
    Assert-True ($log -match 'bridge\.failure' -and $log -match 'Configuration value for Launcher\.FallbackClickXRatio') 'Invalid configuration error was not logged.'

    # Multiple launcher candidates: equal highest version and non-version directories must fail.
    $ambiguous = Join-Path $testRoot 'ambiguous-launcher'
    New-Stub (Join-Path $ambiguous '1.2.0\SilverPalaceLauncherCN.exe')
    New-Stub (Join-Path $ambiguous '1.2.0.0\SilverPalaceLauncherCN.exe')
    New-Stub (Join-Path $ambiguous 'Silver Palace\SilverPalace\Binaries\Win64\SilverPalaceClient-Win64-Shipping.exe')
    Assert-True ((Invoke-Bridge @('--validate', '--no-dialog', '--install-root', $ambiguous)) -ne 0) 'Ambiguous launcher candidates must fail.'
    $log = [IO.File]::ReadAllText($logFile)
    Assert-True ($log -match 'Multiple official launcher candidates') 'Ambiguous launcher error was not logged.'
    $nonVersion = Join-Path $testRoot 'nonversion-launcher'
    New-Stub (Join-Path $nonVersion 'beta\SilverPalaceLauncherCN.exe')
    New-Stub (Join-Path $nonVersion '1.2.0\SilverPalaceLauncherCN.exe')
    New-Stub (Join-Path $nonVersion 'Silver Palace\SilverPalace\Binaries\Win64\SilverPalaceClient-Win64-Shipping.exe')
    Assert-True ((Invoke-Bridge @('--validate', '--no-dialog', '--install-root', $nonVersion)) -ne 0) 'Non-version launcher candidates must fail.'

    # Bounded game discovery: excluded directories and over-depth copies are ignored; two live candidates conflict.
    $bounded = Join-Path $testRoot 'bounded'
    New-Stub (Join-Path $bounded '1.0.0\SilverPalaceLauncherCN.exe')
    New-Stub (Join-Path $bounded 'Backup\SilverPalaceClient-Win64-Shipping.exe')
    New-Stub (Join-Path $bounded 'Good\SilverPalaceClient-Win64-Shipping.exe')
    $boundedConfig = Join-Path $testRoot 'bounded.ini'
    [IO.File]::WriteAllText($boundedConfig, "[Paths]`r`nGameCandidates=Missing\NoGame.exe`r`n")
    Assert-True ((Invoke-Bridge @('--validate', '--no-dialog', '--install-root', $bounded, '--config', $boundedConfig)) -eq 0) 'Excluded directory game copy was not ignored.'
    $log = [IO.File]::ReadAllText($logFile)
    Assert-True ($log -match 'Good\\SilverPalaceClient-Win64-Shipping\.exe' -and $log -notmatch 'Backup\\SilverPalaceClient-Win64-Shipping\.exe') 'Wrong bounded game candidate was selected.'
    New-Stub (Join-Path $bounded 'Other\SilverPalaceClient-Win64-Shipping.exe')
    Assert-True ((Invoke-Bridge @('--validate', '--no-dialog', '--install-root', $bounded, '--config', $boundedConfig)) -ne 0) 'Multiple game candidates must fail.'
    $log = [IO.File]::ReadAllText($logFile)
    Assert-True ($log -match 'Multiple game executable candidates') 'Multiple game candidate error was not logged.'

    $deep = Join-Path $testRoot 'deep'
    New-Stub (Join-Path $deep '1.0.0\SilverPalaceLauncherCN.exe')
    New-Stub (Join-Path $deep 'Level1\Level2\Level3\SilverPalaceClient-Win64-Shipping.exe')
    $deepConfig = Join-Path $testRoot 'deep.ini'
    [IO.File]::WriteAllText($deepConfig, "[Paths]`r`nGameCandidates=Missing\NoGame.exe`r`n[Discovery]`r`nSearchDepth=1`r`n")
    Assert-True ((Invoke-Bridge @('--validate', '--no-dialog', '--install-root', $deep, '--config', $deepConfig)) -ne 0) 'Over-depth game candidate must not be found.'

    # Log retention: entries older than seven days are removed, recent entries and structure survive.
    $old = "[$((Get-Date).AddDays(-7).AddMinutes(-5).ToString('o'))] old-entry"
    $recent = "[$((Get-Date).AddDays(-6).AddHours(-23).ToString('o'))] recent-entry"
    [IO.File]::WriteAllLines($logFile, [string[]]@($old, $recent))
    Assert-True ((Invoke-Bridge @('--validate', '--no-dialog', '--install-root', $standard)) -eq 0) 'Retention validation run failed.'
    $log = [IO.File]::ReadAllText($logFile)
    Assert-True (-not $log.Contains('old-entry') -and $log.Contains('recent-entry')) 'Seven-day log retention failed.'
    $logFiles = @(Get-ChildItem -LiteralPath $logDir -File)
    Assert-True ($logFiles.Count -eq 1 -and $logFiles[0].Name -eq "$bridgeName.log") 'Log directory must contain exactly one primary log file.'

    $missingExit = Invoke-Bridge @('--validate', '--no-dialog', '--install-root', (Join-Path $testRoot 'missing'))
    Assert-True ($missingExit -ne 0) 'Missing installation root must fail.'
    $log = [IO.File]::ReadAllText($logFile)
    Assert-True ($log -match 'bridge\.failure' -and $log -match ' at ') 'Native error log lacks the failure event or stack trace.'

    $productionText = [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($bridgeExe))
    Assert-True ($productionText -notmatch 'requireAdministrator') 'Production EXE should self-elevate instead of requiring administrator in the manifest.'
    Assert-True ($productionText -match 'asInvoker') 'Production EXE lacks the asInvoker manifest.'
    $testHostText = [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($testHost))
    Assert-True ($testHostText -match 'asInvoker') 'Test host lacks the asInvoker manifest.'

    $iconCopy = Join-Path $testRoot 'bridge.ico'
    & (Join-Path $ProjectRoot 'tools\ExtractGameIcon.ps1') -SourceExe $bridgeExe -DestinationIco $iconCopy
    $bytes = [IO.File]::ReadAllBytes($iconCopy)
    Assert-True ($bytes.Length -ge 6 -and [BitConverter]::ToUInt16($bytes, 4) -ge 2) 'Published EXE lacks a multi-size icon.'

    $releaseFiles = Get-ChildItem (Split-Path $bridgeExe -Parent) -File
    $releaseExecutables = @($releaseFiles | Where-Object Extension -eq '.exe')
    $runtimeSidecars = @($releaseFiles | Where-Object Extension -in @('.dll', '.pdb', '.json'))
    Assert-True ($releaseExecutables.Count -eq 1 -and $releaseExecutables[0].Name -eq "$bridgeName.exe" -and $runtimeSidecars.Count -eq 0) 'Release must contain one standalone bridge EXE without runtime sidecars.'

    # Source hygiene: no personal absolute path or credential material in shipped files.
    $tracked = Get-ChildItem -LiteralPath $ProjectRoot -Recurse -File | Where-Object { $_.FullName -notmatch '\\\.git\\' -and $_.FullName -notmatch '\\build\\' -and $_.FullName -notmatch '\\Release\\' }
    foreach ($file in $tracked) {
        if ($file.Extension -in @('.exe', '.ico', '.png')) { continue }
        $text = [IO.File]::ReadAllText($file.FullName)
        Assert-True ($text -notmatch 'C:\\Users\\[^\\]+') "Repository file contains a personal absolute path: $($file.Name)"
    }

    Write-Host 'Silver Palace bridge tests passed: self-test state machine, discovery, version ordering, ambiguity rejection, bounded search, nested discovery, Steam tail isolation, redaction, config overrides, log format/retention, manifest, single-file output, icon and privacy hygiene.'
} finally {
    if (Test-Path -LiteralPath $resolvedTest) { Remove-Item -LiteralPath $resolvedTest -Recurse -Force }
}