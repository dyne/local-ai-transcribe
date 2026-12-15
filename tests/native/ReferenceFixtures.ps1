#Requires -Version 7.0
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Work)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$Work = [IO.Path]::GetFullPath($Work)
if (Test-Path -LiteralPath $Work) { throw 'Test Work must be new.' }
New-Item -ItemType Directory -Path $Work | Out-Null
$prepare = "$PSScriptRoot/../../tools/native/PrepareReferenceCorpus.ps1"
$capture = "$PSScriptRoot/../../tools/native/CaptureReference.ps1"
$manifest = "$PSScriptRoot/../reference/corpus-v1.json"
$count = 0
function Check([bool]$Condition, [string]$Name) {
    if (-not $Condition) { throw "Reference fixture regression: $Name" }
    $script:count++
}
function Rejects([scriptblock]$Action, [string]$Expected) {
    $message = ''
    try { & $Action | Out-Null } catch { $message = $_.Exception.Message }
    Check ($message.Contains($Expected)) "reject $Expected (got $message)"
}
foreach ($file in @($prepare, $capture, "$PSScriptRoot/../../tools/native/ReferenceQuality.psm1")) {
    $tokens = $null; $errors = $null
    [Management.Automation.Language.Parser]::ParseFile($file, [ref]$tokens, [ref]$errors) | Out-Null
    Check ($errors.Count -eq 0) "PowerShell parses $file"
}
& $prepare -Destination "$Work/generated" -GeneratedOnly | Out-Null
$files = @(Get-ChildItem "$Work/generated" -File)
Check ($files.Count -eq 2) 'exactly two generated fixtures'
$corpus = Get-Content -Raw -LiteralPath $manifest | ConvertFrom-Json
foreach ($clip in $corpus.clips | Where-Object kind -In silence,noise) {
    $path = Join-Path "$Work/generated" $clip.file
    Check ((Get-FileHash -LiteralPath $path).Hash.ToLowerInvariant() -eq $clip.sha256) "canonical $($clip.id) hash"
}
Rejects { & $prepare -Destination "$Work/generated" -GeneratedOnly } 'Destination must be new'
$corpus.clips[2].sha256 = '0' * 64
$badManifest = "$Work/bad-hash.json"
$corpus | ConvertTo-Json -Depth 10 | Set-Content -Encoding utf8NoBOM $badManifest
Rejects { & $prepare -Destination "$Work/bad" -Manifest $badManifest -GeneratedOnly } 'Fixture integrity mismatch'
$corpus.schemaVersion = 2
$corpus | ConvertTo-Json -Depth 10 | Set-Content -Encoding utf8NoBOM "$Work/bad-version.json"
Rejects { & $prepare -Destination "$Work/bad-version" -Manifest "$Work/bad-version.json" -GeneratedOnly } 'Unsupported corpus version'
$savedCi = $env:GITHUB_ACTIONS
try {
    $env:GITHUB_ACTIONS = 'false'
    Rejects { & $prepare -Destination "$Work/fetched" } 'Fetched speech fixtures are CI-only'
    Rejects { & $capture -Executable 'unused' -BaselineSource 'unused' -Evidence "$Work/inference" -RuntimeDirectories @('unused') -OracleRevision ('0' * 40) } 'Reference inference is Windows CI-only'
    Check (-not (Test-Path "$Work/fetched") -and -not (Test-Path "$Work/inference")) 'guards fail before side effects'
} finally { $env:GITHUB_ACTIONS = $savedCi }
Write-Output "Reference fixtures: $count executed, 0 failed, 0 skipped. No fetched media, models or inference."
