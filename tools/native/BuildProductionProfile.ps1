#Requires -Version 7.0
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Work,
    [Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{40}$')][string]$Revision,
    [string[]]$ConfigureOptions = @()
)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
Set-StrictMode -Version Latest
$source = (Resolve-Path "$PSScriptRoot/../..").Path
$Work = [IO.Path]::GetFullPath($Work)
New-Item -ItemType Directory -Force $Work | Out-Null
function Invoke-Native([string]$Program, [string[]]$Arguments) {
    & $Program @Arguments
    if ($LASTEXITCODE -ne 0) { throw "Native command failed ($LASTEXITCODE): $Program $Arguments" }
}
$cache = Get-Command ccache -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
if ($IsWindows) {
    # Keep MSVC's linker before MSYS2's unrelated link.exe. Use the same
    # native compiler/tool selection as the retained Windows entrypoint.
    $directories = foreach ($name in @('cmake', 'ninja', 'cl', 'link', 'lib', 'rc', 'mt', 'cvtres')) {
        Split-Path (Get-Command $name -CommandType Application -ErrorAction Stop | Select-Object -First 1 -ExpandProperty Source)
    }
    if ($cache) { $directories += Split-Path $cache.Source }
    $env:PATH = (($directories + @('C:/msys64/usr/bin', "$env:SystemRoot/System32")) | Select-Object -Unique) -join ';'
}
$ffmpegArguments = @("-DDESTINATION=$Work/ffmpeg")
$armSdkOptions = @()
if ($IsMacOS -and [Runtime.InteropServices.RuntimeInformation]::OSArchitecture.ToString() -eq 'Arm64') {
    if (-not [IO.Path]::IsPathFullyQualified($env:SDKROOT) -or -not (Test-Path -LiteralPath $env:SDKROOT -PathType Container)) {
        throw 'Arm production requires the verified native SDKROOT from the cancellation preflight.'
    }
    $ffmpegArguments += @("-DTRANSCRIBE_FFMPEG_SYSROOT=$env:SDKROOT", "-DCC=$env:CC", "-DTRANSCRIBE_FFMPEG_DEPLOYMENT_TARGET=$env:MACOSX_DEPLOYMENT_TARGET")
    $armSdkOptions += @("-DCMAKE_OSX_SYSROOT=$env:SDKROOT", "-DCMAKE_OSX_DEPLOYMENT_TARGET=$env:MACOSX_DEPLOYMENT_TARGET")
}
if ($cache -and -not $IsWindows) { $ffmpegArguments += "-DCCACHE=$($cache.Source)" }
Invoke-Native cmake ($ffmpegArguments + @('-P', "$source/cmake/BuildFFmpeg.cmake"))
$options = @('-S', $source, '-B', "$Work/build", '-G', 'Ninja',
    '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_EXPORT_COMPILE_COMMANDS=ON',
    '-DBUILD_TESTING=ON', '-DTRANSCRIBE_PROFILE=production',
    '-DTRANSCRIBE_BUILD_GUI=ON', "-DTRANSCRIBE_FFMPEG_ROOT=$Work/ffmpeg/install",
    "-DTRANSCRIBE_SOURCE_REVISION=$Revision")
if ($cache) { $options += @("-DCMAKE_C_COMPILER_LAUNCHER=$($cache.Source)", "-DCMAKE_CXX_COMPILER_LAUNCHER=$($cache.Source)") }
$options += $ConfigureOptions
if ($env:TRANSCRIBE_RELEASE_VERSION) { $options += "-DTRANSCRIBE_RELEASE_VERSION=$env:TRANSCRIBE_RELEASE_VERSION" }
$options += $armSdkOptions
Invoke-Native cmake $options
Invoke-Native cmake @('--build', "$Work/build", '--parallel', '2', '--verbose')
# The shared checker supplies its cache-bound FFmpeg runtime environment.
Invoke-Native cmake @("-DSOURCE=$source", "-DBUILD=$Work/build", "-DWORK=$Work/evidence",
    '-DPROFILE=production', '-P', "$source/tests/native/BuildProfile.cmake")
& "$source/tests/native/ReferenceQuality.ps1" 1> "$Work/evidence/reference-quality.log" 2>&1
& "$source/tests/native/ReferenceFixtures.ps1" -Work "$Work/oracle-fixtures" 1> "$Work/evidence/reference-fixtures.log" 2>&1
& "$source/tests/native/ProductionQualification.ps1" -Work "$Work/qualification-contract" 1> "$Work/evidence/production-qualification.log" 2>&1
& "$source/tests/native/CTestGate.ps1" -Work "$Work/negative-gate" 1> "$Work/evidence/ctest-gate.log" 2>&1
& "$source/tools/native/InvokeModelFreeTests.ps1" -Build "$Work/build" -Evidence "$Work/evidence/ctest" -Gui ON -Revision $Revision
@{
    observedAt = [DateTime]::UtcNow.ToString('o'); revision = $Revision
    profile = 'production'; gui = 'ON'; checks = 7; failed = 0; skipped = 0
    os = [Runtime.InteropServices.RuntimeInformation]::OSDescription
    architecture = [Runtime.InteropServices.RuntimeInformation]::OSArchitecture.ToString()
    ctest = Get-Content -Raw "$Work/evidence/ctest/summary.json" | ConvertFrom-Json
    coverage = 'GUI-enabled production CPU compilation, staged help/content and full exact model-free CTest with no macOS exclusions. Synthetic identity errors only; no real model initialization/inference or parity.'
} | ConvertTo-Json -Depth 12 | Set-Content -Encoding utf8NoBOM "$Work/evidence/summary.json"
