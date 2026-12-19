param(
    [string] $Configuration = 'Release',
    [switch] $Clean
)

$ErrorActionPreference = 'Stop'
$projectRoot = $PSScriptRoot
$buildDir = Join-Path $projectRoot 'build\native-x64'
$releaseDir = Join-Path $projectRoot 'Release'

if ($Clean -and (Test-Path -LiteralPath $buildDir)) {
    Remove-Item -LiteralPath $buildDir -Recurse -Force
}

cmake -S $projectRoot -B $buildDir -A x64 -DCMAKE_CONFIGURATION_TYPES=Release
if ($LASTEXITCODE -ne 0) { throw "CMake configure failed: $LASTEXITCODE" }

cmake --build $buildDir --config $Configuration --parallel
if ($LASTEXITCODE -ne 0) { throw "CMake build failed: $LASTEXITCODE" }

$built = Join-Path $buildDir "$Configuration\SilverPalaceLaunchBridge.exe"
if (-not (Test-Path -LiteralPath $built)) { throw "Built bridge was not found: $built" }

[void](New-Item -ItemType Directory -Path $releaseDir -Force)
$destination = Join-Path $releaseDir 'SilverPalaceLaunchBridge.exe'
Copy-Item -LiteralPath $built -Destination $destination -Force
Write-Host "Built $destination"