#Requires -Version 7.0
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Work,
    [Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{40}$')][string]$Revision,
    [Parameter(Mandatory)][ValidateSet('x64','arm64','x86_64')][string]$Architecture
)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
Set-StrictMode -Version Latest
if (-not ($IsWindows -or $IsMacOS) -or $env:CI -ne 'true') { throw 'Desktop production packaging requires Windows/macOS CI.' }
$source = (Resolve-Path "$PSScriptRoot/../..").Path
if ((& git -C $source rev-parse HEAD) -ne $Revision -or $LASTEXITCODE -ne 0) { throw 'Package revision differs from checkout HEAD.' }
$Work = [IO.Path]::GetFullPath($Work)
if (Test-Path -LiteralPath $Work) { throw 'Use a fresh package work directory.' }
New-Item -ItemType Directory -Path $Work | Out-Null
New-Item -ItemType Directory "$Work/package-evidence" | Out-Null
@{observedAt=[DateTime]::UtcNow.ToString('o'); revision=$Revision; architecture=$Architecture; os=[Runtime.InteropServices.RuntimeInformation]::OSDescription; mode='GUI ON model-free native package CI'; realModel=$false} |
    ConvertTo-Json | Set-Content -Encoding utf8NoBOM "$Work/package-evidence/intent.json"
