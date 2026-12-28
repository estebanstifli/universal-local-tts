# Installs the program with the installer, unattended, and uses what was installed: speaks with
# it, moves the models to another folder, installs again over a running service, removes the
# program keeping the models and installs it again to see that it finds them, and removes
# everything. What a person does with the wizard, drive-installer.ps1 does.
#
#   .\tests\packaging\install-silently.ps1 -Installer <setup.exe> -WorkDir <empty folder>
#       [-OtherDrive <folder on another drive>] [-Tasks] [-AllUsers]
#
# Everything is installed inside -WorkDir, in folders whose names have spaces and letters
# outside ASCII, as a user's own folders may have; the programs keep their settings there, and
# the service has an endpoint and a port of its own. A copy of the program that the user of
# this machine has, or runs, is not touched.
#
# The two switches below are meant for a machine that is thrown away afterwards, as a CI runner
# is, because they write outside -WorkDir:
#
# -Tasks also installs with the two tasks of the wizard: the shortcut on the desktop, and the
# reader started with Windows, which is an entry in the registry of whoever runs the test. It
# refuses where that user already has the reader starting with Windows.
#
# -AllUsers also installs for every user of the computer, into Program Files, puts the voices
# of that copy into the system's voice list, where applications speak with them, and removes
# the program with the voices still there. It needs a shell that already runs as an
# administrator: nothing here ever asks for elevation.
#
# Works in Windows PowerShell 5.1 and in PowerShell 7.
param(
    [Parameter(Mandatory = $true)][string]$Installer,
    [Parameter(Mandatory = $true)][string]$WorkDir,
    # A model that is small: it is downloaded for real.
    [string]$Model = 'phonon-31m-en',
    [string]$OtherDrive = '',
    [switch]$Tasks,
    [switch]$AllUsers,
    [int]$Port = 7743
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'

$Installer = (Resolve-Path $Installer).Path

# An installer run where its product is already installed updates that installation, wherever
# it is, and this test would then remove it. The product is known by the identity the installer
# was built with (AppId in packaging\windows\installer.iss): the real one, or the one of an
# installer built with -TestFlavor, which can be tried next to the real program.
$testFlavor = (Get-Item $Installer).VersionInfo.FileDescription -like '*(test)*'
$product = if ($testFlavor) { '{3D0B1F6E-52C7-4E0B-9B1A-7C1B6E0D9A52}' } else { '{C5A0F2D4-8B7E-4D53-A0C6-2F4E91B3D7A8}' }
$readerName = if ($testFlavor) { 'Universal TTS Reader (test)' } else { 'Universal TTS Reader' }

# The installation as Windows' list of programs has it, for this user or for all of them.
function Get-ListedProgram {
    foreach ($hive in 'HKCU:\Software', 'HKLM:\Software', 'HKLM:\Software\WOW6432Node') {
        $listed = Get-ItemProperty "$hive\Microsoft\Windows\CurrentVersion\Uninstall\${product}_is1" -ErrorAction SilentlyContinue
        if ($listed) { return $listed }
    }
}
$installed = Get-ListedProgram
if ($installed) {
    throw "$($installed.DisplayName) is already installed on this computer, in $($installed.InstallLocation). This test would update that installation and then remove it. Remove it first, or test an installer built with package-windows.ps1 -TestFlavor."
}

# What Windows starts when this user signs in, under the name the reader and the installer use.
$runKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'
$runValue = 'UniversalTTSReader'
function Get-RunCommand { (Get-ItemProperty -LiteralPath $runKey -ErrorAction SilentlyContinue).$runValue }
# An entry that would start a copy of the reader that is not this test's.
$anotherCopy = '"C:\Another copy of the program\utts-reader.exe" --minimized'
if ($Tasks -and (Get-RunCommand)) {
    throw "Windows already starts the reader when this user signs in: $(Get-RunCommand). -Tasks would write over that entry; it is for a machine where nobody uses the program."
}

# What of this program is in the system's voice list: the engine's class and its voices, as
# applications of each architecture see them.
$sapiClass = '{80B17508-4032-403D-A8EC-6D02729A4E49}'
function Get-SystemVoices {
    $machine = 'Registry::HKEY_LOCAL_MACHINE'
    $found = @("$machine\Software\Classes\CLSID\$sapiClass", "$machine\Software\Classes\WOW6432Node\CLSID\$sapiClass" | Where-Object { Test-Path -LiteralPath $_ })
    foreach ($key in "$machine\SOFTWARE\Microsoft\Speech\Voices\Tokens", "$machine\SOFTWARE\WOW6432Node\Microsoft\Speech\Voices\Tokens") {
        if (Test-Path -LiteralPath $key) {
            $found += @(Get-ChildItem -LiteralPath $key | Where-Object { $_.PSChildName -like 'UniversalTTS-*' } | ForEach-Object { $_.Name })
        }
    }
    return $found
}

# The program a shortcut starts; nothing when there is no such shortcut.
function Get-ShortcutTarget([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path)) { return $null }
    $item = (New-Object -ComObject Shell.Application).Namespace((Split-Path $Path)).ParseName((Split-Path -Leaf $Path))
    if (-not $item -or -not $item.IsLink) { return $null }
    return $item.GetLink.Path
}
New-Item -ItemType Directory -Force $WorkDir | Out-Null
$WorkDir = (Resolve-Path $WorkDir).Path
$enye = [char]0xF1
$app = Join-Path $WorkDir "programa I${enye}aki $([char]0x65E5)$([char]0x672C)"
$models = Join-Path $WorkDir "modelos ni${enye}o"
$data = Join-Path $WorkDir "datos Jos$([char]0xE9)"
if ((Test-Path $app) -or (Test-Path $models)) { throw "$WorkDir has an installation from an earlier run in it; give an empty folder." }
$elsewhere = if ($OtherDrive) { Join-Path $OtherDrive "utts modelos $PID" } else { Join-Path $WorkDir 'modelos, en otro sitio' }
$utts = Join-Path $app 'utts.exe'
$uninstaller = Join-Path $app 'unins000.exe'
# Where -AllUsers installs: a folder of this run's own under Program Files.
$programFiles = Join-Path $env:ProgramFiles "Universal Local TTS install test $PID"

