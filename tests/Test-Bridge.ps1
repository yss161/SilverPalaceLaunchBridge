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

    [void](New-Item -ItemType Directory -Path $testRoot)
    $standard = Join-Path $testRoot 'standard'
    New-Stub (Join-Path $standard 'Launcher.exe')
    New-Stub (Join-Path $standard '1.2.8.2416\SilverPalaceLauncherCN.exe')
    New-Stub (Join-Path $standard '1.2.8.2416\SilverPalaceMonitorCN.exe')
    New-Stub (Join-Path $standard '1.2.10.0\SilverPalaceLauncherCN.exe')
    New-Stub (Join-Path $standard '1.2.10.0\SilverPalaceMonitorCN.exe')
    New-Stub (Join-Path $standard 'Silver Palace\SilverPalaceClient.exe')
    New-Stub (Join-Path $standard 'Silver Palace\SilverPalace\Binaries\Win64\SilverPalaceClient-Win64-Shipping.exe')

    if ((Invoke-Bridge @('--validate', '--no-dialog', '--install-root', $standard)) -ne 0) { throw 'Standard installation discovery failed.' }
    $log = [IO.File]::ReadAllText($logFile)
    if ($log -notmatch 'launcher=.*1\.2\.10\.0\\SilverPalaceLauncherCN\.exe' -or
        $log -notmatch 'game=.*Silver Palace\\SilverPalace\\Binaries\\Win64\\SilverPalaceClient-Win64-Shipping\.exe' -or
        $log -notmatch 'bridge\.validate_success') { throw 'Launcher version ordering or game path discovery failed.' }

    if ((Invoke-Bridge @('--validate', '--no-dialog', '--install-root', $standard, (Join-Path $standard 'SilverPalaceClient.exe'), '-steam-flag', 'steam-value')) -ne 0) { throw 'Steam command tail isolation failed.' }
    $log = [IO.File]::ReadAllText($logFile)
    if ($log -notmatch 'steamCommandTailIgnored=true' -or $log -notmatch 'arguments\.ignored') { throw 'Steam command tail was not logged as ignored.' }
    if ((Invoke-Bridge @('--validate', '--no-dialog', '--install-root', $standard, '--', (Join-Path $standard 'SilverPalaceClient.exe'), '--steam-owned-option')) -ne 0) { throw 'Explicit Steam command separator handling failed.' }
    if ((Invoke-Bridge @('--unknown-bridge-option', '--custom-value=visible', '--access-token=secret', '--session', 'private-session', '--validate', '--no-dialog', '--install-root', $standard)) -ne 0) { throw 'Unknown bridge options must be ignored.' }
    $log = [IO.File]::ReadAllText($logFile)
    if ($log -notmatch 'arguments\.ignored' -or $log -notmatch '--unknown-bridge-option' -or $log -notmatch 'custom-value=visible' -or
        $log -notmatch 'access-token=<redacted>' -or $log -match 'access-token=secret' -or $log -match 'private-session') { throw 'Ignored argument logging or selective redaction failed.' }

    $nestedBridgeDirectory = Join-Path $standard 'Silver Palace\Tools\Steam\Nested\Bridge'
    [void](New-Item -ItemType Directory -Path $nestedBridgeDirectory -Force)
    $nestedBridge = Join-Path $nestedBridgeDirectory (Split-Path $testHost -Leaf)
    Copy-Item -LiteralPath $testHost -Destination $nestedBridge
    if ((Invoke-BridgeExecutable -Executable $nestedBridge -Arguments @('--validate', '--no-dialog')) -ne 0) { throw 'Discovery from an arbitrary nested installation directory failed.' }
    $nestedLog = Join-Path $nestedBridgeDirectory "$bridgeName-log\$bridgeName.log"
    if (-not (Test-Path -LiteralPath $nestedLog) -or ([IO.File]::ReadAllText($nestedLog) -notmatch 'bridge\.validate_success')) { throw 'Nested installation log was not written next to the nested EXE.' }

    $custom = Join-Path $testRoot 'custom'
    New-Stub (Join-Path $custom 'Launchers\CustomLauncher.exe')
    New-Stub (Join-Path $custom 'Games\Deep\CustomGame.exe')
    $config = Join-Path $testRoot 'custom.ini'
    [IO.File]::WriteAllText($config, "[Paths]`r`nLauncherPath=Launchers\CustomLauncher.exe`r`nGameCandidates=Games\Deep\CustomGame.exe`r`nGameProcessName=CustomGame.exe`r`n")
    if ((Invoke-Bridge @('--validate', '--no-dialog', '--install-root', $custom, '--config', $config)) -ne 0) { throw 'Config override validation failed.' }
    $log = [IO.File]::ReadAllText($logFile)
    if ($log -notmatch 'launcher=.*Launchers\\CustomLauncher\.exe' -or $log -notmatch 'game=.*Games\\Deep\\CustomGame\.exe') { throw 'Configured paths were not selected.' }

    $badConfig = Join-Path $testRoot 'bad.ini'
    [IO.File]::WriteAllText($badConfig, "[Launcher]`r`nFallbackClickXRatio=1.5`r`n")
    if ((Invoke-Bridge @('--validate', '--no-dialog', '--install-root', $standard, '--config', $badConfig)) -eq 0) { throw 'Invalid configuration value must fail.' }
    $log = [IO.File]::ReadAllText($logFile)
    if ($log -notmatch 'bridge\.failure' -or $log -notmatch 'Configuration value for Launcher\.FallbackClickXRatio') { throw 'Invalid configuration error was not logged.' }

    $old = "[$((Get-Date).AddDays(-9).ToString('o'))] old-entry"
    $recent = "[$((Get-Date).AddDays(-1).ToString('o'))] recent-entry"
    [IO.File]::WriteAllLines($logFile, [string[]]@($old, $recent))
    if ((Invoke-Bridge @('--validate', '--no-dialog', '--install-root', $standard)) -ne 0) { throw 'Retention validation run failed.' }
    $log = [IO.File]::ReadAllText($logFile)
    if ($log.Contains('old-entry') -or -not $log.Contains('recent-entry')) { throw 'Seven-day log retention failed.' }

    $missingExit = Invoke-Bridge @('--validate', '--no-dialog', '--install-root', (Join-Path $testRoot 'missing'))
    if ($missingExit -eq 0) { throw 'Missing installation root must fail.' }
    $log = [IO.File]::ReadAllText($logFile)
    if ($log -notmatch 'bridge\.failure' -or $log -notmatch ' at ') { throw 'Native error log lacks the failure event or stack trace.' }

    $productionBytes = [IO.File]::ReadAllBytes($bridgeExe)
    $productionText = [Text.Encoding]::ASCII.GetString($productionBytes)
    if ($productionText -notmatch 'requireAdministrator') { throw 'Production EXE lacks the requireAdministrator manifest.' }
    $testHostText = [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($testHost))
    if ($testHostText -notmatch 'asInvoker') { throw 'Test host lacks the asInvoker manifest.' }

    $iconCopy = Join-Path $testRoot 'bridge.ico'
    & (Join-Path $ProjectRoot 'tools\ExtractGameIcon.ps1') -SourceExe $bridgeExe -DestinationIco $iconCopy
    $bytes = [IO.File]::ReadAllBytes($iconCopy)
    if ($bytes.Length -lt 6 -or [BitConverter]::ToUInt16($bytes, 4) -lt 2) { throw 'Published EXE lacks a multi-size icon.' }

    $releaseFiles = Get-ChildItem (Split-Path $bridgeExe -Parent) -File
    $releaseExecutables = @($releaseFiles | Where-Object Extension -eq '.exe')
    $runtimeSidecars = @($releaseFiles | Where-Object Extension -in @('.dll', '.pdb', '.json'))
    if ($releaseExecutables.Count -ne 1 -or $releaseExecutables[0].Name -ne "$bridgeName.exe" -or $runtimeSidecars.Count -ne 0) {
        throw 'Release must contain one standalone bridge EXE without runtime sidecars.'
    }

    Write-Host 'Silver Palace bridge tests passed: discovery, version ordering, nested discovery, Steam tail isolation, ignored argument redaction, config overrides, log retention, manifest, single-file output and icon.'
} finally {
    if (Test-Path -LiteralPath $resolvedTest) { Remove-Item -LiteralPath $resolvedTest -Recurse -Force }
}