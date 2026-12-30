<#
.SYNOPSIS
    Builds audio.cpp's C ABI library (audiocpp.dll + audiocpp.lib) for use by Universal Local TTS.

.DESCRIPTION
    Universal Local TTS consumes audio.cpp only through its stable C ABI (include/audiocpp.h).
    This script configures and builds that library out-of-tree, so the audio.cpp checkout is
    never modified. The output directory is what -DUTTS_AUDIOCPP_ROOT expects:

        <OutDir>/include/audiocpp.h
        <OutDir>/bin/audiocpp.dll, audiocpp.lib, espeak-ng-data.bin, licenses/...

    With -CpuArch portable the processor code and the graphics backend are libraries of their
    own beside audiocpp.dll (ggml-cpu-<instruction set>.dll, ggml-vulkan.dll), which the engine
    looks for when it starts and picks from: one build runs on every processor, and a machine
    without a usable graphics driver simply does not load the backend.

.PARAMETER Source
    Path to an audio.cpp checkout.

.PARAMETER Backend
    cpu (default), cuda or vulkan. GPU backends need the matching SDK: for vulkan, the one
    install-vulkan-sdk.ps1 downloads, the one VULKAN_SDK names, or -VulkanSdk.

.PARAMETER Models
    Comma separated audio.cpp model targets. Without it, every family of the checkout that
    synthesizes speech (scripts/audiocpp_targets.py works that out, and needs Python).

.PARAMETER CpuArch
    native (default, fastest on this machine, NOT redistributable), avx2 or baseline for
    binaries that must run on other CPUs, or portable: every instruction set, each in a
    library of its own, the best one the processor has chosen when the engine starts.

.PARAMETER NoStaticEspeak
    Do not build the statically linked eSpeak-ng (GPL-3.0-or-later). Kokoro then needs an
    eSpeak-ng shared library installed on the system for most languages.
#>
[CmdletBinding()]
param(
    [string]$Source = "",
    [ValidateSet("cpu", "cuda", "vulkan")]
    [string]$Backend = "cpu",
    [string]$Models = "",
    [ValidateSet("native", "avx2", "baseline", "portable")]
    [string]$CpuArch = "native",
    [string]$OutDir = "",
    [string]$VulkanSdk = "",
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

# --- Which families ---------------------------------------------------------
if (-not $Models) {
    $python = @("python", "python3", "py") | Where-Object { Get-Command $_ -ErrorAction SilentlyContinue } | Select-Object -First 1
    if (-not $python) { throw "Python is needed to list the speech families of the checkout. Install it or pass -Models." }
    $listed = & $python (Join-Path $PSScriptRoot "audiocpp_targets.py") --source $Source --task tts
    if ($LASTEXITCODE -ne 0 -or -not $listed) { throw "scripts/audiocpp_targets.py could not list the speech families of $Source." }
    $Models = "$(@($listed)[0])".Trim()
    Write-Host "Building every speech family of the checkout: $($Models.Split(',').Count) targets"
}

# --- Vulkan SDK -------------------------------------------------------------
if ($Backend -eq "vulkan") {
    if (-not $VulkanSdk) { $VulkanSdk = $env:VULKAN_SDK }
    if (-not $VulkanSdk) {
        $VulkanSdk = Get-ChildItem (Join-Path $RepoRoot "build/tools/vulkan-sdk") -Directory -ErrorAction SilentlyContinue |
            Where-Object { Test-Path (Join-Path $_.FullName "Bin/glslc.exe") } |
            Sort-Object Name -Descending | Select-Object -First 1 -ExpandProperty FullName
    }
    if (-not $VulkanSdk -or -not (Test-Path (Join-Path $VulkanSdk "Bin/glslc.exe"))) {
        throw "No Vulkan SDK found. Run scripts/install-vulkan-sdk.ps1, or pass -VulkanSdk <folder>."
    }
    $VulkanSdk = (Resolve-Path $VulkanSdk).Path
    $env:VULKAN_SDK = $VulkanSdk
    $env:PATH = "$(Join-Path $VulkanSdk 'Bin');$env:PATH"
}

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
    # The description of every family goes into the library: a model file that does not carry
    # its own is still understood, wherever the program is installed.
    "-DAUDIOCPP_DEPLOYMENT_BUILD=ON",
    "-DENGINE_BUILD_TESTS=OFF",
    "-DENGINE_BUILD_EXAMPLES=OFF"
)
if (-not $NoStaticEspeak) { $cmakeArgs += "-DAUDIOCPP_STATIC_ESPEAK=ON" }
switch ($CpuArch) {
    "native"   { $cmakeArgs += "-DENGINE_ENABLE_NATIVE_CPU=ON" }
    "avx2"     { $cmakeArgs += @("-DENGINE_ENABLE_NATIVE_CPU=OFF", "-DGGML_AVX=ON", "-DGGML_AVX2=ON", "-DGGML_FMA=ON", "-DGGML_F16C=ON") }
    "baseline" { $cmakeArgs += "-DENGINE_ENABLE_NATIVE_CPU=OFF" }
    "portable" { $cmakeArgs += @("-DENGINE_ENABLE_NATIVE_CPU=OFF", "-DENGINE_ENABLE_CPU_ALL_VARIANTS=ON") }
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
# `plugins`: the backends are libraries beside this one, and one that is missing is not available.
$manifest = [ordered]@{
    commit = "$commit"; backend = $Backend; plugins = ($CpuArch -eq "portable"); models = $Models.Split(",")
    cpu_arch = $CpuArch; static_espeak = (-not $NoStaticEspeak); built_at = (Get-Date).ToUniversalTime().ToString("o")
} | ConvertTo-Json
[IO.File]::WriteAllText((Join-Path $stageBin "audiocpp-build.json"), $manifest, (New-Object Text.UTF8Encoding $false))

Write-Host ""
Write-Host "audio.cpp C API staged in: $OutDir"
Get-ChildItem $stageBin | Format-Table Name, Length -AutoSize | Out-String | Write-Host
