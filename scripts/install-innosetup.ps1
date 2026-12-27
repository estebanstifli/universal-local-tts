<#
.SYNOPSIS
    Downloads Inno Setup 6, the compiler that package-windows.ps1 builds the installer with.

.DESCRIPTION
    The installer of Inno Setup comes from the project's own releases on GitHub, at a fixed
    version. It is used only when its SHA-256 is the one written here and Windows finds its
    signature valid, and is then unpacked in "portable" mode: nothing is added to the system,
    no administrator prompt comes up, and deleting the folder removes it.

    The result goes to build\tools\innosetup, where package-windows.ps1 looks for it.

.EXAMPLE
    .\scripts\install-innosetup.ps1
#>
param(
    [string]$Version = '6.7.4',
    [string]$Sha256 = 'a549929319f9120716677c685535ca4671e4b937b5fdc87e2585f32d8eb30e8c',
    [string]$OutDir = ''
)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$repo = Split-Path -Parent $PSScriptRoot
if (-not $OutDir) { $OutDir = Join-Path $repo 'build\tools\innosetup' }
$OutDir = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutDir)

if (Test-Path (Join-Path $OutDir 'ISCC.exe')) {
    Write-Host "Inno Setup is already in $OutDir"
    return
}

# A folder of its own for what comes from the network.
$download = "$OutDir-download"
New-Item -ItemType Directory -Force $download | Out-Null
$setup = Join-Path $download "innosetup-$Version.exe"
$url = "https://github.com/jrsoftware/issrc/releases/download/is-$($Version.Replace('.', '_'))/innosetup-$Version.exe"
[Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
Invoke-WebRequest -UseBasicParsing -Uri $url -OutFile $setup

$hash = (Get-FileHash $setup -Algorithm SHA256).Hash.ToLowerInvariant()
if ($hash -ne $Sha256.ToLowerInvariant()) {
    Remove-Item $setup -Force
    throw "What $url gave has SHA-256 $hash, not ${Sha256}: it was not run."
}
$signature = Get-AuthenticodeSignature -LiteralPath $setup
if ($signature.Status -ne 'Valid') {
    Remove-Item $setup -Force
    throw "The signature of innosetup-$Version.exe is not valid ($($signature.Status)): it was not run."
}

# RunAsInvoker: the installer runs with the rights this shell has and asks for no others.
$env:__COMPAT_LAYER = 'RunAsInvoker'
$arguments = "/PORTABLE=1 /VERYSILENT /SUPPRESSMSGBOXES /CURRENTUSER /NOICONS /NORESTART /DIR=`"$OutDir`" /LOG=`"$(Join-Path $download 'install.log')`""
$process = Start-Process -FilePath $setup -ArgumentList $arguments -Wait -PassThru
if ($process.ExitCode -ne 0) { throw "The Inno Setup installer ended with code $($process.ExitCode); see $(Join-Path $download 'install.log')." }
if (-not (Test-Path (Join-Path $OutDir 'ISCC.exe'))) { throw "Inno Setup was unpacked, but there is no ISCC.exe in $OutDir." }
Write-Host "Inno Setup $Version is in $OutDir (signed by $($signature.SignerCertificate.Subject -replace ',.*$', ''))"
