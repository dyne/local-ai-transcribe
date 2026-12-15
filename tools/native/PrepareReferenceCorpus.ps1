#Requires -Version 7.0
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Destination,
    [string]$Manifest = (Join-Path $PSScriptRoot '../../tests/reference/corpus-v1.json'),
    [switch]$GeneratedOnly,
    [switch]$HumanQualification
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$corpus = Get-Content -Raw -LiteralPath $Manifest | ConvertFrom-Json
if ($corpus.schemaVersion -ne 1) { throw 'Unsupported corpus version.' }
# This script never fetches weights or invokes a transcriber. Supervised checks
# generate silence/noise only; fetched speech belongs to the human handoff.
if (-not $GeneratedOnly) {
    Import-Module "$PSScriptRoot/HumanQualification.psm1" -Force
    Assert-HumanQualification -Confirmed:$HumanQualification
}
$Destination = [IO.Path]::GetFullPath($Destination)
if (Test-Path -LiteralPath $Destination) { throw 'Destination must be new; existing fixtures are never replaced.' }
New-Item -ItemType Directory -Path $Destination | Out-Null
foreach ($clip in $corpus.clips) {
    $generated = $clip.PSObject.Properties.Name -contains 'generator'
    if ($GeneratedOnly -and -not $generated) { continue }
    $path = Join-Path $Destination $clip.file
    if ($generated) {
        $stream = [IO.File]::Create($path)
        $writer = [IO.BinaryWriter]::new($stream)
        try {
            # Canonical 44-byte little-endian PCM WAV header; 3s mono 16kHz s16.
            $writer.Write([Text.Encoding]::ASCII.GetBytes('RIFF'))
            $writer.Write([int]96036)
            $writer.Write([Text.Encoding]::ASCII.GetBytes('WAVEfmt '))
            $writer.Write([int]16); $writer.Write([int16]1); $writer.Write([int16]1)
            $writer.Write([int]16000); $writer.Write([int]32000)
            $writer.Write([int16]2); $writer.Write([int16]16)
            $writer.Write([Text.Encoding]::ASCII.GetBytes('data')); $writer.Write([int]96000)
            [uint64]$state = 1
            for ($i = 0; $i -lt 48000; ++$i) {
                [int16]$sample = 0
                if ($clip.generator -eq 'pcm-v1-noise') {
                    $state = (1664525 * $state + 1013904223) -band 0xffffffffL
                    $sample = [int16](([int]($state -shr 24) - 128) * 32)
                } elseif ($clip.generator -ne 'pcm-v1-silence') { throw 'Unknown generator.' }
                $writer.Write($sample)
            }
        } finally { $writer.Dispose(); $stream.Dispose() }
    } else {
        if ($clip.url -notlike "https://raw.githubusercontent.com/ggml-org/whisper.cpp/$($corpus.assetRevision)/samples/*") { throw 'Unapproved fixture source.' }
        Invoke-WebRequest -Uri $clip.url -OutFile $path -TimeoutSec 120
    }
    $hash = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($hash -ne $clip.sha256 -or (Get-Item -LiteralPath $path).Length -ne $clip.bytes) { throw "Fixture integrity mismatch: $($clip.id), actual sha256=$hash" }
    Write-Output "$($clip.id) sha256=$hash"
}
