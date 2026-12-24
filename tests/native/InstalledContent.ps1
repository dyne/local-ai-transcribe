#Requires -Version 7.0
param([Parameter(Mandatory)][string]$Work)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
. "$PSScriptRoot/../../tools/native/VerifyInstalledContent.ps1"
if (Test-Path -LiteralPath $Work) { throw 'Use fresh fixture work.' }
$revision='0000000000000000000000000000000000000000'
$notice = "$PSScriptRoot/../../NOTICE.txt"
$cases=@('wrong-notice','valid','tampered','extra','missing','wrong-source','duplicate','unsafe','interpreter','missing-license')
foreach ($case in $cases) {
    $root="$Work/$case"; $doc="$root/share/doc/local-ai-transcribe"
    New-Item -ItemType Directory "$doc/ffmpeg" | Out-Null
    foreach ($name in @('COPYING','LICENSE.fftw','LICENSE.ssg','LICENSE.curl','LICENSE.json','desktop-sources.txt','whisper-sources.txt','hub-download-versions.txt','preprocessing-versions.txt','ffmpeg/build-options.txt')) { [IO.File]::WriteAllText("$doc/$name",'synthetic notice') }
    Copy-Item -LiteralPath $notice -Destination "$doc/NOTICE.txt"
    if ($case -eq 'wrong-notice') { Set-Content "$doc/NOTICE.txt" 'Obsolete attribution' }
    [IO.File]::WriteAllText("$root/srt2txt.exe",'synthetic, never executed')
    @{sourceRevision=$(if($case -eq 'wrong-source'){'wrong'}else{$revision}); platform='windows-x64'; profile='production'; gui='ON'} | ConvertTo-Json | Set-Content "$doc/release.json"
    if ($case -eq 'interpreter') { [IO.File]::WriteAllText("$root/unwanted.py",'synthetic') }
    if ($case -eq 'missing-license') { Remove-Item "$doc/LICENSE.fftw" }
    $rows=@(Get-ChildItem $root -File -Recurse | ForEach-Object { "$( (Get-FileHash $_.FullName).Hash.ToLowerInvariant())  $([IO.Path]::GetRelativePath($root,$_.FullName).Replace('\','/'))" })
    if ($case -eq 'duplicate') { $rows += $rows[0] }
    if ($case -eq 'unsafe') { $rows += "$('0'*64)  ../escape" }
    [IO.File]::WriteAllLines("$doc/SHA256SUMS",$rows)
    if ($case -eq 'tampered') { [IO.File]::WriteAllText("$root/srt2txt.exe",'changed') }
    if ($case -eq 'extra') { [IO.File]::WriteAllText("$root/extra",'unlisted') }
    if ($case -eq 'missing') { Remove-Item "$root/srt2txt.exe" }
    $rejected=$false
    try { $null=Test-InstalledContent $root $revision 'windows-x64' -ExpectedNotice $notice } catch { $rejected=$true; $_ | Out-String | Set-Content "$Work/$case.error.txt" }
    if ($rejected -eq ($case -eq 'valid')) { throw "Unexpected content validation: $case (rejected=$rejected)" }
}
"PASS $($cases.Count) installed-content fixtures; no binaries executed."
