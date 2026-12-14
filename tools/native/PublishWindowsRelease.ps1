#Requires -Version 7.0
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidatePattern('^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$')][string]$Repository,
    [Parameter(Mandatory)][ValidatePattern('^v(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$')][string]$Version,
    [Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{40}$')][string]$Revision,
    [Parameter(Mandatory)][string]$ArtifactDirectory
)
$ErrorActionPreference = 'Stop'
if ($env:GITHUB_ACTIONS -ne 'true' -or $env:GITHUB_REF -cne 'refs/heads/main' -or
    $env:GITHUB_EVENT_NAME -notin @('push', 'workflow_dispatch') -or $env:GITHUB_SHA -cne $Revision) {
    throw 'Publication requires a main push/manual run for the exact event SHA.'
}
$ArtifactDirectory = (Resolve-Path -LiteralPath $ArtifactDirectory).Path
$archiveName = 'local-ai-transcribe-windows-x64.zip'
$archive = Join-Path $ArtifactDirectory $archiveName
$checksum = "$archive.sha256"
$archiveHash = (Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash.ToLowerInvariant()
if ([IO.File]::ReadAllText($checksum).Trim() -cne "$archiveHash  $archiveName") { throw 'Archive checksum differs.' }
$expectedAssets = @{}
$expectedAssets[$archiveName] = $archiveHash
$expectedAssets["$archiveName.sha256"] = (Get-FileHash -LiteralPath $checksum -Algorithm SHA256).Hash.ToLowerInvariant()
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
    $release = $matches[0]
    if ($release.prerelease -or ($release.target_commitish -match '^[0-9a-fA-F]{40}$' -and $release.target_commitish -cne $Revision)) {
        throw 'Existing release source identity differs.'
    }
    return $release
}
function Test-Assets($Release, [string]$Directory, [switch]$RequireAll) {
    New-Item -ItemType Directory -Path $Directory | Out-Null
    foreach ($name in $expectedAssets.Keys) {
        $assets = @($Release.assets | Where-Object { $_.name -ceq $name })
        if ($assets.Count -gt 1) { throw "Duplicate release asset: $name" }
        if ($assets.Count -eq 0) {
            if ($RequireAll) { throw "Release asset is absent: $name" }
            continue
        }
        Invoke-Gh @('release', 'download', $Version, '--repo', $Repository, '--pattern', $name, '--dir', $Directory) | Out-Null
        $hash = (Get-FileHash -LiteralPath (Join-Path $Directory $name) -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($hash -cne $expectedAssets[$name]) { throw "Existing release asset differs: $name" }
    }
}
$tag = Get-Tag
$release = Get-Release
if ($release -and -not $release.draft) {
    if (-not $tag) { throw 'Published release has no matching tag.' }
    Test-Assets $release (Join-Path $scratch 'published') -RequireAll
    Write-Output "Verified existing $Version for $Revision; Windows ZIP SHA256 $archiveHash"
    return
}
if ($release) { Test-Assets $release (Join-Path $scratch 'existing') }
if (-not $tag) {
    Invoke-Gh @('api', '--method', 'POST', "repos/$Repository/git/refs",
        '--raw-field', "ref=refs/tags/$Version", '--raw-field', "sha=$Revision") | Out-Null
    if (-not (Get-Tag)) { throw 'Created tag was not observed.' }
}
if (-not $release) {
    $notes = Join-Path $scratch 'notes.md'
    $body = "# $Version`n`nSource: $Revision`nWindows archive SHA-256: $archiveHash`n`n" +
        [IO.File]::ReadAllText((Join-Path $PSScriptRoot 'ReleaseNotes.md'))
    [IO.File]::WriteAllText($notes, $body, [Text.UTF8Encoding]::new($false))
    Invoke-Gh @('release', 'create', $Version, '--repo', $Repository, '--verify-tag', '--target', $Revision,
        '--draft', '--title', $Version, '--notes-file', $notes) | Out-Null
    $release = Get-Release
    if (-not $release) { throw 'Created draft release was not observed.' }
}
foreach ($name in $expectedAssets.Keys) {
    if (-not @($release.assets | Where-Object { $_.name -ceq $name }).Count) {
        # No --clobber: published or partially uploaded assets are never replaced.
        Invoke-Gh @('release', 'upload', $Version, (Join-Path $ArtifactDirectory $name), '--repo', $Repository) | Out-Null
    }
}
$release = Get-Release
if (-not $release) { throw 'Release disappeared during upload.' }
Test-Assets $release (Join-Path $scratch 'verified') -RequireAll
if (-not (Get-Tag)) { throw 'Release tag disappeared during upload.' }
if ($release.draft) { Invoke-Gh @('release', 'edit', $Version, '--repo', $Repository, '--draft=false') | Out-Null }
Write-Output "Published/verified $Version for $Revision; Windows ZIP SHA256 $archiveHash"
