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
$build = "$PSScriptRoot/../../tools/native/BuildAndPackage.ps1"
$smoke = "$PSScriptRoot/../../tools/native/SmokeNpu.ps1"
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
foreach ($file in @($prepare, $capture, $build, $smoke, "$PSScriptRoot/../../tools/native/ReferenceQuality.psm1", "$PSScriptRoot/../../tools/native/HumanQualification.psm1")) {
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
$savedThread = $env:CODEX_THREAD_ID
try {
    $env:GITHUB_ACTIONS = 'false'
    Rejects { & $prepare -Destination "$Work/fetched" } 'explicit -HumanQualification is required'
    Rejects { & $capture -Executable 'unused' -BaselineSource 'unused' -Evidence "$Work/inference" -RuntimeDirectories @('unused') -OracleRevision ('0' * 40) } 'explicit -HumanQualification is required'
    Rejects { & $smoke -Executable 'unused' -Evidence "$Work/smoke" -InputFile 'unused' } 'explicit -HumanQualification is required'
    Rejects { & $build -Work "$Work/build" -Revision ('0' * 40) } 'explicit -HumanQualification is required'
    # Even an explicit switch cannot enable real-model work in CI. These
    # rejection checks use nonexistent inputs and must fail before any access.
    $env:GITHUB_ACTIONS = 'true'
    Rejects { & $prepare -Destination "$Work/fetched" -HumanQualification } 'forbidden in CI or supervised sessions'
    Rejects { & $capture -Executable 'unused' -BaselineSource 'unused' -Evidence "$Work/inference" -RuntimeDirectories @('unused') -OracleRevision ('0' * 40) -HumanQualification } 'forbidden in CI or supervised sessions'
    Rejects { & $smoke -Executable 'unused' -Evidence "$Work/smoke" -InputFile 'unused' -HumanQualification } 'forbidden in CI or supervised sessions'
    Rejects { & $build -Work "$Work/build" -Revision ('0' * 40) -HumanQualification } 'forbidden in CI or supervised sessions'
    $env:GITHUB_ACTIONS = 'false'
    $env:CODEX_THREAD_ID = 'model-free-guard-test'
    Rejects { & $prepare -Destination "$Work/fetched" -HumanQualification } 'forbidden in CI or supervised sessions'
    Rejects { & $capture -Executable 'unused' -BaselineSource 'unused' -Evidence "$Work/inference" -RuntimeDirectories @('unused') -OracleRevision ('0' * 40) -HumanQualification } 'forbidden in CI or supervised sessions'
    Rejects { & $smoke -Executable 'unused' -Evidence "$Work/smoke" -InputFile 'unused' -HumanQualification } 'forbidden in CI or supervised sessions'
    Rejects { & $build -Work "$Work/build" -Revision ('0' * 40) -HumanQualification } 'forbidden in CI or supervised sessions'
    $env:GITHUB_ACTIONS = 'true'
    & $prepare -Destination "$Work/ci-generated" -GeneratedOnly | Out-Null
    Check (@(Get-ChildItem "$Work/ci-generated" -File).Count -eq 2) 'CI permits only generated fixture mode'
    Check (-not (Test-Path "$Work/fetched") -and -not (Test-Path "$Work/inference") -and -not (Test-Path "$Work/smoke") -and -not (Test-Path "$Work/build")) 'guards fail before side effects'
} finally { $env:GITHUB_ACTIONS = $savedCi; $env:CODEX_THREAD_ID = $savedThread }
foreach ($workflow in Get-ChildItem "$PSScriptRoot/../../.github/workflows" -File) {
    $text = Get-Content -Raw -LiteralPath $workflow.FullName
    Check ($text -notmatch 'CaptureReference\.ps1|SmokeNpu\.ps1|-HumanQualification') "workflow has no real-model qualification entrypoint: $($workflow.Name)"
}
Write-Output "Reference fixtures: $count executed, 0 failed, 0 skipped. No fetched media, models or inference."
