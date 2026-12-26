<#
.SYNOPSIS
    Checks the capture of selected text against real applications: Notepad, the classic console
    and Microsoft Edge.

.DESCRIPTION
    A check to run by hand, on a desktop nobody is typing on: it opens each application in a
    window of its own, makes a selection in it without the mouse, and asks the capture code of
    utts-reader (through utts_desktop_tests --probe-selection) what it sees, first through
    accessibility and then through the copy keystroke. The keystroke is only sent while the
    window in front belongs to the application under test. Every application is closed again,
    and Edge runs on a profile of its own, in a temporary folder.

    The result is a table; nothing is read aloud and no service is started.

.EXAMPLE
    .\scripts\check-selection.ps1
    .\scripts\check-selection.ps1 -Target edge
#>
param(
    [string]$BinDir = '',
    [ValidateSet('all', 'notepad', 'console', 'edge')][string]$Target = 'all'
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
if (-not $BinDir) { $BinDir = Join-Path $repo 'build\release\bin' }
$probe = Join-Path $BinDir 'utts_desktop_tests.exe'
if (-not (Test-Path $probe)) { throw "utts_desktop_tests.exe is not in $BinDir (build with scripts\build.ps1 -Desktop)." }

$work = Join-Path ([IO.Path]::GetTempPath()) "utts-check-selection-$PID"
New-Item -ItemType Directory -Force $work | Out-Null
$sentence = 'The quick brown fox was selected for the capture check.'
$results = @()

function Invoke-Probe([string]$Application, [string]$Way, [string[]]$Options, [string]$Expect) {
    $output = & $probe --probe-selection @Options 2>&1 | ForEach-Object { "$_" }
    $code = $LASTEXITCODE
    $value = @{}
    foreach ($line in $output) {
        if ($line -match '^([a-z -]+): (.*)$') { $value[$Matches[1]] = $Matches[2] }
    }
    $verdict = if ($code -eq 3) { 'not checked: the window did not come to the front' }
               elseif ($Expect -eq 'text' -and "$($value['text'])".Contains($sentence)) { 'ok' }
               elseif ($Expect -eq 'nothing' -and $value['method'] -eq 'none') { 'ok' }
               else { 'FAILED' }
    $script:results += [pscustomobject]@{
        Application = $Application; Asked = $Way; Method = $value['method']; Note = $value['note']
        Ms = $value['milliseconds']; ClipboardChanges = $value['clipboard changes']; Result = $verdict
    }
}

try {
    if ($Target -in 'all', 'notepad') {
        $file = Join-Path $work 'check.txt'
        Set-Content -Path $file -Value $sentence -Encoding ASCII -NoNewline
        $app = Start-Process notepad.exe -ArgumentList "`"$file`"" -PassThru
        try {
            Start-Sleep -Seconds 2
            $common = @('--expect-process', 'notepad.exe', '--select-all')
            Invoke-Probe 'Notepad' 'accessibility only' ($common + '--no-copy') 'text'
            Invoke-Probe 'Notepad' 'copy keystroke only' ($common + '--no-accessibility') 'text'
        } finally { Stop-Process -Id $app.Id -Force -ErrorAction SilentlyContinue }
    }

    if ($Target -in 'all', 'console') {
        $app = Start-Process cmd.exe -ArgumentList '/k', "echo $sentence" -PassThru
        try {
            Start-Sleep -Seconds 2
            $common = @('--expect-process', 'cmd.exe,conhost.exe,WindowsTerminal.exe,OpenConsole.exe', '--select-all')
            Invoke-Probe 'Console' 'accessibility only' ($common + '--no-copy') 'text'
            # A terminal never gets the keystroke: in one, it could interrupt the running program.
            Invoke-Probe 'Console' 'copy keystroke only' ($common + '--no-accessibility') 'nothing'
        } finally { Stop-Process -Id $app.Id -Force -ErrorAction SilentlyContinue }
    }

    if ($Target -in 'all', 'edge') {
        $edge = @("${env:ProgramFiles(x86)}\Microsoft\Edge\Application\msedge.exe", "$env:ProgramFiles\Microsoft\Edge\Application\msedge.exe") |
            Where-Object { Test-Path $_ } | Select-Object -First 1
        if (-not $edge) {
            $results += [pscustomobject]@{ Application = 'Edge'; Asked = ''; Method = ''; Note = ''; Ms = ''; ClipboardChanges = ''; Result = 'not checked: Edge is not installed' }
        } else {
            # A page that selects its own paragraph: no keys and no mouse are needed.
            $page = Join-Path $work 'check.html'
            Set-Content -Path $page -Encoding ASCII -Value @"
<!doctype html><meta charset="utf-8"><title>Universal TTS selection check</title>
<p>Not selected.</p><p id="wanted">$sentence</p><p>Not selected either.</p>
<script>
function pick() { getSelection().selectAllChildren(document.getElementById('wanted')); }
addEventListener('load', pick); addEventListener('focus', pick); setInterval(pick, 500);
</script>
"@
            $profile = Join-Path $work 'edge-profile'
            $url = 'file:///' + ($page -replace '\\', '/')
            $app = Start-Process $edge -PassThru -ArgumentList "--user-data-dir=`"$profile`"", '--no-first-run',
                '--no-default-browser-check', '--disable-sync', '--new-window', "`"$url`""
            try {
                Start-Sleep -Seconds 6
                $common = @('--expect-process', 'msedge.exe')
                Invoke-Probe 'Edge' 'accessibility only' ($common + '--no-copy') 'text'
                Invoke-Probe 'Edge' 'copy keystroke only' ($common + '--no-accessibility') 'text'
            } finally {
                Stop-Process -Id $app.Id -Force -ErrorAction SilentlyContinue
                Start-Sleep -Seconds 2
            }
        }
    }
} finally {
    Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
}

$results | Format-Table -AutoSize -Wrap | Out-String -Width 200 | Write-Host
if ($results | Where-Object { $_.Result -eq 'FAILED' }) { exit 1 }
