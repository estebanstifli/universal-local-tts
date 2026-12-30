<#
.SYNOPSIS
    Builds the Windows installer of Universal Local TTS from a built tree.

.DESCRIPTION
    Copies what gets installed, and nothing else, from the folder of the built programs into a
    staging folder: the programs, the engine, Qt, the catalog, the license of every component and
    the Visual C++ runtime the programs need, next to them. Checks that every DLL a program asks
    for is either in that folder or a part of Windows, so that the installed program does not
    depend on what happens to be on the machine that built it. Then compiles
    packaging\windows\installer.iss with Inno Setup 6.

    With -Sign, the programs, the installer and its uninstaller are signed with a code signing
    certificate of the user's certificate store. The key of such a certificate is on a token or
    in its issuer's cloud service, which has to be connected while this runs: that is why a
    signed installer is made on its publisher's machine, and not by continuous integration.

    Works in Windows PowerShell 5.1 and in PowerShell 7.

.EXAMPLE
    .\scripts\package-windows.ps1
    .\scripts\package-windows.ps1 -Sign
    .\scripts\package-windows.ps1 -BinDir build\dev\bin -AllowNativeEngine -TestFlavor
#>
param(
    # The folder of the built programs: build.ps1 -Desktop -Sapi leaves everything there.
    [string]$BinDir = '',
    # Where the installer is written. The staging folder is made next to it.
    [string]$OutputDir = '',
    # ISCC.exe of Inno Setup 6. Looked for in build\tools\innosetup, in Program Files and on PATH.
    [string]$InnoSetup = '',
    # The x64 folder of the Visual C++ redistributable files, to take the runtime from. Looked
    # for in the Visual Studio that is installed.
    [string]$VcRedistDir = '',
    # The Qt the reader was built with, to take from it Qt's list of the third-party code in its
    # libraries. The build folder remembers which one it was.
    [string]$QtDir = '',
    # An engine built for the processor of this machine does not run on others: packaging one is
    # refused, unless the installer is only for trying the installer itself.
    [switch]$AllowNativeEngine,
    # An installer with another name and identity, which can be installed next to the real one.
    [switch]$TestFlavor,
    # Stop after the staging folder is made and checked.
    [switch]$StageOnly,
    # Sign every program and DLL of the package that does not come signed by its own publisher,
    # then the installer and the uninstaller inside it.
    [switch]$Sign,
    # The SHA-1 thumbprint of the certificate to sign with. Without it: the code signing
    # certificate of the user's store, when there is exactly one that has its key and is in date.
    [string]$SignThumbprint = '',
    # The server that countersigns the time of each signature, which keeps it valid after the
    # certificate expires. Any RFC 3161 server will do; an empty value leaves the time out.
    [string]$TimestampUrl = 'http://time.certum.pl',
    # signtool.exe of the Windows SDK. Looked for in the installed SDKs and on PATH.
    [string]$SignTool = ''
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'

$repo = Split-Path -Parent $PSScriptRoot
if (-not $BinDir) { $BinDir = Join-Path $repo 'build\release\bin' }
if (-not $OutputDir) { $OutputDir = Join-Path $repo 'build\package' }
if (-not (Test-Path (Join-Path $BinDir 'utts-service.exe'))) { throw "No utts-service.exe in $BinDir. Build first: scripts\build.ps1 -Desktop -Sapi" }
$BinDir = (Resolve-Path $BinDir).Path
New-Item -ItemType Directory -Force $OutputDir | Out-Null
$OutputDir = (Resolve-Path $OutputDir).Path
$stage = Join-Path $OutputDir 'stage'
$packaging = Join-Path $repo 'packaging'

# ---- What is being packaged ----------------------------------------------------------------------

# All of what it prints is taken, and then its first line: cutting the output short would end
# the program early in PowerShell 7, and leave an exit code that is not its own.
$version = "$(@(& (Join-Path $BinDir 'utts.exe') --version)[0])".Trim()
if ($LASTEXITCODE -ne 0 -or "$version" -notmatch '^\d+\.\d+\.\d+$') { throw "utts.exe --version answered '$version', not a version number." }

$engine = Get-Content (Join-Path $BinDir 'audiocpp-build.json') -Raw | ConvertFrom-Json
$noticesCommit = (Get-Content (Join-Path $packaging 'licenses\audio.cpp\COMMIT') -Raw).Trim()
if ($engine.commit -ne $noticesCommit) {
    throw "The engine was built from audio.cpp $($engine.commit), and the license notices in packaging\licenses\audio.cpp are those of $noticesCommit. Bring the notices up to date with the libraries that commit bundles, and its COMMIT file with them."
}
# Vulkan is the one graphics backend that is packaged: all of it is built from open source, and
# what it needs of the card's vendor (vulkan-1.dll) comes with the graphics driver, not with us.
if ($engine.backend -notin @('cpu', 'vulkan')) {
    throw "The engine in $BinDir is a '$($engine.backend)' build. Only the CPU and the Vulkan engine are packaged: the files another graphics card build needs from its vendor are not ours to hand out without their terms."
}
if (-not $engine.static_espeak) { throw 'The engine was built without eSpeak NG inside: the package would lack its phonemizer.' }
if ($engine.cpu_arch -eq 'native' -and -not $AllowNativeEngine) {
    throw "The engine in $BinDir was built for the processor of this machine (cpu_arch: native) and would crash on others. Build it with scripts\build-audiocpp.ps1 -CpuArch avx2, or pass -AllowNativeEngine for an installer that stays on this machine."
}
Write-Host "Packaging Universal Local TTS $version (engine $($engine.commit.Substring(0, 7)), $($engine.cpu_arch))"

# ---- The certificate, when the package is signed -----------------------------------------------------

# Found before anything is staged: a certificate that is missing should not cost a build.
$certificate = $null
$signArguments = @()
if ($Sign) {
    $usable = @(Get-ChildItem Cert:\CurrentUser\My -CodeSigningCert | Where-Object { $_.HasPrivateKey -and $_.NotAfter -gt (Get-Date) -and $_.NotBefore -le (Get-Date) })
    if ($SignThumbprint) {
        $wanted = ($SignThumbprint -replace '[^0-9A-Fa-f]', '').ToUpperInvariant()
        $certificate = $usable | Where-Object { $_.Thumbprint -eq $wanted } | Select-Object -First 1
        if (-not $certificate) { throw "No code signing certificate with the thumbprint $wanted, its key and a date that is good today, in the certificate store of this user." }
    } elseif ($usable.Count -eq 1) {
        $certificate = $usable[0]
    } elseif ($usable.Count -eq 0) {
        throw 'No code signing certificate with its key in the certificate store of this user. A certificate kept on a token or in a cloud service shows up there once its program is connected.'
    } else {
        throw ("There are $($usable.Count) code signing certificates in the certificate store of this user. Pass -SignThumbprint with one of:`n  " +
            (($usable | ForEach-Object { "$($_.Thumbprint)  until $($_.NotAfter.ToString('yyyy-MM-dd'))  $($_.Subject)" }) -join "`n  "))
    }
    if (-not $SignTool) {
        $SignTool = Get-ChildItem (Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10\bin') -Directory -ErrorAction SilentlyContinue |
            Where-Object { $_.Name -match '^\d+(\.\d+){3}$' -and (Test-Path (Join-Path $_.FullName 'x64\signtool.exe')) } |
            Sort-Object { [version]$_.Name } -Descending | ForEach-Object { Join-Path $_.FullName 'x64\signtool.exe' } | Select-Object -First 1
        if (-not $SignTool) {
            $onPath = Get-Command signtool.exe -ErrorAction SilentlyContinue
            if ($onPath) { $SignTool = $onPath.Source }
        }
    }
    if (-not $SignTool -or -not (Test-Path $SignTool)) { throw 'signtool.exe of the Windows SDK was not found. Pass -SignTool <path to signtool.exe>.' }
    $SignTool = (Resolve-Path $SignTool).Path
    $signArguments = @('sign', '/sha1', $certificate.Thumbprint, '/fd', 'sha256')
    if ($TimestampUrl) { $signArguments += @('/tr', $TimestampUrl, '/td', 'sha256') }
    # A certificate that this machine does not trust signs all the same, and Windows then calls
    # the signature untrusted: good for trying this script, and for nothing else.
    $certificateTrusted = $certificate.Verify()
    Write-Host "Signing as $($certificate.GetNameInfo('SimpleName', $false)) (certificate $($certificate.Thumbprint), until $($certificate.NotAfter.ToString('yyyy-MM-dd')))"
    if (-not $certificateTrusted) { Write-Warning 'This machine does not trust that certificate: Windows will not accept the signatures as valid.' }
}

# Whether a file carries a signature made just now with that certificate.
function Assert-Signed([string]$Path) {
    $signature = Get-AuthenticodeSignature -LiteralPath $Path
    $name = Split-Path -Leaf $Path
    if (-not $signature.SignerCertificate -or $signature.SignerCertificate.Thumbprint -ne $certificate.Thumbprint) { throw "$name does not carry a signature of the certificate it was to be signed with." }
    if ($certificateTrusted -and $signature.Status -ne 'Valid') { throw "The signature of $name is not valid: $($signature.Status), $($signature.StatusMessage)" }
    if (-not $certificateTrusted -and $signature.Status -in 'NotSigned', 'HashMismatch') { throw "The signature of $name is not in order: $($signature.Status)." }
    if ($TimestampUrl -and -not $signature.TimeStamperCertificate) { throw "The signature of $name has no time on it from $TimestampUrl." }
}

# ---- The staging folder --------------------------------------------------------------------------

if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
New-Item -ItemType Directory $stage | Out-Null

function Copy-Staged([string]$From, [string]$To) {
    if (-not (Test-Path -LiteralPath $From)) { throw "Missing: $From" }
    $target = Join-Path $stage $To
    New-Item -ItemType Directory -Force (Split-Path -Parent $target) | Out-Null
    Copy-Item -LiteralPath $From -Destination $target -Recurse -Force
}

$programs = @(
    'utts-service.exe', 'utts.exe', 'utts-reader.exe', 'utts-sapi.exe', 'utts-sapi64.dll', 'utts-sapi32.dll',
    'utts_client.dll', 'audiocpp.dll', 'audiocpp-build.json', 'espeak-ng-data.bin',
    'Qt6Core.dll', 'Qt6Gui.dll', 'Qt6Widgets.dll', 'Qt6Sql.dll',
    'platforms\qwindows.dll', 'sqldrivers\qsqlite.dll',
    'catalog\models.json', 'docs\openapi.yaml'
)
foreach ($file in $programs) {
    $from = Join-Path $BinDir $file
    if (-not (Test-Path $from)) {
        $hint = if ($file -like 'utts-sapi*') { ' (scripts\build-sapi.ps1 -Arch all -StageDir <bin> builds the voices for Windows)' }
                elseif ($file -like 'Qt6*' -or $file -eq 'utts-reader.exe') { ' (build.ps1 -Desktop builds the reader)' } else { '' }
        throw "Missing from ${BinDir}: $file$hint"
    }
    Copy-Staged $from $file
}

# An engine built with -CpuArch portable keeps its processor code and its graphics backend in
# libraries of their own, which it looks for beside audiocpp.dll when it starts.
$enginePlugins = ($engine.PSObject.Properties.Name -contains 'plugins') -and $engine.plugins
if ($enginePlugins) {
    $parts = @(Get-ChildItem $BinDir -File -Filter 'ggml*.dll')
    foreach ($needed in @('ggml.dll', 'ggml-base.dll', 'ggml-cpu-x64.dll')) {
        if ($parts.Name -notcontains $needed) { throw "Missing from ${BinDir}: $needed, a part of the engine it was built with (cpu_arch: $($engine.cpu_arch))." }
    }
    if ($engine.backend -ne 'cpu' -and $parts.Name -notcontains "ggml-$($engine.backend).dll") {
        throw "Missing from ${BinDir}: ggml-$($engine.backend).dll, the backend the engine was built with."
    }
    foreach ($part in $parts) { Copy-Staged $part.FullName $part.Name }
} elseif ($engine.backend -ne 'cpu') {
    throw "The engine in $BinDir has the $($engine.backend) backend built into audiocpp.dll, which then needs its driver on every computer. Build it with scripts\build-audiocpp.ps1 -CpuArch portable, where the backend is a library that is simply not loaded without one."
}

# The recordings that the models which clone a voice speak with until the user adds their own.
$voices = Join-Path $BinDir 'voices'
if (-not (Test-Path (Join-Path $voices 'prompt_text')) -or -not (Get-ChildItem $voices -Filter '*.wav')) {
    throw "Missing from ${BinDir}: the voices folder, with its recordings and their words (the build copies it from the repository)."
}
Copy-Staged $voices 'voices'

# For programs that use the service through its library.
Copy-Staged (Join-Path $repo 'sdk\c\include\utts.h') 'sdk\include\utts.h'
Get-ChildItem (Join-Path $repo 'sdk\cpp\include') -File | ForEach-Object { Copy-Staged $_.FullName "sdk\include\$($_.Name)" }
$importLibrary = Join-Path (Split-Path -Parent $BinDir) 'lib\utts_client.lib'
if (Test-Path $importLibrary) { Copy-Staged $importLibrary 'sdk\lib\utts_client.lib' }

# The licenses: what the build left for the libraries it compiled in, the ones kept in the
# repository for what comes inside the engine and next to the programs, and the page that the
# installer shows.
Copy-Item (Join-Path $BinDir 'licenses') (Join-Path $stage 'licenses') -Recurse
Get-ChildItem (Join-Path $packaging 'licenses') -Directory | ForEach-Object {
    Copy-Item $_.FullName (Join-Path $stage "licenses\$($_.Name)") -Recurse -Force
}
Copy-Item (Join-Path $packaging 'windows\license-notice.txt') (Join-Path $stage 'licenses\README.txt')
foreach ($needed in @('universal-local-tts\LICENSE', 'espeak-ng\COPYING', 'audio.cpp\LICENSE', 'qt\LGPL-3.0.txt', 'lame\COPYING', 'miniaudio\LICENSE',
                      'cpp-httplib\LICENSE', 'nlohmann-json\LICENSE.MIT')) {
    if (-not (Test-Path (Join-Path $stage "licenses\$needed"))) { throw "The license notice licenses\$needed is missing from the package." }
}
if (-not (Get-ChildItem (Join-Path $stage 'licenses\espeak-ng') -Filter '*.tar.gz')) {
    throw 'The source of eSpeak NG is missing from licenses\espeak-ng: the GPL asks for it to go with the program.'
}

# Qt's libraries have code of other projects inside. The Qt Project lists it, library by library
# and with the copyright and the license of each piece, in a document that comes with every Qt
# installation: that document goes with the libraries, from the Qt they were taken from.
$qtCore = (Get-Item (Join-Path $stage 'Qt6Core.dll')).VersionInfo
$qtVersion = '{0}.{1}.{2}' -f $qtCore.FileMajorPart, $qtCore.FileMinorPart, $qtCore.FileBuildPart
if ((Get-Content (Join-Path $stage 'licenses\qt\README.txt') -Raw) -notmatch "Qt $([regex]::Escape($qtVersion))\b") {
    throw "The reader was built with Qt $qtVersion, and the notice in packaging\licenses\qt\README.txt names another version. Bring the notice up to date."
}
if (-not $QtDir) {
    $cache = Join-Path (Split-Path -Parent $BinDir) 'CMakeCache.txt'
    if (Test-Path $cache) {
        $remembered = Select-String -LiteralPath $cache -Pattern '^Qt6_DIR:[A-Z]+=(.+)$' | Select-Object -First 1
        if ($remembered) { $QtDir = [IO.Path]::GetFullPath((Join-Path $remembered.Matches[0].Groups[1].Value.Trim() '..\..\..')) }
    }
}
$qtContents = if ($QtDir) { Join-Path $QtDir "sbom\qtbase-$qtVersion.spdx" } else { '' }
if (-not $qtContents -or -not (Test-Path $qtContents)) {
    throw "Qt's list of the third-party code in its libraries, sbom\qtbase-$qtVersion.spdx, was not found$(if ($QtDir) { " in $QtDir" }). Pass -QtDir <the folder of the Qt $qtVersion that the reader was built with>."
}
Copy-Item -LiteralPath $qtContents -Destination (Join-Path $stage 'licenses\qt')

# ---- What the programs ask of the system ---------------------------------------------------------

# The names of the DLLs a program or a DLL loads, read from its import tables.
function Get-Imports([string]$Path) {
    $bytes = [IO.File]::ReadAllBytes($Path)
    $pe = [long][BitConverter]::ToInt32($bytes, 0x3C)
    if ($bytes[$pe] -ne 0x50 -or $bytes[$pe + 1] -ne 0x45) { throw "$Path is not a Windows program." }
    $machine = [BitConverter]::ToUInt16($bytes, $pe + 4)
    $sectionCount = [BitConverter]::ToUInt16($bytes, $pe + 6)
    $optional = $pe + 24
    # The version of the linker is that of the compiler's libraries the file was built with.
    $linker = New-Object Version ([int]$bytes[$optional + 2]), ([int]$bytes[$optional + 3])
    $sections = $optional + [BitConverter]::ToUInt16($bytes, $pe + 20)
    $directories = $optional + $(if ([BitConverter]::ToUInt16($bytes, $optional) -eq 0x20B) { 112 } else { 96 })
    $offsetOf = {
        param([long]$address)
        for ($i = 0; $i -lt $sectionCount; $i++) {
            $section = $sections + 40 * $i
            $size = [Math]::Max([long][BitConverter]::ToUInt32($bytes, $section + 8), [long][BitConverter]::ToUInt32($bytes, $section + 16))
            $start = [long][BitConverter]::ToUInt32($bytes, $section + 12)
            if ($address -ge $start -and $address -lt $start + $size) { return $address - $start + [long][BitConverter]::ToUInt32($bytes, $section + 20) }
        }
        return [long]-1
    }
    $names = @()
    # The import table, and the table of what is loaded on first use: each a row of records with
    # the address of a name in them, ended by an empty record.
    foreach ($table in @(@{ Directory = 1; Size = 20; Name = 12 }, @{ Directory = 13; Size = 32; Name = 4 })) {
        $address = [long][BitConverter]::ToUInt32($bytes, $directories + 8 * $table.Directory)
        if ($address -eq 0) { continue }
        $at = & $offsetOf $address
        while ($at -ge 0) {
            $nameAddress = [long][BitConverter]::ToUInt32($bytes, $at + $table.Name)
            if ($nameAddress -eq 0) { break }
            $name = & $offsetOf $nameAddress
            if ($name -lt 0) { break }
            $end = $name
            while ($bytes[$end] -ne 0) { $end++ }
            $names += [Text.Encoding]::ASCII.GetString($bytes, $name, $end - $name).ToLowerInvariant()
            $at += $table.Size
        }
    }
    return @{ Is64 = ($machine -eq 0x8664); Linker = $linker; Imports = @($names | Sort-Object -Unique) }
}

# Whether a DLL in the system folder is a part of Windows, and not something another program put there.
$systemChecked = @{}
function Test-PartOfWindows([string]$Path) {
    if (-not $systemChecked.ContainsKey($Path)) {
        $signature = Get-AuthenticodeSignature -LiteralPath $Path
        $systemChecked[$Path] = ($signature.Status -eq 'Valid' -and $signature.IsOSBinary)
    }
    return $systemChecked[$Path]
}

$runtimeName = '^(msvcp|vcruntime|vcomp|concrt|vccorlib|vcamp|mfc)\d'
$binaries = @(Get-ChildItem $stage -Recurse -File | Where-Object { $_.Extension -in '.exe', '.dll' })
$runtimeNeeded = @{}
$builtWith = New-Object Version 0, 0
$problems = @()
foreach ($binary in $binaries) {
    $read = Get-Imports $binary.FullName
    $systemDir = Join-Path $env:WINDIR $(if ($read.Is64) { 'System32' } else { 'SysWOW64' })
    foreach ($import in $read.Imports) {
        if ($import -match '^(api-ms-win-|ext-ms-)') { continue }
        if ($import -match $runtimeName) {
            # The 32-bit DLL is loaded into other people's 32-bit programs, where no runtime of
            # ours can be put next to it: it must carry its own.
            if (-not $read.Is64) { $problems += "$($binary.Name) is a 32-bit file and needs $import; it has to be built with the runtime inside (/MT)." }
            elseif ($import -match '\d+d\.dll$') { $problems += "$($binary.Name) needs $import, the runtime of a debug build, which may not be handed out." }
            else {
                $runtimeNeeded[$import] = $true
                if ($read.Linker -gt $builtWith) { $builtWith = $read.Linker }
            }
            continue
        }
        if ($read.Is64 -and (Test-Path (Join-Path $stage $import))) { continue }
        # The Vulkan loader belongs to the graphics driver, which installs it. A computer that
        # has none does not load this one library, and the engine works on the processor.
        if ($binary.Name -eq 'ggml-vulkan.dll' -and $import -eq 'vulkan-1.dll') { continue }
        $inSystem = Join-Path $systemDir $import
        if (-not (Test-Path $inSystem)) { $problems += "$($binary.Name) needs $import, which is neither in the package nor in Windows." }
        elseif (-not (Test-PartOfWindows $inSystem)) { $problems += "$($binary.Name) needs $import, which is on this machine and is not a part of Windows: it has to go in the package." }
    }
}
if ($problems) { throw ("The package would not run on another computer:`n  " + (($problems | Sort-Object -Unique) -join "`n  ")) }

# The Visual C++ runtime goes next to the programs, as its own terms allow: no second installer,
# no administrator prompt, and the version the programs were tested with. It is the newest one
# on this machine, and must not be older than the compiler that built any of the files.
if ($runtimeNeeded.Count) {
    $candidates = @()
    if ($VcRedistDir) { $candidates += $VcRedistDir }
    else {
        $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
        if (Test-Path $vswhere) {
            $candidates += @(& $vswhere -products * -property installationPath) | ForEach-Object { Join-Path $_ 'VC\Redist\MSVC' } |
                Where-Object { Test-Path $_ } | ForEach-Object { Get-ChildItem $_ -Directory } |
                Where-Object { $_.Name -match '^\d+\.\d+\.\d+$' } | Sort-Object { [version]$_.Name } -Descending |
                ForEach-Object { Join-Path $_.FullName 'x64' }
        }
    }
    $taken = $null
    foreach ($candidate in $candidates) {
        if (-not (Test-Path $candidate)) { continue }
        $found = @{}
        Get-ChildItem $candidate -Recurse -File -Filter '*.dll' | Where-Object { $_.FullName -notmatch '\\(debug_nonredist|onecore)\\' } |
            ForEach-Object { $found[$_.Name.ToLowerInvariant()] = $_ }
        if ($runtimeNeeded.Keys | Where-Object { -not $found.ContainsKey($_) }) { continue }
        $oldest = $runtimeNeeded.Keys | ForEach-Object { New-Object Version $found[$_].VersionInfo.FileMajorPart, $found[$_].VersionInfo.FileMinorPart } |
            Sort-Object | Select-Object -First 1
        if ($oldest -lt $builtWith) {
            throw "The Visual C++ runtime in $candidate is version $oldest, and files of the package were built with ${builtWith}: they need a runtime at least that new. Pass -VcRedistDir <...\VC\Redist\MSVC\<version>\x64> of that compiler."
        }
        foreach ($name in $runtimeNeeded.Keys) { Copy-Item -LiteralPath $found[$name].FullName -Destination (Join-Path $stage $found[$name].Name) }
        $taken = "$candidate ($oldest, for files built with up to $builtWith)"
        break
    }
    if (-not $taken) {
        throw "The programs need $(($runtimeNeeded.Keys | Sort-Object) -join ', '), and no Visual C++ redistributable folder with all of them was found. Pass -VcRedistDir <...\VC\Redist\MSVC\<version>\x64>."
    }
    Write-Host "Visual C++ runtime from ${taken}: $(($runtimeNeeded.Keys | Sort-Object) -join ', ')"
}

# ---- The signatures of the programs --------------------------------------------------------------------

# What comes signed by its publisher (Qt's libraries, Microsoft's runtime) stays as it came; what
# was built here, the engine among it, is signed. A file whose signature is broken is not ours
# to sign over.
if ($Sign) {
    $unsigned = @()
    foreach ($binary in @(Get-ChildItem $stage -Recurse -File | Where-Object { $_.Extension -in '.exe', '.dll' })) {
        $status = (Get-AuthenticodeSignature -LiteralPath $binary.FullName).Status
        if ($status -eq 'NotSigned') { $unsigned += $binary.FullName }
        elseif ($status -ne 'Valid') { throw "$($binary.Name) comes with a signature that is not valid ($status)." }
    }
    if ($unsigned) {
        & $SignTool @signArguments /d 'Universal Local TTS' /du 'https://github.com/estebanstifli/universal-local-tts' @unsigned
        if ($LASTEXITCODE -ne 0) { throw "signtool ended with code $LASTEXITCODE. When the key of the certificate is on a token or in a cloud service, see that it is connected." }
        foreach ($file in $unsigned) { Assert-Signed $file }
    }
    Write-Host "Signed $($unsigned.Count) files: $((($unsigned | ForEach-Object { Split-Path -Leaf $_ }) | Sort-Object) -join ', ')"
}

$size = (Get-ChildItem $stage -Recurse -File | Measure-Object Length -Sum).Sum
Write-Host ('Staged {0} files, {1:N1} MB, in {2}' -f (Get-ChildItem $stage -Recurse -File).Count, ($size / 1MB), $stage)
if ($StageOnly) { exit 0 }

# ---- The models the installer offers ------------------------------------------------------------

function ConvertTo-Pascal([string]$Text) { "'" + $Text.Replace("'", "''") + "'" }

$catalog = Get-Content (Join-Path $stage 'catalog\models.json') -Raw -Encoding UTF8 | ConvertFrom-Json
$lines = @('procedure AddCatalogModels();', 'begin')
# The models this project has tried. The others, which the catalog lists as audio.cpp describes
# them, are for the reader's Models window: there are a couple of hundred, and some do not work.
foreach ($model in @($catalog.models | Where-Object { $_.verified })) {
    if ($model.id -notmatch '^[a-z0-9][a-z0-9._-]*$') { throw "The model id '$($model.id)' cannot go on a command line as it is." }
    $bytes = ($model.download.files | Measure-Object size -Sum).Sum
    $megabytes = [int][Math]::Round($bytes / 1e6)
    # What the catalog says of the model, in its first sentence, and the license it comes under.
    $summary = ($model.description -split '\.\s', 2)[0].TrimEnd('.') + '. License: ' + $model.license.spdx
    if ($model.license.commercial_use -eq 'conditional') { $summary += ', which restricts some uses' }
    elseif ($model.license.commercial_use -ne 'yes') { $summary += ', not for commercial use' }
    $chosen = if ($model.id -eq $catalog.default_model) { 'True' } else { 'False' }
    $lines += '  AddModel({0}, {1}, {2}, {3}, {4}, {5});' -f (ConvertTo-Pascal $model.id), (ConvertTo-Pascal $model.name), (ConvertTo-Pascal $summary),
        (ConvertTo-Pascal "$megabytes MB"), $megabytes, $chosen
}
$lines += 'end;'
$modelsInclude = Join-Path $OutputDir 'models.iss.inc'
# With a byte order mark: the compiler would otherwise read it in the system's code page.
[IO.File]::WriteAllLines($modelsInclude, $lines, (New-Object Text.UTF8Encoding($true)))

# ---- The installer ----------------------------------------------------------------------------------

if (-not $InnoSetup) {
    $InnoSetup = @(
        (Join-Path $repo 'build\tools\innosetup\ISCC.exe'),
        (Join-Path ${env:ProgramFiles(x86)} 'Inno Setup 6\ISCC.exe'),
        (Join-Path $env:ProgramFiles 'Inno Setup 6\ISCC.exe')
    ) | Where-Object { Test-Path $_ } | Select-Object -First 1
    if (-not $InnoSetup) {
        $onPath = Get-Command ISCC.exe -ErrorAction SilentlyContinue
        if ($onPath) { $InnoSetup = $onPath.Source }
    }
}
if (-not $InnoSetup -or -not (Test-Path $InnoSetup)) { throw 'ISCC.exe of Inno Setup 6 was not found (https://jrsoftware.org/isdl.php). Pass -InnoSetup <path to ISCC.exe>.' }

$definitions = @("/DAppVersion=$version", "/DStageDir=$stage", "/DOutputDir=$OutputDir", "/DModelsInclude=$modelsInclude")
if ($TestFlavor) { $definitions += '/DTestFlavor=1' }
if ($Sign) {
    # The compiler signs the uninstaller before it packs it, and the installer at the end, with
    # the command given here. In it, $q stands for a quotation mark and $p for what the script
    # of the installer adds: the name to show, and the file.
    $definitions += '/DSign=1'
    $definitions += ('/Sutts=$q' + $SignTool + '$q ' + ($signArguments -join ' ') + ' $p')
}
& $InnoSetup /Q @definitions (Join-Path $packaging 'windows\installer.iss')
if ($LASTEXITCODE -ne 0) { throw "Inno Setup ended with code $LASTEXITCODE." }

$baseName = if ($TestFlavor) { 'UniversalLocalTTS-test' } else { 'UniversalLocalTTS' }
$installer = Join-Path $OutputDir "$baseName-$version-windows-x64-setup.exe"
if (-not (Test-Path $installer)) { throw "Inno Setup did not leave $installer." }
if ($Sign) { Assert-Signed $installer }
$hash = (Get-FileHash $installer -Algorithm SHA256).Hash.ToLowerInvariant()
Write-Host ('{0}  {1:N1} MB' -f $installer, ((Get-Item $installer).Length / 1MB))
Write-Host "SHA-256: $hash"
