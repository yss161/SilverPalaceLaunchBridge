param([string] $CaptureRoot = $PSScriptRoot)

$ErrorActionPreference = 'Stop'
$script = Join-Path $CaptureRoot 'Capture-BridgeContext.ps1'
$sample = Join-Path $CaptureRoot 'samples\redacted-sample.md'
$temp = Join-Path ([IO.Path]::GetTempPath()) ("spl-capture-test-" + [Guid]::NewGuid().ToString('N'))
$pingProcess = $null

function Assert-True([bool] $Condition, [string] $Message) {
    if (-not $Condition) { throw $Message }
}

try {
    if (-not (Test-Path -LiteralPath $script)) { throw "Capture script missing: $script" }
    if (-not (Test-Path -LiteralPath $sample)) { throw "Capture sample missing: $sample" }
    $sampleText = [IO.File]::ReadAllText($sample)
    Assert-True ($sampleText -notmatch 'C:\\Users\\' -and $sampleText -notmatch 'C:\\Program Files\\') 'Capture sample contains an absolute path.'
    Assert-True ($sampleText -notmatch '(?i)access-token=(?!<redacted>)') 'Capture sample leaks a token.'
    Assert-True ($sampleText -match '<redacted>' -and $sampleText -match '<unknown>') 'Capture sample does not demonstrate redaction and unknown markers.'

    $root = Join-Path $temp 'install'
    [void](New-Item -ItemType Directory -Path (Join-Path $root '1.0.0') -Force)
    [void](New-Item -ItemType Directory -Path (Join-Path $root 'Silver Palace\SilverPalace\Binaries\Win64') -Force)
    [IO.File]::WriteAllBytes((Join-Path $root '1.0.0\SilverPalaceLauncherCN.exe'), [byte[]](1, 2, 3))
    [IO.File]::WriteAllBytes((Join-Path $root 'Silver Palace\SilverPalace\Binaries\Win64\SilverPalaceClient-Win64-Shipping.exe'), [byte[]](1, 2, 3))

    # Copy a harmless system process into the installation root to verify process scope filtering.
    $pingSource = Join-Path $env:SystemRoot 'System32\PING.EXE'
    if (Test-Path -LiteralPath $pingSource) {
        $pingCopy = Join-Path $root '1.0.0\PING.EXE'
        Copy-Item -LiteralPath $pingSource -Destination $pingCopy
        $pingProcess = Start-Process -FilePath $pingCopy -ArgumentList @('-n', '20', '127.0.0.1') -PassThru -WindowStyle Hidden
        Start-Sleep -Milliseconds 700
    }

    $out = Join-Path $temp 'out'
    & $script -InstallRoot $root -OutputDirectory $out | Out-Null
    Assert-True ($LASTEXITCODE -eq 0 -or $null -eq $LASTEXITCODE) 'Capture script failed.'
    $summaryPath = Join-Path $out 'capture-summary.md'
    $jsonPath = Join-Path $out 'capture-data.json'
    Assert-True ((Test-Path -LiteralPath $summaryPath) -and (Test-Path -LiteralPath $jsonPath)) 'Capture outputs were not written.'
    $summary = [IO.File]::ReadAllText($summaryPath)
    Assert-True ($summary -match 'Silver Palace Bridge Capture') 'Capture summary header missing.'
    Assert-True ($summary -match '1\.0\.0\\SilverPalaceLauncherCN\.exe') 'Capture did not record launcher metadata.'
    Assert-True ($summary -match 'Silver Palace\\SilverPalace\\Binaries\\Win64\\SilverPalaceClient-Win64-Shipping\.exe') 'Capture did not record game metadata.'
    if ($env:USERNAME) {
        Assert-True (-not $summary.Contains($env:USERNAME)) 'Capture summary leaked the user name.'
        $jsonText = [IO.File]::ReadAllText($jsonPath)
        Assert-True (-not $jsonText.Contains($env:USERNAME)) 'Capture JSON leaked the user name.'
    }
    $data = Get-Content -LiteralPath $jsonPath -Raw | ConvertFrom-Json
    Assert-True ($null -ne $data.capturedAt -and $null -ne $data.os -and $null -ne $data.architecture) 'Capture JSON lacks environment fields.'
    if ($pingProcess) {
        Assert-True ($summary -match 'PING\.EXE') 'Capture did not include processes inside the installation root.'
        Assert-True ($summary -notmatch 'explorer\.exe') 'Capture included processes outside the installation root.'
    }

    $outsideOut = Join-Path $temp 'outside'
    $failed = $false
    try { & $script -InstallRoot $root -OutputDirectory $outsideOut -BridgeExe (Join-Path $temp 'missing.exe') *> $null } catch { $failed = $true }
    Assert-True $failed 'Capture must fail for a missing bridge executable.'

    Write-Host 'Capture tests passed: metadata collection, process scope filtering, redaction and failure handling.'
} finally {
    if ($pingProcess -and -not $pingProcess.HasExited) { Stop-Process -Id $pingProcess.Id -Force -ErrorAction SilentlyContinue }
    $resolvedTemp = [IO.Path]::GetFullPath([IO.Path]::GetTempPath())
    $resolved = [IO.Path]::GetFullPath($temp)
    if ($resolved.StartsWith($resolvedTemp.TrimEnd([IO.Path]::DirectorySeparatorChar) + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase) -and
        (Split-Path $resolved -Leaf).StartsWith('spl-capture-test-', [StringComparison]::Ordinal) -and (Test-Path -LiteralPath $resolved)) {
        Remove-Item -LiteralPath $resolved -Recurse -Force
    }
}