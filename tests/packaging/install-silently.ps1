# Installs the program with the installer, unattended, and uses what was installed: speaks with
# it, moves the models to another folder, installs again over a running service, removes the
# program keeping the models and installs it again to see that it finds them, and removes
# everything. What a person does with the wizard, drive-installer.ps1 does.
#
#   .\tests\packaging\install-silently.ps1 -Installer <setup.exe> -WorkDir <empty folder>
#       [-OtherDrive <folder on another drive>] [-AllUsers]
#
# Everything is installed inside -WorkDir, in folders whose names have spaces and letters
# outside ASCII, as a user's own folders may have; the programs keep their settings there, and
# the service has an endpoint and a port of its own. A copy of the program that the user of
# this machine has, or runs, is not touched.
#
# -AllUsers also installs for every user of the computer, into Program Files, and removes that
# again. It needs a shell that already runs as an administrator, and is meant for a machine
# that is thrown away afterwards, as a CI runner is: nothing here ever asks for elevation.
# Works in Windows PowerShell 5.1 and in PowerShell 7.
param(
    [Parameter(Mandatory = $true)][string]$Installer,
    [Parameter(Mandatory = $true)][string]$WorkDir,
    # A model that is small: it is downloaded for real.
    [string]$Model = 'phonon-31m-en',
    [string]$OtherDrive = '',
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
$product = if ((Get-Item $Installer).VersionInfo.FileDescription -like '*(test)*') { '{3D0B1F6E-52C7-4E0B-9B1A-7C1B6E0D9A52}' } else { '{C5A0F2D4-8B7E-4D53-A0C6-2F4E91B3D7A8}' }
foreach ($hive in 'HKCU:\Software', 'HKLM:\Software', 'HKLM:\Software\WOW6432Node') {
    $installed = Get-ItemProperty "$hive\Microsoft\Windows\CurrentVersion\Uninstall\${product}_is1" -ErrorAction SilentlyContinue
    if ($installed) {
        throw "$($installed.DisplayName) is already installed on this computer, in $($installed.InstallLocation). This test would update that installation and then remove it. Remove it first, or test an installer built with package-windows.ps1 -TestFlavor."
    }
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
    Pass "installed for this user, with no administrator prompt, into '$app'; $Model downloaded into '$models'"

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
    Assert-NothingRunning 'the last removal'
    Pass 'removed with /DELETEMODELS /DELETESETTINGS: nothing is left'

    # ---- For all users ------------------------------------------------------------------------------
    if ($AllUsers) {
        $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
        if (-not (New-Object Security.Principal.WindowsPrincipal $identity).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
            Fail '-AllUsers needs a shell that runs as an administrator; this one does not, and nothing here asks for elevation'
        }
        $shared = Join-Path $WorkDir 'modelos de todos'
        Invoke-Setup @('/ALLUSERS', "/DIR=$programFiles", "/MODELSDIR=$shared", "/MODELS=$Model") 'install-all-users.log'
        $utts = Join-Path $programFiles 'utts.exe'
        if (-not (Test-Path $utts)) { Fail "no utts.exe in $programFiles" }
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
        $stopped = Invoke-Cli @('--no-autostart', 'stop', '--own')
        Invoke-Removal (Join-Path $programFiles 'unins000.exe') @('/DELETEMODELS', '/DELETESETTINGS') 'remove-all-users.log'
        foreach ($gone in @($programFiles, $shared, $data)) {
            if (Test-Path $gone) { Fail "the removal left $gone with: $((Get-ChildItem $gone -Recurse -Force | Select-Object -First 8 | ForEach-Object { $_.Name }) -join ', ')" }
        }
        Assert-NothingRunning 'the removal of the installation for all users'
        Pass "installed for all users into '$programFiles' with a shared models folder that users can write to, and removed again"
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
    if ($OtherDrive -and (Test-Path $elsewhere) -and -not (Get-ChildItem $elsewhere -Recurse -File)) { Remove-Item -Recurse -Force $elsewhere }
}
exit $exitCode
