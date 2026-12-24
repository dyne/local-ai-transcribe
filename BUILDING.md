# Building and testing Local AI Transcribe

The Linux x86-64 production package uses the pinned Dyne musl toolchain in
isolated CI, with fully static executables and an X11 software-rendered GUI.
See [the Linux release contract](tests/reference/linux-musl-release.md) for
toolchain identity, display/dialog prerequisites and model-free qualification.
Local Linux builds remain the GUI-enabled preview described below.

Build prerequisites are CMake 3.22+, a C++20 compiler, Ninja, bash and make.
Windows builds use an x64 MSVC developer shell, the Windows SDK, and MSYS2 bash,
make and pkgconf.

## Legacy Windows build

To compile the application and converter without running tests or creating
a package, run this command in an x64 MSVC developer shell.

```powershell
./tools/native/BuildAndPackage.ps1 -Work (Join-Path ([IO.Path]::GetTempPath()) 'transcribe-build') -Revision (git rev-parse HEAD) -BuildOnly
```

The script acquires SHA-256-pinned native GenAI/runtime/tokenizer archives and
builds pinned FFmpeg, SSG/FFTW, curl and JSON sources. Its build PATH excludes
Python. `-TestOnly` builds with `BUILD_TESTING=ON`, runs the exact model-free
CTest inventory and application/converter checks, then returns before packaging
or real-model validation. Builds use `-Gui ON`; exercise command-line arguments
and `srt2txt` from that same desktop build. `-BuildOnly` produces
`local-ai-transcribe` and `srt2txt`, then returns
before tests, inference or packaging. `-PackageOnly` instead builds the native
archive and checksum, then returns before tests, installed checks or inference.
These three modes are mutually exclusive. Reuse an SDK archive with
`-SdkArchive <absolute-path>`; select MSYS2 with `-MsysRoot <directory>`.
`-Work` must be outside the source tree.

For Windows CMake builds, acquire the SDK with `cmake/AcquireNativeSDK.cmake`,
`NATIVE_SDK_PLATFORM=windows_x64` and an absolute
`NATIVE_SDK_DESTINATION`. Run `cmake -DDESTINATION=<absolute-prefix>
-P cmake/BuildFFmpeg.cmake`, then configure with
`CMAKE_PREFIX_PATH=<sdk>/runtime/cmake;<ffmpeg>/install`,
`TRANSCRIBE_PROFILE=legacy-windows`, `TRANSCRIBE_NATIVE_SDK_ROOT=<sdk>` and
`TRANSCRIBE_FFMPEG_ROOT=<ffmpeg>/install` and `TRANSCRIBE_BUILD_GUI=ON`.
Use `-DBUILD_TESTING=OFF` for a
compile-only build. Build with `cmake --build <build> --parallel 2 --verbose`.
Enable the ccache compiler launcher when available. `make build`, `make test`
and `make package` wrap the native CMake targets; pass `CMAKE_OPTIONS` and
`BUILD_DIR` for your SDK paths.

## Linux preview build

Use the pinned FFmpeg prefix and SDL3 desktop development dependencies. The
Linux native picker uses an available desktop portal or Zenity. The preview
build requires no OpenVINO SDK, OpenCL loader, or model.

```sh
cmake -DDESTINATION="$PWD/build/ffmpeg" -P cmake/BuildFFmpeg.cmake
cmake -S . -B build/preview -G Ninja -DCMAKE_BUILD_TYPE=Release -DTRANSCRIBE_PROFILE=local-preview -DTRANSCRIBE_BUILD_GUI=ON \
  -DTRANSCRIBE_FFMPEG_ROOT="$PWD/build/ffmpeg/install" -DBUILD_TESTING=OFF
cmake --build build/preview --parallel 2
./build/preview/local-ai-transcribe
./build/preview/local-ai-transcribe -R "$HOME/Videos"
```

Set `-DBUILD_TESTING=ON` to run `ctest --test-dir build/preview --no-tests=error
--output-on-failure`. The synthetic loopback Hub tests require OpenSSL development
files and run independently of the app. Local checks, CI and packaging use
`TRANSCRIBE_BUILD_GUI=ON`; the same application exposes the CLI entrypoint.

Preview accepts `--device list` as an inert query and rejects `--model`,
`--language`, `--offline` and device selection. Cached files and environment
variables cannot select production at runtime. The Linux model-free suite
requires a kernel-enforced network-denial and syscall-audit test with synthetic
cache sentinels, unchanged-output checks and native stop/restart coverage.