function Invoke-Native([string]$Program, [string[]]$Arguments) {
    & $Program @Arguments
    if ($LASTEXITCODE -ne 0) { throw "Native command failed ($LASTEXITCODE): $Program $Arguments" }
}
$configure = @()
if ($IsMacOS) {
    if ($Architecture -notin @('arm64','x86_64')) { throw 'macOS requires an explicit native architecture.' }
    $hostArch = (& uname -m).Trim()
    if ($hostArch -ne $Architecture) { throw "Expected native $Architecture runner; observed $hostArch" }
    $ssl = (& brew --prefix openssl@3).Trim()
    if ($LASTEXITCODE -ne 0) { throw 'Cannot locate selected Homebrew OpenSSL.' }
    $formula = @(Get-ChildItem -LiteralPath "$ssl/.brew" -Filter '*.rb' -File)
    if ($formula.Count -ne 1) { throw 'Installed OpenSSL formula identity is ambiguous.' }
    $recipe = Get-Content -Raw -LiteralPath $formula[0].FullName
    $url = [regex]::Match($recipe, '(?m)^\s*url "([^"]*openssl-([0-9][^/"]*)\.tar\.gz)"')
    $sha = [regex]::Match($recipe, '(?m)^\s*sha256 "([0-9a-f]{64})"')
    if (-not $url.Success -or -not $sha.Success) { throw 'Cannot bind installed OpenSSL to its source archive.' }
    $archive = "$Work/openssl-source.tar.gz"
    Invoke-WebRequest -Uri $url.Groups[1].Value -OutFile $archive -TimeoutSec 180
    if ((Get-FileHash $archive).Hash.ToLowerInvariant() -ne $sha.Groups[1].Value) { throw 'OpenSSL source archive hash mismatch.' }
    $members = @(& cmake -E tar tf $archive)
    if ($LASTEXITCODE -ne 0) { throw 'Cannot inspect OpenSSL source archive.' }
    $license = @($members | Where-Object { $_ -match '^[^/]+/LICENSE\.txt$' })
    if ($license.Count -ne 1) { throw 'OpenSSL license member is ambiguous.' }
    New-Item -ItemType Directory "$Work/openssl-license" | Out-Null
    Push-Location "$Work/openssl-license"
    try { Invoke-Native cmake @('-E','tar','xf',$archive,$license[0]) } finally { Pop-Location }
    Copy-Item $formula[0].FullName "$Work/openssl-formula.rb"
    @{version=$url.Groups[2].Value; url=$url.Groups[1].Value; sha256=$sha.Groups[1].Value; prefix=$ssl; formulaSHA256=(Get-FileHash $formula[0].FullName).Hash.ToLowerInvariant()} |
        ConvertTo-Json | Set-Content -Encoding utf8NoBOM "$Work/openssl-source.json"
    $configure += @("-DCMAKE_OSX_ARCHITECTURES=$Architecture", "-DTRANSCRIBE_DESKTOP_OPENSSL_LICENSE=$Work/openssl-license/$($license[0])", "-DTRANSCRIBE_DESKTOP_OPENSSL_IDENTITY=$Work/openssl-source.json")
} elseif ($Architecture -ne 'x64' -or [Runtime.InteropServices.RuntimeInformation]::OSArchitecture.ToString() -ne 'X64') {
    throw 'Windows packaging requires a native MSVC x64 host.'
}
& "$source/tools/native/BuildProductionProfile.ps1" -Work $Work -Revision $Revision -ConfigureOptions $configure
Invoke-Native cmake @('--build',"$Work/build",'--target','native-package','--parallel','2')
$platform = if ($IsWindows) { 'windows-x64' } else { "macos-$Architecture" }
$archive = "$Work/build/local-ai-transcribe-$platform.zip"
$relative = if ($IsMacOS) { 'Local AI Transcribe.app/Contents/MacOS' } else { '' }
Invoke-Native cmake @("-DARCHIVE=$archive", "-DWORK=$Work/installed", "-DPROBE=$Work/build/installed-process-probe$(if($IsWindows){'.exe'})", '-DCONFIG=Release','-DPROFILE=production',"-DAPP_RELATIVE=$relative",'-P',"$source/tests/native/InstalledPackage.cmake")
$render = "$Work/package-render"
New-Item -ItemType Directory $render | Out-Null
$suffix = if ($IsWindows) { '.exe' } else { '' }
$binary = "$render/desktop-application-test$suffix"
Copy-Item "$Work/build/desktop-application-test$suffix" $binary
if ($IsWindows) {
    Copy-Item "$Work/installed/extracted/fonts" "$render/fonts" -Recurse
    Get-ChildItem "$Work/installed/extracted" -Filter '*.dll' -File | Copy-Item -Destination $render
} else {
    Copy-Item "$Work/installed/extracted/Local AI Transcribe.app/Contents/Resources/fonts" "$render/fonts" -Recurse
    Copy-Item "$Work/installed/extracted/Local AI Transcribe.app/Contents/Frameworks" "$render/lib" -Recurse
    Invoke-Native cmake @("-DEXECUTABLE=$binary", "-DLIBRARY_DIR=$render/lib", "-DEXPECTED_ARCH=$Architecture",'-P',"$source/cmake/RelocateMac.cmake")
}
New-Item -ItemType Directory -Force "$Work/package-evidence" | Out-Null
function Start-Clean([string]$Executable, [string[]]$Arguments) {
    $start = [Diagnostics.ProcessStartInfo]::new()
    $start.FileName = $Executable
    $start.UseShellExecute = $false
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    foreach ($argument in $Arguments) { $start.ArgumentList.Add($argument) }
    $start.Environment['PATH'] = $(if($IsWindows){"$env:SystemRoot/System32"}else{'/nonexistent'})
    [void]$start.Environment.Remove('LD_LIBRARY_PATH')
    [void]$start.Environment.Remove('DYLD_LIBRARY_PATH')
    $start.Environment['SDL_RENDER_DRIVER'] = 'software'
    [Diagnostics.Process]::Start($start)
}
$shipped = Start-Clean "$Work/installed/extracted/$relative/local-ai-transcribe$suffix" @()
$out = $shipped.StandardOutput.ReadToEndAsync(); $err = $shipped.StandardError.ReadToEndAsync()
$stayedLive = -not $shipped.WaitForExit(3000)
if ($stayedLive) { $shipped.Kill(); $shipped.WaitForExit() }
[IO.File]::WriteAllText("$Work/package-evidence/shipped.stdout",$out.GetAwaiter().GetResult())
[IO.File]::WriteAllText("$Work/package-evidence/shipped.stderr",$err.GetAwaiter().GetResult())
@{seconds=3; stayedLive=$stayedLive; terminatedOwnedIdleProcess=$stayedLive; noJobStarted=$true} | ConvertTo-Json | Set-Content "$Work/package-evidence/shipped.json"
if (-not $stayedLive) { throw "Shipped GUI exited during bounded idle launch: $($shipped.ExitCode)" }
$shipped.Dispose()
$journey = Start-Clean $binary @("$Work/package-evidence/journeys",'--native-session')
$out = $journey.StandardOutput.ReadToEndAsync(); $err = $journey.StandardError.ReadToEndAsync()
$timedOut = -not $journey.WaitForExit(240000)
if ($timedOut) { $journey.Kill(); $journey.WaitForExit() }
[IO.File]::WriteAllText("$Work/package-evidence/journeys.stdout",$out.GetAwaiter().GetResult())
[IO.File]::WriteAllText("$Work/package-evidence/journeys.stderr",$err.GetAwaiter().GetResult())
if ($timedOut -or $journey.ExitCode -ne 0) { throw "Packaged-asset native journey failed (timeout=$timedOut): $($journey.ExitCode)" }
$journey.Dispose()
$originalPath = $env:PATH
$originalDyld = $env:DYLD_LIBRARY_PATH
try {
    $env:PATH = $(if($IsWindows){"$env:SystemRoot/System32"}else{'/nonexistent'})
    $env:DYLD_LIBRARY_PATH = $null
    [IO.File]::WriteAllText("$Work/installed/companion.srt","1`n00:00:00,000 --> 00:00:01,000`ncaffè 世界`n`n")
    Invoke-Native "$Work/installed/extracted/$relative/srt2txt$suffix" @("$Work/installed/companion.srt",'--output',"$Work/installed/companion.txt")
    if ([IO.File]::ReadAllText("$Work/installed/companion.txt") -cne "caffè 世界`n") { throw 'Packaged UTF-8 companion output differs.' }
} finally { $env:PATH=$originalPath; $env:DYLD_LIBRARY_PATH=$originalDyld }
@{revision=$Revision; platform=$platform; archiveSHA256=(Get-FileHash $archive).Hash.ToLowerInvariant(); nativeJourneyExit=0; gui='ON'; realModel=$false; dialogCoverage='Injected picker/opener answers; native OS acceptance not qualified'; signing='Windows unsigned; macOS ad-hoc only; no Developer ID/notarization'} |
    ConvertTo-Json | Set-Content -Encoding utf8NoBOM "$Work/package-evidence/summary.json"
