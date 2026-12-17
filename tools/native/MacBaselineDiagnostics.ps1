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
    fixtureMarkerSHA256 = $null
    systemDependencyProbeExit = $null
    sourceEvidence = @('native/executable_path.cpp', 'tests/native/installed_process_probe.cpp') | ForEach-Object { @{file = $_; sha256 = (Get-FileHash (Join-Path $source $_)).Hash.ToLowerInvariant()} }
    applicationTestsExecuted = 0
    linuxProcAvailable = Test-Path -LiteralPath '/proc'
    excludedTests = @()
    coverage = 'Dependency/platform diagnostics only; not a macOS application pass.'
    blockers = @()
}
try {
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
    [IO.File]::WriteAllText("$Evidence/bundle-marker.txt", "real-executable-bundle`n")
    $report.fixtureMarkerSHA256 = (Get-FileHash -LiteralPath "$Evidence/bundle-marker.txt").Hash.ToLowerInvariant()
    & "$Evidence/executable-probe" $Evidence 1> "$Evidence/probe.stdout" 2> "$Evidence/probe.stderr"
    $report.probeExit = $LASTEXITCODE
    if ($report.probeExit -ne 0) { throw 'macOS executable-location diagnostic failed; inspect probe output.' }
    $report.status = 'native executable-location diagnostic passed; full package suite remains separate'
    # This standalone service probe does not replace the full package suite.
    $global:LASTEXITCODE = 0
    Write-Output 'macOS executable-location diagnostic passed. Full package suite and inference qualification remain separate.'
} finally {
    $report.completedAt = [DateTime]::UtcNow.ToString('o')
    $report | ConvertTo-Json -Depth 6 | Set-Content -Encoding utf8NoBOM "$Evidence/diagnostics.json"
}
