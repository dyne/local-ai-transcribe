#Requires -Version 7.0
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Work)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
Set-StrictMode -Version Latest
Import-Module "$PSScriptRoot/../../tools/native/CTestGate.psm1" -Force
$Work = [IO.Path]::GetFullPath($Work)
if (Test-Path -LiteralPath $Work) { throw 'Test Work must be new.' }
New-Item -ItemType Directory -Path $Work | Out-Null
$count = 0
function Check([bool]$Condition, [string]$Name) {
    if (-not $Condition) { throw "CTest gate regression: $Name" }
    $script:count++
}
function Rejects([scriptblock]$Action, [string]$Expected) {
    $message = ''
    try { & $Action | Out-Null } catch { $message = $_.Exception.Message }
    Check ($message.Contains($Expected)) "reject $Expected (got $message)"
}
foreach ($file in @('CTestGate.psm1', 'InvokeModelFreeTests.ps1', 'MacBaselineDiagnostics.ps1', 'BuildProductionProfile.ps1')) {
    $tokens = $null; $errors = $null
    [Management.Automation.Language.Parser]::ParseFile("$PSScriptRoot/../../tools/native/$file", [ref]$tokens, [ref]$errors) | Out-Null
    Check ($errors.Count -eq 0) "PowerShell parses $file"
}
$runtimeInventory = [pscustomobject]@{tests = @([pscustomobject]@{name = 'cli_help'; properties = @([pscustomobject]@{name = 'ENVIRONMENT_MODIFICATION'; value = @('PATH=path_list_prepend:C:/SDK/bin', 'PATH=path_list_prepend:C:/FFmpeg/bin')})})}
$runtimePaths = @(Get-CTestRuntimePaths $runtimeInventory)
Check ($runtimePaths.Count -eq 2 -and $runtimePaths[0] -ceq 'C:/SDK/bin' -and $runtimePaths[1] -ceq 'C:/FFmpeg/bin') 'imported DLL context preserved'
$macRuntime = [pscustomobject]@{tests = @([pscustomobject]@{name = 'cli_help'; properties = @([pscustomobject]@{name = 'ENVIRONMENT_MODIFICATION'; value = @('DYLD_LIBRARY_PATH=path_list_prepend:/pinned/ffmpeg/lib')})})}
Check (@(Get-CTestRuntimePaths $macRuntime -Variable DYLD_LIBRARY_PATH)[0] -ceq '/pinned/ffmpeg/lib') 'macOS imported library context preserved'
Rejects { Get-CTestRuntimePaths $macRuntime } 'Unsupported application runtime'
$manifest = Get-Content -Raw "$PSScriptRoot/ctest-inventory.json" | ConvertFrom-Json
$linuxPreview = Get-ModelFreeTestSelection $manifest Linux local-preview
$linuxProduction = Get-ModelFreeTestSelection $manifest Linux production
$windowsProduction = Get-ModelFreeTestSelection $manifest Windows production
$macProduction = Get-ModelFreeTestSelection $manifest macOS production
Check ($linuxPreview.selected.Count -eq 202 -and $linuxPreview.exclusions.Count -eq 0) 'complete Linux preview inventory'
Check ($linuxProduction.selected.Count -eq 202 -and 'preview_cached_models_inert' -cnotin $linuxProduction.registered -and 'whisper_cpu_baseline' -cin $linuxProduction.selected) 'production requires synthetic CPU math and cannot run preview media guard'
Check ($windowsProduction.selected.Count -eq 199 -and $windowsProduction.exclusions.Count -eq 0) 'complete Windows production inventory'
Check ($macProduction.registered.Count -eq 201 -and $macProduction.selected.Count -eq 201 -and
       $macProduction.exclusions.Count -eq 0 -and 'whisper_cancel_inference' -cin $macProduction.selected -and
       'whisper_cancel_window_batch' -cin $macProduction.selected -and
       'cli_executable_location' -cin $macProduction.selected -and 'installed_process_observation' -cin $macProduction.selected) 'macOS requires native executable location and process observation'
