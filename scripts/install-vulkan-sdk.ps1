<#
.SYNOPSIS
    Downloads the Vulkan SDK, which build-audiocpp.ps1 -Backend vulkan compiles the engine with.

.DESCRIPTION
    Only building needs it: the headers, the import library of the loader and glslc, which
    compiles the shaders that go into the engine. A machine that runs the program needs none
    of it, only a graphics driver.

    The installer comes from LunarG at a fixed version. It is used only when its SHA-256 is the
    one written here and Windows finds its signature valid, and is then unpacked with
    "copy_only": files are copied into a folder and nothing else happens. Nothing is added to
    the system, no administrator prompt comes up, and deleting the folder removes it.

    The result goes to build\tools\vulkan-sdk\<version>, where build-audiocpp.ps1 looks for it.
    Of the 1.2 GB the SDK unpacks to, what the build reads is kept: the headers, vulkan-1.lib,
    glslc.exe and the license texts, some 40 MB. -Whole keeps everything.

.EXAMPLE
    .\scripts\install-vulkan-sdk.ps1
#>
param(
    [string]$Version = '1.4.370.0',
    [string]$Sha256 = '05b984f7279c82b5e4cee9db326ade1f759230fa07a37f5f1f486f158f3a4102',
    [string]$OutDir = '',
    [switch]$Whole
)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$repo = Split-Path -Parent $PSScriptRoot
if (-not $OutDir) { $OutDir = Join-Path $repo "build\tools\vulkan-sdk\$Version" }
$OutDir = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutDir)

if (Test-Path (Join-Path $OutDir 'Bin\glslc.exe')) {
    Write-Host "The Vulkan SDK is already in $OutDir"
    return
}

# A folder of its own for what comes from the network.
$download = Join-Path (Split-Path -Parent (Split-Path -Parent $OutDir)) 'vulkan-sdk-download'
New-Item -ItemType Directory -Force $download | Out-Null
$setup = Join-Path $download "vulkansdk-windows-X64-$Version.exe"
$url = "https://sdk.lunarg.com/sdk/download/$Version/windows/vulkansdk-windows-X64-$Version.exe"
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
    throw "The signature of the Vulkan SDK installer is not valid ($($signature.Status)): it was not run."
}

# RunAsInvoker: the installer runs with the rights this shell has and asks for no others.
$env:__COMPAT_LAYER = 'RunAsInvoker'
$log = Join-Path $download 'install.log'
$arguments = "--root `"$OutDir`" --accept-licenses --default-answer --confirm-command install copy_only=1"
$process = Start-Process -FilePath $setup -ArgumentList $arguments -Wait -PassThru -WindowStyle Hidden -RedirectStandardOutput $log
if ($process.ExitCode -ne 0) { throw "The Vulkan SDK installer ended with code $($process.ExitCode); see $log." }
if (-not (Test-Path (Join-Path $OutDir 'Bin\glslc.exe'))) { throw "The Vulkan SDK was unpacked, but there is no Bin\glslc.exe in $OutDir." }

if (-not $Whole) {
    # What compiling the engine reads, and what says under which terms it is used.
    $kept = @('Bin\glslc.exe', 'Lib\vulkan-1.lib')
    Get-ChildItem $OutDir -Force | ForEach-Object {
        if ($_.PSIsContainer) {
            if ($_.Name -in 'Include', 'Licenses') { return }
            if ($_.Name -in 'Bin', 'Lib') {
                $folder = $_.Name
                Get-ChildItem $_.FullName -Force | Where-Object { $kept -notcontains "$folder\$($_.Name)" } |
                    Remove-Item -Recurse -Force
                return
            }
            Remove-Item $_.FullName -Recurse -Force
        } elseif ($_.Extension -notin '.txt', '.md', '.rtf') {
            Remove-Item $_.FullName -Force
        }
    }
    foreach ($needed in @('Bin\glslc.exe', 'Lib\vulkan-1.lib', 'Include\vulkan\vulkan.h', 'Include\vulkan\vulkan.hpp')) {
        if (-not (Test-Path (Join-Path $OutDir $needed))) { throw "The Vulkan SDK in $OutDir has no $needed." }
    }
}
Write-Host "The Vulkan SDK $Version is in $OutDir (signed by $($signature.SignerCertificate.GetNameInfo('SimpleName', $false)))"
