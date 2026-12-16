#Requires -Version 7.0
# Schema/comparator fixtures only. No executable/model/media is opened.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Work)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
if (Test-Path -LiteralPath $Work) { throw 'Qualification contract Work must be new.' }
New-Item -ItemType Directory -Path $Work | Out-Null
Import-Module "$PSScriptRoot/../../tools/native/ReferenceQuality.psm1" -Force
$schema = "$PSScriptRoot/../reference/production-qualification-v1.schema.json"
$count = 0
function Check([bool]$Condition, [string]$Name) {
    if (-not $Condition) { throw "Production qualification regression: $Name" }
    $script:count++
}
function Validate($Record) {
    $json = $Record | ConvertTo-Json -Depth 12
    return Test-Json -Json $json -SchemaFile $schema -ErrorAction SilentlyContinue
}
$record = [ordered]@{
    schemaVersion=1; owner='human-after-terminal-review'; reviewedSource=('0'*40); observedAt='2026-12-16T00:00:00Z'
    artifact=@{packageSha256=('0'*64);applicationSha256=('0'*64);companionSha256=('0'*64);gui=$true}
    engine=@{name='whisper.cpp';revision='96ec4d9823e9d0211944172da35f9f29134af990';profile='production'}
    model=@{tier='tiny';selector='ggerganov/whisper.cpp@5359861c739e955e79d9a303bcbc70fb988958b1/ggml-tiny.bin';sha256='be07e048e1e599ad46341c8d2a135645097a538221678b7acdd1b1919c6e1b21';bytes=77691713;format='GGML-F16'}
    platform=@{os='Windows';osVersion='synthetic';architecture='x64';device='CPU';hardware='synthetic';threads=4;memoryMeasurement='synthetic bytes, not measured'}
    fixture=@{id='synthetic-schema-only';sha256=('0'*64);referenceSha256=('0'*64);durationSeconds=11;language='en';provenance='synthetic schema fixture; no real qualification'}
    settings=@{task='transcribe';format='srt';language='en';chunkSeconds=30;silenceDetect=$true}
    run=@{case='cold';cacheBeforeSha256=('0'*64);cacheAfterSha256=('0'*64);offline=$true;acquisitionSeconds=0}
    metrics=@{exit=0;elapsedSeconds=5.5;rtf=0.5;peakResidentBytes=1000;wer=0;cer=0;boundaryErrorSeconds=0;cueCount=1;normalizedWords='synthetic';qualityPassed=$true;failures=@()}
    output=@{sha256=('0'*64);sourcePositionSeconds=11;txtCreationMetadataVerified=$null}
    evidence=@{commands=@('synthetic schema fixture only');stdoutSha256=('0'*64);stderrSha256=('0'*64);referenceRecordSha256=('0'*64)}
}
foreach ($os in @('Windows','Linux','macOS')) {
    $record.platform.os=$os
    Check (Validate $record) "complete synthetic tiny record/$os"
}
$record.model=@{tier='large-v3-turbo';selector='ggerganov/whisper.cpp@5359861c739e955e79d9a303bcbc70fb988958b1/ggml-large-v3-turbo.bin';sha256='1fc70f774d38eb169993ac391eea357ef47c88757ef72ee5943879b7e8e2bc69';bytes=1624555275;format='GGML-F16'}
$record.settings.format='txt'; $record.output.txtCreationMetadataVerified=$true
Check (Validate $record) 'complete synthetic turbo TXT record'
Check ($record.metrics.rtf -eq $record.metrics.elapsedSeconds / $record.fixture.durationSeconds) 'recorded RTF units'
foreach ($field in @('os','device','hardware','threads','memoryMeasurement')) {
    $bad=$record | ConvertTo-Json -Depth 12 | ConvertFrom-Json -AsHashtable
    $bad.platform.Remove($field)
    Check (-not (Validate $bad)) "missing platform/$field fails"
}
foreach ($field in @('selector','sha256','bytes')) {
    $bad=$record | ConvertTo-Json -Depth 12 | ConvertFrom-Json -AsHashtable
    $bad.model.Remove($field)
    Check (-not (Validate $bad)) "missing model/$field fails"
}
$bad=$record | ConvertTo-Json -Depth 12 | ConvertFrom-Json -AsHashtable
$bad.model.sha256='0'*64
Check (-not (Validate $bad)) 'wrong pinned tier digest fails'
$bad.model=$record.model; $bad.settings.task='translate'
Check (-not (Validate $bad)) 'translation record fails'
$record | ConvertTo-Json -Depth 12 | Set-Content -Encoding utf8NoBOM "$Work/synthetic-schema-record.json"
foreach ($reference in @('Bonjour le monde voici une phrase de référence','Guten Tag dies ist ein deutscher Beispielsatz','日本語の文章です')) {
    $clip=[pscustomobject]@{id='synthetic-multilingual';reference=$reference;durationSeconds=3;maxWer=0.15;maxCer=0.10;firstSpeechSeconds=0;lastSpeechSeconds=3;maxBoundaryErrorSeconds=1}
    $srt="1`n00:00:00,000 --> 00:00:03,000`n$reference`n`n"
    $result=Measure-ReferenceQuality $clip $srt
    Check ($result.passed -and $result.wer -eq 0 -and $result.cer -eq 0) 'multilingual injected text'
    Check (-not (Measure-ReferenceQuality $clip '').passed) 'empty speech output fails'
}
Write-Output "Production qualification contract: $count executed, 0 failed, 0 skipped. Synthetic schema/text only; no human qualification or inference."
