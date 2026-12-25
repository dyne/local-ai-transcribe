#Requires -Version 7.0
# Synthetic evidence only: no application, media, model, gh or network call.
param([Parameter(Mandatory)][string]$Work)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
. "$PSScriptRoot/../../tools/native/ReleaseEligibility.ps1"
Import-Module "$PSScriptRoot/../../tools/native/CTestGate.psm1" -Force
if (Test-Path -LiteralPath $Work) { throw 'Use fresh release-contract work.' }
$revision='1'*40; $repository='example/synthetic'; $version='v4.0.0'; $baseline="$Work/baseline"
New-Item -ItemType Directory "$baseline/assets" | Out-Null
function Write-Json([string]$Path,$Value) { $Value | ConvertTo-Json -Depth 20 | Set-Content -LiteralPath $Path -Encoding utf8NoBOM }
function Ref([string]$Root,[string]$Path) { Get-ReleaseFile $Root $Path }
& "$PSScriptRoot/ProductionQualification.ps1" -Work "$Work/schema" > "$Work/schema.log"
$template=Get-Content -Raw "$Work/schema/synthetic-schema-record.json" | ConvertFrom-Json -AsHashtable
$inventory=Get-Content -Raw "$PSScriptRoot/ctest-inventory.json" | ConvertFrom-Json
$inventoryLF=[IO.File]::ReadAllText("$PSScriptRoot/ctest-inventory.json").Replace("`r`n","`n")
$hashAlgorithm=[Security.Cryptography.SHA256]::Create()
try { $inventorySHA=[Convert]::ToHexString($hashAlgorithm.ComputeHash([Text.Encoding]::UTF8.GetBytes($inventoryLF))).ToLowerInvariant() }
finally { $hashAlgorithm.Dispose() }
# Installed checks and release assembly use the production build label.
$arm = Get-ReleaseTargets | Where-Object { $_.platform -eq "macos-arm64" }
if ($arm.prefix -cne "production-macos-15-gui-ON") { throw "Arm64 artifact prefix must match the production build." }
$intel = Get-ReleaseTargets | Where-Object { $_.platform -eq 'macos-x86_64' }
if ($intel.prefix -cne 'production-macos-15-intel-gui-ON') { throw 'Intel artifact prefix must match the production build.' }
$targets=@(); $humanTargets=@()
foreach ($definition in Get-ReleaseTargets) {
    $directory="$baseline/$($definition.platform)"
    New-Item -ItemType Directory $directory | Out-Null
    [IO.File]::WriteAllText("$baseline/assets/$($definition.archive)","SYNTHETIC archive, never execute: $($definition.platform)")
    $archive=Ref $baseline "$baseline/assets/$($definition.archive)"
    "$($archive.sha256)  $($definition.archive)" | Set-Content -Encoding utf8NoBOM "$baseline/assets/$($definition.archive).sha256"
    $metadata=@{sourceRevision=$revision;profile='production';gui='ON';platform=$definition.platform;version=$version;action='abc4ba007dfe8305b78ca772445db4418090e64f';toolchainSHA256='53d059be3b7ade7411c402fc57319400971490b4d4bc9b433a6f52e059c111ac'}
    Write-Json "$directory/release.json" $metadata
    $selection=Get-ModelFreeTestSelection $inventory $definition.os production
    $cases=@($selection.selected | ForEach-Object { "<testcase name=`"$_`" status=`"run`"/>" }) -join ''
    [IO.File]::WriteAllText("$directory/ctest.xml","<testsuite tests=`"$($selection.selected.Count)`" failures=`"0`" skipped=`"0`" disabled=`"0`">$cases</testsuite>")
    Write-Json "$directory/ctest.json" @{sourceRevision=$revision;status='passed';gui='ON';profile='production';inventorySHA256=$inventorySHA;ctestExit=0;counts=@{executed=$selection.selected.Count;failed=0;skipped=0}}
    $captures=@()
    foreach ($size in @('1120-1','1120-2','460-1','460-2')) {
        New-Item -ItemType Directory "$directory/$size" | Out-Null
        [IO.File]::WriteAllText("$directory/$size/idle.png",'SYNTHETIC capture identity, not an image')
        $captures += Ref $baseline "$directory/$size/idle.png"
    }
    $checks=@('help','devices','converter-help','converter','gui')
    if ($definition.os -cne 'Linux') { $checks += 'native-preferences-base' }
    $processChecks=@($checks | ForEach-Object { @{name=$_;exit=0;boundedIdle=($_ -ceq 'gui');stayedLive=($_ -ceq 'gui');preferenceDirectoryReady=$true} })
    $packageInput=@{sourceRevision=$revision;platform=$definition.platform;archiveSHA256=$archive.sha256;repository=$repository;runId='12';runAttempt='1';artifactId=123;artifactDigest=('sha256:'+('2'*64));artifactName="$($definition.prefix)-$revision-1"}
    Write-Json "$directory/installed.json" @{sourceRevision=$revision;qualifierRevision=$revision;platform=$definition.platform;archiveSHA256=$archive.sha256;realModel=$false;inputIdentity=$packageInput;checks=$processChecks}
    Write-Json "$directory/gui-readiness.json" @{directoryCreated=$true;exited=$false;idleSeconds=3;startupDeadlineSeconds=30}
    Write-Json "$directory/build-input.json" $packageInput
    Write-Json "$directory/preference-directories.json" @{synthetic=$true}
    $target=@{platform=$definition.platform;applicationSHA256=('3'*64);companionSHA256=('4'*64);archive=$archive;checksum=(Ref $baseline "$baseline/assets/$($definition.archive).sha256");metadata=(Ref $baseline "$directory/release.json");ctest=(Ref $baseline "$directory/ctest.json");junit=(Ref $baseline "$directory/ctest.xml");captures=$captures;installed=(Ref $baseline "$directory/installed.json");runtimeEvidence=@((Ref $baseline "$directory/gui-readiness.json"),(Ref $baseline "$directory/build-input.json"),(Ref $baseline "$directory/preference-directories.json"))}
    if ($definition.os -ceq 'Linux') {
        foreach ($binary in @(@('local-ai-transcribe',$target.applicationSHA256),@('srt2txt',$target.companionSHA256))) {
            [IO.File]::WriteAllText("$directory/$($binary[0]).elf.txt","binarySHA256=$($binary[1])`nSYNTHETIC static contract, never an executed ELF; Advanced Micro Devices X86-64`n")
            $target.runtimeEvidence += Ref $baseline "$directory/$($binary[0]).elf.txt"
        }
    }
    $targets += $target
    $records=@()
    foreach ($tier in @('tiny','large-v3-turbo')) { foreach ($case in @('cold','warm','offline','stop-resume','batch','multilingual','short-tail')) { foreach ($format in @('srt','txt')) {
        $record=$template | ConvertTo-Json -Depth 20 | ConvertFrom-Json -AsHashtable
        $record.reviewedSource=$revision; $record.observedAt='2026-12-16T00:02:00Z'
        $record.artifact.packageSha256=$archive.sha256; $record.artifact.applicationSha256=$target.applicationSHA256; $record.artifact.companionSha256=$target.companionSHA256
        $record.platform.os=$definition.os; $record.platform.architecture=$definition.architecture; $record.run.case=$case; $record.settings.format=$format
        if ($tier -ceq 'tiny') { $record.model=@{tier='tiny';selector='ggerganov/whisper.cpp@5359861c739e955e79d9a303bcbc70fb988958b1/ggml-tiny.bin';sha256='be07e048e1e599ad46341c8d2a135645097a538221678b7acdd1b1919c6e1b21';bytes=77691713;format='GGML-F16'} }
        $recordPath="$directory/human-$tier-$case-$format.json"
        Write-Json $recordPath $record
        $records += Ref $baseline $recordPath
    } } }
    $humanTargets += @{platform=$definition.platform;archiveSHA256=$archive.sha256;records=$records}
}
Write-Json "$baseline/matrix.json" @{schemaVersion=1;kind='synthetic';sourceRevision=$revision;repository=$repository;version=$version;modelFreeResult='success';runId='12';runAttempt='1';targets=$targets}
[IO.File]::WriteAllText("$baseline/decision.txt",'SYNTHETIC fixture only; no review, human run or authority exists.')
$matrixSHA=(Get-FileHash "$baseline/matrix.json").Hash.ToLowerInvariant()
foreach ($entry in @(@('terminal-review','terminal-review','00:01'),@('human-qualification','post-review-human-qualification','00:03'),@('release-authorization','separate-public-release-authorization','00:04'))) {
    $approval=@{kind=$entry[1];author='SYNTHETIC fixture, never a real decision';approved=$true;sourceRevision=$revision;matrixSHA256=$matrixSHA;completedAt="2026-12-16T$($entry[2]):00Z";evidence=(Ref $baseline "$baseline/decision.txt")}
    if ($entry[0] -ceq 'human-qualification') { $approval.checklistComplete=$true; $approval.unresolvedAdvisoryAccepted=$true; $approval.targets=$humanTargets }
    Write-Json "$baseline/$($entry[0]).json" $approval
}
$results=[Collections.Generic.List[object]]::new()
$eligibility=Test-ReviewedQualification $baseline $revision $repository $version -AllowSynthetic
$results.Add(@{name='complete-synthetic-dry-run';passed=$true})
$crlfRoot="$Work/windows-crlf-inventory"
Copy-Item -LiteralPath $baseline -Destination $crlfRoot -Recurse
$crlfMatrix=Get-Content -Raw "$crlfRoot/matrix.json"|ConvertFrom-Json -AsHashtable
$windowsTarget=$crlfMatrix.targets|Where-Object platform -CEQ 'windows-x64'
$windowsSuitePath="$crlfRoot/$($windowsTarget.ctest.path)"
$windowsSuite=Get-Content -Raw $windowsSuitePath|ConvertFrom-Json -AsHashtable
$canonicalInventory=[IO.File]::ReadAllText("$PSScriptRoot/ctest-inventory.json").Replace("`r`n","`n")
$crlfInventory="$crlfRoot/native-windows-inventory.json"
[IO.File]::WriteAllText($crlfInventory,$canonicalInventory.Replace("`n","`r`n"),[Text.UTF8Encoding]::new($false))
$windowsSuite.inventorySHA256=(Get-FileHash $crlfInventory).Hash.ToLowerInvariant()
Write-Json $windowsSuitePath $windowsSuite
$windowsTarget.ctest=Ref $crlfRoot $windowsSuitePath
Write-Json "$crlfRoot/matrix.json" $crlfMatrix
$null=Assert-ReleaseMatrix $crlfRoot $revision $repository $version -AllowSynthetic
$results.Add(@{name='native-windows-crlf-inventory-raw-hash';passed=$true})
function Reject([string]$Name,[scriptblock]$Mutation,[string]$Expected) {
    $root="$Work/$Name"
    Copy-Item -LiteralPath $baseline -Destination $root -Recurse
    & $Mutation $root
    $failed=$false
    try { $null=Test-ReviewedQualification $root $revision $repository $version -AllowSynthetic }
    catch { $failed=$true; $_ | Out-String | Set-Content "$root/rejection.txt"; if ($_.Exception.Message -notmatch $Expected) { throw "Wrong denial for $Name`: $($_.Exception.Message)" } }
    if (-not $failed) { throw "Release gate accepted $Name" }
    $results.Add(@{name=$Name;passed=$true})
}
function Save-Matrix([string]$Root,$Matrix) {
    Write-Json "$Root/matrix.json" $Matrix
    $sha=(Get-FileHash "$Root/matrix.json").Hash.ToLowerInvariant()
    foreach ($name in @('terminal-review','human-qualification','release-authorization')) {
        $approval=Get-Content -Raw "$Root/$name.json" | ConvertFrom-Json -AsHashtable
        $approval.matrixSHA256=$sha; Write-Json "$Root/$name.json" $approval
    }
}
Reject 'failed-matrix' {param($root) $m=Get-Content -Raw "$root/matrix.json"|ConvertFrom-Json -AsHashtable;$m.modelFreeResult='failure';Save-Matrix $root $m} 'matrix is missing or failed'
Reject 'wrong-source' {param($root) $m=Get-Content -Raw "$root/matrix.json"|ConvertFrom-Json -AsHashtable;$m.sourceRevision='9'*40;Save-Matrix $root $m} 'matrix is missing or failed'
Reject 'missing-target' {param($root) $m=Get-Content -Raw "$root/matrix.json"|ConvertFrom-Json -AsHashtable;$m.targets=@($m.targets|Select-Object -First 3);Save-Matrix $root $m} 'four desktop artifacts'
Reject 'changed-archive' {param($root) Add-Content "$root/assets/local-ai-transcribe-windows-x64.zip" 'changed'} 'Evidence digest differs'
Reject 'invalid-internal-sidecar' {
    param($root)
    $m = Get-Content -Raw "$root/matrix.json" | ConvertFrom-Json -AsHashtable
    $path = "$root/$($m.targets[0].checksum.path)"
    Set-Content -LiteralPath $path -Value ('0' * 64)
    $m.targets[0].checksum = Ref $root $path
    Save-Matrix $root $m
} 'archive naming/checksum differs'
Reject 'historical-installed-source' {param($root) $m=Get-Content -Raw "$root/matrix.json"|ConvertFrom-Json -AsHashtable;$p="$root/$($m.targets[0].installed.path)";$r=Get-Content -Raw $p|ConvertFrom-Json -AsHashtable;$r.sourceRevision='9'*40;Write-Json $p $r;$m.targets[0].installed=Ref $root $p;Save-Matrix $root $m} 'another source, run or archive'
Reject 'historical-installed-run' {param($root) $m=Get-Content -Raw "$root/matrix.json"|ConvertFrom-Json -AsHashtable;$p="$root/$($m.targets[0].installed.path)";$r=Get-Content -Raw $p|ConvertFrom-Json -AsHashtable;$r.inputIdentity.runId='99';Write-Json $p $r;$m.targets[0].installed=Ref $root $p;Save-Matrix $root $m} 'another source, run or archive'
Reject 'failed-ctest' {param($root) $m=Get-Content -Raw "$root/matrix.json"|ConvertFrom-Json -AsHashtable;$p="$root/$($m.targets[0].ctest.path)";$r=Get-Content -Raw $p|ConvertFrom-Json -AsHashtable;$r.counts.failed=1;Write-Json $p $r;$m.targets[0].ctest=Ref $root $p;Save-Matrix $root $m} 'CTest evidence differs or failed'
Reject 'wrong-inventory-content' {param($root) $m=Get-Content -Raw "$root/matrix.json"|ConvertFrom-Json -AsHashtable;$p="$root/$($m.targets[1].ctest.path)";$r=Get-Content -Raw $p|ConvertFrom-Json -AsHashtable;$r.inventorySHA256='9'*64;Write-Json $p $r;$m.targets[1].ctest=Ref $root $p;Save-Matrix $root $m} 'CTest evidence differs or failed'
Reject 'missing-capture' {param($root) $m=Get-Content -Raw "$root/matrix.json"|ConvertFrom-Json -AsHashtable;$m.targets[0].captures=@($m.targets[0].captures|Select-Object -Skip 1);Save-Matrix $root $m} 'Missing native GUI capture'
Reject 'missing-review' {param($root) Remove-Item "$root/terminal-review.json"} 'does not exist'
Reject 'missing-human' {param($root) Remove-Item "$root/human-qualification.json"} 'does not exist'
Reject 'missing-authorization' {param($root) Remove-Item "$root/release-authorization.json"} 'does not exist'
Reject 'approval-digest' {param($root) $r=Get-Content -Raw "$root/human-qualification.json"|ConvertFrom-Json -AsHashtable;$r.matrixSHA256='9'*64;Write-Json "$root/human-qualification.json" $r} 'approval identity differs'
Reject 'authorization-before-human' {param($root) $r=Get-Content -Raw "$root/release-authorization.json"|ConvertFrom-Json -AsHashtable;$r.completedAt='2026-12-16T00:00:00Z';Write-Json "$root/release-authorization.json" $r} 'must occur in that order'
Reject 'human-wrong-artifact' {param($root) $r=Get-Content -Raw "$root/human-qualification.json"|ConvertFrom-Json -AsHashtable;$r.targets[0].archiveSHA256='9'*64;Write-Json "$root/human-qualification.json" $r} 'another installed artifact'
Reject 'human-missing-tier' {param($root) $r=Get-Content -Raw "$root/human-qualification.json"|ConvertFrom-Json -AsHashtable;$r.targets[0].records=@($r.targets[0].records|Where-Object path -NotMatch 'large-v3-turbo');Write-Json "$root/human-qualification.json" $r} 'Missing human qualification'
Reject 'human-failed-metric' {param($root) $r=Get-Content -Raw "$root/human-qualification.json"|ConvertFrom-Json -AsHashtable;$p="$root/$($r.targets[0].records[0].path)";$record=Get-Content -Raw $p|ConvertFrom-Json -AsHashtable;$record.metrics.wer=0.9;Write-Json $p $record;$r.targets[0].records[0]=Ref $root $p;Write-Json "$root/human-qualification.json" $r} 'Human process record failed'
$plan=@(Get-ReleasePublicationPlan $eligibility $revision $version @{tag=$null;release=$null})
if ('create-exact-lightweight-tag' -notin $plan -or 'publish-verified-draft' -notin $plan) { throw 'Successful dry-run plan incomplete.' }
$results.Add(@{name='new-draft-plan';passed=$true})
$archives = @(Get-ReleaseTargets | ForEach-Object { $_.archive } | Sort-Object -CaseSensitive)
$expectedAssets = @($archives) + 'SHA256SUMS'
if ($eligibility.assets.Count -ne 5 -or @($eligibility.assets.Keys | Where-Object { $_ -cnotin $expectedAssets }).Count) {
    throw 'Public release must contain four archives and the single SHA256SUMS manifest.'
}
$rows = foreach ($name in $archives) {
    "$((Ref $baseline "$baseline/assets/$name").sha256)  $name"
}
$expectedManifest = ($rows -join "`n") + "`n"
if ([Text.Encoding]::ASCII.GetString($eligibility.manifest) -cne $expectedManifest) {
    throw 'The public manifest must list each verified archive exactly once in filename order.'
}
[IO.File]::WriteAllBytes("$Work/SHA256SUMS", $eligibility.manifest)
if ((Ref $Work "$Work/SHA256SUMS").sha256 -cne $eligibility.assets['SHA256SUMS']) {
    throw 'The published manifest digest does not match the bytes to upload.'
}
$results.Add(@{name='single-public-checksum-manifest';passed=$true})
foreach ($state in @(@{tag=@{type='commit';sha=('9'*40)};release=$null},@{tag=$null;release=@{version=$version;sourceRevision=$revision;draft=$true;assets=@(@{name='unexpected';sha256=('9'*64)})}},@{tag=$null;release=@{version=$version;sourceRevision=$revision;draft=$true;assets=@(@{name='local-ai-transcribe-windows-x64.zip';sha256=('9'*64)})}})) {
    $failed=$false;try{$null=Get-ReleasePublicationPlan $eligibility $revision $version $state}catch{$failed=$true}
    if(-not $failed){throw 'Immutable tag/asset check accepted a conflict.'};$results.Add(@{name='immutable-conflict';passed=$true})
}
$allAssets=@($eligibility.assets.Keys|ForEach-Object {@{name=$_;sha256=$eligibility.assets[$_]}})
$public=@(Get-ReleasePublicationPlan $eligibility $revision $version @{tag=@{type='commit';sha=$revision};release=@{version=$version;sourceRevision=$revision;draft=$false;assets=$allAssets}})
if ($public.Count -ne 1 -or $public[0] -cne 'verify-existing-public-read-only') { throw 'Existing public release must remain read-only.' }
$results.Add(@{name='existing-public-read-only';passed=$true})
$resumed=@(Get-ReleasePublicationPlan $eligibility $revision $version @{tag=@{type='commit';sha=$revision};release=@{version=$version;sourceRevision=$revision;draft=$true;assets=@($allAssets|Select-Object -First 1)}})
if ('create-exact-lightweight-tag' -in $resumed -or 'create-draft' -in $resumed -or 'upload-only-missing-matching-assets' -notin $resumed) { throw 'Matching drafts must resume without replacing identities.' }
$results.Add(@{name='matching-draft-resume';passed=$true})
function gh { throw 'No GitHub call is permitted in a dry-run fixture.' }
# The live publisher checks the workflow identity, including on publish-only retries.
$run=@{id=12;run_attempt=1;status='in_progress';head_sha=$revision;head_branch='main';event='push';path='.github/workflows/build-and-release.yaml'}
$identity=@{kind='observed';sourceRevision=$revision;runId='12';runAttempt='1'}
Assert-PublicationRun $run $identity '12' '1' '1' 'push'
$retry=$run.Clone()
$retry.run_attempt=2
$retry.event='workflow_dispatch'
Assert-PublicationRun $retry $identity '12' '2' '1' 'workflow_dispatch'
$results.Add(@{name='main-and-publish-only-retry';passed=$true})
foreach ($key in @('id','run_attempt','head_sha','head_branch','event','path','status')) {
    $wrong=$run.Clone()
    $wrong[$key]='other'
    $failed=$false
    try { Assert-PublicationRun $wrong $identity '12' '1' '1' 'push' } catch { $failed=$true }
    if (-not $failed) { throw "Accepted incorrect run field $key" }
    $results.Add(@{name="reject-run-$key";passed=$true})
}
foreach ($key in @('kind','runId','runAttempt')) {
    $wrong=$identity.Clone()
    $wrong[$key]='other'
    $failed=$false
    try { Assert-PublicationRun $run $wrong '12' '1' '1' 'push' } catch { $failed=$true }
    if (-not $failed) { throw "Accepted incorrect matrix field $key" }
    $results.Add(@{name="reject-evidence-$key";passed=$true})
}
# The automated release path needs the matrix alone. Never invent approvals.
foreach ($name in @('terminal-review','human-qualification','release-authorization')) {
    Remove-Item -LiteralPath "$baseline/$name.json"
}
$before=@(Get-ChildItem $baseline -File -Recurse | Sort-Object FullName | ForEach-Object { (Get-FileHash $_.FullName).Hash }) -join ','
& "$PSScriptRoot/../../tools/native/PublishWindowsRelease.ps1" -Repository $repository -Version $version -Revision $revision -ArtifactDirectory "$baseline/assets" -EvidenceDirectory $baseline -AllowSyntheticDryRun > "$Work/publisher-dry-run.json"
$dry=Get-Content -Raw "$Work/publisher-dry-run.json"|ConvertFrom-Json
if ($dry.publicReleaseAllowed -ne $false -or $dry.mode -cne 'dry-run') { throw 'Dry-run exposed publication.' }
if (@($dry.assets.PSObject.Properties).Count -ne 5 -or $dry.assets.SHA256SUMS -cne $eligibility.assets['SHA256SUMS']) {
    throw 'Dry-run asset list differs from the publication manifest.'
}
$draft=$dry.draftRequest
if ($draft.tag_name -cne $version -or $draft.name -cne $version -or $draft.target_commitish -cne $revision -or
    $draft.draft -isnot [bool] -or -not $draft.draft -or
    $draft.generate_release_notes -isnot [bool] -or -not $draft.generate_release_notes -or
    'body' -in $draft.PSObject.Properties.Name) {
    throw 'New drafts must request GitHub notes without a fixed body.'
}
$results.Add(@{name='new-draft-github-generated-notes';passed=$true})
$after=@(Get-ChildItem $baseline -File -Recurse | Sort-Object FullName | ForEach-Object { (Get-FileHash $_.FullName).Hash }) -join ','
if ($before -cne $after) { throw 'Dry-run modified its input evidence or assets.' }
$results.Add(@{name='publisher-dry-run-no-external-call';passed=$true})
$failed=$false;try { & "$PSScriptRoot/../../tools/native/PublishWindowsRelease.ps1" -Repository $repository -Version $version -Revision $revision -ArtifactDirectory "$baseline/assets" -EvidenceDirectory $baseline -Publish -AllowSyntheticDryRun } catch { $failed=$true }
if(-not $failed){throw 'Synthetic publication was not blocked.'};$results.Add(@{name='synthetic-publication-blocked';passed=$true})
# Exercise the same matrix assembler with real synthetic ZIP/tar containers,
# full synthetic JUnit identities and explicitly unpublishable fixture output.
$assembly="$Work/assembly"
New-Item -ItemType Directory "$assembly/inputs" | Out-Null
foreach ($definition in Get-ReleaseTargets) {
    $build="$assembly/inputs/$($definition.prefix)-$revision-1"
    $suite="$build/$($definition.suite)"
    $source="$baseline/$($definition.platform)"
    $installed="$assembly/inputs/current-installed-$($definition.platform)-$revision-1/current-installed"
    $stage="$Work/stage-$($definition.platform)"
    New-Item -ItemType Directory "$stage/share/doc/local-ai-transcribe","$build/package",$suite,$installed | Out-Null
    Copy-Item "$source/release.json" "$stage/share/doc/local-ai-transcribe/release.json"
    $relative=if($definition.os -ceq 'macOS'){'Local AI Transcribe.app/Contents/MacOS/'}else{''}
    $suffix=if($definition.os -ceq 'Windows'){'.exe'}else{''}
    [void][IO.Directory]::CreateDirectory("$stage/$relative")
    foreach($binary in @('local-ai-transcribe','srt2txt')){[IO.File]::WriteAllText("$stage/$relative/$binary$suffix",'SYNTHETIC executable bytes, never executed')}
    $asset="$build/package/$($definition.archive)"
    Push-Location $stage
    try { if($definition.os -ceq 'Linux'){& cmake -E tar cfz $asset --format=gnutar .}else{& cmake -E tar cf $asset --format=zip .};if($LASTEXITCODE -ne 0){throw 'Synthetic archive creation failed.'} } finally { Pop-Location }
    $sha=(Get-FileHash $asset).Hash.ToLowerInvariant()
    "$sha  $($definition.archive)" | Set-Content -Encoding utf8NoBOM "$asset.sha256"
    Copy-Item "$source/ctest.json" "$suite/summary.json"
    Copy-Item "$source/ctest.xml" "$suite/ctest.xml"
    foreach($size in @('1120-1','1120-2','460-1','460-2')){New-Item -ItemType Directory "$suite/desktop-native/$size"|Out-Null;Copy-Item "$source/$size/idle.png" "$suite/desktop-native/$size/idle.png"}
    Copy-Item "$source/gui-readiness.json","$source/build-input.json","$source/preference-directories.json" $installed
    $receipt=Get-Content -Raw "$source/installed.json"|ConvertFrom-Json -AsHashtable
    $receipt.archiveSHA256=$sha;$receipt.inputIdentity.archiveSHA256=$sha
    Write-Json "$installed/summary.json" $receipt
    Write-Json "$installed/build-input.json" $receipt.inputIdentity
    if($definition.os -ceq 'Linux'){
        foreach($binary in @('local-ai-transcribe','srt2txt')){
            $hash=(Get-FileHash "$stage/$binary").Hash.ToLowerInvariant()
            [IO.File]::WriteAllText("$installed/$binary.elf.txt","binarySHA256=$hash`nSYNTHETIC static evidence; Advanced Micro Devices X86-64`n")
        }
    }
}
& "$PSScriptRoot/../../tools/native/CreateReleaseMatrix.ps1" -Root $assembly -Revision $revision -Repository $repository -RunId 12 -Attempt 1 -Version $version -SyntheticFixture
$assembled=Get-Content -Raw "$assembly/matrix.json"|ConvertFrom-Json
if($assembled.kind -cne 'synthetic' -or @($assembled.targets).Count -ne 4){throw 'Synthetic assembler provenance was lost.'}
$results.Add(@{name='four-archive-matrix-assembler-synthetic';passed=$true})
Write-Json "$Work/result.json" @{executed=$results.Count;failed=0;skipped=0;kind='synthetic';publication=$false;results=$results}
"PASS $($results.Count) release eligibility/draft/immutable-asset fixtures; no model, gh, network or publication."
