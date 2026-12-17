#Requires -Version 7.0
<#
.SYNOPSIS
Run a local, offline NPU smoke against a built or extracted native executable.
.DESCRIPTION
Requires an installed NPU driver and a complete cached/local NPU export. Every
invocation creates a new evidence subdirectory; existing results are preserved.
Supply your own audio file. Optional expected TXT enforces an exact byte match.
Human-owned after terminal review; forbidden in CI and supervised sessions.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Executable,
    [Parameter(Mandatory)][string]$Evidence,
    [Parameter(Mandatory)][string]$InputFile,
    [string]$Model,
    [string]$HubCache,
    [string]$ExpectedTranscriptFile,
    [ValidatePattern('^[0-9a-fA-F]{40}$')][string]$ExpectedModelRevision,
    [string]$Probe,
    [switch]$ValidateCacheReuse,
    [switch]$HumanQualification,
    [string[]]$RuntimeDirectories = @(),
    [ValidateRange(1, 7200)][int]$TimeoutSeconds = 1800
)
$ErrorActionPreference = 'Stop'
Import-Module "$PSScriptRoot/HumanQualification.psm1" -Force
Assert-HumanQualification -Confirmed:$HumanQualification
$Executable = (Resolve-Path -LiteralPath $Executable).Path
$InputFile = (Resolve-Path -LiteralPath $InputFile).Path
if (-not [IO.File]::Exists($Executable) -or -not [IO.File]::Exists($InputFile)) { throw 'Executable and InputFile must be files.' }
if ($Model -and (Test-Path -LiteralPath $Model)) { $Model = (Resolve-Path -LiteralPath $Model).Path }
if ($ExpectedTranscriptFile) { $ExpectedTranscriptFile = (Resolve-Path -LiteralPath $ExpectedTranscriptFile).Path }
if ($Probe) { $Probe = (Resolve-Path -LiteralPath $Probe).Path }
$Evidence = [IO.Path]::GetFullPath($Evidence)
foreach ($directory in $RuntimeDirectories) {
    if (-not [IO.Directory]::Exists($directory)) { throw "Runtime directory is absent: $directory" }
}
$RuntimeDirectories = @($RuntimeDirectories | ForEach-Object { [IO.Path]::GetFullPath($_) })
New-Item -ItemType Directory -Force -Path $Evidence | Out-Null
$run = Join-Path $Evidence ('npu-smoke-' + [DateTime]::UtcNow.ToString('yyyyMMddTHHmmssfffZ') + '-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $run | Out-Null
$utf8 = [Text.UTF8Encoding]::new($false, $true)
function Invoke-Captured([string]$Name, [string[]]$Arguments) {
    $stdout = Join-Path $run "$Name.stdout"
    $stderr = Join-Path $run "$Name.stderr"
    $record = [ordered]@{
        executable = $Executable; arguments = $Arguments
        startedAt = [DateTime]::UtcNow.ToString('o'); completedAt = $null
        exitCode = $null; timedOut = $false; error = $null
        stdout = $stdout; stderr = $stderr
    }
    $process = [Diagnostics.Process]::new()
    $process.StartInfo.FileName = $Probe ? $Probe : $Executable
    $process.StartInfo.WorkingDirectory = $run
    $process.StartInfo.UseShellExecute = $false
    $process.StartInfo.CreateNoWindow = $true
    $process.StartInfo.RedirectStandardOutput = $true
    $process.StartInfo.RedirectStandardError = $true
    if ($Probe) {
        $record.observation = Join-Path $run "$Name.process.json"
        foreach ($argument in @($record.observation, $stdout, $stderr, '--', $Executable)) { $process.StartInfo.ArgumentList.Add($argument) }
    }
    foreach ($argument in $Arguments) { $process.StartInfo.ArgumentList.Add($argument) }
    $outStream = [IO.File]::Create($Probe ? (Join-Path $run "$Name.probe.stdout") : $stdout)
    $errStream = [IO.File]::Create($Probe ? (Join-Path $run "$Name.probe.stderr") : $stderr)
    $started = $false
    try {
        $started = $process.Start()
        if (-not $started) { throw 'Cannot start the native executable.' }
        # Copy raw bytes concurrently; PowerShell/console decoding must not
        # change UTF-8 paths, text or the original native diagnostics.
        $outCopy = $process.StandardOutput.BaseStream.CopyToAsync($outStream)
        $errCopy = $process.StandardError.BaseStream.CopyToAsync($errStream)
        if (-not $process.WaitForExit($TimeoutSeconds * 1000)) {
            $record.timedOut = $true
            $process.Kill($true)
            $process.WaitForExit()
        }
        $outCopy.GetAwaiter().GetResult() | Out-Null
        $errCopy.GetAwaiter().GetResult() | Out-Null
        $record.exitCode = $process.ExitCode
        if ($Probe) {
            $observation = Get-Content -Raw -LiteralPath $record.observation | ConvertFrom-Json
            if ($observation.samples -lt 1 -or @($observation.observedChildren).Count -ne 0) { throw 'Incomplete sampling or unexpected child processes.' }
            $record.systemDriverModules = @()
            foreach ($module in $observation.loadedModules) {
                if ([IO.Path]::GetFileName($module) -match 'python') { throw "Interpreter loaded: $module" }
                # Intel's installed NPU driver supplies this compiler loader.
                # Application runtime libraries must still come from the package.
                if ($IsWindows) {
                    $driverRelative = [IO.Path]::GetRelativePath((Join-Path $env:SystemRoot 'System32/DriverStore/FileRepository'), $module)
                    if ($driverRelative -match '^npu\.inf_amd64_[a-z0-9]+[/\\]openvino_intel_npu_compiler_loader\.dll$') {
                        $record.systemDriverModules += $module
                        continue
                    }
                }
                if ($module -match '(?i)(\.so(\.|$)|\.dll$)' -and $module -match '(?i)openvino|tokenizers|libssl|libcrypto|avcodec|avformat|avutil|tbb') {
                    $relative = [IO.Path]::GetRelativePath((Split-Path -Parent $Executable), $module)
                    if ([IO.Path]::IsPathRooted($relative) -or $relative -eq '..' -or $relative.StartsWith('../') -or $relative.StartsWith('..\')) { throw "Application dependency outside package: $module" }
                }
            }
        }
    } catch {
        $record.error = $_.Exception.Message
    } finally {
        if ($started -and -not $process.HasExited) { $process.Kill($true); $process.WaitForExit() }
        $outStream.Dispose()
        $errStream.Dispose()
        $process.Dispose()
    }
    $record.completedAt = [DateTime]::UtcNow.ToString('o')
    if (Test-Path -LiteralPath $stdout) { $record.stdoutSHA256 = (Get-FileHash -LiteralPath $stdout -Algorithm SHA256).Hash.ToLowerInvariant() }
    if (Test-Path -LiteralPath $stderr) { $record.stderrSHA256 = (Get-FileHash -LiteralPath $stderr -Algorithm SHA256).Hash.ToLowerInvariant() }
    return $record
}
$saved = @{}
foreach ($key in @('PATH', 'LD_LIBRARY_PATH', 'HF_HUB_CACHE', 'LOCALAPPDATA', 'XDG_CACHE_HOME', 'HTTP_PROXY', 'HTTPS_PROXY', 'ALL_PROXY', 'HF_HUB_OFFLINE', 'TRANSFORMERS_OFFLINE')) {
    $saved[$key] = [Environment]::GetEnvironmentVariable($key)
}
$result = [ordered]@{
    status = 'failed'; failure = $null; observedAt = [DateTime]::UtcNow.ToString('o')
    executable = $Executable; executableSHA256 = (Get-FileHash -LiteralPath $Executable -Algorithm SHA256).Hash.ToLowerInvariant()
    sourceRevision = $null; input = $InputFile; inputSHA256 = (Get-FileHash -LiteralPath $InputFile -Algorithm SHA256).Hash.ToLowerInvariant()
    requestedDevice = 'NPU'; requestedModel = $Model ? $Model : 'OpenVINO/whisper-large-v3-turbo-int8-ov (default)'
    offline = $true; devices = @(); enumeration = $null; transcription = $null
    selectedDevice = $null; resolvedModel = $null; modelRevision = $null
    modelRevisionNote = 'No immutable shared-cache snapshot revision observed.'
    output = $null; outputSHA256 = $null; text = $null
    expectedTranscript = $ExpectedTranscriptFile; expectedModelRevision = $ExpectedModelRevision
    exactTranscript = $null; cacheReuse = $null; pythonCommandsFound = @(); moduleObservation = [bool]$Probe
    runtimeCacheRoot = (Join-Path $Evidence 'runtime-cache')
    coverage = 'Actual device enumeration and offline NPU transcription; no whole-package validation claim.'
}
$status = 1
try {
    $appDirectory = Split-Path -Parent $Executable
    if ($IsWindows) { $env:PATH = (@($appDirectory) + $RuntimeDirectories + @("$env:SystemRoot/System32")) -join ';' }
    else {
        $env:PATH = '/nonexistent'
        $env:LD_LIBRARY_PATH = (@((Join-Path $appDirectory 'lib')) + $RuntimeDirectories) -join ':'
    }
    if (Get-Command python,python3,py -CommandType Application -ErrorAction SilentlyContinue) { throw 'Python is visible on the native smoke PATH.' }
    if ($HubCache) { $env:HF_HUB_CACHE = [IO.Path]::GetFullPath($HubCache) }
    $env:HTTPS_PROXY = $env:HTTP_PROXY = $env:ALL_PROXY = 'http://127.0.0.1:9'
    [Environment]::SetEnvironmentVariable('HF_HUB_OFFLINE', $null)
    [Environment]::SetEnvironmentVariable('TRANSFORMERS_OFFLINE', $null)
    New-Item -ItemType Directory -Force -Path $result.runtimeCacheRoot | Out-Null
    if ($IsWindows) { $env:LOCALAPPDATA = $result.runtimeCacheRoot }
    else { $env:XDG_CACHE_HOME = $result.runtimeCacheRoot }
    $sources = Join-Path $appDirectory 'share/doc/local-ai-transcribe/SOURCES.txt'
    if (Test-Path -LiteralPath $sources) {
        $line = Get-Content -LiteralPath $sources -TotalCount 1
        if ($line -match '^Application revision ([0-9a-fA-F]{40})$') { $result.sourceRevision = $Matches[1] }
    }
    $result.enumeration = Invoke-Captured 'device-list' @('--device', 'list')
    $result.devices = @((@([IO.File]::ReadAllLines($result.enumeration.stdout, $utf8)) +
        @([IO.File]::ReadAllLines($result.enumeration.stderr, $utf8))) |
        Where-Object { $_ -match '^(CPU|GPU|NPU)(\..+)?$' } | ForEach-Object { $_.Trim() })
    if ($result.enumeration.exitCode -ne 0 -or $result.enumeration.timedOut -or $result.enumeration.error) { throw 'Native device enumeration failed; inspect device-list.stderr.' }
    if (-not ($result.devices -match '^NPU(?:\..+)?$')) { throw 'OpenVINO did not enumerate an NPU.' }
    $arguments = @($InputFile, '--device', 'NPU', '--offline', '--format', 'txt', '--yes', '--output-dir', (Join-Path $run 'transcripts'))
    if ($Model) { $arguments += @('--model', $Model) }
    $result.transcription = Invoke-Captured 'transcription' $arguments
    $diagnostics = [IO.File]::ReadAllText($result.transcription.stderr, $utf8)
    if ($diagnostics -match '(?m)^Using device: ([^\r\n]+)') { $result.selectedDevice = $Matches[1].Trim() }
    if ($diagnostics -match '(?m)^Using model: ([^\r\n]+)') {
        $result.resolvedModel = $Matches[1].Trim()
        $leaf = [IO.Path]::GetFileName($result.resolvedModel)
        if ($leaf -match '^[0-9a-fA-F]{40}$' -and [IO.Path]::GetFileName([IO.Path]::GetDirectoryName($result.resolvedModel)) -eq 'snapshots') {
            $result.modelRevision = $leaf
            $result.modelRevisionNote = 'Immutable revision from the actual selected shared-cache snapshot path.'
        }
    }
    $output = Join-Path $run ('transcripts/' + [IO.Path]::GetFileNameWithoutExtension($InputFile) + '.txt')
    if (Test-Path -LiteralPath $output) {
        $result.output = $output
        $result.outputSHA256 = (Get-FileHash -LiteralPath $output -Algorithm SHA256).Hash.ToLowerInvariant()
        $result.text = [IO.File]::ReadAllText($output, $utf8)
    }
    if ($result.transcription.exitCode -ne 0 -or $result.transcription.timedOut -or $result.transcription.error) { throw 'Native NPU transcription failed; inspect transcription.stderr.' }
    if ($result.selectedDevice -cne 'NPU' -or -not $result.resolvedModel -or -not $result.text -or -not $result.text.Trim()) { throw 'NPU selection, resolved model or non-empty output was not observed.' }
    if ($ExpectedModelRevision -and $result.modelRevision -cne $ExpectedModelRevision) { throw "Selected snapshot differs from pinned revision $ExpectedModelRevision" }
    if ($ExpectedTranscriptFile) {
        $result.expectedTranscriptSHA256 = (Get-FileHash -LiteralPath $ExpectedTranscriptFile -Algorithm SHA256).Hash.ToLowerInvariant()
        $result.exactTranscript = $result.outputSHA256 -ceq $result.expectedTranscriptSHA256
        if (-not $result.exactTranscript) { throw 'NPU TXT differs from the confirmed UTF-8 reference bytes.' }
    }
    if ($ValidateCacheReuse) {
        $env:HTTPS_PROXY = $env:HTTP_PROXY = $env:ALL_PROXY = 'http://127.0.0.1:9'
        $warmArguments = @($InputFile, '--device', 'NPU', '--offline', '--format', 'txt', '--yes', '--output-dir', (Join-Path $run 'warm-transcripts'))
        if ($Model) { $warmArguments += @('--model', $Model) }
        $result.cacheReuse = Invoke-Captured 'warm-reuse' $warmArguments
        if ($result.cacheReuse.exitCode -ne 0 -or $result.cacheReuse.timedOut -or $result.cacheReuse.error) { throw 'Warm offline cache reuse failed.' }
        $warmDiagnostics = [IO.File]::ReadAllText($result.cacheReuse.stderr, $utf8)
        if (-not $warmDiagnostics.Contains("Using device: NPU") -or -not $warmDiagnostics.Contains("Using model: $($result.resolvedModel)")) { throw 'Warm reuse selected a different device or model.' }
        $result.cacheReuse.output = Join-Path $run ('warm-transcripts/' + [IO.Path]::GetFileNameWithoutExtension($InputFile) + '.txt')
        $result.cacheReuse.outputSHA256 = (Get-FileHash -LiteralPath $result.cacheReuse.output -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($result.cacheReuse.outputSHA256 -cne $result.outputSHA256) { throw 'Warm cache output differs from offline output.' }
    }
    $result.coverage = $Probe ? 'Offline NPU and optional warm cache reuse; sampled package-only application libraries and no child processes. The Windows NPU driver compiler loader is recorded separately. Sampling is not a kernel trace.' : $result.coverage
    $result.status = 'passed'
    $status = 0
} catch {
    $result.failure = $_.Exception.Message
} finally {
    foreach ($key in $saved.Keys) { [Environment]::SetEnvironmentVariable($key, $saved[$key]) }
    $result.completedAt = [DateTime]::UtcNow.ToString('o')
    $result | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $run 'result.json') -Encoding utf8NoBOM
}
[Console]::Error.WriteLine("NPU smoke $($result.status): $run")
if ($result.failure) { [Console]::Error.WriteLine($result.failure) }
exit $status