$env:UTTS_DATA_DIR = $data
$env:UTTS_ENDPOINT = "utts-install-test-$PID"
$env:UTTS_AUDIO_BACKEND = 'null'
$env:__COMPAT_LAYER = 'RunAsInvoker'

function Pass([string]$Message) { Write-Host "ok: $Message" }
function Fail([string]$Message) { throw "FAILED: $Message" }

# Start-Process joins its arguments with spaces and nothing else: the ones with a space are quoted here.
function Join-Arguments([string[]]$Arguments) {
    ($Arguments | ForEach-Object { if ($_ -match '[\s,]') { '"' + $_ + '"' } else { $_ } }) -join ' '
}

# Runs a program to its end, for at most the given time. Gives back its exit code (124 if it had
# to be stopped) and what it printed, read as the UTF-8 the programs write.
function Invoke-Tool([string]$Exe, [string[]]$Arguments, [int]$TimeoutSeconds = 300) {
    $out = Join-Path $WorkDir 'tool.out'
    $err = Join-Path $WorkDir 'tool.err'
    $process = Start-Process -FilePath $Exe -ArgumentList (Join-Arguments $Arguments) -NoNewWindow -PassThru `
        -RedirectStandardOutput $out -RedirectStandardError $err
    $null = $process.Handle
    $code = 124
    if ($process.WaitForExit($TimeoutSeconds * 1000)) { $code = $process.ExitCode } else { Stop-Process -Id $process.Id -Force }
    $text = ([IO.File]::ReadAllText($out, [Text.Encoding]::UTF8) + [IO.File]::ReadAllText($err, [Text.Encoding]::UTF8)).Trim()
    return @{ Code = $code; Text = $text }
}

function Invoke-Setup([string[]]$Arguments, [string]$Log) {
    $result = Invoke-Tool $Installer (@('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', "/LOG=$(Join-Path $WorkDir $Log)") + $Arguments) 900
    if ($result.Code -ne 0) { Fail "the installer ended with code $($result.Code); see $Log" }
}

# The uninstaller goes on in a copy of itself and may return before that copy is done.
function Invoke-Removal([string]$Exe, [string[]]$Arguments, [string]$Log) {
    $result = Invoke-Tool $Exe (@('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', "/LOG=$(Join-Path $WorkDir $Log)") + $Arguments) 300
    if ($result.Code -ne 0) { Fail "the uninstaller ended with code $($result.Code); see $Log" }
    for ($i = 0; $i -lt 100 -and (Test-Path $Exe); $i++) { Start-Sleep -Milliseconds 200 }
    if (Test-Path $Exe) { Fail "the uninstaller left itself in place; see $Log" }
}

function Invoke-Cli([string[]]$Arguments, [int]$TimeoutSeconds = 300) { Invoke-Tool $utts $Arguments $TimeoutSeconds }

# The programs of the copies under test that are running: nobody else's are under these folders.
function Get-OwnProcesses {
    @(Get-Process -ErrorAction SilentlyContinue | Where-Object {
        $_.Path -and ($_.Path.StartsWith($WorkDir, [StringComparison]::OrdinalIgnoreCase) -or
                      $_.Path.StartsWith($programFiles, [StringComparison]::OrdinalIgnoreCase)) })
}

# A test that stops half way takes its installation with it: left in place, it would be found
# by the next run, which would refuse to start.
function Remove-Installation([string]$Folder) {
    $remover = Join-Path $Folder 'unins000.exe'
    if (-not (Test-Path $remover)) { return }
    try {
        Start-Process -FilePath $remover -ArgumentList '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /DELETEMODELS /DELETESETTINGS' -Wait
        for ($i = 0; $i -lt 100 -and (Test-Path $remover); $i++) { Start-Sleep -Milliseconds 200 }
    } catch { [Console]::Error.WriteLine("while removing what the test installed: $_") }
    if (Test-Path $remover) { [Console]::Error.WriteLine("the test's installation in $Folder could not be removed; remove it from Windows' list of programs") }
}

function Assert-NothingRunning([string]$After) {
    Start-Sleep -Milliseconds 500
    $running = Get-OwnProcesses
    if ($running.Count) { Fail "$After left running: $(($running | ForEach-Object { $_.ProcessName }) -join ', ')" }
}

# Speaks a sentence into a file with the installed programs, and checks that it is sound.
function Assert-Speaks([string]$What) {
    $wav = Join-Path $WorkDir 'spoken.wav'
    Remove-Item $wav -ErrorAction SilentlyContinue
    $spoken = Invoke-Cli @('speak', 'The installed program speaks this sentence into a file.', '-m', $Model, '--no-play', '-o', $wav)
    if ($spoken.Code -ne 0) { Fail "$What`: utts speak: $($spoken.Text)" }
    $bytes = [IO.File]::ReadAllBytes($wav)
    if ($bytes.Length -lt 40000 -or [Text.Encoding]::ASCII.GetString($bytes, 0, 4) -ne 'RIFF') { Fail "$What`: utts speak wrote $($bytes.Length) bytes that are not speech" }
    $peak = 0
    for ($i = 44; $i + 1 -lt $bytes.Length; $i += 2) {
        $sample = [Math]::Abs([int][BitConverter]::ToInt16($bytes, $i))
        if ($sample -gt $peak) { $peak = $sample }
    }
    if ($peak -le 1000) { Fail "$What`: the file utts speak wrote is silent" }
}