## Desktop candidate validation

CMake also provides named `local-preview` and `production` presets.
`local-preview` is the default profile on every host and excludes whisper.cpp,
ggml, OpenVINO and the model-fetch executable. Tests may build a synthetic
loopback Hub transport; `BUILD_TESTING=OFF` excludes that transport too.
Select production explicitly with `cmake --preset production` and supply the
pinned FFmpeg prefix and ccache compiler launchers as above. Use separate build
directories when switching profiles.

The production profile links verified whisper.cpp source at
`96ec4d9823e9d0211944172da35f9f29134af990` through an in-process C API adapter.
For whisper.cpp the shared CLI/desktop setup resolves the pinned multilingual
GGML identity and reports its name/path; online misses may fetch that file into
the shared Hub cache. `--offline` forbids fetching. Transfers verify size/type/hash
before atomic publication, support cancellation and retain old IR caches.
The model context lasts one batch; each file gets fresh inference state. The
existing decoder/SSG supply bounded source windows, and only the inference
call pads short input. Segment times are converted from centiseconds once and
clipped to the unpadded source interval. `--language` accepts auto detection,
language codes and legacy `<|code|>` tokens. The adapter has model-free injected
coverage; real loading, quality and memory remain pending human validation.
See [GGML identities and cache behavior](tests/reference/ggml-models.md).
The existing Windows build/package script explicitly uses
`legacy-windows` and preserves its migration behavior. Production CI compiles
GUI-enabled builds on Linux, macOS and Windows and runs full applicable
model-free CTest plus target graphs, staged help and content with an explicit
codec-library environment. macOS requires all 200 native/model-free tests with
no service exclusions. Windows and both macOS architectures also build
[desktop packages](tests/reference/desktop-packages.md), check extracted
entrypoints and render with packaged assets. Signing/distribution acceptance
and real-model quality remain separate qualification gates.

The [source and advisory record](tests/reference/build-profiles.md) records the
pin, current security limitations and exact profile checks.

The repository contains source only. The versioned
[behavior and quality guide](tests/reference/behavior-v1.md) records the
v3.3.3 CLI, desktop, output and resume contracts. Its
[corpus manifest](tests/reference/corpus-v1.json) pins licensed fetched/generated
fixtures, an original-engine model snapshot and numeric quality/timing bounds;
media and model weights are not committed. Real transcription reference and
candidate qualification belong to the human after terminal review, against the
reviewed SHA and exact artifacts. Quality, timing, memory, hardware and inference
parity remain **pending human validation**. No automatic workflow runs the
reference, acquires weights or performs actual transcription.

