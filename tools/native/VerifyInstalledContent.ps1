# Model-free content validation shared by clean installation and synthetic tests.
function Test-InstalledContent([string]$Root, [string]$Revision, [string]$Platform, [string]$ExpectedNotice = '') {
    $Root = [IO.Path]::GetFullPath($Root)
    foreach ($entry in Get-ChildItem -LiteralPath $Root -Recurse -Force) {
        if ($entry.LinkType) {
            $resolved = $entry.ResolveLinkTarget($true)
            if (-not $resolved -or -not $resolved.FullName.StartsWith($Root + [IO.Path]::DirectorySeparatorChar, [StringComparison]::Ordinal)) { throw "Escaping installed link: $($entry.Name)" }
        }
    }
    $doc = Join-Path $Root 'share/doc/local-ai-transcribe'
    $metadata = Get-Content -Raw -LiteralPath "$doc/release.json" | ConvertFrom-Json
    if ($metadata.sourceRevision -cne $Revision -or $metadata.platform -cne $Platform -or
        $metadata.profile -cne 'production' -or $metadata.gui -cne 'ON') { throw 'Installed source/profile/platform differs.' }
    $listed = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
    foreach ($row in Get-Content -LiteralPath "$doc/SHA256SUMS") {
        if ($row -notmatch '^([a-f0-9]{64})  (.+)$') {
            if ($row -ceq "source $Revision" -or $row -ceq "platform $Platform") { continue }
            throw 'Invalid installed checksum row.'
        }
        $expected = $Matches[1]; $relative = $Matches[2]
        if ([IO.Path]::IsPathRooted($relative) -or $relative -match '(^|[/\\])\.\.([/\\]|$)' -or -not $listed.Add($relative)) { throw 'Unsafe or duplicate installed path.' }
        $path = Join-Path $Root $relative
        if ((Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant() -cne $expected) { throw "Installed digest differs: $relative" }
    }
    $files = @(Get-ChildItem -LiteralPath $Root -File -Recurse -Force)
    foreach ($file in $files) {
        $relative = [IO.Path]::GetRelativePath($Root, $file.FullName).Replace('\','/')
        if ($relative -match '(?i)\.(py|pyc|pyo|whl|bin|gguf|safetensors)$|(^|/)(python[^/]*|libpython[^/]*)(/|$)') { throw "Forbidden installed payload: $relative" }
        if ($relative -cne 'share/doc/local-ai-transcribe/SHA256SUMS' -and -not $listed.Contains($relative)) { throw "Unlisted installed file: $relative" }
    }
    if ($listed.Count -ne $files.Count - 1) { throw 'Installed file inventory is incomplete.' }
    foreach ($required in @('COPYING','NOTICE.txt','LICENSE.fftw','LICENSE.ssg','LICENSE.curl','LICENSE.json','desktop-sources.txt','whisper-sources.txt','hub-download-versions.txt','preprocessing-versions.txt','ffmpeg/build-options.txt')) {
        if (-not (Test-Path -LiteralPath "$doc/$required" -PathType Leaf)) { throw "Missing installed notice/source identity: $required" }
    }
    if ($ExpectedNotice -and (Get-FileHash -LiteralPath "$doc/NOTICE.txt").Hash -cne (Get-FileHash -LiteralPath $ExpectedNotice).Hash) {
        throw 'Installed application notice differs from the source notice.'
    }
    return @{files=$files.Count; checksums=$listed.Count; metadata=$metadata}
}
