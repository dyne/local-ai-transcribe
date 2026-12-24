#Requires -Version 7.0
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Archive,
    [Parameter(Mandatory)][string]$Work,
    [Parameter(Mandatory)][ValidatePattern('^[a-f0-9]{40}$')][string]$Revision,
    [Parameter(Mandatory)][ValidatePattern('^[a-f0-9]{64}$')][string]$SHA256,
    [Parameter(Mandatory)][ValidateSet('linux-x86_64-musl','windows-x64','macos-arm64','macos-x86_64')][string]$Platform,
    [string]$PreferenceProbe = '',
    [string]$InputIdentityFile = ''
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
. "$PSScriptRoot/VerifyInstalledContent.ps1"
. "$PSScriptRoot/InstalledPreferences.ps1"
if ($env:CI -ne 'true') { throw 'Installed production execution requires isolated CI.' }
if (($IsLinux -and $Platform -ne 'linux-x86_64-musl') -or ($IsWindows -and $Platform -ne 'windows-x64') -or
    ($IsMacOS -and $Platform -notmatch '^macos-')) { throw 'Artifact requires its native OS.' }
if ($IsMacOS -and "macos-$((& /usr/bin/uname -m).Trim())" -cne $Platform) { throw 'Artifact requires its native architecture.' }
if (-not $IsLinux -and (-not [IO.Path]::IsPathRooted($PreferenceProbe) -or -not (Test-Path -LiteralPath $PreferenceProbe -PathType Leaf))) { throw 'Pass the CI-only native OS preference-base observer.' }
$Archive = (Resolve-Path -LiteralPath $Archive).Path
$Work = [IO.Path]::GetFullPath($Work)
$source = (Resolve-Path "$PSScriptRoot/../..").Path
if (Test-Path -LiteralPath $Work) { throw 'Use a fresh installation work directory.' }
if ($Work.StartsWith($source + [IO.Path]::DirectorySeparatorChar)) { throw 'Install outside the source/build trees.' }
if ((Get-FileHash -LiteralPath $Archive).Hash.ToLowerInvariant() -cne $SHA256) { throw 'Selected archive digest differs.' }
$inputIdentity=$null
if ($InputIdentityFile) {
    $inputIdentity=Get-Content -Raw -LiteralPath $InputIdentityFile | ConvertFrom-Json
    if ($inputIdentity.sourceRevision -cne $Revision -or $inputIdentity.platform -cne $Platform -or $inputIdentity.archiveSHA256 -cne $SHA256 -or
        $inputIdentity.runId -cne $env:GITHUB_RUN_ID -or $inputIdentity.runAttempt -cne $env:GITHUB_RUN_ATTEMPT -or
        $inputIdentity.repository -cne $env:GITHUB_REPOSITORY -or $inputIdentity.artifactId -le 0 -or $inputIdentity.artifactDigest -notmatch '^sha256:[a-f0-9]{64}$') { throw 'Current-run package input identity differs.' }
}
$sidecar = (Get-Content -Raw -LiteralPath "$Archive.sha256").Trim()
if ($sidecar -cne "$SHA256  $([IO.Path]::GetFileName($Archive))") { throw 'Archive checksum sidecar differs.' }
New-Item -ItemType Directory "$Work/extracted","$Work/run","$Work/home" | Out-Null
if ($InputIdentityFile) { Copy-Item -LiteralPath $InputIdentityFile -Destination "$Work/build-input.json" }
Push-Location "$Work/extracted"
try { & cmake -E tar xf $Archive; if ($LASTEXITCODE -ne 0) { throw 'Archive extraction failed.' } }
finally { Pop-Location }
$root = "$Work/extracted"
# Historical archives were built from a different checkout.
$notice = if ($InputIdentityFile) { "$source/NOTICE.txt" } else { '' }
$content = Test-InstalledContent $root $Revision $Platform -ExpectedNotice $notice
$relative = if ($IsMacOS) { 'Local AI Transcribe.app/Contents/MacOS' } else { '' }
$suffix = if ($IsWindows) { '.exe' } else { '' }
$cli = "$root/$relative/local-ai-transcribe$suffix"
$converter = "$root/$relative/srt2txt$suffix"
foreach ($binary in @($cli,$converter)) { if (-not (Test-Path -LiteralPath $binary -PathType Leaf)) { throw "Missing installed executable: $binary" } }
if ($IsLinux) {
    foreach ($file in Get-ChildItem -LiteralPath $root -File -Recurse) {
        if ($file.Name -match '\.(so($|\.)|dll$|dylib$|la$)') { throw 'Static package contains shared libraries/plugins.' }
        $stream = [IO.File]::OpenRead($file.FullName)
        try { $magic = [byte[]]::new(4); $count = $stream.Read($magic,0,4) } finally { $stream.Dispose() }
        if ($count -eq 4 -and [Convert]::ToHexString($magic) -eq '7F454C46') {
            & cmake "-DBINARY=$($file.FullName)" "-DEVIDENCE=$Work/$($file.Name).elf.txt" -P "$source/tests/native/StaticElf.cmake"
            if ($LASTEXITCODE -ne 0) { throw 'Installed ELF is not fully static x86-64.' }
        }
    }
}
if ($IsMacOS) {
    & cmake "-DBUNDLE=$root/Local AI Transcribe.app" "-DEVIDENCE=$Work/signatures" -P "$source/cmake/VerifyMacBundle.cmake"
    if ($LASTEXITCODE -ne 0) { throw 'Installed ad-hoc signature validation failed.' }
    foreach ($binary in @($cli,$converter) + @(Get-ChildItem "$root/Local AI Transcribe.app/Contents/Frameworks" -Filter '*.dylib' | ForEach-Object FullName)) {
        $loads = & /usr/bin/otool -L $binary
        if ($LASTEXITCODE -ne 0) { throw 'Cannot inspect installed Mach-O dependencies.' }
        [IO.File]::AppendAllText("$Work/macho.txt",($loads -join "`n") + "`n")
        foreach ($line in $loads | Select-Object -Skip 1) {
            $load = $line.Trim().Split(' ')[0]
            if ($load -notmatch '^(@rpath/|@loader_path/|@executable_path/|/usr/lib/|/System/Library/)') { throw "Unowned installed loader path: $load" }
        }
    }
}
$checks = [Collections.Generic.List[object]]::new()
function Invoke-Installed([string]$Name,[string]$Executable,[string[]]$Arguments,[switch]$Idle,[string]$ReadyDirectory='') {
    $start = [Diagnostics.ProcessStartInfo]::new()
    $start.FileName=$Executable; $start.WorkingDirectory="$Work/run"
    $start.UseShellExecute=$false; $start.RedirectStandardOutput=$true; $start.RedirectStandardError=$true
    foreach ($argument in $Arguments) { $start.ArgumentList.Add($argument) }
    $start.Environment.Clear()
    $start.Environment['PATH']=$(if($IsWindows){"$env:SystemRoot/System32"}else{'/nonexistent'})
    if ($IsWindows) { $start.Environment['SystemRoot']=$env:SystemRoot; $start.Environment['WINDIR']=$env:SystemRoot }
    foreach ($environmentKey in @('HOME','USERPROFILE','APPDATA','LOCALAPPDATA','XDG_DATA_HOME','XDG_CONFIG_HOME','XDG_CACHE_HOME','HF_HUB_CACHE','TMP','TEMP','TMPDIR')) { $start.Environment[$environmentKey]="$Work/home" }
    $start.Environment['HF_HUB_OFFLINE']='1'; $start.Environment['TRANSFORMERS_OFFLINE']='1'
    $start.Environment['SDL_RENDER_DRIVER']='software'; $start.Environment['LANG']='C.UTF-8'
    if ($IsLinux) { $start.Environment['DISPLAY']=$env:DISPLAY; $start.Environment['SDL_VIDEODRIVER']='x11'; $start.Environment['XLOCALEDIR']="$root/share/X11/locale" }
    $process = [Diagnostics.Process]::Start($start)
    try {
        $stdout=$process.StandardOutput.ReadToEndAsync(); $stderr=$process.StandardError.ReadToEndAsync()
        $ready = -not $Idle
        if ($Idle) {
            $deadline=[DateTime]::UtcNow.AddSeconds(30)
            do {
                $finished=$process.WaitForExit(100)
                $ready=Test-Path -LiteralPath $ReadyDirectory -PathType Container
            } until ($finished -or $ready -or [DateTime]::UtcNow -ge $deadline)
            if ($ready -and -not $finished) { $finished=$process.WaitForExit(3000) }
            $windowTitle=''
            if (-not $finished) { try { $windowTitle=$process.MainWindowTitle } catch { $windowTitle='unavailable' } }
            @{nativePreferenceDirectory=$ReadyDirectory; directoryCreated=$ready; startupDeadlineSeconds=30; idleSeconds=3; exited=$finished; mainWindowTitle=$windowTitle} |
                ConvertTo-Json | Set-Content -Encoding utf8NoBOM "$Work/gui-readiness.json"
        } else { $finished=$process.WaitForExit(30000) }
        if (-not $finished) { $process.Kill($true); $process.WaitForExit() }
        [IO.File]::WriteAllText("$Work/$Name.stdout",$stdout.GetAwaiter().GetResult())
        [IO.File]::WriteAllText("$Work/$Name.stderr",$stderr.GetAwaiter().GetResult())
        $checks.Add(@{name=$Name; exit=$process.ExitCode; boundedIdle=[bool]$Idle; preferenceDirectoryReady=$ready; stayedLive=(-not $finished); observedAt=[DateTime]::UtcNow.ToString('o')})
        if (($Idle -and ($finished -or -not $ready)) -or (-not $Idle -and (-not $finished -or $process.ExitCode -ne 0))) { throw "Installed $Name failed; inspect retained stdout/stderr and gui-readiness.json." }
    } finally {
        try { if (-not $process.HasExited) { $process.Kill($true); $process.WaitForExit() } }
        finally { $process.Dispose() }
    }
}
Invoke-Installed 'help' $cli @('--help')
Invoke-Installed 'devices' $cli @('--device','list')
Invoke-Installed 'converter-help' $converter @('--help')
[IO.File]::WriteAllText("$Work/run/companion.srt","1`n00:00:00,000 --> 00:00:01,000`ncaffè 世界`n`n")
Invoke-Installed 'converter' $converter @("$Work/run/companion.srt",'--output',"$Work/run/companion.txt")
if ([IO.File]::ReadAllText("$Work/run/companion.txt") -cne "caffè 世界`n") { throw 'Installed UTF-8 companion output differs.' }
$preferencesBase = "$Work/home"
if (-not $IsLinux) {
    Invoke-Installed 'native-preferences-base' $PreferenceProbe @()
    $preferencesBase=[IO.File]::ReadAllText("$Work/native-preferences-base.stdout").TrimEnd([char[]]"`r`n")
}
$preferenceObservation=Invoke-InstalledPreferenceCheck $preferencesBase $Work {
    param($expectedDirectory)
    Invoke-Installed 'gui' $cli @() -Idle -ReadyDirectory $expectedDirectory
}
$preferenceObservation | ConvertTo-Json | Set-Content -Encoding utf8NoBOM "$Work/preference-directories.json"
[IO.File]::WriteAllLines("$Work/user-directories.txt", @(Get-ChildItem "$Work/home" -Directory -Recurse | ForEach-Object { [IO.Path]::GetRelativePath("$Work/home",$_.FullName) }))
@{sourceRevision=$Revision; archiveSHA256=$SHA256; platform=$Platform; qualifierRevision=(& git -C $source rev-parse HEAD); observedAt=[DateTime]::UtcNow.ToString('o'); files=$content.files; checks=$checks; inputIdentity=$inputIdentity; realModel=$false; environment='Empty child environment plus isolated homes, offline flags, OS display/system prerequisites; no Python/backend search paths'; limits='Idle GUI only; source-matched injected journey captures and process-module observations remain separate. No human inference, hardware acceleration, native dialog, signing trust or offline model reuse claim.'} |
    ConvertTo-Json -Depth 8 | Set-Content -Encoding utf8NoBOM "$Work/summary.json"