All supervised local and CI checks are model-free. Use
`BUILD_TESTING=ON` and `ctest --test-dir <build> --no-tests=error
--output-on-failure` for independent contracts. The quality comparator can be
checked without media or models with
`pwsh -NoProfile -File tests/native/ReferenceQuality.ps1`; deterministic
silence/noise generation uses `tools/native/PrepareReferenceCorpus.ps1
-Destination <new-directory> -GeneratedOnly`. Guard/fixture checks use
`pwsh -NoProfile -File tests/native/ReferenceFixtures.ps1 -Work <new-directory>`.
`CaptureReference.ps1` preserves the human Windows CPU reference procedure;
see the [human handoff](tests/reference/behavior-v1.md#human-qualification-after-terminal-review).
Real-model tools require `-HumanQualification` and reject CI and assistant
sessions before acquisition or execution. Assistants must never invoke their
real-model paths or bypass these guards.

## Hardware smoke test

Run this target against a built or extracted executable. It reports the OS,
architecture, build profile, compiled backends and enumerated devices, then
prints the path to the saved diagnostics and JSON report. PowerShell 7 is
required.

```sh
make test-hardware HARDWARE_EXE=/path/to/local-ai-transcribe
```

On Windows, point at the extracted `local-ai-transcribe.exe`. On macOS,
use `Local AI Transcribe.app/Contents/MacOS/local-ai-transcribe`, quoting
the full path. The equivalent direct command is
`pwsh -NoProfile -File tools/native/SmokeNpu.ps1 -Executable <path> -Evidence <directory>`.

For a real transcription check after review, pass
`HARDWARE_OPTIONS='-InputFile speech.wav -Device GPU -Model /path/to/ggml-tiny.bin -HumanQualification'`
to make, or pass those options directly to the script. It runs offline
with the selected device only. Use `CPU` for the CPU baseline, `GPU` with
GGML for Metal or Vulkan, and `NPU` with a cached or local OpenVINO export on
Windows. To check Intel OpenVINO GPU, give `GPU` a complete OpenVINO export.
The Linux static release supports CPU. The Linux Vulkan check requires a
native production build with Vulkan enabled.

Add `-ValidateCacheReuse` to run a second pass in the same isolated runtime
cache and compare output bytes. The report records the requested and selected
devices, model path, exit status and elapsed time. Device enumeration and
selection do not measure where the model's operations ran.

## Manual NPU checks

Only a human may run these checks, after terminal review and outside
automation. Supply your own audio file.

```powershell
./tools/native/BuildAndPackage.ps1 -Work C:/temp/transcribe-validation -Revision (git rev-parse HEAD) -InputFile C:/audio/speech.wav -HubCache C:/models/huggingface/hub -HumanQualification
```

This runs the independent checks, creates the archive, verifies extracted
integrity/help/device enumeration, and runs the extracted CLI on NPU with
`--offline` twice to check cache reuse. The default NPU snapshot revision is
`b568445dd5dc8c695bde596f8acbb4694fd6ba64`; the model must already be cached.
`-ExpectedTranscriptFile C:/audio/verified.txt` optionally enforces exact UTF-8
output bytes. Without expected text, a successful smoke records execution and
output for your review; it does not establish transcript accuracy.
`-Validation ModelIndependent` skips NPU inference. GitHub Actions accepts
`-TestOnly`, `-BuildOnly` and `-PackageOnly`; real-model validation stays human-owned.
A release archive requires a clean checkout of its declared
`-Revision`; retain the diff when validating an uncommitted change.

For human-only NPU qualification with the exact reviewed extracted executable:

```powershell
./tools/native/SmokeNpu.ps1 -Executable C:/apps/transcribe/local-ai-transcribe.exe -InputFile C:/audio/speech.wav -Evidence C:/temp/npu-evidence -HubCache C:/models/huggingface/hub -ValidateCacheReuse -HumanQualification
```

The Intel NPU driver and a complete cached/local export are prerequisites.
`-Model <export-or-repo>` overrides the NPU default.
`-ExpectedTranscriptFile` and `-ExpectedModelRevision` enforce exact text and a
snapshot revision when supplied. The command explicitly selects NPU and offline
mode on a Python-free PATH. Each run retains raw diagnostics, selected
device/model, hashes and output. A build-tree executable can use
`-RuntimeDirectories <native-DLL-directories>` on Windows.
`-Probe <installed-process-probe>` checks sampled package library paths and
child processes. The system NPU driver compiler loader is recorded separately.
Sampling is not a kernel trace.

## Release packages

FFmpeg 7.1.6 provides native audio decoding in common containers. Build options,
source hashes, licenses and source identities are packaged under
`share/doc/local-ai-transcribe`. Check `SHA256SUMS` and the archive's adjacent
`.sha256` file. The Windows ZIP includes the application, converter, and runtime
libraries. Models are acquired separately on Windows.

The desktop build fetches pinned SDL3, Dear ImGui, ImKit, and Clay sources.

Pull requests require the GUI-enabled preview/legacy and production model-free
suites, native diagnostics, and clean installed checks for Windows, Linux musl,
and Intel macOS. Manual and release qualification also build and check native
macOS Arm64 and assemble the source/digest-bound release matrix. The
[CI baseline](tests/reference/ci-baseline.md) documents exact inventories and
`Model-free required`. On `main`, a release bump triggers fresh builds of the
four shipping packages with the intended version, their full production tests,
clean installs and evidence checks. Without a bump, CI stops after version
resolution. After successful qualification, the final job automatically
publishes all four packages and checksums with GitHub-generated release notes.
CI never acquires, initializes or transcribes real model weights.
The release workflow previews the version read-only on PRs with pinned
`ietf-tools/semver-action`, using full tag history and the exact event SHA.
The v2.2.0 to v3.0.0 cutover required a breaking change. Subsequent
releases follow Conventional Commits. If the commits require no version
bump, the workflow skips publication.

The publisher defaults to a dry run locally. Only the final release job on
`main` gets write access. It checks all eight draft assets against the exact
source and package digests before publishing. Existing tags and assets are
immutable. Matching drafts can resume, and existing public releases are
checked read-only. See [release gates](tests/reference/release-gates.md).
Model-free CI establishes no transcript accuracy or hardware parity.

`--profile --profile-output path.svg` uses the optional native in-process
sampler; no profiler process or Python package is required.
