<#
.SYNOPSIS
    Builds the Windows SAPI 5 engine DLLs, utts-sapi64.dll and utts-sapi32.dll.

.DESCRIPTION
    The engine is loaded by other programs, 64-bit and 32-bit ones, so each architecture has a
    build tree of its own (build\sapi-x64, build\sapi-x86) with the C runtime linked in. The DLLs
    are then copied next to utts-service.exe, which is where they look for the service and where
    `utts-sapi register` expects them.

    With -Test the engine's tests run too. The ones that speak need utts-service.exe in the
    stage directory and a models directory; without them they are skipped.

.EXAMPLE
    .\scripts\build-sapi.ps1 -Test -ModelsDir D:\models
#>
param(
    [ValidateSet('all', 'x64', 'x86')][string]$Arch = 'all',
    [ValidateSet('Release', 'RelWithDebInfo', 'Debug')][string]$Config = 'Release',
    # Where the DLLs are copied to. Default: build\<config>\bin, next to utts-service.exe.
    [string]$StageDir = '',
    [string]$ModelsDir = '',
    [switch]$Test,
    [switch]$Clean
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
if (-not $StageDir) { $StageDir = Join-Path $repo "build\$($Config.ToLower())\bin" }

if ($Arch -eq 'all') {
    # One child process per architecture: a session can hold only one compiler environment.
    $shell = (Get-Process -Id $PID).Path
    foreach ($one in 'x64', 'x86') {
        $childArgs = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $PSCommandPath,
                       '-Arch', $one, '-Config', $Config, '-StageDir', $StageDir)
        if ($ModelsDir) { $childArgs += @('-ModelsDir', $ModelsDir) }
        if ($Test) { $childArgs += '-Test' }
        if ($Clean) { $childArgs += '-Clean' }
        & $shell @childArgs
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    }
    exit 0
}

. (Join-Path $PSScriptRoot 'dev-env.ps1') -TargetArch $Arch

function Resolve-ForCMake([string]$path) {
    $full = if (Test-Path $path) { (Resolve-Path $path).Path } else { [IO.Path]::GetFullPath((Join-Path (Get-Location) $path)) }
    return $full.Replace('\', '/')
}

$buildDir = Join-Path $repo "build\sapi-$Arch"
if ($Clean -and (Test-Path $buildDir)) { Remove-Item -Recurse -Force $buildDir }

$cmakeArgs = @('-S', $repo, '-B', $buildDir, '-G', 'Ninja', "-DCMAKE_BUILD_TYPE=$Config", '-DUTTS_SAPI_ONLY=ON')
$service = Join-Path $StageDir 'utts-service.exe'
if ($ModelsDir -and (Test-Path $service)) {
    $cmakeArgs += "-DUTTS_SAPI_TEST_SERVICE=$(Resolve-ForCMake $service)"
    $cmakeArgs += "-DUTTS_TEST_MODELS_DIR=$(Resolve-ForCMake $ModelsDir)"
}

& cmake @cmakeArgs
if ($LASTEXITCODE -ne 0) { throw "CMake configuration failed ($Arch)." }
& cmake --build $buildDir
if ($LASTEXITCODE -ne 0) { throw "Build failed ($Arch)." }

if ($Test) {
    & ctest --test-dir $buildDir --output-on-failure
    if ($LASTEXITCODE -ne 0) { throw "Tests failed ($Arch)." }
}

$dll = Join-Path $buildDir "bin\$(if ($Arch -eq 'x64') { 'utts-sapi64.dll' } else { 'utts-sapi32.dll' })"
New-Item -ItemType Directory -Force $StageDir | Out-Null
Copy-Item $dll $StageDir -Force
Write-Host "Copied $(Split-Path -Leaf $dll) to $StageDir"
