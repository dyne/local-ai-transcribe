#Requires -Version 7.0
<# Human-owned Windows original-engine qualification, only after terminal review.
   Never invoke from an assistant, supervised test, or automatic workflow. #>
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Executable,
    [Parameter(Mandatory)][string]$BaselineSource,
    [Parameter(Mandatory)][string]$Evidence,
    [Parameter(Mandatory)][string[]]$RuntimeDirectories,
    [Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{40}$')][string]$OracleRevision,
    [switch]$HumanQualification
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
Import-Module "$PSScriptRoot/HumanQualification.psm1" -Force
Assert-HumanQualification -Confirmed:$HumanQualification
if (-not $IsWindows) { throw 'Human reference qualification requires Windows.' }
$oracleSource = (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path
$actualOracle = & git -C $oracleSource rev-parse HEAD
if ($LASTEXITCODE -ne 0 -or $actualOracle -ne $OracleRevision) { throw 'Human qualification must use the exact reviewed oracle revision.' }
$oracleDirty = & git -C $oracleSource status --porcelain
if ($LASTEXITCODE -ne 0 -or $oracleDirty) { throw 'The reviewed oracle checkout must be clean.' }
$manifestPath = Join-Path $PSScriptRoot '../../tests/reference/corpus-v1.json'
$corpus = Get-Content -Raw -LiteralPath $manifestPath | ConvertFrom-Json
Import-Module "$PSScriptRoot/ReferenceQuality.psm1" -Force
$sourceRevision = & git -C $BaselineSource rev-parse HEAD
if ($LASTEXITCODE -ne 0 -or $sourceRevision -ne $corpus.baselineSource) { throw 'Reference source revision mismatch.' }
$dirty = & git -C $BaselineSource status --porcelain
if ($LASTEXITCODE -ne 0 -or $dirty) { throw 'Reference checkout must be clean.' }
$Executable = (Resolve-Path -LiteralPath $Executable).Path
$Evidence = [IO.Path]::GetFullPath($Evidence)
if (Test-Path -LiteralPath $Evidence) { throw 'Evidence directory must be new.' }
New-Item -ItemType Directory -Path $Evidence | Out-Null
$report = [ordered]@{
    schemaVersion = 1; status = 'failed'; failure = $null
    observedAt = [DateTime]::UtcNow.ToString('o'); completedAt = $null
    baselineSource = $sourceRevision; oracleRevision = $OracleRevision
    owner = 'human after terminal review'; runId = $null; runAttempt = $null
    runner = [Environment]::MachineName; os = [Environment]::OSVersion.VersionString
    cpu = @(Get-CimInstance Win32_Processor | Select-Object Name, NumberOfCores, NumberOfLogicalProcessors)
    executableSHA256 = (Get-FileHash -LiteralPath $Executable).Hash.ToLowerInvariant()
    manifestSHA256 = (Get-FileHash -LiteralPath $manifestPath).Hash.ToLowerInvariant()
    model = $corpus.model; settings = $corpus.settings
    modelFiles = @(); acquisitionSeconds = $null; deviceEnumeration = $null
    checks = [Collections.Generic.List[object]]::new()
    hardwareCoverage = 'Human Windows CPU reference only; GPU/NPU and real-window screenshots remain unverified.'
    cacheMeaning = 'Cold means empty application cache, not flushed OS cache. Warm reuses it; a hit is not inferred.'
}
$saved = @{}
foreach ($key in @('PATH', 'LOCALAPPDATA', 'HF_TOKEN', 'HF_HUB_CACHE', 'HTTP_PROXY', 'HTTPS_PROXY', 'ALL_PROXY')) {
    $saved[$key] = [Environment]::GetEnvironmentVariable($key)
}
function Invoke-Observed([string]$Name, [string[]]$Arguments) {
    $process = [Diagnostics.Process]::new()
    $process.StartInfo.FileName = $Executable
    $process.StartInfo.WorkingDirectory = $Evidence
    $process.StartInfo.UseShellExecute = $false
    $process.StartInfo.CreateNoWindow = $true
    $process.StartInfo.RedirectStandardInput = $true
    $process.StartInfo.RedirectStandardOutput = $true
    $process.StartInfo.RedirectStandardError = $true
    foreach ($argument in $Arguments) { $process.StartInfo.ArgumentList.Add($argument) }
    $outPath = Join-Path $Evidence "$Name.stdout"
    $errPath = Join-Path $Evidence "$Name.stderr"
    $outStream = [IO.File]::Create($outPath)
    $errStream = [IO.File]::Create($errPath)
    $watch = [Diagnostics.Stopwatch]::StartNew()
    $record = [ordered]@{name = $Name; executable = $Executable; arguments = $Arguments; startedAt = [DateTime]::UtcNow.ToString('o'); exitCode = $null; seconds = $null; peakWorkingSetMiB = $null; memorySamples = 0; stdout = $outPath; stderr = $errPath}
    $started = $false
    $outCopy = $null; $errCopy = $null
    [long]$peak = 0
    try {
        $started = $process.Start()
        if (-not $started) { throw 'Failed to launch reference executable.' }
        $process.StandardInput.Close()
        $outCopy = $process.StandardOutput.BaseStream.CopyToAsync($outStream)
        $errCopy = $process.StandardError.BaseStream.CopyToAsync($errStream)
        while (-not $process.WaitForExit(50)) {
            if ($watch.Elapsed.TotalSeconds -gt 360) { throw 'Reference subprocess timeout (360 seconds).' }
            $process.Refresh()
            try { $peak = [Math]::Max($peak, $process.PeakWorkingSet64); $record.memorySamples++ } catch [InvalidOperationException] { }
        }
        $outCopy.GetAwaiter().GetResult() | Out-Null
        $errCopy.GetAwaiter().GetResult() | Out-Null
        $record.exitCode = $process.ExitCode
    } finally {
        if ($started -and -not $process.HasExited) { $process.Kill($true); $process.WaitForExit() }
        if ($null -ne $outCopy) { $outCopy.GetAwaiter().GetResult() | Out-Null }
        if ($null -ne $errCopy) { $errCopy.GetAwaiter().GetResult() | Out-Null }
        $outStream.Dispose(); $errStream.Dispose(); $process.Dispose(); $watch.Stop()
        $record.seconds = $watch.Elapsed.TotalSeconds
        if ($peak -gt 0) { $record.peakWorkingSetMiB = $peak / 1MB }
        $record.completedAt = [DateTime]::UtcNow.ToString('o')
        $record | ConvertTo-Json -Depth 8 | Set-Content -Encoding utf8NoBOM "$Evidence/$Name.process.json"
    }
    return [pscustomobject]$record
}
try {
    & "$PSScriptRoot/PrepareReferenceCorpus.ps1" -Destination "$Evidence/corpus" -HumanQualification
    $acquisition = [Diagnostics.Stopwatch]::StartNew()
    # Fetch only the immutable snapshot's declared files. Hash every downloaded
    # blob against its Git/LFS identity, then retain SHA256 in the report.
    $repo = $corpus.model.repository
    $revision = $corpus.model.revision
    $metadata = Invoke-RestMethod "https://huggingface.co/api/models/$repo/revision/${revision}?blobs=true" -TimeoutSec 120
    if ($metadata.sha -ne $revision) { throw 'Model metadata is not the pinned snapshot.' }
    $modelPath = Join-Path $Evidence 'model'
    New-Item -ItemType Directory -Path $modelPath | Out-Null
    foreach ($file in $metadata.siblings) {
        $name = $file.rfilename
        if ($name -eq '.gitattributes' -or $name -eq 'README.md') { continue }
        if ($name -notmatch '^[A-Za-z0-9_.-]+$') { throw 'Unexpected model filename.' }
        $path = Join-Path $modelPath $name
        try { Invoke-WebRequest "https://huggingface.co/$repo/resolve/$revision/$name" -OutFile $path -TimeoutSec 180 }
        catch { throw "Pinned model acquisition failed: $name" }
        $bytes = [IO.File]::ReadAllBytes($path)
        $sha256 = [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($bytes)).ToLowerInvariant()
        if ($bytes.Length -ne $file.size) { throw "Model length mismatch: $name" }
        if ($file.PSObject.Properties.Name -contains 'lfs') {
            if ($sha256 -ne $file.lfs.sha256) { throw "Model LFS hash mismatch: $name" }
        } else {
            $header = [Text.Encoding]::ASCII.GetBytes("blob $($bytes.Length)`0")
            $blob = [byte[]]::new($header.Length + $bytes.Length)
            $header.CopyTo($blob, 0); $bytes.CopyTo($blob, $header.Length)
            $gitHash = [Convert]::ToHexString([Security.Cryptography.SHA1]::HashData($blob)).ToLowerInvariant()
            if ($gitHash -ne $file.blobId) { throw "Model Git hash mismatch: $name" }
        }
        $report.modelFiles += @{file = $name; bytes = $bytes.Length; sha256 = $sha256; gitBlob = $file.blobId}
    }
    $acquisition.Stop(); $report.acquisitionSeconds = $acquisition.Elapsed.TotalSeconds
    # No inherited credentials/proxies/caches participate in offline runs.
    foreach ($key in @('HF_TOKEN', 'HTTP_PROXY', 'HTTPS_PROXY', 'ALL_PROXY')) { [Environment]::SetEnvironmentVariable($key, $null) }
    $env:PATH = (@((Split-Path $Executable)) + $RuntimeDirectories + @("$env:SystemRoot/System32")) -join ';'
    if (Get-Command python,python3,py -CommandType Application -ErrorAction SilentlyContinue) { throw 'Python is present on reference execution PATH.' }
    $env:HF_HUB_CACHE = Join-Path $Evidence 'unused-hub-cache'
    $report.deviceEnumeration = Invoke-Observed 'devices' @('--device', 'list')
    if ($report.deviceEnumeration.exitCode -ne 0 -or (Get-Content -Raw "$Evidence/devices.stderr") -notmatch '(?m)^CPU\r?$') { throw 'Actual CPU device not enumerated.' }
    foreach ($clip in $corpus.clips) {
        $cache = Join-Path $Evidence "$($clip.id)-application-cache"
        New-Item -ItemType Directory -Path $cache | Out-Null
        $env:LOCALAPPDATA = $cache
        foreach ($temperature in @('cold', 'warm')) {
            $name = "$($clip.id)-$temperature"
            $outputDirectory = Join-Path $Evidence $name
            New-Item -ItemType Directory -Path $outputDirectory | Out-Null
            $before = @(Get-ChildItem -LiteralPath $cache -File -Recurse | ForEach-Object { @{file = [IO.Path]::GetRelativePath($cache, $_.FullName); bytes = $_.Length} })
            $arguments = @((Join-Path "$Evidence/corpus" $clip.file), '--device', 'CPU', '--model', $modelPath, '--offline', '--language', '<|en|>', '--chunk-seconds', '30', '--silence-detect', '--format', 'srt', '--output-dir', $outputDirectory, '--yes')
            $process = Invoke-Observed $name $arguments
            $report.checks.Add($process)
            $process | Add-Member -NotePropertyName cacheBefore -NotePropertyValue $before
            $process | Add-Member -NotePropertyName cacheAfter -NotePropertyValue @(Get-ChildItem -LiteralPath $cache -File -Recurse | ForEach-Object { @{file = [IO.Path]::GetRelativePath($cache, $_.FullName); bytes = $_.Length} })
            $srtPath = Join-Path $outputDirectory ([IO.Path]::ChangeExtension($clip.file, '.srt'))
            $srt = if ([IO.File]::Exists($srtPath)) { [IO.File]::ReadAllText($srtPath, [Text.UTF8Encoding]::new($false, $true)) } else { '' }
            $quality = Measure-ReferenceQuality $clip $srt
            $process | Add-Member -NotePropertyName quality -NotePropertyValue $quality
            $expectedExit = if ($clip.reference) { 0 } else { 2 }
            if ($process.exitCode -ne $expectedExit) { throw "Reference exit mismatch: $name, got $($process.exitCode), expected $expectedExit" }
            if (-not $clip.reference -and [IO.File]::Exists($srtPath)) { throw "No-speech reference emitted a transcript: $name" }
            if ((Get-Item -LiteralPath $process.stdout).Length -ne 0) { throw "Reference wrote to stdout: $name" }
            $diagnostics = Get-Content -Raw -LiteralPath $process.stderr
            if ($diagnostics -notmatch 'Using device: CPU' -or -not $diagnostics.Contains($modelPath)) { throw "Selected runtime/model unverified: $name" }
            if (-not $quality.passed) { throw "Reference quality failed: $name, $($quality.failures -join ',')" }
            $limit = if ($temperature -eq 'cold') { $clip.maxColdSeconds } else { $clip.maxWarmSeconds }
            if ($process.seconds -gt $limit -or $null -eq $process.peakWorkingSetMiB -or $process.peakWorkingSetMiB -gt $clip.maxPeakWorkingSetMiB) { throw "Reference duration/memory failed or unobserved: $name" }
        }
    }
    if ($report.checks.Count -ne 8) { throw 'Reference inventory must execute eight clip/process checks.' }
    $report.status = 'passed'
} catch {
    $report.failure = $_.Exception.Message
    throw
} finally {
    $report.completedAt = [DateTime]::UtcNow.ToString('o')
    $report | ConvertTo-Json -Depth 16 | Set-Content -Encoding utf8NoBOM "$Evidence/reference.json"
    # Retain hashes/observations and transcripts, never upload model weights.
    foreach ($key in $saved.Keys) { [Environment]::SetEnvironmentVariable($key, $saved[$key]) }
}
