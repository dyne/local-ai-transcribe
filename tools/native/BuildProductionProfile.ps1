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
$aria2 = Get-Command aria2c -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
$downloadOptions = @()
if ($aria2) { $downloadOptions += "-DTRANSCRIBE_ARIA2C:FILEPATH=$($aria2.Source)" }
if ($IsWindows) {
    if ($env:GITHUB_ACTIONS -eq 'true') {
        # CI-only build tools. Keep the driver, registry and machine PATH untouched.
        $version = '1.4.370.0'
        $digest = '05b984f7279c82b5e4cee9db326ade1f759230fa07a37f5f1f486f158f3a4102'
        $url = "https://sdk.lunarg.com/sdk/download/$version/windows/vulkan_sdk.exe"
        $archive = Join-Path $Work "vulkan-$version.exe"
        $env:VULKAN_SDK = Join-Path $Work "VulkanSDK-$version"
        Invoke-Native cmake ($downloadOptions + @("-DDOWNLOAD_URL=$url", "-DDOWNLOAD_ARCHIVE=$archive",
            "-DDOWNLOAD_SHA256=$digest", '-P', "$source/cmake/DownloadPinnedArchive.cmake"))
        $install = Start-Process -FilePath $archive -Wait -PassThru -ArgumentList @(
            '--root', ('"' + $env:VULKAN_SDK + '"'), '--accept-licenses', '--default-answer',
            '--confirm-command', 'install', 'copy_only=1')
        if ($install.ExitCode -ne 0 -or !(Test-Path "$env:VULKAN_SDK/Bin/glslc.exe")) {
            throw 'Vulkan SDK tool extraction failed.'
        }
    }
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
Invoke-Native cmake ($downloadOptions + $ffmpegArguments + @('-P', "$source/cmake/BuildFFmpeg.cmake"))
$options = @('-S', $source, '-B', "$Work/build", '-G', 'Ninja',
    '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_EXPORT_COMPILE_COMMANDS=ON',
    '-DBUILD_TESTING=ON', '-DTRANSCRIBE_PROFILE=production',
    '-DTRANSCRIBE_BUILD_GUI=ON', "-DTRANSCRIBE_FFMPEG_ROOT=$Work/ffmpeg/install",
    "-DTRANSCRIBE_SOURCE_REVISION=$Revision")
if ($IsWindows) {
    Invoke-Native cmake ($downloadOptions + @('-DNATIVE_SDK_PLATFORM=windows_x64', "-DNATIVE_SDK_DESTINATION=$Work/sdk",
        '-P', "$source/cmake/AcquireNativeSDK.cmake"))
    $sdk = @(Get-ChildItem "$Work/sdk" -Directory -Filter 'openvino_genai_*')
    if ($sdk.Count -ne 1) { throw 'Expected one pinned OpenVINO GenAI SDK.' }
    $root = $sdk[0].FullName
    $options += @("-DCMAKE_PREFIX_PATH=$root/runtime/cmake;$Work/ffmpeg/install",
        "-DTRANSCRIBE_NATIVE_SDK_ROOT=$root", '-DCMAKE_TRY_COMPILE_CONFIGURATION=Release')
    if ($env:GITHUB_ACTIONS -eq 'true') {
        $options += '-DTRANSCRIBE_REQUIRE_VULKAN=ON'
    }
}
if ($cache) { $options += @("-DCMAKE_C_COMPILER_LAUNCHER=$($cache.Source)", "-DCMAKE_CXX_COMPILER_LAUNCHER=$($cache.Source)") }
$options += $ConfigureOptions
if ($env:TRANSCRIBE_RELEASE_VERSION) { $options += "-DTRANSCRIBE_RELEASE_VERSION=$env:TRANSCRIBE_RELEASE_VERSION" }
$options += $armSdkOptions
Invoke-Native cmake $options
Invoke-Native cmake @('--build', "$Work/build", '--parallel', '2', '--verbose')
# The shared checker supplies its cache-bound FFmpeg runtime environment.
Invoke-Native cmake @("-DSOURCE=$source", "-DBUILD=$Work/build", "-DWORK=$Work/evidence",
    '-DPROFILE=production', '-P', "$source/tests/native/BuildProfile.cmake")
if ($IsWindows -and $env:GITHUB_ACTIONS -eq 'true') {
    Add-Content -LiteralPath "$Work/build/whisper-sources.txt" -Value "Vulkan SDK build tools $url SHA256 $digest. The host driver provides vulkan-1.dll."
}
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
    coverage = 'GUI-enabled production compilation, staged help/content and full model-free CTest. Synthetic identity errors only. No real model initialization, acceleration or parity claim.'
} | ConvertTo-Json -Depth 12 | Set-Content -Encoding utf8NoBOM "$Work/evidence/summary.json"
