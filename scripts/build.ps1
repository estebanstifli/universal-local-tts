<#
.SYNOPSIS
    Configures, builds and optionally tests Universal Local TTS on Windows.

.EXAMPLE
    .\scripts\build.ps1 -Test -ModelsDir D:\models
#>
param(
    [string]$BuildDir = '',
    [ValidateSet('Release', 'RelWithDebInfo', 'Debug')][string]$Config = 'Release',
    [string]$AudioCppRoot = '',
    [string]$ModelsDir = '',
    # Build the Qt 6 desktop application (utts-reader). -QtDir is the Qt to build it with, for
    # example C:\Qt\6.8.3\msvc2022_64; without it, the one install-qt.ps1 downloads is used.
    [string]$QtDir = '',
    [switch]$Desktop,
    # Also build the SAPI 5 engine DLLs (64-bit and 32-bit) and put them next to the binaries.
    [switch]$Sapi,
    # Build everything that does not need the audio.cpp engine library: the core, the IPC and REST
    # servers, the SDK, the CLI and the unit and transport tests.
    [switch]$NoService,
    [switch]$Test,
    [switch]$Clean
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'dev-env.ps1')

if (-not $BuildDir) { $BuildDir = Join-Path $repo "build\$($Config.ToLower())" }
if ($Clean -and (Test-Path $BuildDir)) { Remove-Item -Recurse -Force $BuildDir }

$cmakeArgs = @('-S', $repo, '-B', $BuildDir, '-G', 'Ninja', "-DCMAKE_BUILD_TYPE=$Config")
# Absolute, with forward slashes: CMake would otherwise read a relative path against its own
# directories and a backslash as an escape.
function Resolve-ForCMake([string]$path) {
    $full = if (Test-Path $path) { (Resolve-Path $path).Path } else { [IO.Path]::GetFullPath((Join-Path (Get-Location) $path)) }
    return $full.Replace('\', '/')
}
if ($AudioCppRoot) { $cmakeArgs += "-DUTTS_AUDIOCPP_ROOT=$(Resolve-ForCMake $AudioCppRoot)" }
if ($ModelsDir) { $cmakeArgs += "-DUTTS_TEST_MODELS_DIR=$(Resolve-ForCMake $ModelsDir)" }
# Without -QtDir, the desktop application is built with the Qt that install-qt.ps1 downloaded.
if ($Desktop -and -not $QtDir) {
    $QtDir = Get-ChildItem (Join-Path $repo 'build\tools\qt') -Directory -ErrorAction SilentlyContinue |
        Sort-Object Name -Descending |
        ForEach-Object { Join-Path $_.FullName 'msvc2022_64' } |
        Where-Object { Test-Path (Join-Path $_ 'bin\Qt6Widgets.dll') } |
        Select-Object -First 1
    if (-not $QtDir) { Write-Host 'No Qt in build\tools\qt (scripts\install-qt.ps1 downloads it): leaving it to CMake to find one.' }
}
if ($QtDir) { $cmakeArgs += "-DCMAKE_PREFIX_PATH=$QtDir" }
if ($Desktop) { $cmakeArgs += '-DUTTS_BUILD_DESKTOP=ON' }
$cmakeArgs += "-DUTTS_BUILD_SERVICE=$(if ($NoService) { 'OFF' } else { 'ON' })"

& cmake @cmakeArgs
if ($LASTEXITCODE -ne 0) { throw 'CMake configuration failed.' }
& cmake --build $BuildDir
if ($LASTEXITCODE -ne 0) { throw 'Build failed.' }

if ($Test) {
    & ctest --test-dir $BuildDir --output-on-failure
    if ($LASTEXITCODE -ne 0) { throw 'Tests failed.' }
}

if ($Sapi) {
    $sapiArgs = @{ Config = $Config; StageDir = (Join-Path $BuildDir 'bin') }
    if ($ModelsDir) { $sapiArgs.ModelsDir = $ModelsDir }
    if ($Test) { $sapiArgs.Test = $true }
    if ($Clean) { $sapiArgs.Clean = $true }
    & (Join-Path $PSScriptRoot 'build-sapi.ps1') @sapiArgs
    if ($LASTEXITCODE -ne 0) { throw 'Building the SAPI 5 engine failed.' }
}
