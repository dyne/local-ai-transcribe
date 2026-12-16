#Requires -Version 7.0
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Work,
    [Parameter(Mandatory)][ValidateSet('ON', 'OFF')][string]$Gui,
    [Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{40}$')][string]$Revision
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
if ($cache -and -not $IsWindows) { $ffmpegArguments += "-DCCACHE=$($cache.Source)" }
Invoke-Native cmake ($ffmpegArguments + @('-P', "$source/cmake/BuildFFmpeg.cmake"))
$options = @('-S', $source, '-B', "$Work/build", '-G', 'Ninja',
    '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_EXPORT_COMPILE_COMMANDS=ON',
    '-DBUILD_TESTING=OFF', '-DTRANSCRIBE_PROFILE=production',
    "-DTRANSCRIBE_BUILD_GUI=$Gui", "-DTRANSCRIBE_FFMPEG_ROOT=$Work/ffmpeg/install",
    "-DTRANSCRIBE_SOURCE_REVISION=$Revision")
if ($cache) { $options += @("-DCMAKE_C_COMPILER_LAUNCHER=$($cache.Source)", "-DCMAKE_CXX_COMPILER_LAUNCHER=$($cache.Source)") }
Invoke-Native cmake $options
Invoke-Native cmake @('--build', "$Work/build", '--parallel', '2', '--verbose')
# Staging inspection has an explicit codec-runtime environment. Relocatable
# distribution packaging and platform parity remain later milestone gates.
$originalPath = $env:PATH
$originalDyld = $env:DYLD_LIBRARY_PATH
try {
    if ($IsWindows) { $env:PATH = "$Work/ffmpeg/install/bin;$originalPath" }
    if ($IsMacOS) { $env:DYLD_LIBRARY_PATH = "$Work/ffmpeg/install/lib" }
    Invoke-Native cmake @("-DSOURCE=$source", "-DBUILD=$Work/build", "-DWORK=$Work/evidence",
        '-DPROFILE=production', '-P', "$source/tests/native/BuildProfile.cmake")
} finally {
    $env:PATH = $originalPath
    $env:DYLD_LIBRARY_PATH = $originalDyld
}
@{
    observedAt = [DateTime]::UtcNow.ToString('o'); revision = $Revision
    profile = 'production'; gui = $Gui; checks = 4; failed = 0; skipped = 0
    os = [Runtime.InteropServices.RuntimeInformation]::OSDescription
    architecture = [Runtime.InteropServices.RuntimeInformation]::OSArchitecture.ToString()
    coverage = 'CPU compilation, graph, staged help and content only; no models, inference or application parity.'
} | ConvertTo-Json | Set-Content -Encoding utf8NoBOM "$Work/evidence/summary.json"
