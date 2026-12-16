#Requires -Version 7.0
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Evidence)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
Set-StrictMode -Version Latest
if (-not $IsMacOS) { throw 'macOS is required for baseline dependency diagnostics.' }
$source = (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path
$Evidence = [IO.Path]::GetFullPath($Evidence)
if (Test-Path -LiteralPath $Evidence) { throw 'Evidence must be a new directory.' }
New-Item -ItemType Directory -Path $Evidence | Out-Null
$report = [ordered]@{
    status = 'incomplete'; observedAt = [DateTime]::UtcNow.ToString('o')
    sourceRevision = (& git -C $source rev-parse HEAD)
    os = [Runtime.InteropServices.RuntimeInformation]::OSDescription
    architecture = [Runtime.InteropServices.RuntimeInformation]::OSArchitecture.ToString()
    tools = @(); probeCompileExit = $null; probeExit = $null
    systemDependencyProbeExit = $null
    sourceEvidence = @('native/executable_path.cpp', 'tests/native/installed_process_probe.cpp') | ForEach-Object { @{file = $_; sha256 = (Get-FileHash (Join-Path $source $_)).Hash.ToLowerInvariant()} }
    applicationTestsExecuted = 0
    linuxProcAvailable = Test-Path -LiteralPath '/proc'
    excludedTests = @('cli_executable_location', 'installed_process_observation')
    coverage = 'Dependency/platform diagnostics only; not a macOS application pass.'
    blockers = @('native/executable_path.cpp has no macOS executable-location implementation.', 'tests/native/installed_process_probe.cpp POSIX sampling uses Linux /proc.', 'Pinned FFmpeg prefix and GUI/package platform contracts still need macOS qualification in the portability milestone.')
}
try {
    if ($report.linuxProcAvailable) { throw 'Linux /proc unexpectedly exists; re-evaluate the exact process-observer exclusion.' }
    foreach ($name in @('clang++', 'cmake', 'ninja', 'pkg-config')) {
        $command = Get-Command $name -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($command) {
            & $command.Source --version 1> "$Evidence/$name.version" 2>&1
            $report.tools += @{name = $name; path = $command.Source; exit = $LASTEXITCODE}
        } else { $report.tools += @{name = $name; path = $null; exit = $null} }
    }
    $pkgConfig = Get-Command pkg-config -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($pkgConfig) {
        & $pkgConfig.Source --modversion libavformat libavcodec libavutil openssl 1> "$Evidence/system-dependencies.stdout" 2> "$Evidence/system-dependencies.stderr"
        $report.systemDependencyProbeExit = $LASTEXITCODE
    }
    $compiler = Get-Command clang++ -CommandType Application -ErrorAction Stop | Select-Object -First 1 -ExpandProperty Source
    & $compiler -std=c++20 "-I$source/native" "$source/native/executable_path.cpp" "$source/tests/native/executable_path_test.cpp" -o "$Evidence/executable-probe" 1> "$Evidence/compile.log" 2>&1
    $report.probeCompileExit = $LASTEXITCODE
    if ($report.probeCompileExit -ne 0) { throw 'macOS executable-location diagnostic did not compile; inspect compile.log.' }
    & "$Evidence/executable-probe" $Evidence 1> "$Evidence/probe.stdout" 2> "$Evidence/probe.stderr"
    $report.probeExit = $LASTEXITCODE
    if ($report.probeExit -ne 1 -or (Get-Content -Raw "$Evidence/probe.stderr") -notmatch 'Executable location is unavailable on this platform') {
        throw 'Baseline platform behavior changed; update the macOS inventory instead of accepting stale diagnostics.'
    }
    $report.status = 'diagnostics-complete; application unsupported at baseline'
    # The probe's expected exit1 is diagnostic evidence, not this script's exit.
    $global:LASTEXITCODE = 0
    Write-Output 'macOS diagnostic reproduced unsupported executable location. Zero application-suite tests; no parity or inference claim.'
} finally {
    $report.completedAt = [DateTime]::UtcNow.ToString('o')
    $report | ConvertTo-Json -Depth 6 | Set-Content -Encoding utf8NoBOM "$Evidence/diagnostics.json"
}
