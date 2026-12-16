#Requires -Version 7.0
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Build,
    [Parameter(Mandatory)][string]$Evidence,
    [ValidateSet('ON')][string]$Gui = 'ON',
    [Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{40}$')][string]$Revision
)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
Set-StrictMode -Version Latest
if (-not ($IsWindows -or $IsLinux -or $IsMacOS)) { throw 'Model-free suite gate supports the three desktop OSes.' }
Import-Module "$PSScriptRoot/CTestGate.psm1" -Force
$source = (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path
$Build = (Resolve-Path -LiteralPath $Build).Path
$cache = [IO.File]::ReadAllText((Join-Path $Build 'CMakeCache.txt'))
$profileMatch = [regex]::Match($cache, '(?m)^TRANSCRIBE_PROFILE:STRING=(local-preview|production|legacy-windows)\r?$')
if (-not $profileMatch.Success) { throw 'Build has no supported explicit profile.' }
$profile = $profileMatch.Groups[1].Value
foreach ($required in @('BUILD_TESTING:BOOL=ON', "TRANSCRIBE_BUILD_GUI:BOOL=$Gui", "TRANSCRIBE_SOURCE_REVISION:STRING=$Revision")) {
    if ($cache -notmatch "(?m)^$([regex]::Escape($required))`r?`$") { throw "Build profile mismatch: $required" }
}
$homeMatch = [regex]::Match($cache, '(?m)^CMAKE_HOME_DIRECTORY:INTERNAL=(.+)\r?$')
if (-not $homeMatch.Success -or [IO.Path]::GetFullPath($homeMatch.Groups[1].Value.Trim()) -ne [IO.Path]::GetFullPath($source)) { throw 'Build belongs to a different source tree.' }
$Evidence = [IO.Path]::GetFullPath($Evidence)
if (Test-Path -LiteralPath $Evidence) { throw 'Evidence must be a new directory.' }
New-Item -ItemType Directory -Path $Evidence | Out-Null
$ctest = Get-Command ctest -CommandType Application -ErrorAction Stop | Select-Object -First 1 -ExpandProperty Source
$manifestPath = Join-Path $source 'tests/native/ctest-inventory.json'
$manifest = Get-Content -Raw -LiteralPath $manifestPath | ConvertFrom-Json
$platform = if ($IsWindows) { 'Windows' } elseif ($IsLinux) { 'Linux' } else { 'macOS' }
$selection = Get-ModelFreeTestSelection -Manifest $manifest -Platform $platform -Profile $profile
[string[]]$expected = $selection.selected
$excluded = @($selection.exclusions | ForEach-Object {
    @{name = $_.name; reason = $_.reason; owner = $_.owner; executed = $false
      sourceEvidence = @($_.sourceEvidence | ForEach-Object {
          @{file = $_; sha256 = (Get-FileHash -LiteralPath (Join-Path $source $_)).Hash.ToLowerInvariant()}
      })}
})
$record = [ordered]@{
    sourceRevision = $Revision; source = $source; build = $Build; gui = $Gui; profile = $profile
    os = [Runtime.InteropServices.RuntimeInformation]::OSDescription
    architecture = [Runtime.InteropServices.RuntimeInformation]::OSArchitecture.ToString()
    cmakeVersion = (& cmake --version | Select-Object -First 1)
    ctestVersion = (& $ctest --version | Select-Object -First 1)
    ctest = $ctest; inventorySHA256 = (Get-FileHash -LiteralPath $manifestPath).Hash.ToLowerInvariant()
    startedAt = [DateTime]::UtcNow.ToString('o'); completedAt = $null
    registeredCount = $selection.registered.Count; expectedCount = $expected.Count
    exclusions = $excluded; inventoryExit = $null; ctestExit = $null
    counts = $null; status = 'failed'; failure = $null
    applicationChecks = 0
    applicationHelpExit = $null; applicationRuntimePaths = @()
    desktopSession = $null
    applicationRuntimeVariable = $null
    coverage = 'Full applicable model-free selection. Listed platform exclusions are not executed or passed; no inference/parity claim.'
    inference = 'None; injected runtime, synthetic media/Hub files and pinned SSG PCM fixtures only.'
}
$originalPath = $env:PATH
$originalDyld = $env:DYLD_LIBRARY_PATH
try {
    & $ctest --test-dir $Build --show-only=json-v1 1> "$Evidence/inventory.json" 2> "$Evidence/inventory.stderr"
    $record.inventoryExit = $LASTEXITCODE
    if ($record.inventoryExit -ne 0) { throw "CTest inventory command failed: $($record.inventoryExit)" }
    $inventory = Get-Content -Raw "$Evidence/inventory.json" | ConvertFrom-Json
    Assert-CTestInventory $selection.registered @($inventory.tests | ForEach-Object name)
    $selection.registered | ConvertTo-Json | Set-Content -Encoding utf8NoBOM "$Evidence/registered.json"
    ConvertTo-Json -InputObject $excluded -Depth 6 | Set-Content -Encoding utf8NoBOM "$Evidence/exclusions.json"
    $staticMusl = $cache -match '(?m)^TRANSCRIBE_MUSL_SDK:PATH=.+\r?$'
    if ($IsLinux -and $staticMusl) {
        foreach ($entry in @('local-ai-transcribe', 'srt2txt', 'media-decode-test', 'desktop-application-test')) {
            & cmake "-DBINARY=$Build/$entry" "-DEVIDENCE=$Evidence/$entry.elf.txt" -P "$source/tests/native/StaticElf.cmake"
            if ($LASTEXITCODE -ne 0) { throw "Static musl ELF inspection failed: $entry" }
        }
    } elseif ($IsLinux) {
        & ldd "$Build/media-decode-test" 1> "$Evidence/media-runtime.stdout" 2> "$Evidence/media-runtime.stderr"
        if ($LASTEXITCODE -ne 0) { throw 'Cannot inspect native media runtime dependencies.' }
        $prefix = [regex]::Match($cache, '(?m)^TRANSCRIBE_FFMPEG_ROOT:PATH=(.+)\r?$')
        $resampler = [regex]::Match([IO.File]::ReadAllText("$Evidence/media-runtime.stdout"), '(?m)^\s*libswresample\.so\.5\s+=>\s+(.+?)\s+\(0x')
        if (-not $prefix.Success -or -not $resampler.Success -or
            -not [IO.Path]::GetFullPath($resampler.Groups[1].Value).StartsWith([IO.Path]::GetFullPath($prefix.Groups[1].Value.Trim()).TrimEnd('/') + '/', [StringComparison]::Ordinal)) {
            throw 'Native media consumer did not resolve libswresample from the pinned FFmpeg prefix.'
        }
    }
    $expected | ConvertTo-Json | Set-Content -Encoding utf8NoBOM "$Evidence/expected.json"
    $ctestArguments = @('--test-dir', $Build, '--no-tests=error', '--output-on-failure', '--output-junit', "$Evidence/ctest.xml")
    if ($excluded.Count) {
        $expression = '^(' + (($excluded | ForEach-Object { [regex]::Escape($_.name) }) -join '|') + ')$'
        $ctestArguments += @('--exclude-regex', $expression)
    }
    $ctestArguments | ConvertTo-Json | Set-Content -Encoding utf8NoBOM "$Evidence/ctest-arguments.json"
    & $ctest @ctestArguments 1> "$Evidence/ctest.log" 2> "$Evidence/ctest.stderr"
    $record.ctestExit = $LASTEXITCODE
    $record.counts = Assert-CTestReport -Path "$Evidence/ctest.xml" -Expected $expected -CTestExit $record.ctestExit
    if ($IsWindows -or $IsMacOS) {
        # CTest applies these imported-target DLL paths only to its children.
        # Standalone entrypoints need the identical validated runtime context.
        $variable = if ($IsWindows) { 'PATH' } else { 'DYLD_LIBRARY_PATH' }
        $record.applicationRuntimeVariable = $variable
        $record.applicationRuntimePaths = @(Get-CTestRuntimePaths $inventory -Variable $variable)
        foreach ($directory in $record.applicationRuntimePaths) {
            if (-not [IO.Directory]::Exists($directory)) { throw "Application runtime directory is absent: $directory" }
            $current = [Environment]::GetEnvironmentVariable($variable)
            [Environment]::SetEnvironmentVariable($variable, $directory + [IO.Path]::PathSeparator + $current)
        }
    }
    # Execute same-build help/converter entrypoints without supplying model
    # input. Only the local-preview profile may execute media preview below.
    $extension = if ($IsWindows) { '.exe' } else { '' }
    $cli = Join-Path $Build "local-ai-transcribe$extension"
    $converter = Join-Path $Build "srt2txt$extension"
    & $cli --help 1> "$Evidence/application-help.stdout" 2> "$Evidence/application-help.stderr"
    $record.applicationHelpExit = $LASTEXITCODE
    if ($record.applicationHelpExit -ne 0 -or (Get-Content -Raw "$Evidence/application-help.stdout") -notmatch 'usage: local-ai-transcribe') { throw "Built application help contract failed (exit $($record.applicationHelpExit))." }
    $record.applicationChecks++
    & $converter --help 1> "$Evidence/converter-help.stdout" 2> "$Evidence/converter-help.stderr"
    if ($LASTEXITCODE -ne 0) { throw 'Built converter help contract failed.' }
    $record.applicationChecks++
    "1`n00:00:00,000 --> 00:00:01,000`ncaffè 世界`n`n" | Set-Content -Encoding utf8NoBOM -NoNewline "$Evidence/entrypoint.srt"
    & $converter "$Evidence/entrypoint.srt" --output "$Evidence/entrypoint.txt" 1> "$Evidence/converter.stdout" 2> "$Evidence/converter.stderr"
    if ($LASTEXITCODE -ne 0 -or [IO.File]::ReadAllText("$Evidence/entrypoint.txt") -cne "caffè 世界`n") { throw 'Built converter exact UTF-8 output failed.' }
    $record.applicationChecks++
    if ($IsLinux -and $profile -eq 'local-preview') {
        & "$PSScriptRoot/PrepareReferenceCorpus.ps1" -Destination "$Evidence/synthetic" -GeneratedOnly | Out-Null
        & $cli "$Evidence/synthetic/silence.wav" --format txt --output-dir "$Evidence/synthetic" 1> "$Evidence/preview.stdout" 2> "$Evidence/preview.stderr"
        if ($LASTEXITCODE -ne 0 -or (Test-Path "$Evidence/synthetic/silence.txt") -or (Get-Item "$Evidence/preview.stdout").Length -ne 0) { throw 'Built Linux preview failed or emitted a transcript.' }
        $record.applicationChecks++
    }
    # Separate actual native-window evidence from CTest's deterministic dummy
    # video backend. Neither route uses real models or real OS dialog answers.
    if ($IsLinux) {
        & bash "$source/tools/native/RunDesktopSession.sh" "$Build/desktop-application-test" "$Evidence/desktop-native" 1> "$Evidence/desktop-native.stdout" 2> "$Evidence/desktop-native.stderr"
        $sessionExit = $LASTEXITCODE
        $record.desktopSession = @{exit=$sessionExit; driver='owned Xvfb/X11'; timeoutSeconds=180}
    } else {
        $start = [Diagnostics.ProcessStartInfo]::new()
        $start.FileName = "$Build/desktop-application-test$extension"
        $start.UseShellExecute = $false
        $start.RedirectStandardOutput = $true
        $start.RedirectStandardError = $true
        $start.ArgumentList.Add("$Evidence/desktop-native")
        $start.ArgumentList.Add('--native-session')
        $start.Environment['SDL_RENDER_DRIVER'] = 'software'
        $process = [Diagnostics.Process]::Start($start)
        $stdout = $process.StandardOutput.ReadToEndAsync()
        $stderr = $process.StandardError.ReadToEndAsync()
        $timedOut = -not $process.WaitForExit(240000)
        if ($timedOut) { $process.Kill($true); $process.WaitForExit() }
        [IO.File]::WriteAllText("$Evidence/desktop-native.stdout", $stdout.GetAwaiter().GetResult())
        [IO.File]::WriteAllText("$Evidence/desktop-native.stderr", $stderr.GetAwaiter().GetResult())
        $sessionExit = $process.ExitCode
        $record.desktopSession = @{exit=$sessionExit; driver='native SDL host, software renderer'; timedOut=$timedOut; timeoutSeconds=240}
        $process.Dispose()
    }
    if ($sessionExit -ne 0) { throw "Native desktop journey failed or its session prerequisite is unavailable (exit $sessionExit); inspect desktop-native evidence." }
    $record.status = 'passed'
    Write-Output "Model-free CTest: $($record.counts.executed) executed, 0 failed, 0 skipped; $($excluded.Count) explicit platform exclusions; profile=$profile; GUI=$Gui."
} catch {
    $record.failure = $_.Exception.Message
    # Keep complete diagnostics in artifacts; print only the first useful tail.
    if (Test-Path "$Evidence/ctest.log") { Get-Content "$Evidence/ctest.log" -Tail 35 | Write-Output }
    throw
} finally {
    $env:PATH = $originalPath
    $env:DYLD_LIBRARY_PATH = $originalDyld
    $record.completedAt = [DateTime]::UtcNow.ToString('o')
    $record | ConvertTo-Json -Depth 8 | Set-Content -Encoding utf8NoBOM "$Evidence/summary.json"
    foreach ($file in @('CMakeCache.txt', 'preprocessing-versions.txt', 'hub-download-versions.txt', 'desktop-sources.txt')) {
        $path = Join-Path $Build $file
        if (Test-Path -LiteralPath $path) { Copy-Item -LiteralPath $path -Destination $Evidence }
    }
    if ($IsLinux -and (Test-Path "$Build/preview-guard")) {
        New-Item -ItemType Directory -Force "$Evidence/preview-guard" | Out-Null
        Get-ChildItem "$Build/preview-guard" -File | Where-Object Extension -In @('.tsv', '.stdout', '.stderr') |
            Copy-Item -Destination "$Evidence/preview-guard"
    }
    if (Test-Path "$Build/desktop-application-results") {
        Copy-Item -Recurse -LiteralPath "$Build/desktop-application-results" -Destination "$Evidence/desktop-application"
    }
    foreach ($compilerFile in Get-ChildItem "$Build/CMakeFiles/*/CMakeCXXCompiler.cmake" -File) {
        Copy-Item -LiteralPath $compilerFile.FullName -Destination "$Evidence/$($compilerFile.Directory.Name)-CMakeCXXCompiler.cmake"
    }
    if (Test-Path "$Build/Testing/Temporary/LastTest.log") { Copy-Item "$Build/Testing/Temporary/LastTest.log" $Evidence }
    if (Test-Path "$Build/Testing/Temporary/LastTestsFailed.log") { Copy-Item "$Build/Testing/Temporary/LastTestsFailed.log" $Evidence }
}