Rejects { Get-ModelFreeTestSelection $manifest Linux legacy-windows } 'Legacy profile requires Windows'
$badManifest = $manifest | ConvertTo-Json -Depth 12 | ConvertFrom-Json
$badManifest.exclusions.macOS = @([pscustomobject]@{name='unregistered';reason='fixture';owner='fixture';sourceEvidence=@('native/executable_path.cpp')})
Rejects { Get-ModelFreeTestSelection $badManifest macOS production } 'Invalid or unregistered'
$badManifest = $manifest | ConvertTo-Json -Depth 12 | ConvertFrom-Json
$badManifest.exclusions.macOS = @([pscustomobject]@{name='cli_executable_location';reason='';owner='fixture';sourceEvidence=@('native/executable_path.cpp')})
Rejects { Get-ModelFreeTestSelection $badManifest macOS production } 'Invalid or unregistered'
Rejects { Get-CTestRuntimePaths ([pscustomobject]@{tests = @()}) } 'exactly one cli_help'
$runtimeInventory.tests[0].properties[0].value = @('PATH=set:unreviewed')
Rejects { Get-CTestRuntimePaths $runtimeInventory } 'Unsupported application runtime'
$valid = '<testsuite name="native-contracts" tests="1" failures="0" skipped="0" disabled="0"><testcase name="fixture" status="run"><system-out>PASS meaningful fixture</system-out></testcase></testsuite>'
$report = "$Work/report.xml"
$valid | Set-Content -Encoding utf8NoBOM $report
$result = Assert-CTestReport -Path $report -Expected @('fixture') -CTestExit 0
Check ($result.executed -eq 1 -and $result.failed -eq 0) 'executed exact inventory accepted'
Rejects { Assert-CTestInventory @('fixture') @() } 'nonempty'
Rejects { Assert-CTestInventory @('fixture') @('other') } 'inventory mismatch'
Rejects { Assert-CTestInventory @('fixture') @('fixture', 'fixture') } 'Duplicate'
Rejects { Assert-CTestReport -Path $report -Expected @('fixture') -CTestExit 8 } 'CTest failed'
foreach ($change in @(
    @('<system-out>', '<skipped/><system-out>', 'skipped tests'),
    @('<system-out>', '<failure/><system-out>', 'failed and'),
    @('status="run"', 'status="notrun"', 'not executed'),
    @('PASS meaningful fixture', '-- SKIP symlink subcase', 'skipped subcase'),
    @('tests="1"', 'tests="2"', 'counts contradict')
)) {
    $valid.Replace($change[0], $change[1]) | Set-Content -Encoding utf8NoBOM $report
    Rejects { Assert-CTestReport -Path $report -Expected @('fixture') -CTestExit 0 } $change[2]
}
# Real CTest negative check: a required fixture is absent. Its failed runtime
# must remain rejected, even if a caller accidentally supplies exit zero.
New-Item -ItemType Directory -Path "$Work/project" | Out-Null
@'
cmake_minimum_required(VERSION 3.22)
project(negative_gate NONE)
enable_testing()
add_test(NAME fixture COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_CURRENT_SOURCE_DIR}/RequireFixture.cmake")
'@ | Set-Content -Encoding utf8NoBOM "$Work/project/CMakeLists.txt"
'file(READ "${CMAKE_CURRENT_LIST_DIR}/missing-fixture.bin" required)' | Set-Content -Encoding utf8NoBOM "$Work/project/RequireFixture.cmake"
& cmake -S "$Work/project" -B "$Work/negative-build" 1> "$Work/configure.log" 2>&1
if ($LASTEXITCODE -ne 0) { throw 'Negative gate setup failed.' }
& ctest --test-dir "$Work/negative-build" --no-tests=error --output-on-failure --output-junit "$Work/negative.xml" 1> "$Work/negative.log" 2>&1
$negativeExit = $LASTEXITCODE
Check ($negativeExit -ne 0) 'real missing-fixture CTest is nonzero'
Rejects { Assert-CTestReport -Path "$Work/negative.xml" -Expected @('fixture') -CTestExit 0 } 'failed and'
# The native failure above was expected and verified. GitHub's pwsh wrapper
# propagates LASTEXITCODE, so report the regression harness outcome explicitly.
$global:LASTEXITCODE = 0
Write-Output "CTest gate: $count executed, 0 failed, 0 skipped; negative CTest executed 1 intentionally failing fixture, rejected as expected. No inference."