function Get-ModelsDir {
    $answer = Invoke-Cli @('--own', 'config', 'models_dir')
    if ($answer.Code -ne 0) { Fail "utts config models_dir: $($answer.Text)" }
    return ($answer.Text -split "`r?`n")[0].Trim()
}

function Assert-Installed([string]$Where) {
    $listed = Invoke-Cli @('models')
    if ($listed.Text -notmatch "(?m)^$([regex]::Escape($Model))\s+installed") { Fail "$Where`: the service does not list $Model as installed:`n$($listed.Text)" }
}

$exitCode = 1
try {
    New-Item -ItemType Directory -Force $data | Out-Null
    [IO.File]::WriteAllText((Join-Path $data 'config.json'), "{`"rest_port`": $Port}")

    # ---- A first installation ---------------------------------------------------------------------
    Invoke-Setup @("/DIR=$app", "/MODELSDIR=$models", "/MODELS=$Model") 'install.log'
    foreach ($file in @('utts.exe', 'utts-service.exe', 'utts-reader.exe', 'utts-sapi.exe', 'audiocpp.dll', 'vcruntime140.dll', 'licenses\README.txt',
                        'licenses\espeak-ng\COPYING', 'catalog\models.json', 'unins000.exe')) {
        if (-not (Test-Path (Join-Path $app $file))) { Fail "the installation has no $file" }
    }
    $install = Get-Content (Join-Path $app 'install.json') -Raw | ConvertFrom-Json
    if ($install.models_dir -ne $models) { Fail "install.json names '$($install.models_dir)', not '$models'" }
    if (-not (Get-ChildItem $models -Recurse -Filter '*.gguf')) { Fail "no model was downloaded into $models" }
    Assert-NothingRunning 'the installer'
    if (Test-Path (Join-Path $data 'Reader')) { Fail 'installing made the reader''s folder, which is the reader''s to make when it is first used' }
    $menu = Join-Path ([Environment]::GetFolderPath('Programs')) "$readerName.lnk"
    $reader = Join-Path $app 'utts-reader.exe'
    if ((Get-ShortcutTarget $menu) -ne $reader) { Fail "the Start menu has no '$readerName' that starts $reader; '$menu' starts '$(Get-ShortcutTarget $menu)'" }
    $desktopShortcut = Join-Path ([Environment]::GetFolderPath('DesktopDirectory')) "$readerName.lnk"
    if (Test-Path -LiteralPath $desktopShortcut) { Fail "the installer put a shortcut on the desktop, which it was not asked to: $desktopShortcut" }
    $listed = Get-ListedProgram
    if (-not $listed -or "$($listed.InstallLocation)".TrimEnd('\') -ne $app) { Fail "Windows' list of programs does not have the installation in $app" }
    Pass "installed for this user, with no administrator prompt, into '$app'; $Model downloaded into '$models'; the reader is in the Start menu"

    # A signed installer leaves signed programs, and an uninstaller signed by the same publisher.
    $signer = (Get-AuthenticodeSignature -LiteralPath $Installer).SignerCertificate
    if ($signer) {
        foreach ($file in @('utts.exe', 'utts-service.exe', 'utts-reader.exe', 'utts-sapi.exe', 'utts-sapi64.dll', 'utts-sapi32.dll', 'utts_client.dll',
                            'audiocpp.dll', 'unins000.exe')) {
            $signature = Get-AuthenticodeSignature -LiteralPath (Join-Path $app $file)
            if (-not $signature.SignerCertificate -or $signature.SignerCertificate.Thumbprint -ne $signer.Thumbprint) { Fail "the installer is signed, and the installed $file is not signed by the same certificate" }
            if ($signature.Status -in 'NotSigned', 'HashMismatch') { Fail "the signature of the installed $file is not in order: $($signature.Status)" }
        }
        foreach ($file in @(Get-ChildItem $app -Recurse -File | Where-Object { $_.Extension -in '.exe', '.dll' })) {
            if ((Get-AuthenticodeSignature -LiteralPath $file.FullName).Status -in 'NotSigned', 'HashMismatch') { Fail "the installer is signed, and the installed $($file.Name) carries no signature that is in order" }
        }
        Pass "the installer is signed ($((Get-AuthenticodeSignature -LiteralPath $Installer).Status)), and so are the programs it installed and its uninstaller, by the same certificate"
    }

    $version = Invoke-Cli @('--version')
    Assert-Installed 'after installing'
    Assert-Speaks 'after installing'
    Pass "utts $($version.Text) speaks with the model from that folder"

    # ---- The models go to another folder ---------------------------------------------------------
    $moved = Invoke-Cli @('--own', 'config', 'models_dir', $elsewhere) 1800
    if ($moved.Code -ne 0 -or $moved.Text -notlike "*Moved to*$Model*") { Fail "utts config models_dir did not move the model: $($moved.Text)" }
    if (-not (Get-ChildItem $elsewhere -Recurse -Filter '*.gguf')) { Fail "the model is not in $elsewhere" }
    if (Test-Path $models) { Fail "the folder the models were moved from was left behind: $models" }
    Assert-Speaks 'after moving the models'
    Pass "the models moved to '$elsewhere'$(if ($OtherDrive) { ', on another drive,' }) and the program speaks with them there"

    # ---- An update, over a service that is running --------------------------------------------
    if (-not (Get-OwnProcesses | Where-Object { $_.ProcessName -eq 'utts-service' })) { Fail 'the service of the installed copy should be running here' }
    Invoke-Setup @() 'update.log'
    Assert-NothingRunning 'the update'
    if ((Get-ModelsDir) -ne $elsewhere) { Fail "after the update the models folder is '$(Get-ModelsDir)', not '$elsewhere'" }
    Assert-Installed 'after the update'
    $stopped = Invoke-Cli @('--no-autostart', 'stop', '--own')
    Pass 'installed again over the running service: it was stopped, the files replaced, and the models are where they were'

    # ---- Removed with the models kept, and installed again -----------------------------------
    Invoke-Removal $uninstaller @() 'remove-keeping.log'
    if (Test-Path $app) { Fail "the removal left $app with: $((Get-ChildItem $app -Recurse -Force | Select-Object -First 8 | ForEach-Object { $_.Name }) -join ', ')" }
    if (-not (Get-ChildItem $elsewhere -Recurse -Filter '*.gguf')) { Fail 'the removal deleted the models, which it was not asked to' }
    if (-not (Test-Path (Join-Path $data 'config.json'))) { Fail 'the removal deleted the settings, which it was not asked to' }
    Assert-NothingRunning 'the removal'
    Pass 'removed: the programs are gone, the models and the settings stay'

    Invoke-Setup @("/DIR=$app", '/MODELS=none') 'install-again.log'
    if ((Get-ModelsDir) -ne $elsewhere) { Fail "installed again, the models folder is '$(Get-ModelsDir)', not the '$elsewhere' they were left in" }
    Assert-Installed 'installed again'
    Assert-Speaks 'installed again'
    $stopped = Invoke-Cli @('--no-autostart', 'stop', '--own')
    Pass 'installed again without naming a folder: the installer found the models where they had been left'

    # The same with the settings deleted: only the note the uninstaller leaves says where they are.
    Invoke-Removal $uninstaller @('/DELETESETTINGS') 'remove-keeping-models-only.log'
    if (Test-Path (Join-Path $data 'config.json')) { Fail '/DELETESETTINGS left the settings' }
    # The test's own port again, which went with the settings.
    [IO.File]::WriteAllText((Join-Path $data 'config.json'), "{`"rest_port`": $Port}")
    Invoke-Setup @("/DIR=$app", '/MODELS=none') 'install-third.log'
    if ((Get-ModelsDir) -ne $elsewhere) { Fail "with the settings deleted, the models folder is '$(Get-ModelsDir)', not the '$elsewhere' they were left in" }
    Assert-Installed 'installed a third time'
    $stopped = Invoke-Cli @('--no-autostart', 'stop', '--own')
    Pass 'and also when the settings had been deleted with the program'

    # ---- Removed with everything -----------------------------------------------------------------
    Invoke-Removal $uninstaller @('/DELETEMODELS', '/DELETESETTINGS') 'remove-all.log'
    foreach ($gone in @($app, $models, $elsewhere, $data)) {
        if (Test-Path $gone) { Fail "removing everything left $gone with: $((Get-ChildItem $gone -Recurse -Force | Select-Object -First 8 | ForEach-Object { $_.Name }) -join ', ')" }
    }
    if (Test-Path -LiteralPath $menu) { Fail "removing everything left the shortcut in the Start menu: $menu" }
    if (Get-ListedProgram) { Fail 'removing everything left the program in Windows'' list of programs' }
    Assert-NothingRunning 'the last removal'
    Pass 'removed with /DELETEMODELS /DELETESETTINGS: nothing is left, in the folders, in the Start menu or in the list of programs'

    # ---- The two tasks of the wizard ------------------------------------------------------------
    if ($Tasks) {
        New-Item -ItemType Directory -Force $data | Out-Null
        [IO.File]::WriteAllText((Join-Path $data 'config.json'), "{`"rest_port`": $Port}")
        Invoke-Setup @("/DIR=$app", "/MODELSDIR=$models", '/MODELS=none', '/TASKS=desktopicon,autostart') 'install-tasks.log'
        # The entry has to be the one the reader's own setting writes, letter for letter, or the
        # reader shows that setting as off: the program between quotes, and --minimized.
        $expected = "`"$reader`" --minimized"
        if ((Get-RunCommand) -ne $expected) { Fail "Windows was told to start '$(Get-RunCommand)' when the user signs in, not '$expected'" }
        if ((Get-ShortcutTarget $desktopShortcut) -ne $reader) { Fail "the desktop has no '$readerName' that starts $reader; '$desktopShortcut' starts '$(Get-ShortcutTarget $desktopShortcut)'" }
        Assert-NothingRunning 'the installer with its two tasks'
        Invoke-Removal $uninstaller @('/DELETEMODELS', '/DELETESETTINGS') 'remove-tasks.log'
        if (Get-RunCommand) { Fail "the removal left Windows starting '$(Get-RunCommand)' when the user signs in" }
        if (Test-Path -LiteralPath $desktopShortcut) { Fail "the removal left the shortcut on the desktop: $desktopShortcut" }
        if (Test-Path -LiteralPath $menu) { Fail "the removal left the shortcut in the Start menu: $menu" }
        Pass 'installed with its two tasks: the reader is on the desktop and Windows starts it, minimized, at sign-in; the removal took both away'

        # An entry that starts another copy of the reader is not this copy's to take away.
        New-Item -ItemType Directory -Force $data | Out-Null
        [IO.File]::WriteAllText((Join-Path $data 'config.json'), "{`"rest_port`": $Port}")
        Invoke-Setup @("/DIR=$app", "/MODELSDIR=$models", '/MODELS=none') 'install-no-tasks.log'
        if (Get-RunCommand) { Fail "installed without that task, Windows was told to start '$(Get-RunCommand)' all the same" }
        if (Test-Path -LiteralPath $desktopShortcut) { Fail 'installed without that task, there is a shortcut on the desktop all the same' }
        Set-ItemProperty -LiteralPath $runKey -Name $runValue -Value $anotherCopy
        Invoke-Removal $uninstaller @('/DELETEMODELS', '/DELETESETTINGS') 'remove-no-tasks.log'
        $left = Get-RunCommand
        Remove-ItemProperty -LiteralPath $runKey -Name $runValue -ErrorAction SilentlyContinue
        if ($left -ne $anotherCopy) { Fail "the removal changed the entry that starts another copy of the reader at sign-in: it is now '$left'" }
        foreach ($gone in @($app, $models, $data)) {
            if (Test-Path $gone) { Fail "the removal left $gone with: $((Get-ChildItem $gone -Recurse -Force | Select-Object -First 8 | ForEach-Object { $_.Name }) -join ', ')" }
        }
        Assert-NothingRunning 'the removal'
        Pass 'installed without the tasks it writes neither, and its removal leaves alone the entry that starts another copy'
    }

    # ---- For all users ------------------------------------------------------------------------------
    if ($AllUsers) {
        $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
        if (-not (New-Object Security.Principal.WindowsPrincipal $identity).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
            Fail '-AllUsers needs a shell that runs as an administrator; this one does not, and nothing here asks for elevation'
        }
        if (@(Get-SystemVoices).Count) { Fail "voices of this program are in the system's voice list already; the test would replace and then remove them: $((Get-SystemVoices) -join ', ')" }
        $shared = Join-Path $WorkDir 'modelos de todos'
        Invoke-Setup @('/ALLUSERS', "/DIR=$programFiles", "/MODELSDIR=$shared", "/MODELS=$Model") 'install-all-users.log'
        $utts = Join-Path $programFiles 'utts.exe'
        if (-not (Test-Path $utts)) { Fail "no utts.exe in $programFiles" }
        $menuOfAll = Join-Path ([Environment]::GetFolderPath('CommonPrograms')) "$readerName.lnk"
        if ((Get-ShortcutTarget $menuOfAll) -ne (Join-Path $programFiles 'utts-reader.exe')) { Fail "the Start menu of all users has no '$readerName' that starts the installed reader; '$menuOfAll' starts '$(Get-ShortcutTarget $menuOfAll)'" }
        $install = Get-Content (Join-Path $programFiles 'install.json') -Raw | ConvertFrom-Json
        if ($install.models_dir -ne $shared) { Fail "install.json names '$($install.models_dir)', not '$shared'" }
        # S-1-5-32-545 is the group of the computer's users, whatever the language of Windows.
        $rights = (Get-Acl $shared).Access | Where-Object {
            $_.IdentityReference.Translate([Security.Principal.SecurityIdentifier]).Value -eq 'S-1-5-32-545' -and
            ($_.FileSystemRights -band [Security.AccessControl.FileSystemRights]::Modify) -eq [Security.AccessControl.FileSystemRights]::Modify
        }
        if (-not $rights) { Fail "the users of the computer cannot write into the shared models folder $shared" }
        if (Get-ChildItem $shared -Recurse -Filter '*.gguf') { Fail 'installed for all users, the installer downloaded a model on somebody''s behalf' }
        Assert-NothingRunning 'the installer for all users'
        if (Test-Path $data) { Fail "installed for all users, the installer made a folder for the settings of whoever ran it: $data" }
        # The service of whoever uses the program then keeps the models in the shared folder. It
        # is started here with the test's own port, as before.
        New-Item -ItemType Directory -Force $data | Out-Null
        [IO.File]::WriteAllText((Join-Path $data 'config.json'), "{`"rest_port`": $Port}")
        if ((Get-ModelsDir) -ne $shared) { Fail "the installed service keeps its models in '$(Get-ModelsDir)', not in '$shared'" }
        $pulled = Invoke-Cli @('--own', 'pull', $Model) 900
        if ($pulled.Code -ne 0) { Fail "utts pull, into the shared models folder: $($pulled.Text)" }
        if (-not (Get-ChildItem $shared -Recurse -Filter '*.gguf')) { Fail "the model was not downloaded into the shared folder $shared" }
        Assert-Speaks 'installed for all users'
        $stopped = Invoke-Cli @('--no-autostart', 'stop', '--own')
        # The service ends a moment after it has answered that it will.
        for ($i = 0; $i -lt 100 -and @(Get-OwnProcesses).Count; $i++) { Start-Sleep -Milliseconds 200 }
        Assert-NothingRunning 'utts stop'
        Pass "installed for all users into '$programFiles' with a shared models folder that users can write to; a user's service downloaded $Model into it and speaks"

        # The voices of that copy in the system's voice list, which is what an installation for
        # all users is for: the end-to-end test of the voices, on the installed programs. It
        # registers them, has a 64-bit and a 32-bit application speak, and takes them out again.
        $voicesTest = Join-Path (Split-Path (Split-Path $PSScriptRoot)) 'scripts\smoke-sapi.ps1'
        $voices = Invoke-Tool (Get-Process -Id $PID).Path @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $voicesTest,
                                                            '-ModelsDir', $shared, '-BinDir', $programFiles, '-System') 900
        if ($voices.Code -ne 0) { Fail "the voices of the installed copy, in the system's voice list:`n$($voices.Text)" }
        Assert-NothingRunning 'the test of the voices'
        Pass "the voices of the installed copy work in the system's voice list: $((($voices.Text -split "`r?`n") | Where-Object { $_ -like 'ok: a *-bit PowerShell spoke*' } | ForEach-Object { $_.Substring(4) }) -join '; ')"

        # The program removed while its voices are in that list: they would be left pointing at
        # files that are gone.
        if ((Get-ModelsDir) -ne $shared) { Fail "the installed service keeps its models in '$(Get-ModelsDir)', not in '$shared'" }
        $registered = Invoke-Tool (Join-Path $programFiles 'utts-sapi.exe') @('register', '--endpoint', $env:UTTS_ENDPOINT)
        if ($registered.Code -ne 0) { Fail "utts-sapi register, from the installed copy: $($registered.Text)" }
        $server = (Get-ItemProperty -LiteralPath "Registry::HKEY_LOCAL_MACHINE\Software\Classes\CLSID\$sapiClass\InprocServer32" -ErrorAction SilentlyContinue).'(default)'
        if (-not "$server".StartsWith("$programFiles\", [StringComparison]::OrdinalIgnoreCase)) { Fail "the voices are not registered from the installed copy: their engine is '$server'" }
        $before = @(Get-SystemVoices).Count
        $stopped = Invoke-Cli @('--no-autostart', 'stop', '--own')
        Invoke-Removal (Join-Path $programFiles 'unins000.exe') @('/DELETEMODELS', '/DELETESETTINGS') 'remove-all-users.log'
        if (@(Get-SystemVoices).Count) { Fail "the removal left voices of the program in the system's voice list: $((Get-SystemVoices) -join ', ')" }
        foreach ($gone in @($programFiles, $shared, $data)) {
            if (Test-Path $gone) { Fail "the removal left $gone with: $((Get-ChildItem $gone -Recurse -Force | Select-Object -First 8 | ForEach-Object { $_.Name }) -join ', ')" }
        }
        if (Test-Path -LiteralPath $menuOfAll) { Fail "the removal left the shortcut in the Start menu of all users: $menuOfAll" }
        if (Get-ListedProgram) { Fail 'the removal left the program in Windows'' list of programs' }
        Assert-NothingRunning 'the removal of the installation for all users'
        Pass "removed while its voices were in the system's voice list ($before entries in the registry): the voices went with it, and nothing is left"
    }

    Write-Host 'installation test passed'
    $exitCode = 0
} catch {
    [Console]::Error.WriteLine("$_")
    Get-ChildItem $WorkDir -Filter '*.log' -ErrorAction SilentlyContinue | Sort-Object LastWriteTime | Select-Object -Last 1 | ForEach-Object {
        [Console]::Error.WriteLine("--- last lines of $($_.Name)")
        Get-Content $_.FullName -Tail 25 -Encoding UTF8 | ForEach-Object { [Console]::Error.WriteLine($_) }
    }
} finally {
    Get-OwnProcesses | ForEach-Object { Stop-Process -Id $_.Id -Force -ErrorAction SilentlyContinue }
    if ($exitCode -ne 0) {
        Remove-Installation $app
        if ($AllUsers) { Remove-Installation $programFiles }
    }
    if ($Tasks -and (Get-RunCommand) -eq $anotherCopy) { Remove-ItemProperty -LiteralPath $runKey -Name $runValue -ErrorAction SilentlyContinue }
    if ($OtherDrive -and (Test-Path $elsewhere) -and -not (Get-ChildItem $elsewhere -Recurse -File)) { Remove-Item -Recurse -Force $elsewhere }
}
exit $exitCode
