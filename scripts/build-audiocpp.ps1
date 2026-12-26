<#
.SYNOPSIS
    Builds audio.cpp's C ABI library (audiocpp.dll + audiocpp.lib) for use by Universal Local TTS.

.DESCRIPTION
    Universal Local TTS consumes audio.cpp only through its stable C ABI (include/audiocpp.h).
    This script configures and builds that library out-of-tree, so the audio.cpp checkout is
    never modified. The output directory is what -DUTTS_AUDIOCPP_ROOT expects:

        <OutDir>/include/audiocpp.h
        <OutDir>/bin/audiocpp.dll, audiocpp.lib, espeak-ng-data.bin, licenses/...

.PARAMETER Source
    Path to an audio.cpp checkout.

.PARAMETER Backend
    cpu (default), cuda or vulkan. GPU backends need the matching SDK installed.

.PARAMETER Models
    Comma separated audio.cpp model targets. The default set is the lightweight TTS families.

.PARAMETER CpuArch
    native (default, fastest on this machine, NOT redistributable) or avx2 / baseline for
    binaries that must run on other CPUs.

.PARAMETER NoStaticEspeak
    Do not build the statically linked eSpeak-ng (GPL-3.0-or-later). Kokoro then needs an
    eSpeak-ng shared library installed on the system for most languages.
#>
[CmdletBinding()]
param(
    [string]$Source = "",
    [ValidateSet("cpu", "cuda", "vulkan")]
    [string]$Backend = "cpu",
    [string]$Models = "kokoro_tts,pocket_tts,supertonic,kitten_tts,piper_tts",
    [ValidateSet("native", "avx2", "baseline")]
    [string]$CpuArch = "native",
    [string]$OutDir = "",
    [switch]$NoStaticEspeak,
    [int]$Jobs = 0
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$RepoRoot = Split-Path -Parent $PSScriptRoot
if (-not $Source) {
    foreach ($candidate in @((Join-Path $RepoRoot "third_party/audio.cpp"), (Join-Path (Split-Path -Parent $RepoRoot) "audio.cpp"))) {
        if (Test-Path (Join-Path $candidate "include/audiocpp.h")) { $Source = $candidate; break }
    }
}
if (-not $Source -or -not (Test-Path (Join-Path $Source "include/audiocpp.h"))) {
    throw "audio.cpp checkout not found. Pass -Source <path>."
}
$Source = (Resolve-Path $Source).Path
if (-not $OutDir) { $OutDir = Join-Path $RepoRoot "build/audiocpp-$Backend" }
$BuildDir = Join-Path $OutDir "_build"
New-Item -ItemType Directory -Force -Path $BuildDir | Out-Null

# --- MSVC environment -------------------------------------------------------
$vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio/Installer/vswhere.exe"
if (-not (Test-Path $vswhere)) { throw "vswhere.exe not found; install Visual Studio 2022 Build Tools." }
$vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsPath) { throw "No Visual Studio installation with the C++ x64 toolset was found." }
$vcvars = Join-Path $vsPath "VC/Auxiliary/Build/vcvars64.bat"
cmd /c "`"$vcvars`" >nul 2>&1 && set" | ForEach-Object {
    if ($_ -match '^([^=]+)=(.*)$') { [Environment]::SetEnvironmentVariable($matches[1], $matches[2], "Process") }
}
if (-not (Get-Command ninja -ErrorAction SilentlyContinue)) {
    $bundled = Join-Path $vsPath "Common7/IDE/CommonExtensions/Microsoft/CMake/Ninja"
    if (Test-Path (Join-Path $bundled "ninja.exe")) { $env:PATH = "$bundled;$env:PATH" }
    else { throw "ninja not found. Install the 'C++ CMake tools for Windows' component or put ninja on PATH." }
}

# --- Configure --------------------------------------------------------------
$cmakeArgs = @(
    "-S", $Source, "-B", $BuildDir, "-G", "Ninja",
    "-DCMAKE_BUILD_TYPE=Release",
    "-DAUDIOCPP_BUILD_C_API=ON",
    "-DAUDIOCPP_MODEL_SET=custom",
    "-DAUDIOCPP_MODELS=$Models",
    "-DENGINE_BUILD_TESTS=OFF",
    "-DENGINE_BUILD_EXAMPLES=OFF"
)
if (-not $NoStaticEspeak) { $cmakeArgs += "-DAUDIOCPP_STATIC_ESPEAK=ON" }
switch ($CpuArch) {
    "native"   { $cmakeArgs += "-DENGINE_ENABLE_NATIVE_CPU=ON" }
    "avx2"     { $cmakeArgs += @("-DENGINE_ENABLE_NATIVE_CPU=OFF", "-DGGML_AVX=ON", "-DGGML_AVX2=ON", "-DGGML_FMA=ON", "-DGGML_F16C=ON") }
    "baseline" { $cmakeArgs += "-DENGINE_ENABLE_NATIVE_CPU=OFF" }
}
switch ($Backend) {
    "cuda"   { $cmakeArgs += "-DENGINE_ENABLE_CUDA=ON" }
    "vulkan" { $cmakeArgs += "-DENGINE_ENABLE_VULKAN=ON" }
    default  { }
}

Write-Host "> cmake $($cmakeArgs -join ' ')"
& cmake @cmakeArgs
if ($LASTEXITCODE -ne 0) { throw "audio.cpp configure failed ($LASTEXITCODE)" }

# --- Build ------------------------------------------------------------------
$buildArgs = @("--build", $BuildDir, "--target", "audiocpp")
if ($Jobs -gt 0) { $buildArgs += @("--parallel", "$Jobs") }
Write-Host "> cmake $($buildArgs -join ' ')"
& cmake @buildArgs
if ($LASTEXITCODE -ne 0) { throw "audio.cpp build failed ($LASTEXITCODE)" }

# --- Stage a self-contained prefix -----------------------------------------
$stageInclude = Join-Path $OutDir "include"
$stageBin = Join-Path $OutDir "bin"
New-Item -ItemType Directory -Force -Path $stageInclude, $stageBin | Out-Null
Copy-Item (Join-Path $Source "include/audiocpp.h") $stageInclude -Force
Copy-Item (Join-Path $Source "LICENSE") (Join-Path $OutDir "LICENSE.audio.cpp") -Force
$builtBin = Join-Path $BuildDir "bin"
Get-ChildItem $builtBin -File | Where-Object { $_.Extension -in ".dll", ".lib", ".bin", ".pdb" } |
    ForEach-Object { Copy-Item $_.FullName $stageBin -Force }
if (Test-Path (Join-Path $builtBin "licenses")) {
    Copy-Item (Join-Path $builtBin "licenses") $stageBin -Recurse -Force
}
$commit = (& git -C $Source rev-parse HEAD 2>$null)
# The manifest ships next to the library so the service can report what the engine was built with.
# It deliberately omits local paths.
$manifest = [ordered]@{
    commit = "$commit"; backend = $Backend; models = $Models.Split(",")
    cpu_arch = $CpuArch; static_espeak = (-not $NoStaticEspeak); built_at = (Get-Date).ToUniversalTime().ToString("o")
} | ConvertTo-Json
[IO.File]::WriteAllText((Join-Path $stageBin "audiocpp-build.json"), $manifest, (New-Object Text.UTF8Encoding $false))

Write-Host ""
Write-Host "audio.cpp C API staged in: $OutDir"
Get-ChildItem $stageBin | Format-Table Name, Length -AutoSize | Out-String | Write-Host
