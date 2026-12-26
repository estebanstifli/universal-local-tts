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
    [string]$QtDir = '',
    [switch]$Desktop,
    [switch]$Sapi,
    [switch]$Test,
    [switch]$Clean
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'dev-env.ps1')

if (-not $BuildDir) { $BuildDir = Join-Path $repo "build\$($Config.ToLower())" }
if ($Clean -and (Test-Path $BuildDir)) { Remove-Item -Recurse -Force $BuildDir }

$cmakeArgs = @('-S', $repo, '-B', $BuildDir, '-G', 'Ninja', "-DCMAKE_BUILD_TYPE=$Config")
if ($AudioCppRoot) { $cmakeArgs += "-DUTTS_AUDIOCPP_ROOT=$AudioCppRoot" }
if ($ModelsDir) { $cmakeArgs += "-DUTTS_TEST_MODELS_DIR=$ModelsDir" }
if ($QtDir) { $cmakeArgs += "-DCMAKE_PREFIX_PATH=$QtDir" }
if ($Desktop) { $cmakeArgs += '-DUTTS_BUILD_DESKTOP=ON' }
if ($Sapi) { $cmakeArgs += '-DUTTS_BUILD_SAPI=ON' }

& cmake @cmakeArgs
if ($LASTEXITCODE -ne 0) { throw 'CMake configuration failed.' }
& cmake --build $BuildDir
if ($LASTEXITCODE -ne 0) { throw 'Build failed.' }

if ($Test) {
    & ctest --test-dir $BuildDir --output-on-failure
    if ($LASTEXITCODE -ne 0) { throw 'Tests failed.' }
}
