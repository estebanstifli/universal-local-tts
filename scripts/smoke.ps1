# End-to-end smoke test on Windows: starts the real utts-service, speaks through the command line
# and through the REST API, checks the access rules and the single-instance rule, changes a
# setting and starts the service again to see it kept, and stops the service. It needs a built
# tree and an installed model. The service reads and writes a configuration file of the test's
# own, never the user's. Works in Windows PowerShell 5.1 and in PowerShell 7.
#
#   .\scripts\smoke.ps1 -ModelsDir <dir> [-BinDir build\release\bin] [-Port 7701] [-Endpoint <name>]
#
# Without -Endpoint the service takes the per-user endpoint, as an installed one would, so the
# test refuses to run while another service of this user is already there.
param(
    [Parameter(Mandatory = $true)][string]$ModelsDir,
    [string]$BinDir = '',
    [int]$Port = 7701,
    [string]$Endpoint = ''
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'

$repo = Split-Path -Parent $PSScriptRoot
if (-not $BinDir) { $BinDir = Join-Path $repo 'build\release\bin' }
$utts = Join-Path $BinDir 'utts.exe'
$serviceExe = Join-Path $BinDir 'utts-service.exe'
if (-not (Test-Path $serviceExe)) {
    [Console]::Error.WriteLine("no utts-service.exe in $BinDir; build first")
    exit 2
}

$work = Join-Path ([IO.Path]::GetTempPath()) ('utts-smoke-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $work | Out-Null
# What the service keeps for the user (the token of the REST API, for one) goes to a folder of
# this test, not to the folder of whoever uses the program on this machine.
$env:UTTS_DATA_DIR = Join-Path $work 'data'
New-Item -ItemType Directory $env:UTTS_DATA_DIR | Out-Null
$url = "http://127.0.0.1:$Port"
$endpointArgs = @()
if ($Endpoint) { $endpointArgs = @('--endpoint', $Endpoint) }
$service = $null

# Start-Process joins its arguments with spaces and nothing else, so the ones that hold a space
# are quoted here.
function Join-Arguments([string[]]$Arguments) {
    ($Arguments | ForEach-Object { if ($_ -match '\s') { '"' + $_ + '"' } else { $_ } }) -join ' '
}

# Runs a program to its end, for at most the given time. Returns its exit code (124 if it had to
# be stopped) and what it printed.
function Invoke-Tool([string]$Exe, [string[]]$Arguments, [int]$TimeoutSeconds = 120) {
    $out = Join-Path $work 'tool.out'
    $err = Join-Path $work 'tool.err'
    $process = Start-Process -FilePath $Exe -ArgumentList (Join-Arguments $Arguments) -NoNewWindow -PassThru `
        -RedirectStandardOutput $out -RedirectStandardError $err
    $null = $process.Handle  # keeps the exit code readable after the process ends
    $code = 124
    if ($process.WaitForExit($TimeoutSeconds * 1000)) { $code = $process.ExitCode } else { Stop-Process -Id $process.Id -Force }
    $text = ((Get-Content $out -Raw), (Get-Content $err -Raw) | Where-Object { $_ }) -join ''
    return @{ Code = $code; Text = "$text".Trim() }
}

function Invoke-Cli([string[]]$Arguments) {
    Invoke-Tool $utts ($endpointArgs + @('--no-autostart') + $Arguments)
}

# The HTTP status of a request, whether it succeeded or not.
function Get-Status([hashtable]$Request) {
    try {
        return [int](Invoke-WebRequest -UseBasicParsing -TimeoutSec 60 @Request).StatusCode
    } catch {
        if ($_.Exception.Response) { return [int]$_.Exception.Response.StatusCode }
        return 0
    }
}

function Pass([string]$Message) { Write-Host "ok: $Message" }

function Fail([string]$Message) {
    throw "FAILED: $Message"
}

# Starts the service and waits until it answers.
function Start-TestService {
    $serviceArgs = $endpointArgs + @('--config', $configFile, '--models-dir', $ModelsDir, '--port', "$Port", '--log-file', $serviceLog)
    $started = Start-Process -FilePath $serviceExe -ArgumentList (Join-Arguments $serviceArgs) -NoNewWindow -PassThru `
        -RedirectStandardOutput (Join-Path $work 'service.out') -RedirectStandardError (Join-Path $work 'service.err')
    $null = $started.Handle
    $script:service = $started
    $up = $false
    for ($i = 0; $i -lt 60 -and -not $up; $i++) {
        if ($started.HasExited) { Fail "the service exited while starting with code $($started.ExitCode)" }
        $up = (Get-Status @{ Uri = "$url/health" }) -eq 200
        if (-not $up) { Start-Sleep -Milliseconds 500 }
    }
    if (-not $up) { Fail "the service did not answer on $url within 30 s" }
}

function Stop-TestService {
    $stop = Invoke-Cli @('stop')
    if ($stop.Code -ne 0) { Fail "utts stop: $($stop.Text)" }
    if (-not $script:service.WaitForExit(20000)) { Fail 'the service was still running 20 s after utts stop' }
    if ($script:service.ExitCode -ne 0) { Fail "the service exited with $($script:service.ExitCode) after utts stop" }
}

$serviceLog = Join-Path $work 'service.log'
$configFile = Join-Path $work 'config.json'

if ((Invoke-Cli @('status')).Code -eq 0) {
    [Console]::Error.WriteLine('a service is already running on this endpoint; stop it or pass -Endpoint')
    Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
    exit 2
}

$exitCode = 1
try {
    [IO.File]::WriteAllText($configFile, '{}')
    Start-TestService
    Pass "service started and answers on $url"

    $status = Invoke-Cli @('status')
    if ($status.Code -ne 0) { Fail "utts status: $($status.Text)" }
    Pass 'utts reaches the service over the local endpoint'

    $wav = Join-Path $work 'cli.wav'
    $speak = Invoke-Cli @('speak', 'Hello from the smoke test. This sentence went through the command line.',
                          '--no-play', '-o', $wav, '--stats')
    if ($speak.Code -ne 0) { Fail "utts speak: $($speak.Text)" }
    $bytes = [IO.File]::ReadAllBytes($wav)
    if ([Text.Encoding]::ASCII.GetString($bytes, 0, 4) -ne 'RIFF') { Fail 'utts speak did not write a WAV file' }
    $channels = [BitConverter]::ToInt16($bytes, 22)
    $rate = [BitConverter]::ToInt32($bytes, 24)
    $data = 12
    while ($data + 8 -le $bytes.Length -and [Text.Encoding]::ASCII.GetString($bytes, $data, 4) -ne 'data') {
        $data += 8 + [BitConverter]::ToInt32($bytes, $data + 4)
    }
    if ($data + 8 -gt $bytes.Length) { Fail 'the WAV file has no audio data' }
    $first = $data + 8
    $count = [Math]::Min([BitConverter]::ToInt32($bytes, $data + 4), $bytes.Length - $first)
    $peak = 0
    for ($i = $first; $i + 1 -lt $first + $count; $i += 2) {
        $sample = [Math]::Abs([int][BitConverter]::ToInt16($bytes, $i))
        if ($sample -gt $peak) { $peak = $sample }
    }
    $seconds = $count / 2 / $channels / $rate
    $summary = '{0:N2} s at {1} Hz, peak {2}' -f $seconds, $rate, $peak
    if ($seconds -le 2 -or $seconds -ge 15 -or $peak -le 1000) { Fail "the WAV from utts speak is not speech: $summary" }
    Pass "utts speak wrote speech: $summary"

    $pcm = Join-Path $work 'rest.pcm'
    $speech = @{ Uri = "$url/v1/audio/speech"; Method = 'Post'; ContentType = 'application/json' }
    $code = Get-Status ($speech + @{ Body = '{"input":"Hello from the REST API.","response_format":"pcm"}'; OutFile = $pcm; PassThru = $true })
    $size = 0
    if (Test-Path $pcm) { $size = (Get-Item $pcm).Length }
    if ($code -ne 200 -or $size -le 20000) { Fail "REST synthesis answered $code with $size bytes" }
    Pass "REST synthesis answered 200 with $size bytes of PCM"

    $code = Get-Status ($speech + @{ Body = '{"input":"x"}'; Headers = @{ Origin = 'https://evil.example' } })
    if ($code -ne 403) { Fail "a request from a foreign web origin answered $code, not 403" }
    Pass 'a request from a foreign web origin is refused (403)'

    # With a JSON body: the service checks the content type before the token, and PowerShell
    # labels a POST without a body as a form.
    $code = Get-Status @{ Uri = "$url/api/shutdown"; Method = 'Post'; ContentType = 'application/json'; Body = '{}' }
    if ($code -ne 401) { Fail "a shutdown without the token answered $code, not 401" }
    Pass 'a management call without the token is refused (401)'

    $second = Invoke-Tool $serviceExe ($endpointArgs + @('--config', $configFile, '--models-dir', $ModelsDir, '--port', "$($Port + 1)")) 15
    if ($second.Code -ne 3) { Fail "a second instance exited with $($second.Code), not 3: $($second.Text)" }
    Pass 'a second instance refuses to start (exit code 3)'

    # What an installer relies on: with --own, a copy of the program acts on the service that
    # was started from its own folder and on no other.
    $own = Invoke-Cli @('--own', 'status')
    if ($own.Code -ne 0) { Fail "utts --own status, from the folder of the service: $($own.Text)" }
    $otherCopy = Join-Path $work 'other'
    New-Item -ItemType Directory $otherCopy | Out-Null
    Copy-Item $utts $otherCopy
    $other = Invoke-Tool (Join-Path $otherCopy 'utts.exe') ($endpointArgs + @('--no-autostart', '--own', 'status'))
    if ($other.Code -ne 3) { Fail "utts --own from another folder ended with $($other.Code), not 3: $($other.Text)" }
    if ((Invoke-Cli @('status')).Code -ne 0) { Fail 'the service was gone after a copy in another folder asked with --own' }
    Pass 'utts --own reaches the service of its own folder, and a copy in another folder leaves it alone (exit code 3)'

    $unload = Invoke-Cli @('unload')
    if ($unload.Code -ne 0) { Fail "utts unload: $($unload.Text)" }
    Pass 'the model unloads on request'

    $config = Invoke-Cli @('config', 'threads', '3', 'idle-unload-seconds=120')
    if ($config.Code -ne 0) { Fail "utts config: $($config.Text)" }
    if ($config.Text -notmatch '(?m)^threads +3\s*$') { Fail "utts config did not set the threads: $($config.Text)" }
    if ((Invoke-Cli @('config', 'rest_port', '80')).Code -eq 0) { Fail 'utts config changed a setting that needs a restart' }
    $load = Invoke-Cli @('load')
    if ($load.Code -ne 0) { Fail "utts load after the change: $($load.Text)" }
    $devices = Invoke-Cli @('devices', '--json')
    if ($devices.Code -ne 0) { Fail "utts devices: $($devices.Text)" }
    $inUse = @((ConvertFrom-Json $devices.Text).in_use)
    if ($inUse.Count -ne 1 -or $inUse[0].threads -ne 3) { Fail "the model was not loaded with 3 threads: $($devices.Text)" }
    Pass 'settings change while the service runs, and the next model is loaded with them'

    Stop-TestService
    Pass 'the service stops cleanly'

    Start-TestService
    $config = Invoke-Cli @('config', '--json')
    if ($config.Code -ne 0) { Fail "utts config: $($config.Text)" }
    $kept = ConvertFrom-Json $config.Text
    if ($kept.threads -ne 3 -or $kept.idle_unload_seconds -ne 120) { Fail "the changed settings were not there after a restart: $($config.Text)" }
    Stop-TestService
    Pass 'a service started again has the changed settings'

    Write-Host 'smoke test passed'
    $exitCode = 0
} catch {
    [Console]::Error.WriteLine("$_")
    $log = Join-Path $work 'service.log'
    if (Test-Path $log) {
        [Console]::Error.WriteLine('--- last lines of the service log')
        Get-Content $log -Tail 30 | ForEach-Object { [Console]::Error.WriteLine($_) }
    }
} finally {
    if ($service -and -not $service.HasExited) {
        Stop-Process -Id $service.Id -Force
        $service.WaitForExit(5000) | Out-Null
    }
    Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
}
exit $exitCode
