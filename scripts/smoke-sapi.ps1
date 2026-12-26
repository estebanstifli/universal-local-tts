# End-to-end test of the SAPI 5 voices on Windows: starts the real utts-service on a private
# endpoint, registers its voices with utts-sapi, makes a 64-bit and a 32-bit Windows PowerShell
# speak with one of them, and removes the registration again.
#
#   .\scripts\smoke-sapi.ps1 -ModelsDir <dir> [-BinDir build\release\bin] [-System]
#
# Without -System the voices are registered for development: private to the user, outside the
# system's voice list, no administrator rights involved. The PowerShell processes open the voice
# by its token id through SAPI's automation objects, the way a script or an Office macro can. That
# shows that the engine DLL of each architecture loads into a foreign process, finds the service
# and speaks; it does not show that applications list the voices.
#
# With -System the voices go into the system's voice list, and the PowerShell processes find them
# there the way applications do, through SAPI's voice enumeration and through .NET's System.Speech,
# which also does the speaking. This changes the machine for all its users until the test removes
# the voices again, so it only runs in a session that already has administrator rights, such as a
# CI machine, and never asks for them.
param(
    [Parameter(Mandatory = $true)][string]$ModelsDir,
    [string]$BinDir = '',
    [switch]$System
)

$ErrorActionPreference = 'Stop'

$repo = Split-Path -Parent $PSScriptRoot
if (-not $BinDir) { $BinDir = Join-Path $repo 'build\release\bin' }
$utts = Join-Path $BinDir 'utts.exe'
$serviceExe = Join-Path $BinDir 'utts-service.exe'
$tool = Join-Path $BinDir 'utts-sapi.exe'
$clsid = '{80B17508-4032-403D-A8EC-6D02729A4E49}'
if ($System) {
    $hive = 'Registry::HKEY_LOCAL_MACHINE'
    $tokenKeys = @("$hive\SOFTWARE\Microsoft\Speech\Voices\Tokens", "$hive\SOFTWARE\WOW6432Node\Microsoft\Speech\Voices\Tokens")
    $scopeArgs = @()
} else {
    $hive = 'Registry::HKEY_CURRENT_USER'
    $tokenKeys = @("$hive\SOFTWARE\UniversalTTS\SAPI\Tokens")
    $scopeArgs = @('--dev')
}
$classKeys = @("$hive\Software\Classes\CLSID\$clsid", "$hive\Software\Classes\WOW6432Node\CLSID\$clsid")

# Everything of this project that the chosen kind of registration puts in the registry.
function Get-Registered {
    $found = @($classKeys | Where-Object { Test-Path -LiteralPath $_ })
    foreach ($key in $tokenKeys) {
        if (Test-Path -LiteralPath $key) {
            $found += @(Get-ChildItem -LiteralPath $key | Where-Object { $_.PSChildName -like 'UniversalTTS-*' } | ForEach-Object { $_.Name })
        }
    }
    return $found
}

foreach ($needed in $serviceExe, $tool, $utts) {
    if (-not (Test-Path $needed)) {
        [Console]::Error.WriteLine("no $(Split-Path -Leaf $needed) in $BinDir; build first")
        exit 2
    }
}
# Windows PowerShell of each architecture, whichever kind of process this script runs in.
$system64 = if ([Environment]::Is64BitProcess) { 'System32' } else { 'Sysnative' }
$hosts = @()
if (Test-Path (Join-Path $BinDir 'utts-sapi64.dll')) {
    $hosts += @{ Bits = 64; Exe = Join-Path $env:windir "$system64\WindowsPowerShell\v1.0\powershell.exe" }
}
if (Test-Path (Join-Path $BinDir 'utts-sapi32.dll')) {
    $hosts += @{ Bits = 32; Exe = Join-Path $env:windir 'SysWOW64\WindowsPowerShell\v1.0\powershell.exe' }
}
if ($hosts.Count -eq 0) {
    [Console]::Error.WriteLine("no engine DLL in $BinDir; build them with scripts\build-sapi.ps1")
    exit 2
}
$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
$elevated = (New-Object Security.Principal.WindowsPrincipal $identity).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if ($System -and -not $elevated) {
    [Console]::Error.WriteLine('-System needs a session that already has administrator rights; the test does not ask for them')
    exit 2
}
if (-not $System -and $elevated) {
    # COM hides classes registered for one user from programs that run as administrator.
    [Console]::Error.WriteLine('this session has administrator rights, where a development registration cannot work; pass -System')
    exit 2
}
if (@(Get-Registered).Count -ne 0) {
    [Console]::Error.WriteLine("voices are already registered; the test would replace and then remove them. Remove them first: utts-sapi unregister $scopeArgs")
    exit 2
}

