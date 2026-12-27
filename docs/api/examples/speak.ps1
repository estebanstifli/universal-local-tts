# Universal Local TTS from PowerShell (Windows PowerShell 5.1 or PowerShell 7).
#
#   .\speak.ps1 -Text "Hola desde PowerShell" -Voice ef_dora [-Play] [-Unload]
#
# The service must be running (`utts start`).
param(
    [Parameter(Mandatory = $true)][string]$Text,
    [string]$Voice = '',
    [double]$Speed = 1.0,
    [string]$Out = 'speech.wav',
    [string]$BaseUrl = 'http://127.0.0.1:7701',
    [switch]$Play,
    [switch]$Unload
)

$ErrorActionPreference = 'Stop'

$status = Invoke-RestMethod "$BaseUrl/api/status"
Write-Host "service $($status.version), default model $($status.default_model)"

# WAV, which Windows can play without anything else; without response_format the answer is MP3.
$body = @{ input = $Text; speed = $Speed; response_format = 'wav' }
if ($Voice) { $body.voice = $Voice }
# Send the JSON as UTF-8 bytes; Windows PowerShell would otherwise encode a string body as Latin-1.
$json = [System.Text.Encoding]::UTF8.GetBytes(($body | ConvertTo-Json -Compress))

$response = Invoke-WebRequest "$BaseUrl/v1/audio/speech" -Method Post -Body $json `
    -ContentType 'application/json' -OutFile $Out -PassThru -UseBasicParsing
Write-Host "$Out written with voice $($response.Headers['X-UTTS-Voice']), $($response.Headers['X-UTTS-Audio-Ms']) ms of audio"

if ($Play) {
    $player = New-Object System.Media.SoundPlayer (Resolve-Path $Out).Path
    $player.PlaySync()
}

if ($Unload) {
    # Management calls need the API token; the status says where the file is.
    $token = (Get-Content $status.rest.token_file -TotalCount 1).Trim()
    $result = Invoke-RestMethod "$BaseUrl/api/models/unload" -Method Post -Body '{}' `
        -ContentType 'application/json' -Headers @{ Authorization = "Bearer $token" }
    Write-Host "models unloaded: $($result.unloaded)"
}
