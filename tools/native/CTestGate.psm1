#Requires -Version 7.0
Set-StrictMode -Version Latest

function Assert-CTestInventory([string[]]$Expected, [string[]]$Actual) {
    if ($Expected.Count -eq 0 -or $Actual.Count -eq 0) { throw 'CTest inventory must be nonempty.' }
    foreach ($names in @($Expected, $Actual)) {
        if (@($names | Group-Object -CaseSensitive | Where-Object Count -GT 1).Count) { throw 'Duplicate CTest identity.' }
    }
    $different = @(Compare-Object -ReferenceObject $Expected -DifferenceObject $Actual -CaseSensitive)
    if ($different.Count) { throw "CTest inventory mismatch: $($different | ForEach-Object { "$($_.SideIndicator)$($_.InputObject)" } | Join-String -Separator ', ')" }
}

function Assert-CTestReport {
    param([Parameter(Mandatory)][string]$Path, [string[]]$Expected, [Parameter(Mandatory)][int]$CTestExit)
    [xml]$xml = [IO.File]::ReadAllText($Path)
    if ($xml.DocumentElement.LocalName -ne 'testsuite') { throw 'Unsupported CTest JUnit root.' }
    $cases = @($xml.SelectNodes('/testsuite/testcase'))
    Assert-CTestInventory $Expected @($cases | ForEach-Object { $_.GetAttribute('name') })
    $failed = @($xml.SelectNodes('/testsuite/testcase/failure | /testsuite/testcase/error')).Count
    $skipped = @($xml.SelectNodes('/testsuite/testcase/skipped')).Count
    if ($CTestExit -ne 0) { throw "CTest failed with exit $CTestExit ($failed failure elements)." }
    if ($failed -gt 0 -or $skipped -gt 0) { throw "CTest report has $failed failed and $skipped skipped tests." }
    foreach ($case in $cases) {
        if ($case.GetAttribute('status') -ne 'run') { throw "CTest identity was not executed: $($case.GetAttribute('name'))" }
        if ($case.InnerText -match '(?m)^(?:-- )?SKIP[: ]') { throw "Unexpected skipped subcase: $($case.GetAttribute('name'))" }
    }
    $suite = $xml.DocumentElement
    if ($suite.GetAttribute('tests') -ne [string]$cases.Count -or $suite.GetAttribute('failures') -ne '0' -or $suite.GetAttribute('skipped') -ne '0' -or $suite.GetAttribute('disabled') -ne '0') {
        throw 'CTest JUnit counts contradict executed identities.'
    }
    return [pscustomobject]@{executed = $cases.Count; passed = $cases.Count; failed = 0; skipped = 0}
}
function Get-ModelFreeTestSelection {
    param([Parameter(Mandatory)]$Manifest,
        [ValidateSet('Linux','Windows','macOS')][string]$Platform,
        [ValidateSet('local-preview','production','legacy-windows')][string]$Profile)
    if ($Manifest.schemaVersion -ne 2) { throw 'Unsupported test inventory schema.' }
    if ($Profile -eq 'legacy-windows' -and $Platform -ne 'Windows') { throw 'Legacy profile requires Windows.' }
    [string[]]$registered = @($Manifest.groups.common) + @($Manifest.groups.gui)
    if ($Profile -eq 'production') { $registered += $Manifest.groups.production }
    if ($Platform -ne 'Windows') { $registered += $Manifest.groups.posix }
    if ($Platform -eq 'Linux') {
        $registered += $Manifest.groups.linux
        if ($Profile -eq 'local-preview') { $registered += $Manifest.groups.linuxPreview }
    }
    $registered = @($registered | Sort-Object -CaseSensitive)
    Assert-CTestInventory $registered $registered
    $excluded = @(if ($Platform -eq 'macOS') { $Manifest.exclusions.macOS })
    [string[]]$names = @($excluded | ForEach-Object name)
    if (@($names | Group-Object -CaseSensitive | Where-Object Count -GT 1).Count) { throw 'Duplicate excluded test identity.' }
    foreach ($entry in $excluded) {
        if ($entry.name -notmatch '^[a-z0-9_]+$' -or $entry.name -cnotin $registered -or
            -not $entry.reason -or -not $entry.owner -or @($entry.sourceEvidence).Count -eq 0) {
            throw 'Invalid or unregistered platform exclusion.'
        }
    }
    [string[]]$selected = @($registered | Where-Object { $_ -cnotin $names })
    if ($selected.Count -eq 0) { throw 'Applicable CTest inventory must be nonempty.' }
    return [pscustomobject]@{registered = $registered; selected = $selected; exclusions = $excluded}
}
function Get-CTestRuntimePaths($Inventory, [ValidateSet('PATH','DYLD_LIBRARY_PATH')][string]$Variable = 'PATH') {
    $help = @($Inventory.tests | Where-Object name -CEQ 'cli_help')
    if ($help.Count -ne 1) { throw 'Application runtime context requires exactly one cli_help identity.' }
    $context = @($help[0].properties | Where-Object name -CEQ 'ENVIRONMENT_MODIFICATION')
    if ($context.Count -ne 1) { throw 'Application runtime context is missing.' }
    $prefix = "$Variable=path_list_prepend:"
    foreach ($operation in $context[0].value) {
        if (-not $operation.StartsWith($prefix) -or $operation.Length -eq $prefix.Length) { throw 'Unsupported application runtime environment operation.' }
        $operation.Substring($prefix.Length)
    }
}
Export-ModuleMember -Function Assert-CTestInventory, Assert-CTestReport, Get-CTestRuntimePaths, Get-ModelFreeTestSelection
