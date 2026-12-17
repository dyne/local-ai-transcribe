# Windows and macOS production package contracts

The standard `model-free.yml` production matrix uses native Windows MSVC x64,
macOS Arm64 (`macos-26`) and macOS Intel (`macos-26-intel`) runners. All build GUI ON production, then execute
the full exact model-free inventory: Windows198 and macOS200, with no macOS
exclusions. Linux production/musl defaults are separate and unchanged. No
workflow acquires, initializes or transcribes real model weights.

macOS production forces curl's `CURL_ZLIB`, `CURL_BROTLI` and `CURL_ZSTD`
cache strings to `OFF`, including preexisting `AUTO` entries. These optional
HTTP compression dependencies must not enter either the shipped app or its
separate package-asset journey executable through host discovery. The pinned
curl macro creates cache strings, so parent normal variables alone do not
enforce that policy. HTTPS/OpenSSL and strict runtime ownership checks remain
enabled; unowned Homebrew libraries are not copied as a workaround.

Only the Arm package lane resolves the image-default Xcode through
`xcode-select -p`, validates major26 and exports `DEVELOPER_DIR` plus its
resolved C/C++ compilers. It uses no hardcoded Xcode installation path or
fallback. Xcode26 supplies the required C++20 cancellation types without
experimental switches. The former `macos-15` route twice canceled without
acquiring a runner; the alternate standard `macos-26` route still must execute
all native package gates. Artifact labels consequently use `production-macos-26`.
Before dependency builds, the Arm lane logs Xcode, SDK, compiler and actual
host runtime, then compiles, links and runs `stop_source`, `stop_token` and
`jthread` cancellation with a ten-second process bound. The macOS
SDK is resolved with `xcrun --sdk macosx --show-sdk-path`, validated and passed
as `-isysroot` to the probe. Its verified `SDKROOT` is exported for the full
Arm job; CMake receives `CMAKE_OSX_SYSROOT` and FFmpeg receives its explicit
`--sysroot`, selected compiler and compile/link deployment flags. These values
are retained in preflight metadata, CMakeCache and FFmpeg build options.
The explicit deployment
target is 15.0; this is a build target, while execution evidence applies to the
actual hosted macOS version. Package load-command metadata records the actual
SDK/minimum version. Intel packaging and the independent diagnostic keep their
existing defaults. This route executes on the actual hosted macOS26 version;
the 15.0 deployment target does not establish a macOS15 runtime test.
No cancellation implementation or test inventory changes.

`BuildDesktopRelease.ps1` reuses `BuildProductionProfile.ps1` and the existing
`native-package` target. Windows keeps `local-ai-transcribe-windows-x64.zip`.
macOS produces `local-ai-transcribe-macos-arm64.zip` and
`local-ai-transcribe-macos-x86_64.zip`, each containing `Local AI Transcribe.app`.
The GUI/CLI executable and `srt2txt` live in `Contents/MacOS`; fonts and asset
notices live in `Contents/Resources`, matching SDL's bundle base-directory
contract. Owned dylibs live in `Contents/Frameworks`. CLI arguments use the
same GUI executable, including when invoked directly from the app bundle.

The production branch stages the application and assets with CMake install,
collects the actual runtime dependency closure and records source, compiler,
architecture and file identities. FFmpeg uses the pinned native source build.
Windows copies the matching MSVC redistributable runtime files and codecs,
rejects debug DLLs and verifies x64 PE headers. macOS accepts only dylibs
owned by that FFmpeg prefix or the selected OpenSSL keg. The installed Homebrew
formula binds OpenSSL's source URL/hash/version; CI verifies that source
archive and packages its license alongside the formula identity. macOS production explicitly disables curl8.24's optional `USE_LIBIDN2` discovery: model origins use ASCII hostnames, and UTF-8 path handling/HTTPS with OpenSSL stay enabled. The runtime ownership gate remains strict; optional Homebrew libraries are not implicitly redistributed. System Apple
frameworks, libSystem and libc++ remain OS prerequisites.

Every copied Mach-O is checked for its single expected architecture. Non-system
load commands are rewritten to bundle-relative paths and original rpaths are
removed before signing starts. Nested dylibs and the companion receive ad-hoc
signatures first; the top-level bundle is sealed last, without separately
signing its main executable as a bundle. Strict nested-code and bundle
verification repeats after ZIP extraction. No deep-sign shortcut is used.
These are development artifacts: bundle version0.0.0/build1 and exact source
revision are recorded; a semantic release version is assigned later by the
publication workflow. Windows packages are unsigned. No Developer ID,
notarization, Windows signing credentials or public release is attempted.
Gatekeeper/quarantine acceptance is outside this model-free package check.

Each ZIP includes licenses, dependency/source pins, runtime source paths,
inspection facts, release metadata and SHA256SUMS; the archive has a separate
SHA256 sidecar. CI extracts it outside the source/build trees and reuses
`InstalledPackage.cmake` with Python and SDK directories absent from PATH and
library search variables cleared. It checks GUI-binary help/device listing
and the companion, then requires exact UTF-8 conversion of synthetic SRT.
A bounded idle launch exercises the shipped GUI in the host desktop. A
separate injection-enabled executable renders the shared SDL/app code using
the extracted package fonts and runtime libraries. That executable is a
validation artifact and is never shipped in the ZIP. Native picker/opener
answers are injected; actual dialog acceptance, external file associations,
real-model quality/performance and the later L7 release matrix remain separate.

Local verification is Linux GUI-preview only. Portable recipe fixtures test ZIP
integrity and forbidden payload rejection; mocked macOS tools validate load-path,
rpath, architecture and signing error handling without claiming Mach-O execution.
Actual Windows/macOS build, signatures, dependency closure and rendering require
the exact candidate's native CI artifacts.
