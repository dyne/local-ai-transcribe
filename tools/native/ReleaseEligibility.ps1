# Pure, local validation. JSON approval records document decisions; their schema
# and hashes do not independently prove a human performed qualification.
function Get-ReleaseTargets {
    @(
        @{platform='linux-x86_64-musl'; os='Linux'; architecture='x86_64'; prefix='linux-x86_64-musl-gui-ON'; suite='musl-release/evidence/ctest'; archive='local-ai-transcribe-linux-x86_64-musl.tar.gz'},
        @{platform='windows-x64'; os='Windows'; architecture='x64'; prefix='production-windows-2025-gui-ON'; suite='production/evidence/ctest'; archive='local-ai-transcribe-windows-x64.zip'},
        @{platform='macos-arm64'; os='macOS'; architecture='arm64'; prefix='production-macos-15-gui-ON'; suite='production/evidence/ctest'; archive='local-ai-transcribe-macos-arm64.zip'},
        @{platform='macos-x86_64'; os='macOS'; architecture='x86_64'; prefix='production-macos-15-intel-gui-ON'; suite='production/evidence/ctest'; archive='local-ai-transcribe-macos-x86_64.zip'}
    )
}
function Get-ReleaseFile([string]$Root,[string]$Path) {
    $full=[IO.Path]::GetFullPath($Path)
    $relative=[IO.Path]::GetRelativePath([IO.Path]::GetFullPath($Root),$full).Replace('\','/')
    if ($relative -match '^\.\.(/|$)' -or [IO.Path]::IsPathRooted($relative)) { throw 'Evidence file leaves its bundle.' }
    $item=Get-Item -LiteralPath $full -Force
    if ($item -is [IO.DirectoryInfo]) { throw 'Evidence reference must be a regular file.' }
    while ($null -ne $item -and $item.FullName -cne [IO.Path]::GetFullPath($Root)) {
        if ($item.LinkType) { throw 'Evidence reference must not traverse a link.' }
        $parent=if($item -is [IO.DirectoryInfo]){$item.Parent}else{$item.Directory}
        $item=if($null -eq $parent){$null}else{Get-Item -LiteralPath $parent.FullName -Force}
    }
    return @{path=$relative; sha256=(Get-FileHash -LiteralPath $full -Algorithm SHA256).Hash.ToLowerInvariant()}
}
function Assert-ReleaseFile([string]$Root,$Reference) {
    if ($Reference.sha256 -cnotmatch '^[a-f0-9]{64}$' -or [IO.Path]::IsPathRooted($Reference.path) -or $Reference.path -match '(^|[/\\])\.\.([/\\]|$)') { throw 'Unsafe evidence reference.' }
    $full=Join-Path $Root $Reference.path
    $actual=Get-ReleaseFile $Root $full
    if ($actual.sha256 -cne $Reference.sha256) { throw "Evidence digest differs: $($Reference.path)" }
    return $full
}
function Assert-ReleaseMatrix([string]$Root,[string]$Revision,[string]$Repository,[string]$Version,[switch]$AllowSynthetic) {
    $matrix=Get-Content -Raw -LiteralPath "$Root/matrix.json" | ConvertFrom-Json
    if ($matrix.schemaVersion -ne 1 -or $matrix.sourceRevision -cne $Revision -or $matrix.repository -cne $Repository -or $matrix.version -cne $Version -or
        $matrix.modelFreeResult -cne 'success' -or $matrix.runId -notmatch '^[1-9][0-9]*$' -or $matrix.runAttempt -notmatch '^[1-9][0-9]*$') { throw 'Exact source/version/CI matrix is missing or failed.' }
    if ($matrix.kind -cne 'observed' -and -not ($AllowSynthetic -and $matrix.kind -ceq 'synthetic')) { throw 'Synthetic matrix cannot authorize publication.' }
    Import-Module "$PSScriptRoot/CTestGate.psm1" -Force
    $inventory=Get-Content -Raw "$PSScriptRoot/../../tests/native/ctest-inventory.json" | ConvertFrom-Json
    # Windows checkout may use CRLF. Preserve the producer's actual raw hash;
    # accept only encodings derived from this trusted source, never arbitrary
    # inventories. Exact selected identities are still checked against JUnit.
    $inventoryLF=[IO.File]::ReadAllText("$PSScriptRoot/../../tests/native/ctest-inventory.json").Replace("`r`n","`n")
    $sha=[Security.Cryptography.SHA256]::Create()
    try {
        $inventoryLFHash=[Convert]::ToHexString($sha.ComputeHash([Text.Encoding]::UTF8.GetBytes($inventoryLF))).ToLowerInvariant()
        $inventoryCRLFHash=[Convert]::ToHexString($sha.ComputeHash([Text.Encoding]::UTF8.GetBytes($inventoryLF.Replace("`n","`r`n")))).ToLowerInvariant()
    } finally { $sha.Dispose() }
    $assets=@{}; $packageInputs=@()
    if (@($matrix.targets).Count -ne 4) { throw 'Release requires exactly four desktop artifacts.' }
    foreach ($definition in Get-ReleaseTargets) {
        $matches=@($matrix.targets | Where-Object platform -CEQ $definition.platform)
        if ($matches.Count -ne 1) { throw 'Release target is absent or duplicated.' }
        $target=$matches[0]
        if ($target.applicationSHA256 -cnotmatch '^[a-f0-9]{64}$' -or $target.companionSHA256 -cnotmatch '^[a-f0-9]{64}$') { throw 'Installed executable identities are missing.' }
        $archive=Assert-ReleaseFile $Root $target.archive
        $checksum=Assert-ReleaseFile $Root $target.checksum
        if ($target.archive.path -cne "assets/$($definition.archive)" -or $target.checksum.path -cne "assets/$($definition.archive).sha256" -or
            [IO.Path]::GetFileName($archive) -cne $definition.archive -or [IO.File]::ReadAllText($checksum).Trim() -cne "$($target.archive.sha256)  $($definition.archive)") { throw 'Release archive naming/checksum differs.' }
        $assets[$definition.archive]=$target.archive.sha256
        $metadata=Get-Content -Raw (Assert-ReleaseFile $Root $target.metadata) | ConvertFrom-Json
        if ($metadata.sourceRevision -cne $Revision -or $metadata.platform -cne $definition.platform -or $metadata.gui -cne 'ON' -or $metadata.profile -cne 'production' -or $metadata.version -cne $Version) { throw 'Packaged source/profile/version differs.' }
        if ($definition.os -ceq 'Linux' -and ($metadata.action -cne 'abc4ba007dfe8305b78ca772445db4418090e64f' -or $metadata.toolchainSHA256 -cne '53d059be3b7ade7411c402fc57319400971490b4d4bc9b433a6f52e059c111ac')) { throw 'Linux distribution requires the approved static-x11 action/toolchain.' }
        $suite=Get-Content -Raw (Assert-ReleaseFile $Root $target.ctest) | ConvertFrom-Json
        $selection=Get-ModelFreeTestSelection -Manifest $inventory -Platform $definition.os -Profile production
        $allowedInventoryHashes=@($inventoryLFHash)
        if ($definition.os -ceq 'Windows') { $allowedInventoryHashes += $inventoryCRLFHash }
        if ($suite.sourceRevision -cne $Revision -or $suite.status -cne 'passed' -or $suite.gui -cne 'ON' -or $suite.profile -cne 'production' -or $suite.inventorySHA256 -cnotin $allowedInventoryHashes -or
            $suite.ctestExit -ne 0 -or $suite.counts.executed -ne @($selection.selected).Count -or $suite.counts.failed -ne 0 -or $suite.counts.skipped -ne 0) { throw 'Full exact model-free CTest evidence differs or failed.' }
        $null=Assert-CTestReport -Path (Assert-ReleaseFile $Root $target.junit) -Expected $selection.selected -CTestExit 0
        foreach ($size in @('1120-1','1120-2','460-1','460-2')) {
            if (-not @($target.captures | Where-Object { $_.path -match "/$size/idle[.]png$" }).Count) { throw "Missing native GUI capture: $size" }
        }
        foreach ($capture in $target.captures) { $null=Assert-ReleaseFile $Root $capture }
        $receipt=Get-Content -Raw (Assert-ReleaseFile $Root $target.installed) | ConvertFrom-Json
        $packageInput=$receipt.inputIdentity
        if ($receipt.sourceRevision -cne $Revision -or $receipt.qualifierRevision -cne $Revision -or $receipt.platform -cne $definition.platform -or $receipt.archiveSHA256 -cne $target.archive.sha256 -or $receipt.realModel -ne $false -or
            $packageInput.sourceRevision -cne $Revision -or $packageInput.platform -cne $definition.platform -or $packageInput.archiveSHA256 -cne $target.archive.sha256 -or $packageInput.repository -cne $Repository -or
            $packageInput.runId -cne $matrix.runId -or $packageInput.runAttempt -cne $matrix.runAttempt -or $packageInput.artifactId -le 0 -or $packageInput.artifactDigest -cnotmatch '^sha256:[a-f0-9]{64}$' -or
            $packageInput.artifactName -cne "$($definition.prefix)-$Revision-$($matrix.runAttempt)") { throw 'Installed receipt/input belongs to another source, run or archive.' }
        $packageInputs += $packageInput
        $expectedChecks=@('help','devices','converter-help','converter','gui')
        if ($definition.os -cne 'Linux') { $expectedChecks += 'native-preferences-base' }
        if (@($receipt.checks).Count -ne $expectedChecks.Count) { throw 'Installed process check inventory differs.' }
        foreach ($name in $expectedChecks) {
            $check=@($receipt.checks | Where-Object name -CEQ $name)
            if ($check.Count -ne 1) { throw 'Installed process check is missing or duplicated.' }
            if ($name -ceq 'gui') {
                if (-not $check[0].boundedIdle -or -not $check[0].stayedLive -or -not $check[0].preferenceDirectoryReady) { throw 'Installed GUI readiness failed.' }
            } elseif ($check[0].exit -ne 0 -or $check[0].stayedLive) { throw 'Installed entrypoint failed.' }
        }
        foreach ($reference in $target.runtimeEvidence) { $null=Assert-ReleaseFile $Root $reference }
        if (@($target.runtimeEvidence).Count -lt 3) { throw 'Installed runtime evidence is incomplete.' }
        $readiness=@($target.runtimeEvidence | Where-Object { $_.path -match '/gui-readiness[.]json$' })
        if ($readiness.Count -ne 1) { throw 'Installed GUI readiness receipt is missing.' }
        $ready=Get-Content -Raw (Assert-ReleaseFile $Root $readiness[0]) | ConvertFrom-Json
        if (-not $ready.directoryCreated -or $ready.exited -or $ready.idleSeconds -lt 3 -or $ready.startupDeadlineSeconds -gt 30) { throw 'Installed GUI readiness receipt failed.' }
        $inputFiles=@($target.runtimeEvidence | Where-Object { $_.path -match '/build-input[.]json$' })
        if ($inputFiles.Count -ne 1) { throw 'Installed artifact input receipt is missing.' }
        $recordedInput=Get-Content -Raw (Assert-ReleaseFile $Root $inputFiles[0]) | ConvertFrom-Json
        foreach ($field in @('sourceRevision','platform','archiveSHA256','repository','runId','runAttempt','artifactId','artifactDigest','artifactName')) {
            if ($recordedInput.$field -cne $packageInput.$field) { throw 'Installed artifact input receipt contradicts its summary.' }
        }
        if ($definition.os -ceq 'Linux') {
            foreach ($binary in @(@('local-ai-transcribe',$target.applicationSHA256),@('srt2txt',$target.companionSHA256))) {
                $elf=@($target.runtimeEvidence | Where-Object { $_.path -match "/$($binary[0])[.]elf[.]txt$" })
                if ($elf.Count -ne 1) { throw 'Installed static ELF evidence is absent.' }
                $facts=[IO.File]::ReadAllText((Assert-ReleaseFile $Root $elf[0]))
                if ($facts -notmatch "^binarySHA256=$($binary[1])" -or $facts -notmatch 'Advanced Micro Devices X86-64' -or $facts -match 'INTERP|NEEDED|GLIBC_') { throw 'Installed ELF identity/static contract differs.' }
            }
        }
    }
    # Generate the public manifest from the four verified archives. Stable order
    # and LF endings keep its digest identical across publication retries.
    $rows = foreach ($name in ($assets.Keys | Sort-Object -CaseSensitive)) {
        "$($assets[$name])  $name"
    }
    $manifest = [Text.Encoding]::ASCII.GetBytes(($rows -join "`n") + "`n")
    $sha = [Security.Cryptography.SHA256]::Create()
    try { $assets['SHA256SUMS'] = [Convert]::ToHexString($sha.ComputeHash($manifest)).ToLowerInvariant() }
    finally { $sha.Dispose() }
    return @{matrix=$matrix; matrixSHA256=(Get-FileHash "$Root/matrix.json").Hash.ToLowerInvariant(); assets=$assets; manifest=$manifest; inputs=$packageInputs}
}
function Assert-PublicationRun($Run, $Matrix, [string]$RunId, [string]$RunAttempt, [string]$EvidenceAttempt, [string]$Event) {
    # The publisher is the last job in the live workflow. Its successful
    # qualification dependency supplies the bundle attempt, even on a job retry.
    if ($Matrix.kind -cne 'observed' -or $Matrix.runId -cne $RunId -or $Matrix.runAttempt -cne $EvidenceAttempt -or
        $EvidenceAttempt -cnotmatch '^[1-9][0-9]*$' -or [long]$EvidenceAttempt -gt [long]$RunAttempt -or
        [string]$Run.id -cne $RunId -or [string]$Run.run_attempt -cne $RunAttempt -or
        $Run.status -cne 'in_progress' -or $Run.head_sha -cne $Matrix.sourceRevision -or
        $Run.head_branch -cne 'main' -or $Run.event -cne $Event -or $Event -cnotin @('push','workflow_dispatch') -or
        $Run.path -cne '.github/workflows/build-and-release.yaml') {
        throw 'Evidence must come from the successful qualification job of this main release workflow.'
    }
}

# Optional review records support human inference claims independently of publication.
function Test-ReviewedQualification([string]$Root,[string]$Revision,[string]$Repository,[string]$Version,[switch]$AllowSynthetic) {
    if ($Revision -cnotmatch '^[a-f0-9]{40}$' -or $Version -cnotmatch '^v(0|[1-9][0-9]*)[.](0|[1-9][0-9]*)[.](0|[1-9][0-9]*)$') { throw 'An exact SHA and semantic release version are required.' }
    $result=Assert-ReleaseMatrix $Root $Revision $Repository $Version -AllowSynthetic:$AllowSynthetic
    $review=Get-Content -Raw "$Root/terminal-review.json" | ConvertFrom-Json
    $human=Get-Content -Raw "$Root/human-qualification.json" | ConvertFrom-Json
    $authorization=Get-Content -Raw "$Root/release-authorization.json" | ConvertFrom-Json
    foreach ($approval in @($review,$human,$authorization)) {
        if ($approval.sourceRevision -cne $Revision -or $approval.matrixSHA256 -cne $result.matrixSHA256 -or $approval.approved -isnot [bool] -or $approval.approved -ne $true -or [string]::IsNullOrWhiteSpace($approval.author)) { throw 'Missing approval or approval identity differs.' }
        $null=Assert-ReleaseFile $Root $approval.evidence
    }
    if ($review.kind -cne 'terminal-review' -or $human.kind -cne 'post-review-human-qualification' -or $authorization.kind -cne 'separate-public-release-authorization' -or
        [DateTimeOffset]$human.completedAt -le [DateTimeOffset]$review.completedAt -or [DateTimeOffset]$authorization.completedAt -le [DateTimeOffset]$human.completedAt) { throw 'Review, human qualification and separate authorization must occur in that order.' }
    if ($human.checklistComplete -ne $true -or $human.unresolvedAdvisoryAccepted -ne $true -or @($human.targets).Count -ne 4) { throw 'Human qualification checklist/exposure decision is incomplete.' }
    foreach ($target in $result.matrix.targets) {
        $definition=Get-ReleaseTargets | Where-Object platform -CEQ $target.platform
        $qualified=@($human.targets | Where-Object platform -CEQ $target.platform)
        if ($qualified.Count -ne 1 -or $qualified[0].archiveSHA256 -cne $target.archive.sha256 -or @($qualified[0].records).Count -lt 2) { throw 'Human evidence belongs to another installed artifact.' }
        $coverage=@()
        foreach ($reference in $qualified[0].records) {
            $recordPath=Assert-ReleaseFile $Root $reference
            if (-not (Test-Json -Json (Get-Content -Raw $recordPath) -SchemaFile "$PSScriptRoot/../../tests/reference/production-qualification-v1.schema.json" -ErrorAction SilentlyContinue)) { throw 'Human process record does not meet the versioned schema.' }
            $record=Get-Content -Raw $recordPath | ConvertFrom-Json
            if ($record.reviewedSource -cne $Revision -or $record.artifact.packageSha256 -cne $target.archive.sha256 -or $record.artifact.applicationSha256 -cne $target.applicationSHA256 -or $record.artifact.companionSha256 -cne $target.companionSHA256 -or
                $record.platform.os -cne $definition.os -or $record.platform.architecture -cne $definition.architecture -or $record.metrics.qualityPassed -ne $true -or $record.metrics.exit -ne 0 -or @($record.metrics.failures).Count -or
                [DateTimeOffset]$record.observedAt -le [DateTimeOffset]$review.completedAt -or [DateTimeOffset]$record.observedAt -gt [DateTimeOffset]$human.completedAt -or
                $record.metrics.wer -gt 0.15 -or $record.metrics.cer -gt 0.10 -or $record.metrics.boundaryErrorSeconds -gt 1 -or $record.metrics.peakResidentBytes -gt 4294967296 -or $record.metrics.elapsedSeconds -gt 360 -or -not $record.run.offline -or
                [Math]::Abs($record.metrics.rtf - $record.metrics.elapsedSeconds / $record.fixture.durationSeconds) -gt 0.000001) { throw 'Human process record failed, predates review or has another candidate identity.' }
            if (($record.run.case -ceq 'cold' -and $record.metrics.elapsedSeconds -gt 300) -or ($record.run.case -in @('warm','offline') -and $record.metrics.elapsedSeconds -gt 120)) { throw 'Human timing threshold failed.' }
            $coverage += "$($record.model.tier)/$($record.run.case)/$($record.settings.format)"
        }
        foreach ($tier in @('tiny','large-v3-turbo')) { foreach ($case in @('cold','warm','offline','stop-resume','batch','multilingual','short-tail')) { foreach ($format in @('srt','txt')) {
            if ("$tier/$case/$format" -cnotin $coverage) { throw "Missing human qualification: $($target.platform)/$tier/$case/$format" }
        } } }
    }
    return $result
}
function Get-ReleasePublicationPlan($Eligibility,[string]$Revision,[string]$Version,$State) {
    if ($State.tag -and ($State.tag.type -cne 'commit' -or $State.tag.sha -cne $Revision)) { throw 'Immutable release tag differs.' }
    $operations=@()
    if ($State.release) {
        if ($State.release.version -cne $Version -or $State.release.sourceRevision -cne $Revision) { throw 'Existing draft/public release identity differs.' }
        $names=[Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
        foreach ($asset in $State.release.assets) {
            if (-not $names.Add($asset.name)) { throw 'Duplicate release asset.' }
            if (-not $Eligibility.assets.ContainsKey($asset.name) -or $asset.sha256 -cne $Eligibility.assets[$asset.name]) { throw 'Existing release asset differs; never overwrite it.' }
        }
        if (-not $State.release.draft -and (-not $State.tag -or @($State.release.assets).Count -ne $Eligibility.assets.Count)) { throw 'Existing public release is incomplete.' }
        if (-not $State.release.draft) { return @('verify-existing-public-read-only') }
    }
    if (-not $State.tag) { $operations += 'create-exact-lightweight-tag' }
    if (-not $State.release) { $operations += 'create-draft' }
    $operations += @('upload-only-missing-matching-assets','verify-all-assets-and-tag','publish-verified-draft')
    return $operations
}
