#Requires -Version 7.0
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Evidence)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
Set-StrictMode -Version Latest
if (-not $IsMacOS -or $env:CI -ne 'true' -or [Runtime.InteropServices.RuntimeInformation]::OSArchitecture.ToString() -ne 'Arm64') {
    throw 'This toolchain preflight requires the native macOS Arm64 CI host.'
}
New-Item -ItemType Directory -Force $Evidence | Out-Null
@{observedAt=[DateTime]::UtcNow.ToString('o'); developerDirectory=$env:DEVELOPER_DIR; deploymentTarget=$env:MACOSX_DEPLOYMENT_TARGET; runtime=[Runtime.InteropServices.RuntimeInformation]::OSDescription; architecture='arm64'; modelFree=$true} |
    ConvertTo-Json | Set-Content -Encoding utf8NoBOM "$Evidence/intent.json"
function Capture([string]$Name, [string]$Program, [string[]]$Arguments) {
    & $Program @Arguments 1> "$Evidence/$Name.stdout" 2> "$Evidence/$Name.stderr"
    if ($LASTEXITCODE -ne 0) { throw "Toolchain preflight failed ($LASTEXITCODE): $Program $Arguments" }
}
Capture xcode xcodebuild @('-version')
if ((Get-Content -Raw "$Evidence/xcode.stdout") -notmatch '(?m)^Xcode 26(?:\.|\s|$)') {
    throw 'Arm packaging requires the supported image-default Xcode major26; inspect toolchain evidence.'
}
Capture sdk-version xcrun @('--sdk','macosx','--show-sdk-version')
Capture sdk-path xcrun @('--sdk','macosx','--show-sdk-path')
$sdk = (Get-Content -Raw "$Evidence/sdk-path.stdout").Trim()
if (-not [IO.Path]::IsPathFullyQualified($sdk) -or -not (Test-Path -LiteralPath $sdk -PathType Container)) {
    throw 'Resolved macOS SDK is not an existing absolute directory.'
}
$env:SDKROOT = $sdk
@{observedAt=[DateTime]::UtcNow.ToString('o'); sdkRoot=$sdk; deploymentTarget=$env:MACOSX_DEPLOYMENT_TARGET; developerDirectory=$env:DEVELOPER_DIR} |
    ConvertTo-Json | Set-Content -Encoding utf8NoBOM "$Evidence/sdk-selection.json"
Capture compiler-path xcrun @('--find','clang++')
$compiler = (Get-Content -Raw "$Evidence/compiler-path.stdout").Trim()
Capture compiler $compiler @('--version')
@'
#include <atomic>
#include <stop_token>
#include <thread>
int main() {
    std::stop_source source;
    const std::stop_token token = source.get_token();
    if (!token.stop_possible() || token.stop_requested()) return 1;
    if (!source.request_stop() || !token.stop_requested()) return 2;
    std::atomic<bool> observed{false};
    std::jthread worker([&](std::stop_token stop) {
        while (!stop.stop_requested()) std::this_thread::yield();
        observed.store(true);
    });
    if (!worker.request_stop()) return 3;
    worker.join();
    return observed.load() ? 0 : 4;
}
'@ | Set-Content -Encoding utf8NoBOM "$Evidence/cancellation.cpp"
Capture compile $compiler @('-std=c++20','-arch','arm64','-isysroot',$sdk,"-mmacosx-version-min=$env:MACOSX_DEPLOYMENT_TARGET","$Evidence/cancellation.cpp",'-o',"$Evidence/cancellation")
Capture build-version otool @('-l',"$Evidence/cancellation")
$start = [Diagnostics.ProcessStartInfo]::new("$Evidence/cancellation")
$start.UseShellExecute = $false
$start.RedirectStandardOutput = $true
$start.RedirectStandardError = $true
$process = [Diagnostics.Process]::Start($start)
$stdout = $process.StandardOutput.ReadToEndAsync(); $stderr = $process.StandardError.ReadToEndAsync()
$timedOut = -not $process.WaitForExit(10000)
if ($timedOut) { $process.Kill(); $process.WaitForExit() }
[IO.File]::WriteAllText("$Evidence/run.stdout",$stdout.GetAwaiter().GetResult())
[IO.File]::WriteAllText("$Evidence/run.stderr",$stderr.GetAwaiter().GetResult())
$exitCode = $process.ExitCode
$process.Dispose()
@{observedAt=[DateTime]::UtcNow.ToString('o'); timeoutSeconds=10; timedOut=$timedOut; exitCode=$exitCode; binarySHA256=(Get-FileHash "$Evidence/cancellation").Hash.ToLowerInvariant(); coverage='Actual stop_source/token and jthread cancellation compiled, linked and run on hosted Arm macOS; no model.'} |
    ConvertTo-Json | Set-Content -Encoding utf8NoBOM "$Evidence/result.json"
if ($timedOut -or $exitCode -ne 0) { throw "C++20 cancellation preflight failed (timeout=$timedOut): $exitCode" }
