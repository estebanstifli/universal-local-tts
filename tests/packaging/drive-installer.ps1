# Goes through the installer the way a person does, page by page, and then through the
# uninstaller: on a second Windows desktop that nobody sees, so that it can run on a machine
# somebody is working at, and in CI. It takes a picture of every page and keeps their texts, so
# that what the wizard shows can be looked at afterwards, and checks what the installation left
# and what the removal took away.
#
#   .\tests\packaging\drive-installer.ps1 -Installer <setup.exe> -WorkDir <empty folder> -Pictures <folder>
#                                          [-SkipDownload | -FailDownload]
#
# With either switch the service is given an address for the models that nobody answers at.
# -SkipDownload presses "Skip the download" while the service is still trying: the installation
# has to end well, at once, with no model and no complaint. -FailDownload waits instead: the
# installer has to say that the model was not downloaded and where it is downloaded later, and
# end well all the same.
#
# Everything is installed inside -WorkDir, the programs keep their settings there, and the
# service that is started has an endpoint and a port of its own: a copy of the program that the
# user of this machine has, or runs, is not touched. No administrator prompt can come up.
# Works in Windows PowerShell 5.1 and in PowerShell 7.
param(
    [Parameter(Mandatory = $true)][string]$Installer,
    [Parameter(Mandatory = $true)][string]$WorkDir,
    [Parameter(Mandatory = $true)][string]$Pictures,
    # The model the wizard is told to have ticked: a small one, the download is real.
    [string]$Model = 'phonon-31m-en',
    [int]$Port = 7741,
    [switch]$SkipDownload,
    [switch]$FailDownload
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'

if ($SkipDownload -and $FailDownload) { throw '-SkipDownload and -FailDownload are two different runs.' }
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
New-Item -ItemType Directory -Force $WorkDir, $Pictures | Out-Null
$WorkDir = (Resolve-Path $WorkDir).Path
$Pictures = (Resolve-Path $Pictures).Path
# Names with a space and letters outside ASCII, as a user's own folders may have.
$app = Join-Path $WorkDir "programa I$([char]0xF1)aki"
$models = Join-Path $WorkDir 'modelos de voz'
$data = Join-Path $WorkDir 'datos'
if ((Test-Path $app) -or (Test-Path $models)) { throw "$WorkDir has an installation from an earlier run in it; give an empty folder." }
New-Item -ItemType Directory -Force $data | Out-Null
$settings = "{`"rest_port`": $Port}"
if ($SkipDownload -or $FailDownload) { $settings = "{`"rest_port`": $Port, `"download_base_url`": `"http://127.0.0.1:9`"}" }
[IO.File]::WriteAllText((Join-Path $data 'config.json'), $settings)

$env:UTTS_DATA_DIR = $data
$env:UTTS_ENDPOINT = "utts-installer-test-$PID"
$env:UTTS_AUDIO_BACKEND = 'null'
$env:__COMPAT_LAYER = 'RunAsInvoker'

Add-Type -Path (Join-Path $PSScriptRoot 'HiddenDesktop.cs')
$desktop = New-Object Utts.Test.HiddenDesktop "utts-installer-test-$PID"
$transcript = Join-Path $Pictures 'pages.txt'
Set-Content $transcript "The installer's pages, as they were shown. Pictures are next to this file.`r`n" -Encoding UTF8
$script:picture = 0
$script:started = @()

function Pass([string]$Message) { Write-Host "ok: $Message" }
function Fail([string]$Message) { throw "FAILED: $Message" }

# A picture of a window and its texts, under the next number.
function Save-Page($Window, [string]$Name, $Controls) {
    $script:picture++
    $file = '{0:D2}-{1}.png' -f $script:picture, $Name
    $desktop.Capture($Window.Handle, (Join-Path $Pictures $file))
    $texts = @($Controls | Where-Object { $_.Visible -and $_.Text.Trim() } | ForEach-Object { "  [$($_.Class)] $($_.Text.Trim())" })
    Add-Content $transcript (@("== $file  ($($Window.Text))") + $texts + '') -Encoding UTF8
    return $file
}

function Get-Button($Controls, [string[]]$Captions) {
    $Controls | Where-Object { $_.Visible -and $_.Enabled -and $_.Class -eq 'TNewButton' -and $Captions -contains $_.Text } | Select-Object -First 1
}

# What a page says: the texts a person reads on it. Two pages do not say the same.
function Get-Signature($Controls) {
    (@($Controls | Where-Object { $_.Visible -and $_.Class -eq 'TNewStaticText' } | ForEach-Object { $_.Text }) -join '|')
}

function Stop-Tree([int]$Id) {
    Get-CimInstance Win32_Process -Filter "ParentProcessId=$Id" -ErrorAction SilentlyContinue | ForEach-Object { Stop-Tree $_.ProcessId }
    Stop-Process -Id $Id -Force -ErrorAction SilentlyContinue
}

# The programs of the copy under test that are running: nobody else's are under this folder.
function Get-OwnProcesses {
    @(Get-Process -ErrorAction SilentlyContinue | Where-Object { $_.Path -and $_.Path.StartsWith($WorkDir, [StringComparison]::OrdinalIgnoreCase) })
}

# What this test started and is still there when it ends: the installer and the uninstaller go
# on in copies of themselves, which are known by the folder of the test on their command lines
# and by the windows they have on the test's desktop.
function Stop-Leftovers {
    foreach ($id in $script:started) { if (Test-Running $id) { Stop-Tree $id } }
    $ids = @($desktop.Windows() | ForEach-Object { [int]$_.ProcessId })
    $ids += @(Get-CimInstance Win32_Process -ErrorAction SilentlyContinue |
        Where-Object { $_.ProcessId -ne $PID -and $_.CommandLine -and $_.CommandLine.IndexOf($WorkDir, [StringComparison]::OrdinalIgnoreCase) -ge 0 } |
        ForEach-Object { [int]$_.ProcessId })
    $ids += @(Get-OwnProcesses | ForEach-Object { $_.Id })
    $ids | Sort-Object -Unique | ForEach-Object { Stop-Process -Id $_ -Force -ErrorAction SilentlyContinue }
}

function Test-Running([int]$Id) { [bool](Get-Process -Id $Id -ErrorAction SilentlyContinue) }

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

# Answers the message boxes that are up. $Answers maps a piece of a box's text to the button to
# press: 1 OK, 6 Yes, 7 No. A box nobody expected stops the test.
function Step-MessageBoxes($Answers) {
    foreach ($box in @($desktop.Windows() | Where-Object { $_.Class -eq '#32770' })) {
        $controls = $desktop.Controls($box.Handle)
        $text = (@($controls | Where-Object { $_.Class -eq 'Static' -and $_.Text } | ForEach-Object { $_.Text }) -join ' ')
        $file = Save-Page $box 'message' $controls
        $answer = $Answers.Keys | Where-Object { $text -like "*$_*" } | Select-Object -First 1
        if (-not $answer) { Fail "a message nobody expected came up ($file): $text" }
        $buttons = @($controls | Where-Object { $_.Class -eq 'Button' })
        $button = $buttons | Where-Object { $_.Id -eq $Answers[$answer] } | Select-Object -First 1
        # Windows gives the only button of a box that just says something the number of Cancel.
        if (-not $button -and $Answers[$answer] -eq 1 -and $buttons.Count -eq 1) { $button = $buttons[0] }
        if (-not $button) { Fail "the message '$text' has no button $($Answers[$answer])" }
        $desktop.Press($button)
        Start-Sleep -Milliseconds 400
    }
}

$exitCode = 1
try {
    # ---- Installing ---------------------------------------------------------------------------
    $log = Join-Path $WorkDir 'install.log'
    $setup = $desktop.Start("`"$Installer`" /DIR=`"$app`" /MODELSDIR=`"$models`" /MODELS=$Model /LOG=`"$log`"")
    $script:started += $setup
    $seen = @{}
    $pages = @()
    $progressPictures = 0
    $finished = $false
    $skipped = $null
    # The one message the installer may show: that of a download that did not work, when this
    # run made it not work.
    $expectedMessages = @{}
    if ($FailDownload) { $expectedMessages['a voice model was not downloaded'] = 1 }
    $lastSignature = $null
    $lastChange = Get-Date
    $deadline = (Get-Date).AddMinutes(8)
    while (Test-Running $setup) {
        if ((Get-Date) -gt $deadline) { Fail 'the installer was still there after 8 minutes' }
        Step-MessageBoxes $expectedMessages
        $wizard = $desktop.Windows() | Where-Object { $_.Class -eq 'TWizardForm' } | Select-Object -First 1
        if (-not $wizard) { Start-Sleep -Milliseconds 200; continue }
        $controls = $desktop.Controls($wizard.Handle)
        $signature = Get-Signature $controls
        $next = Get-Button $controls @('&Next', '&Next >', '&Install', '&Finish')
        # A wizard that shows the same thing for two minutes is waiting for something that will not come.
        if ($signature -ne $lastSignature) { $lastSignature = $signature; $lastChange = Get-Date }
        elseif (((Get-Date) - $lastChange).TotalSeconds -gt 120) { Fail 'the wizard stayed on one page for two minutes' }
        if (-not $next) {
            $skip = Get-Button $controls @('&Skip the download')
            if ($SkipDownload -and $skip -and -not $skipped) {
                Save-Page $wizard 'download-to-skip' $controls | Out-Null
                $desktop.Press($skip)
                $skipped = Get-Date
            }
            # Installing, or the page after it: a picture now and then while it lasts.
            if ($progressPictures -lt 14) { Save-Page $wizard 'working' $controls | Out-Null; $progressPictures++ }
            Start-Sleep -Milliseconds 600
            continue
        }
        if ($seen.ContainsKey($signature)) { Start-Sleep -Milliseconds 200; continue }
        $seen[$signature] = $true
        if ($next.Text -eq '&Finish') {
            # The reader is not started: it would be a window of the test's left on this machine.
            $run = $controls | Where-Object { $_.Visible -and $_.Class -eq 'TNewCheckListBox' } | Select-Object -First 1
            Save-Page $wizard 'finished' $controls | Out-Null
            if ($run) { $desktop.ToggleFirst($run); Start-Sleep -Milliseconds 400 }
            Save-Page $wizard 'finished-reader-not-started' ($desktop.Controls($wizard.Handle)) | Out-Null
            $finished = $true
            if ($skipped) { $skipTook = ((Get-Date) - $skipped).TotalSeconds }
        } else {
            $pages += (Save-Page $wizard 'page' $controls)
        }
        $desktop.Press($next)
        Start-Sleep -Milliseconds 500
    }
    if (-not $finished) { Fail 'the installer ended before its last page' }
    Pass "the wizard went through $($pages.Count) pages to the end; pictures in $Pictures"
    if ($SkipDownload) {
        if (-not $skipped) { Fail 'the button to skip the download was never there to press' }
        # Without the button the service would have gone on trying for most of half a minute.
        if ($skipTook -gt 12) { Fail ("the wizard took {0:N0} s to end after the download was skipped" -f $skipTook) }
        Pass ("'Skip the download' ended the download, and the wizard was at its last page {0:N1} s later with no complaint" -f $skipTook)
    }

    $said = Get-Content $transcript -Raw -Encoding UTF8
    foreach ($expected in @('Folder for the voice models', 'Which models should be downloaded now?', $models, 'Voice models to download:',
                            'Finishing the installation')) {
        if ($said -notlike "*$expected*") { Fail "no page of the wizard said '$expected'" }
    }
    Pass 'the pages for the folder of the models, for the models and for the download were shown'
    if ($FailDownload) {
        foreach ($expected in @('The program is installed, but a voice model was not downloaded', 'Open the reader and choose Models')) {
            if ($said -notlike "*$expected*") { Fail "the download could not work, and the installer did not say '$expected'" }
        }
        if ((Get-Content $log -Raw) -notlike '*the download ended in state "failed"*') { Fail "the installer's log does not say that the download failed: $log" }
        Pass 'the download failed, and the installer said so, said where the model is downloaded later, and went on to its last page'
    }

    Start-Sleep -Seconds 1
    $reader = @(Get-OwnProcesses | Where-Object { $_.ProcessName -eq 'utts-reader' })
    if ($reader) { $reader | Stop-Process -Force; Fail 'the reader was started although its box was unticked' }
    if (@(Get-OwnProcesses).Count) { Fail "the installer left running: $((Get-OwnProcesses | ForEach-Object { $_.ProcessName }) -join ', ')" }
    Pass 'nothing was left running'

    $utts = Join-Path $app 'utts.exe'
    if (-not (Test-Path $utts)) { Fail "no utts.exe in $app" }
    $install = Get-Content (Join-Path $app 'install.json') -Raw | ConvertFrom-Json
    if ($install.models_dir -ne $models) { Fail "install.json names '$($install.models_dir)', not '$models'" }
    $listed = (& $utts models) -join "`n"
    $isInstalled = $listed -match "(?m)^$([regex]::Escape($Model))\s+installed"
    & $utts --no-autostart stop --own | Out-Null
    if ($SkipDownload -or $FailDownload) {
        if ($isInstalled -or (Get-ChildItem $models -Recurse -Filter '*.gguf')) { Fail "there was no download, and $Model is installed all the same" }
        Pass "the programs are in '$app', and no model: the reader is where it is downloaded from now on"
    } else {
        if (-not (Get-ChildItem $models -Recurse -Filter '*.gguf')) { Fail "no model was downloaded into $models" }
        if (-not $isInstalled) { Fail "the service does not list $Model as installed:`n$listed" }
        Pass "the programs are in '$app', and $Model in '$models', where the installed service finds it"
    }

    # ---- Removing ------------------------------------------------------------------------------
    $uninstaller = Join-Path $app 'unins000.exe'
    $removal = $desktop.Start("`"$uninstaller`" /LOG=`"$(Join-Path $WorkDir 'uninstall.log')`"")
    $script:started += $removal
    $answers = @{
        'Are you sure you want to completely remove' = 6
        'Delete the voice models'                    = 6
        'Delete your settings'                       = 6
        'was successfully removed'                   = 1
    }
    $deadline = (Get-Date).AddMinutes(4)
    $progressShown = $false
    # The uninstaller goes on in a copy of itself: it is over when its windows and its folder are gone.
    while ((Test-Running $removal) -or (Test-Path $uninstaller) -or @($desktop.Windows() | Where-Object { $_.Class -in '#32770', 'TUninstallProgressForm' }).Count) {
        if ((Get-Date) -gt $deadline) { Fail 'the uninstaller was still there after 4 minutes' }
        Step-MessageBoxes $answers
        $progress = $desktop.Windows() | Where-Object { $_.Class -eq 'TUninstallProgressForm' } | Select-Object -First 1
        if ($progress -and -not $progressShown) { Save-Page $progress 'removing' ($desktop.Controls($progress.Handle)) | Out-Null; $progressShown = $true }
        Start-Sleep -Milliseconds 300
    }
    $said = Get-Content $transcript -Raw -Encoding UTF8
    foreach ($expected in @('Delete the voice models', 'Delete your settings', 'was successfully removed')) {
        if ($said -notlike "*$expected*") { Fail "the uninstaller did not say '$expected'" }
    }
    Pass 'the uninstaller asked about the models and the settings, and said it was done'

    Start-Sleep -Seconds 1
    foreach ($gone in @($app, $models, $data)) {
        if (Test-Path $gone) { Fail "the removal left $gone with: $((Get-ChildItem $gone -Recurse -Force | Select-Object -First 8 | ForEach-Object { $_.Name }) -join ', ')" }
    }
    if (@(Get-OwnProcesses).Count) { Fail 'the uninstaller left a program running' }
    Pass 'the programs, the models and the settings are gone, and nothing is running'

    Write-Host 'installer walk-through passed'
    $exitCode = 0
} catch {
    [Console]::Error.WriteLine("$_")
    # What was on the hidden desktop when it went wrong.
    try {
        foreach ($window in $desktop.Windows()) {
            if ($window.Width -gt 0) { Save-Page $window 'at-failure' ($desktop.Controls($window.Handle)) | Out-Null }
        }
    } catch { }
    [Console]::Error.WriteLine("the pages that were shown are in $transcript")
} finally {
    try { Stop-Leftovers } catch { [Console]::Error.WriteLine("while cleaning up: $_") }
    $desktop.Dispose()
    if ($exitCode -ne 0) { Remove-Installation $app }
}
exit $exitCode
