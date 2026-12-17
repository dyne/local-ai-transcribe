#Requires -Version 7.0
param([Parameter(Mandatory)][string]$Work)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
. "$PSScriptRoot/../../tools/native/InstalledPreferences.ps1"
if (Test-Path -LiteralPath $Work) { throw 'Use fresh fixture work.' }
foreach ($case in @('new','existing','failed-new','failed-existing','wrong-location')) {
    $caseRoot=Join-Path $Work $case
    $base=Join-Path $caseRoot 'native-user-base'
    $evidence=Join-Path $caseRoot 'evidence'
    New-Item -ItemType Directory -Path $base,$evidence | Out-Null
    $target=Join-Path $base 'local-ai/transcribe'
    $existing=$case -match 'existing$'
    if ($existing) { New-Item -ItemType Directory $target | Out-Null; [IO.File]::WriteAllText("$target/format",'prior settings') }
    $failed=$false
    try {
        $null=Invoke-InstalledPreferenceCheck $base $evidence {
            param($expected)
            if ($case -eq 'wrong-location') { New-Item -ItemType Directory "$caseRoot/unrelated/transcribe" | Out-Null; return }
            New-Item -ItemType Directory -Path $expected | Out-Null
            [IO.File]::WriteAllText("$expected/format",'observed settings')
            if ($case -match '^failed') { throw 'Synthetic launch failure' }
        }
    } catch { $failed=$true; $_ | Out-String | Set-Content "$caseRoot/error.txt" }
    if ($failed -ne ($case -match '^failed|^wrong')) { throw "Unexpected preference outcome: $case" }
    if ($existing) {
        if ([IO.File]::ReadAllText("$target/format") -cne 'prior settings') { throw 'Prior settings were not restored.' }
    } elseif (Test-Path -LiteralPath $target) { throw 'New native-user preference path was not isolated after observation.' }
    if ($case -ne 'wrong-location' -and [IO.File]::ReadAllText("$evidence/preferences-observed/format") -cne 'observed settings') { throw 'Observed preference evidence was lost.' }
}
'PASS 5 synthetic native preference path/preservation/failure fixtures.'
