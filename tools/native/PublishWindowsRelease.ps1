#Requires -Version 7.0
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidatePattern('^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$')][string]$Repository,
    [Parameter(Mandatory)][ValidatePattern('^v(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$')][string]$Version,
    [Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{40}$')][string]$Revision,
    [Parameter(Mandatory)][string]$ArtifactDirectory,
    [Parameter(Mandatory)][string]$EvidenceDirectory,
    [string]$PublicationState = '',
    [switch]$Publish,
    [switch]$AllowSyntheticDryRun
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
. "$PSScriptRoot/ReleaseEligibility.ps1"
if ($Publish -and $AllowSyntheticDryRun) { throw 'Synthetic evidence is dry-run only.' }
$eligibility=Test-ReleaseEligibility $EvidenceDirectory $Revision $Repository $Version -AllowSynthetic:$AllowSyntheticDryRun
$ArtifactDirectory = (Resolve-Path -LiteralPath $ArtifactDirectory).Path
if ($ArtifactDirectory -cne (Resolve-Path "$EvidenceDirectory/assets").Path) { throw 'Use the artifacts bound by the reviewed evidence bundle.' }
if (-not $Publish) {
    $state=if($PublicationState){Get-Content -Raw $PublicationState | ConvertFrom-Json}else{@{tag=$null;release=$null}}
    $operations=@(Get-ReleasePublicationPlan $eligibility $Revision $Version $state)
    @{mode='dry-run'; sourceRevision=$Revision; matrixSHA256=$eligibility.matrixSHA256; publicReleaseAllowed=$false; operations=$operations} | ConvertTo-Json -Depth 6
    return
}
if ($env:GITHUB_ACTIONS -ne 'true' -or $env:GITHUB_REF -cne 'refs/heads/main' -or
    $env:GITHUB_EVENT_NAME -notin @('push', 'workflow_dispatch') -or $env:GITHUB_SHA -cne $Revision) {
    throw 'Publication requires a main push/manual run for the exact event SHA.'
}
$checkout=(& git -C "$PSScriptRoot/../.." rev-parse HEAD).Trim()
if ($LASTEXITCODE -ne 0 -or $checkout -cne $Revision -or (& git -C "$PSScriptRoot/../.." status --porcelain --untracked-files=no)) { throw 'Publication tools require the exact clean reviewed source.' }
$archiveName = 'local-ai-transcribe-windows-x64.zip'
$archive = Join-Path $ArtifactDirectory $archiveName
$checksum = "$archive.sha256"
$archiveHash = (Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash.ToLowerInvariant()
if ([IO.File]::ReadAllText($checksum).Trim() -cne "$archiveHash  $archiveName") { throw 'Archive checksum differs.' }
$expectedAssets = $eligibility.assets
$zip = [IO.Compression.ZipFile]::OpenRead($archive)
try {
    $entries = @{}
    foreach ($entry in $zip.Entries) {
        $name = $entry.FullName.Replace('\', '/') -replace '^\./', ''
        if ($entries.ContainsKey($name)) { throw "Duplicate archive entry: $name" }
        $entries[$name] = $entry
        if ($name -match '\.(py|pyc|pyo|whl)$|(^|/)(python[^/]*|libpython[^/]*)(/|$)') { throw 'Interpreter content in archive.' }
    }
    foreach ($name in @('local-ai-transcribe.exe', 'srt2txt.exe')) {
        if (-not $entries.ContainsKey($name) -or $entries[$name].Length -eq 0) { throw "Missing executable: $name" }
    }
    foreach ($pair in @(
        @('share/doc/local-ai-transcribe/SOURCES.txt', "Application revision $Revision"),
        @('share/doc/local-ai-transcribe/SHA256SUMS', "source $Revision"))) {
        if (-not $entries.ContainsKey($pair[0])) { throw "Missing source manifest: $($pair[0])" }
        $reader = [IO.StreamReader]::new($entries[$pair[0]].Open(), [Text.UTF8Encoding]::new($false, $true))
        try { $stamp = $reader.ReadLine() } finally { $reader.Dispose() }
        if ($stamp -cne $pair[1]) { throw "Archive source differs: $stamp" }
    }
} finally { $zip.Dispose() }

# Local verification above completes before any GitHub mutation.
$scratch = Join-Path ([IO.Path]::GetTempPath()) ('native-release-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $scratch | Out-Null
function Invoke-Gh([string[]]$Arguments, [switch]$AllowMissing) {
    $errorPath = Join-Path $scratch 'gh.stderr'
    $output = @(& gh @Arguments 2> $errorPath)
    $status = $LASTEXITCODE
    if ($status -ne 0) {
        $errorText = [IO.File]::ReadAllText($errorPath)
        if ($AllowMissing -and $errorText -match '\bHTTP 404\b') { return $null }
        throw "gh failed ($status): $errorText"
    }
    return ($output -join "`n")
}
function Get-Tag {
    $json = Invoke-Gh @('api', "repos/$Repository/git/ref/tags/$Version") -AllowMissing
    if ($null -eq $json) { return $null }
    $tag = $json | ConvertFrom-Json
    if ($tag.ref -cne "refs/tags/$Version" -or $tag.object.type -cne 'commit' -or $tag.object.sha -cne $Revision) {
        throw 'Existing release tag does not point directly at the exact source SHA.'
    }
    return $tag
}
function Get-Release {
    # Listing includes drafts so interrupted uploads can resume before publishing.
    $pages = Invoke-Gh @('api', '--paginate', '--slurp', "repos/$Repository/releases?per_page=100") | ConvertFrom-Json -NoEnumerate
    $matches = @($pages | ForEach-Object { $_ } | ForEach-Object { $_ } | Where-Object { $_.tag_name -ceq $Version })
    if ($matches.Count -gt 1) { throw 'Multiple releases use the requested tag.' }
    if ($matches.Count -eq 0) { return $null }
    return $matches[0]
}
function Assert-Release($Release) {
    if ($Release.id -le 0 -or $Release.tag_name -cne $Version -or $Release.prerelease -or
        ($Release.target_commitish -match '^[0-9a-fA-F]{40}$' -and $Release.target_commitish -cne $Revision)) {
        throw 'Existing release source identity differs.'
    }
}
function Test-Assets($Release, [switch]$RequireAll) {
    foreach ($asset in $Release.assets) {
        if (-not $expectedAssets.ContainsKey($asset.name)) { throw 'Unexpected release asset; never overwrite or publish a mixed draft.' }
    }
    foreach ($name in $expectedAssets.Keys) {
        $assets = @($Release.assets | Where-Object { $_.name -ceq $name })
        if ($assets.Count -gt 1) { throw "Duplicate release asset: $name" }
        if ($assets.Count -eq 0) {
            if ($RequireAll) { throw "Release asset is absent: $name" }
            continue
        }
        if ($assets[0].state -cne 'uploaded' -or $assets[0].digest -cne "sha256:$($expectedAssets[$name])") {
            throw "Release asset is incomplete or has a different SHA-256 digest: $name"
        }
    }
}
$run=Invoke-Gh @('api',"repos/$Repository/actions/runs/$($eligibility.matrix.runId)") | ConvertFrom-Json
if ($run.status -cne 'completed' -or $run.conclusion -cne 'success' -or $run.head_sha -cne $Revision -or $run.run_attempt -ne $eligibility.matrix.runAttempt -or
    $run.path -cnotin @('.github/workflows/model-free.yml','.github/workflows/build-and-release.yaml')) {
    throw 'Exact model-free source/artifact matrix run is not currently successful.'
}
$pages=Invoke-Gh @('api','--paginate','--slurp',"repos/$Repository/actions/runs/$($eligibility.matrix.runId)/artifacts?per_page=100") | ConvertFrom-Json
foreach ($packageInput in $eligibility.inputs) {
    $matched=@($pages.artifacts | Where-Object { $_.id -eq $packageInput.artifactId -and $_.name -ceq $packageInput.artifactName -and $_.digest -ceq $packageInput.artifactDigest -and -not $_.expired })
    if ($matched.Count -ne 1) { throw 'Recorded CI artifact identity/digest is no longer retrievable.' }
}
$tag = Get-Tag
$release = Get-Release
if ($release) { Assert-Release $release }
if ($release -and -not $release.draft) {
    if (-not $tag) { throw 'Published release has no matching tag.' }
    Test-Assets $release -RequireAll
    Write-Output "Verified existing $Version for $Revision; Windows ZIP SHA256 $archiveHash"
    return
}
if ($release) { Test-Assets $release }
if (-not $tag) {
    Invoke-Gh @('api', '--method', 'POST', "repos/$Repository/git/refs",
        '--raw-field', "ref=refs/tags/$Version", '--raw-field', "sha=$Revision") | Out-Null
    if (-not (Get-Tag)) { throw 'Created tag was not observed.' }
}
if (-not $release) {
    $body = "# $Version`n`nSource: $Revision`nReviewed four-artifact matrix SHA-256: $($eligibility.matrixSHA256)`nWindows archive SHA-256: $archiveHash`n`n" +
        [IO.File]::ReadAllText((Join-Path $PSScriptRoot 'ReleaseNotes.md'))
    $request = Join-Path $scratch 'release.json'
    @{ tag_name = $Version; target_commitish = $Revision; draft = $true; name = $Version; body = $body } |
        ConvertTo-Json -Compress | Set-Content -LiteralPath $request -Encoding utf8NoBOM
    # Keep the ID returned by creation. The release list can omit a new draft.
    $release = Invoke-Gh @('api', '--method', 'POST', "repos/$Repository/releases", '--input', $request) |
        ConvertFrom-Json
    Assert-Release $release
    if (-not $release.draft) { throw 'Created release is not a draft.' }
}
$releaseId = [long]$release.id
$releaseEndpoint = "repos/$Repository/releases/$releaseId"
foreach ($name in $expectedAssets.Keys) {
    if (-not @($release.assets | Where-Object { $_.name -ceq $name }).Count) {
        # GitHub rejects an upload with the same name as an existing asset.
        Invoke-Gh @('api', '--method', 'POST', "https://uploads.github.com/${releaseEndpoint}/assets?name=$name",
            '-H', 'Content-Type: application/octet-stream', '--input', (Join-Path $ArtifactDirectory $name)) | Out-Null
    }
}
$release = Invoke-Gh @('api', $releaseEndpoint) | ConvertFrom-Json
Assert-Release $release
Test-Assets $release -RequireAll
if (-not (Get-Tag)) { throw 'Release tag disappeared during upload.' }
if ($release.draft) {
    $release = Invoke-Gh @('api', '--method', 'PATCH', $releaseEndpoint, '--field', 'draft=false') | ConvertFrom-Json
    Assert-Release $release
    if ($release.draft) { throw 'Release remained a draft after publishing.' }
    Test-Assets $release -RequireAll
    if (-not (Get-Tag)) { throw 'Release tag disappeared during publication.' }
}
Write-Output "Published/verified $Version for $Revision; Windows ZIP SHA256 $archiveHash"