$work = Join-Path ([IO.Path]::GetTempPath()) ('utts-smoke-sapi-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $work | Out-Null
$endpoint = "utts-smoke-sapi-$PID"
$service = $null
$registered = $false
$previousEndpoint = $env:UTTS_ENDPOINT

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

function Pass([string]$Message) { Write-Host "ok: $Message" }

function Fail([string]$Message) {
    throw "FAILED: $Message"
}

# Seconds, sample rate and peak of a 16-bit PCM WAV file.
function Measure-Wav([string]$Path) {
    $bytes = [IO.File]::ReadAllBytes($Path)
    if ($bytes.Length -lt 44 -or [Text.Encoding]::ASCII.GetString($bytes, 0, 4) -ne 'RIFF') { Fail "$Path is not a WAV file" }
    $channels = [BitConverter]::ToInt16($bytes, 22)
    $rate = [BitConverter]::ToInt32($bytes, 24)
    $bits = [BitConverter]::ToInt16($bytes, 34)
    if ([BitConverter]::ToInt16($bytes, 20) -ne 1 -or $bits -ne 16) { Fail "$Path is not 16-bit PCM" }
    $data = 12
    while ($data + 8 -le $bytes.Length -and [Text.Encoding]::ASCII.GetString($bytes, $data, 4) -ne 'data') {
        $data += 8 + [BitConverter]::ToInt32($bytes, $data + 4)
    }
    if ($data + 8 -gt $bytes.Length) { Fail "$Path has no audio data" }
    $first = $data + 8
    $count = [Math]::Min([BitConverter]::ToInt32($bytes, $data + 4), $bytes.Length - $first)
    $peak = 0
    for ($i = $first; $i + 1 -lt $first + $count; $i += 2) {
        $sample = [Math]::Abs([int][BitConverter]::ToInt16($bytes, $i))
        if ($sample -gt $peak) { $peak = $sample }
    }
    return @{ Seconds = $count / 2 / $channels / $rate; Rate = $rate; Peak = $peak }
}

$exitCode = 1
try {
    $serviceLog = Join-Path $work 'service.log'
    $serviceArgs = @('--endpoint', $endpoint, '--models-dir', $ModelsDir, '--no-rest', '--log-file', $serviceLog)
    $service = Start-Process -FilePath $serviceExe -ArgumentList (Join-Arguments $serviceArgs) -NoNewWindow -PassThru `
        -RedirectStandardOutput (Join-Path $work 'service.out') -RedirectStandardError (Join-Path $work 'service.err')
    $null = $service.Handle

    $up = $false
    for ($i = 0; $i -lt 60 -and -not $up; $i++) {
        if ($service.HasExited) { Fail "the service exited while starting with code $($service.ExitCode)" }
        $up = (Invoke-Tool $utts @('--endpoint', $endpoint, '--no-autostart', 'status') 10).Code -eq 0
        if (-not $up) { Start-Sleep -Milliseconds 500 }
    }
    if (-not $up) { Fail 'the service did not answer within 30 s' }
    Pass "service started on the private endpoint $endpoint"

    $registered = $true  # from here on, whatever was written is removed again
    $register = Invoke-Tool $tool (@('register') + $scopeArgs + @('--endpoint', $endpoint))
    if ($register.Code -ne 0) { Fail "utts-sapi register: $($register.Text)" }
    $tokens = @(Get-ChildItem -LiteralPath $tokenKeys[0] | Where-Object { $_.PSChildName -like 'UniversalTTS-*' })
    if ($tokens.Count -eq 0) { Fail 'utts-sapi register wrote no voice' }
    Pass "utts-sapi registered $($tokens.Count) voice(s) $(if ($System) { 'in the system voice list' } else { 'for development' })"

    # An English voice when there is one, for the English sentence below.
    $token = $tokens | Where-Object { (Get-ItemProperty -LiteralPath (Join-Path $_.PSPath 'Attributes')).Language -eq '409' } | Select-Object -First 1
    if (-not $token) { $token = $tokens[0] }
    $tokenId = $token.Name  # HKEY_...\..., which is how SAPI names a token
    $voiceName = (Get-ItemProperty -LiteralPath (Join-Path $token.PSPath 'Attributes')).Name

    $speakScript = Join-Path $work 'speak.ps1'
    if ($System) {
        Set-Content -Path $speakScript -Encoding ASCII -Value @'
param([string]$Voice, [string]$Text, [string]$Out)
$ErrorActionPreference = 'Stop'
# What an application that lists the voices gets from SAPI...
$listed = 0
foreach ($token in (New-Object -ComObject SAPI.SpVoice).GetVoices()) {
    if ($token.Id -like '*\UniversalTTS-*') { $listed++ }
}
# ...and from .NET's System.Speech, which then speaks.
Add-Type -AssemblyName System.Speech
$synthesizer = New-Object System.Speech.Synthesis.SpeechSynthesizer
$installed = @($synthesizer.GetInstalledVoices() | Where-Object { $_.Enabled -and $_.VoiceInfo.Name -like 'UTTS *' }).Count
$synthesizer.SelectVoice($Voice)
$synthesizer.SetOutputToWaveFile($Out)
$synthesizer.Speak($Text)
$synthesizer.Dispose()
"listed=$listed installed=$installed"
'@
        $voiceArgument = $voiceName
    } else {
        Set-Content -Path $speakScript -Encoding ASCII -Value @'
param([string]$Voice, [string]$Text, [string]$Out)
$ErrorActionPreference = 'Stop'
$token = New-Object -ComObject SAPI.SpObjectToken
$token.SetId($Voice)
$speaker = New-Object -ComObject SAPI.SpVoice
$speaker.Voice = $token
$stream = New-Object -ComObject SAPI.SpFileStream
$stream.Open($Out, 3)  # SSFMCreateForWrite
$speaker.AudioOutputStream = $stream
$null = $speaker.Speak($Text)
$stream.Close()
'@
        $voiceArgument = $tokenId
    }

    # The engine DLL finds the service through this variable, as the tests of the SDK do.
    $env:UTTS_ENDPOINT = $endpoint
    foreach ($h in $hosts) {
        $wav = Join-Path $work "sapi-$($h.Bits).wav"
        $watch = [Diagnostics.Stopwatch]::StartNew()
        $spoken = Invoke-Tool $h.Exe @('-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', $speakScript,
                                       '-Voice', $voiceArgument,
                                       '-Text', 'Hello from the smoke test. This sentence went through a Windows voice.',
                                       '-Out', $wav)
        $elapsed = $watch.ElapsedMilliseconds
        if ($spoken.Code -ne 0) { Fail "the $($h.Bits)-bit PowerShell could not speak with '$voiceName': $($spoken.Text)" }
        if (-not (Test-Path $wav)) { Fail "the $($h.Bits)-bit PowerShell wrote no file: $($spoken.Text)" }
        if ($System) {
            if ($spoken.Text -notmatch 'listed=(\d+) installed=(\d+)') { Fail "unexpected answer from the $($h.Bits)-bit PowerShell: $($spoken.Text)" }
            $listed = [int]$Matches[1]
            $installed = [int]$Matches[2]
            if ($listed -ne $tokens.Count -or $installed -ne $tokens.Count) {
                Fail "a $($h.Bits)-bit application finds $listed voice(s) through SAPI and $installed through System.Speech, not $($tokens.Count)"
            }
            Pass "a $($h.Bits)-bit application finds all $($tokens.Count) voices, through SAPI and through System.Speech"
        }
        $audio = Measure-Wav $wav
        $summary = '{0:N2} s at {1} Hz, peak {2}, in {3} ms' -f $audio.Seconds, $audio.Rate, $audio.Peak, $elapsed
        if ($audio.Seconds -le 2 -or $audio.Seconds -ge 15 -or $audio.Peak -le 1000) {
            Fail "what the $($h.Bits)-bit PowerShell got from '$voiceName' is not speech: $summary"
        }
        $way = if ($System) { 'System.Speech' } else { 'SAPI' }
        Pass "a $($h.Bits)-bit PowerShell spoke with '$voiceName' through ${way}: $summary"
    }

    $unregister = Invoke-Tool $tool (@('unregister') + $scopeArgs)
    if ($unregister.Code -ne 0) { Fail "utts-sapi unregister: $($unregister.Text)" }
    $left = @(Get-Registered)
    if ($left.Count -ne 0) { Fail "utts-sapi unregister left $($left -join ', ')" }
    $registered = $false
    Pass 'utts-sapi removed the registration and left nothing in the registry'

    $stop = Invoke-Tool $utts @('--endpoint', $endpoint, '--no-autostart', 'stop')
    if ($stop.Code -ne 0) { Fail "utts stop: $($stop.Text)" }
    if (-not $service.WaitForExit(20000)) { Fail 'the service was still running 20 s after utts stop' }
    Pass 'the service stops cleanly'

    Write-Host 'SAPI smoke test passed'
    $exitCode = 0
} catch {
    [Console]::Error.WriteLine("$_")
    $log = Join-Path $work 'service.log'
    if (Test-Path $log) {
        [Console]::Error.WriteLine('--- last lines of the service log')
        Get-Content $log -Tail 30 | ForEach-Object { [Console]::Error.WriteLine($_) }
    }
} finally {
    $env:UTTS_ENDPOINT = $previousEndpoint
    if ($registered) { $null = Invoke-Tool $tool (@('unregister') + $scopeArgs) 30 }
    if ($service -and -not $service.HasExited) {
        Stop-Process -Id $service.Id -Force
        $service.WaitForExit(5000) | Out-Null
    }
    Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
}
exit $exitCode
