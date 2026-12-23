#Requires -Version 7.0
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Work,
    [Parameter(Mandatory)][ValidatePattern('^[0-9a-fA-F]{40}$')][string]$Revision,
    [string]$InputFile,
    [string]$ExpectedTranscriptFile,
    [string]$SdkArchive,
    [switch]$BuildOnly,
    [switch]$PackageOnly,
    [switch]$TestOnly,
    [ValidateSet('ON')][string]$Gui = 'ON',
    [switch]$HumanQualification,
    [ValidateSet('NPU', 'ModelIndependent')][string]$Validation = 'NPU',
    [string]$HubCache,
    [string]$NpuModelRevision = 'b568445dd5dc8c695bde596f8acbb4694fd6ba64',
    [string]$MsysRoot = $env:MSYS2_ROOT
)
$ErrorActionPreference = 'Stop'
if (@($BuildOnly, $PackageOnly, $TestOnly | Where-Object { $_ }).Count -gt 1) { throw '-BuildOnly, -PackageOnly and -TestOnly are mutually exclusive.' }
if (-not ($BuildOnly -or $PackageOnly -or $TestOnly) -and $Validation -eq 'NPU') {
    Import-Module "$PSScriptRoot/HumanQualification.psm1" -Force
    Assert-HumanQualification -Confirmed:$HumanQualification
}
if (-not $IsWindows) { throw 'Windows is required for native inference packaging. Use CMake for the Linux media preview.' }
if ($env:GITHUB_ACTIONS -eq 'true' -and -not ($BuildOnly -or $PackageOnly -or $TestOnly)) { throw 'GitHub Actions requires -BuildOnly, -PackageOnly or -TestOnly; all supervised validation is model-free.' }
if ($TestOnly -and ($InputFile -or $ExpectedTranscriptFile -or $HubCache)) { throw '-TestOnly uses injected outputs and synthetic fixtures, not real media/model arguments.' }
if (-not ($BuildOnly -or $PackageOnly -or $TestOnly) -and $Validation -eq 'NPU' -and -not $InputFile) { throw '-Validation NPU requires -InputFile with your local audio file.' }
if ($ExpectedTranscriptFile -and $Validation -ne 'NPU') { throw '-ExpectedTranscriptFile requires -Validation NPU.' }
if ($InputFile) {
    $InputFile = (Resolve-Path -LiteralPath $InputFile).Path
    if (-not [IO.File]::Exists($InputFile)) { throw 'InputFile must be a file.' }
}
if ($ExpectedTranscriptFile) {
    $ExpectedTranscriptFile = (Resolve-Path -LiteralPath $ExpectedTranscriptFile).Path
    if (-not [IO.File]::Exists($ExpectedTranscriptFile)) { throw 'ExpectedTranscriptFile must be a file.' }
}
$source = (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path
$Work = [IO.Path]::GetFullPath($Work)
$relativeWork = [IO.Path]::GetRelativePath($source, $Work)
if (-not [IO.Path]::IsPathRooted($relativeWork) -and $relativeWork -ne '..' -and
    -not $relativeWork.StartsWith('../') -and -not $relativeWork.StartsWith('..\')) {
    throw 'Work must be outside the source tree so extracted-package tests run outside it.'
}
New-Item -ItemType Directory -Force $Work | Out-Null
$cmake = Get-Command cmake -CommandType Application | Select-Object -First 1 -ExpandProperty Source
$ctest = Get-Command ctest -CommandType Application | Select-Object -First 1 -ExpandProperty Source
$cache = Get-Command ccache -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
$aria2 = Get-Command aria2c -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
$downloadOptions = @()
if ($aria2) { $downloadOptions += "-DTRANSCRIBE_ARIA2C:FILEPATH=$($aria2.Source)" }
$toolPath = Join-Path $Work 'native-tools'
New-Item -ItemType Directory -Force $toolPath | Out-Null
$directories = @()
foreach ($name in @('cmake','ctest','ninja','cl','link','lib','rc','mt','cvtres')) {
    $command = Get-Command $name -CommandType Application -ErrorAction Stop | Select-Object -First 1
    $directories += Split-Path $command.Source
}
if (-not $MsysRoot) { $MsysRoot = 'C:/msys64' }
$msys = Join-Path $MsysRoot 'usr/bin'
$posixBin = Join-Path $toolPath 'usr/bin'
# The copied MSYS2 runtime resolves /tmp relative to its isolated root.
New-Item -ItemType Directory -Force -Path $posixBin, (Join-Path $toolPath 'tmp') | Out-Null
if (-not (Test-Path "$msys/bash.exe")) { throw 'MSYS2 bash/make are required for the native MSVC FFmpeg build' }
if (-not (Test-Path "$msys/pkg-config.exe")) { throw 'Install the MSYS2 pkgconf package for the native FFmpeg build' }
# Copy native POSIX orchestration tools with their DLLs, never interpreters.
Get-ChildItem "$msys/*.dll" | Where-Object Name -NotMatch 'python' | Copy-Item -Destination $posixBin
foreach ($name in @('bash','sh','make','pkg-config','pkgconf','sed','awk','grep','cat','cut','basename','dirname','uname','mkdir','rmdir','rm','cp','mv','ln','ls','sort','head','tail','wc','expr','tr','printf','env','install','cmp','diff','find','touch','test','sleep','cygpath','readlink','od','xargs','tee','chmod','uniq','date','mktemp','paste','comm','join','stat','realpath')) {
    if (Test-Path "$msys/$name.exe") { Copy-Item "$msys/$name.exe" $posixBin }
}
$env:PATH = (($directories + @($posixBin, "$env:SystemRoot/System32")) | Select-Object -Unique) -join ';'
$platform = 'windows_x64'
$assetName = 'local-ai-transcribe-windows-x64.zip'
if (Get-Command python,python3,py -CommandType Application -ErrorAction SilentlyContinue) { throw 'Python is visible on the native build PATH' }
@{
    sourceRevision = $Revision
    nativeBuildPath = $env:PATH
    pythonCommandsFound = @()
    os = [Runtime.InteropServices.RuntimeInformation]::OSDescription
    architecture = [Runtime.InteropServices.RuntimeInformation]::OSArchitecture.ToString()
    cmake = $cmake
    ctest = $ctest
    compilerCache = $cache ? $cache.Source : $null
    observedAt = [DateTime]::UtcNow.ToString('o')
} | ConvertTo-Json -Depth 3 | Set-Content -Encoding utf8NoBOM "$Work/native-build-environment.json"
Write-Output 'Native build PATH verified: python, python3 and py are absent.'
Set-Location $source
function Invoke-Native([string]$Program, [string[]]$Arguments) {
    & $Program @Arguments
    if ($LASTEXITCODE -ne 0) { throw "Native command failed (exit $LASTEXITCODE): $Program $Arguments" }
}
$sdkArguments = @("-DNATIVE_SDK_PLATFORM=$platform", "-DNATIVE_SDK_DESTINATION=$Work/sdk")
if ($SdkArchive) { $sdkArguments += "-DNATIVE_SDK_ARCHIVE=$([IO.Path]::GetFullPath($SdkArchive))" }
Invoke-Native $cmake ($downloadOptions + $sdkArguments + @('-P', 'cmake/AcquireNativeSDK.cmake'))
$sdk = Get-ChildItem "$Work/sdk" -Directory | Where-Object Name -Like 'openvino_genai_*' | Select-Object -ExpandProperty FullName
if (@($sdk).Count -ne 1) { throw 'Expected exactly one pinned GenAI SDK' }
$ffmpegArguments = @("-DDESTINATION=$Work/ffmpeg")
if ($cache) { $ffmpegArguments += "-DCCACHE=$($cache.Source)" }
Invoke-Native $cmake ($downloadOptions + $ffmpegArguments + @('-P', 'cmake/BuildFFmpeg.cmake'))
$options = @('-S', $source, '-B', "$Work/build", '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_TRY_COMPILE_CONFIGURATION=Release', "-DBUILD_TESTING=$(($BuildOnly -or $PackageOnly) ? 'OFF' : 'ON')",
    '-DTRANSCRIBE_PROFILE=legacy-windows', "-DTRANSCRIBE_BUILD_GUI=$Gui",
    "-DCMAKE_PREFIX_PATH=$sdk/runtime/cmake;$Work/ffmpeg/install", "-DTRANSCRIBE_NATIVE_SDK_ROOT=$sdk",
    "-DTRANSCRIBE_FFMPEG_ROOT=$Work/ffmpeg/install", "-DTRANSCRIBE_SOURCE_REVISION=$Revision")
if ($env:TRANSCRIBE_RELEASE_VERSION) {
    $options += "-DTRANSCRIBE_RELEASE_VERSION=$env:TRANSCRIBE_RELEASE_VERSION"
}
if ($cache) { $options += @("-DCMAKE_C_COMPILER_LAUNCHER=$($cache.Source)", "-DCMAKE_CXX_COMPILER_LAUNCHER=$($cache.Source)") }
Invoke-Native $cmake $options
if ($PackageOnly) {
    Invoke-Native $cmake @('--build', "$Work/build", '--target', 'native-package', '--parallel', '2', '--verbose')
    foreach ($file in @($assetName, "$assetName.sha256")) {
        if (-not [IO.File]::Exists((Join-Path "$Work/build" $file))) { throw "Package output is absent: $file" }
    }
    Write-Output "Native package: $Work/build/$assetName"
    return
}
if ($BuildOnly) {
    Invoke-Native $cmake @('--build', "$Work/build", '--target', 'local-ai-transcribe', 'srt2txt', '--parallel', '2', '--verbose')
    foreach ($name in @('local-ai-transcribe', 'srt2txt')) {
        $executable = Join-Path "$Work/build" ("$name.exe")
        if (-not [IO.File]::Exists($executable)) { throw "Compiled executable is absent: $executable" }
    }
    Write-Output "Native executables: $Work/build"
    return
}
Invoke-Native $cmake @('--build', "$Work/build", '--parallel', '2', '--verbose')
if ($TestOnly) {
    & "$PSScriptRoot/InvokeModelFreeTests.ps1" -Build "$Work/build" -Evidence "$Work/ctest" -Gui $Gui -Revision $Revision
    return
}
Invoke-Native $ctest @('--test-dir', "$Work/build", '--no-tests=error', '--output-on-failure', '--output-junit', "$Work/native-tests.xml")
Invoke-Native $cmake @('--build', "$Work/build", '--target', 'native-package')
$probe = "$Work/build/installed-process-probe.exe"
Invoke-Native $cmake @("-DARCHIVE=$Work/build/$assetName", "-DWORK=$Work/installed", "-DPROBE=$probe", '-DCONFIG=Release', '-P', 'tests/native/InstalledPackage.cmake')
if ($Validation -eq 'NPU') {
    $smoke = @{ Executable = "$Work/installed/extracted/local-ai-transcribe.exe"; Evidence = "$Work/npu-release";
        InputFile = $InputFile;
        ExpectedModelRevision = $NpuModelRevision; Probe = $probe; ValidateCacheReuse = $true }
    if ($HubCache) { $smoke.HubCache = $HubCache }
    if ($ExpectedTranscriptFile) { $smoke.ExpectedTranscriptFile = $ExpectedTranscriptFile }
    & "$PSScriptRoot/SmokeNpu.ps1" @smoke -HumanQualification
    if ($LASTEXITCODE -ne 0) { throw 'Extracted NPU release validation failed.' }
}
Write-Output "Native package: $Work/build/$assetName"
