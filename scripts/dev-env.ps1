<#
.SYNOPSIS
    Imports the MSVC build environment into the current PowerShell session.

.DESCRIPTION
    Locates Visual Studio with vswhere, runs vcvarsall.bat and copies the resulting environment,
    and puts the Ninja that ships with Visual Studio's CMake on PATH. Dot-source it:

        . .\scripts\dev-env.ps1
        . .\scripts\dev-env.ps1 -TargetArch x86    # 32-bit programs, built on a 64-bit machine

    Load one architecture per session: a second call would pile its paths on top of the first.
#>
param([ValidateSet('x64', 'x86')][string]$TargetArch = 'x64')
$ErrorActionPreference = 'Stop'

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path $vswhere)) { throw 'vswhere.exe not found: install Visual Studio 2022 or its Build Tools.' }
$vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsPath) { throw 'No Visual Studio installation with the C++ x64 tools was found.' }

$vcvars = Join-Path $vsPath 'VC\Auxiliary\Build\vcvarsall.bat'
$vcvarsArch = if ($TargetArch -eq 'x86') { 'x64_x86' } else { 'x64' }
cmd /c "`"$vcvars`" $vcvarsArch >nul 2>&1 && set" | ForEach-Object {
    if ($_ -match '^([^=]+)=(.*)$') { Set-Item -Path "env:$($Matches[1])" -Value $Matches[2] }
}

if (-not (Get-Command ninja -ErrorAction SilentlyContinue)) {
    $ninjaDir = Join-Path $vsPath 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja'
    if (Test-Path (Join-Path $ninjaDir 'ninja.exe')) { $env:PATH = "$ninjaDir;$env:PATH" }
}
Write-Host "MSVC $TargetArch environment loaded from $vsPath"
