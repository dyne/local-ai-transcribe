#Requires -Version 7.0
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Root,[Parameter(Mandatory)][string]$Revision,[Parameter(Mandatory)][string]$Repository,
      [Parameter(Mandatory)][string]$RunId,[Parameter(Mandatory)][string]$Attempt,[string]$Version='',[switch]$SyntheticFixture)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
. "$PSScriptRoot/ReleaseEligibility.ps1"
$Root=(Resolve-Path -LiteralPath $Root).Path
if (Test-Path "$Root/matrix.json") { throw 'Use fresh release evidence.' }
New-Item -ItemType Directory "$Root/assets","$Root/metadata","$Root/inspection" | Out-Null
$targets=@()
foreach ($definition in Get-ReleaseTargets) {
    $build="$Root/inputs/$($definition.prefix)-$Revision-$Attempt"
    $installed="$Root/inputs/current-installed-$($definition.platform)-$Revision-$Attempt/current-installed"
    $archives=@(Get-ChildItem $build -Recurse -File | Where-Object Name -CEQ $definition.archive)
    if ($archives.Count -ne 1) { throw 'Expected one source-matched package archive.' }
    Copy-Item $archives[0].FullName "$Root/assets/$($definition.archive)"
    Copy-Item "$($archives[0].FullName).sha256" "$Root/assets/$($definition.archive).sha256"
    $inspection="$Root/inspection/$($definition.platform)"
    New-Item -ItemType Directory $inspection | Out-Null
    Push-Location $inspection
    try { & cmake -E tar xf $archives[0].FullName; if ($LASTEXITCODE -ne 0) { throw 'Cannot inspect packaged metadata.' } } finally { Pop-Location }
    Copy-Item "$inspection/share/doc/local-ai-transcribe/release.json" "$Root/metadata/$($definition.platform).json"
    $relative=if($definition.os -ceq 'macOS'){'Local AI Transcribe.app/Contents/MacOS/'}else{''}
    $suffix=if($definition.os -ceq 'Windows'){'.exe'}else{''}
    $applicationSHA256=(Get-FileHash "$inspection/$relative/local-ai-transcribe$suffix").Hash.ToLowerInvariant()
    $companionSHA256=(Get-FileHash "$inspection/$relative/srt2txt$suffix").Hash.ToLowerInvariant()
    Remove-Item -LiteralPath $inspection -Recurse
    $suite="$build/$($definition.suite)"
    $captures=@(Get-ChildItem "$suite/desktop-native" -Recurse -File -Filter '*.png' | Sort-Object FullName | ForEach-Object { Get-ReleaseFile $Root $_.FullName })
    $runtime=@(Get-ChildItem $installed -Recurse -File | Where-Object { $_.Extension -in @('.json','.txt','.stdout','.stderr') } | Sort-Object FullName | ForEach-Object { Get-ReleaseFile $Root $_.FullName })
    $targets += @{platform=$definition.platform; applicationSHA256=$applicationSHA256; companionSHA256=$companionSHA256;
        archive=(Get-ReleaseFile $Root "$Root/assets/$($definition.archive)"); checksum=(Get-ReleaseFile $Root "$Root/assets/$($definition.archive).sha256");
        metadata=(Get-ReleaseFile $Root "$Root/metadata/$($definition.platform).json"); ctest=(Get-ReleaseFile $Root "$suite/summary.json"); junit=(Get-ReleaseFile $Root "$suite/ctest.xml");
        captures=$captures; installed=(Get-ReleaseFile $Root "$installed/summary.json"); runtimeEvidence=$runtime}
}
Remove-Item "$Root/inspection"
@{schemaVersion=1; kind=$(if($SyntheticFixture){'synthetic'}else{'observed'}); sourceRevision=$Revision; repository=$Repository; runId=$RunId; runAttempt=$Attempt; version=$Version; modelFreeResult='success'; targets=$targets;
    observedAt=[DateTime]::UtcNow.ToString('o'); humanQualification='pending after terminal review'; releaseAuthorization='absent; public release held'} |
    ConvertTo-Json -Depth 14 | Set-Content -Encoding utf8NoBOM "$Root/matrix.json"
$result=Assert-ReleaseMatrix $Root $Revision $Repository $Version -AllowSynthetic:$SyntheticFixture
"$($result.matrixSHA256)  matrix.json" | Set-Content -Encoding utf8NoBOM "$Root/matrix.json.sha256"
@{sourceRevision=$Revision; matrixSHA256=$result.matrixSHA256; artifacts=4; publicReleaseAllowed=$false; reason='Terminal review, post-review human qualification and separate authorization are not provided by CI.'} |
    ConvertTo-Json | Set-Content -Encoding utf8NoBOM "$Root/readiness.json"
