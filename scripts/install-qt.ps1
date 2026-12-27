<#
.SYNOPSIS
    Downloads the Qt 6 libraries that the desktop application is built with.

.DESCRIPTION
    Qt comes from the Qt Project's own download servers through aqtinstall, which checks every
    archive against the checksum those servers publish. aqtinstall is installed at a fixed
    version into a Python environment of its own, so nothing is added to the system's Python.
    Only the qtbase archive is fetched: Core, Gui, Widgets, Sql and the tools the build needs.

    The result goes to build\tools\qt, where build.ps1 -Desktop looks for it.

.EXAMPLE
    .\scripts\install-qt.ps1
#>
param(
    [string]$Version = '6.8.3',
    [string]$OutDir = '',
    [string]$AqtVersion = '3.3.0'
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
if (-not $OutDir) { $OutDir = Join-Path $repo 'build\tools\qt' }
$OutDir = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutDir)
$qtDir = Join-Path $OutDir "$Version\msvc2022_64"

if (Test-Path (Join-Path $qtDir 'bin\Qt6Widgets.dll')) {
    Write-Host "Qt $Version is already in $qtDir"
    return
}

$python = Get-Command python -ErrorAction SilentlyContinue
if (-not $python) { throw 'Python 3 is needed to download Qt (python was not found).' }

$venv = Join-Path $repo 'build\tools\aqt-venv'
$venvPython = Join-Path $venv 'Scripts\python.exe'
if (-not (Test-Path $venvPython)) {
    & $python.Source -m venv $venv
    if ($LASTEXITCODE -ne 0) { throw 'The Python environment for aqtinstall could not be created.' }
}
& $venvPython -m pip install --quiet --disable-pip-version-check "aqtinstall==$AqtVersion"
if ($LASTEXITCODE -ne 0) { throw "aqtinstall $AqtVersion could not be installed." }

# aqtinstall writes its log into the directory it is run from: keep that out of the sources.
Push-Location $venv
try {
    & $venvPython -m aqt install-qt windows desktop $Version win64_msvc2022_64 --outputdir $OutDir --archives qtbase
    $downloaded = $LASTEXITCODE -eq 0
} finally {
    Pop-Location
}
if (-not $downloaded) { throw "Qt $Version could not be downloaded." }
if (-not (Test-Path (Join-Path $qtDir 'bin\Qt6Widgets.dll'))) { throw "Qt was downloaded, but $qtDir is not where it was expected." }
Write-Host "Qt $Version is in $qtDir"
