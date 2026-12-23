# local-ai-transcribe

Create **SRT subtitles or plain text beside your local audio/video files** using
the native desktop or command line. Production builds select a Whisper runtime for the available hardware.
Windows x64 supports OpenVINO and Vulkan, macOS supports Metal, and all
platforms include whisper.cpp on CPU. The static Linux release uses CPU.
Audio is processed on the machine. Real-model parity of the new artifacts is
pending human qualification.
Network access is needed only to download a missing model; `--offline` prohibits
downloads.

Open the app without arguments for the desktop workspace. Pass arguments to the
same executable to run it from a terminal or script.

## Install

Download your platform archive and its SHA-256 checksum from
[GitHub Releases](https://github.com/dyne/local-ai-transcribe/releases/latest).
The desktop archives are
`local-ai-transcribe-windows-x64.zip`, `local-ai-transcribe-macos-arm64.zip`,
`local-ai-transcribe-macos-x86_64.zip`, and
`local-ai-transcribe-linux-x86_64-musl.tar.gz`. See the
[compatibility and rollout guide](tests/reference/compatibility-guide.md) for
native paths, prerequisites, migration and the reversible Windows rollout.
Extract an archive into its own application directory.
Each archive contains `local-ai-transcribe` and `srt2txt` (`.exe` on Windows),
their native libraries, notices, source information and file checksums.
Run the commands from that directory, or use their absolute paths. Python,
PyInstaller, pip and model conversion tools are not required.

```powershell
.\local-ai-transcribe.exe --help
.\local-ai-transcribe.exe --device list
```

Default source builds provide a **model-free media preview** for testing the
app's workflow. Linux distribution builds are separately made in isolated CI
with the approved Dyne static musl/X11 toolchain. CPU production needs no GPU/NPU
driver. Windows acceleration requires the corresponding Intel or Vulkan
drivers. The Intel NPU uses the driver's Level Zero loader. Models are acquired separately.

## Create subtitles or text

### Desktop

Double-click `local-ai-transcribe.exe` on Windows or run `./local-ai-transcribe`
without arguments. Select **Choose media** to open the system picker. Open an
audio or video file, or use **Use folder** in the Windows picker to include media
in subfolders. On Linux, select **Media file** or **Folder** to open its picker.

Choose **SRT subtitles** (the default) or **TXT text**, then select
**Start transcription**. The app remembers the format and writes each transcript beside
its input. Click the output filename to open it in its associated application. The waveform shows the source audio across the file,
with completed audio in green and the active window highlighted. A background
reader builds the overview and shows the container, audio codec, channels, sample rate,
and available bit depth and bitrate as soon as a file is selected. The selected device
and full model name are confirmed after setup; tentative choices appear in
preparation activity. **Overall speed**
divides completed audio seconds by elapsed run time, including setup.
**Audio settings** remembers the maximum window length (1–30 seconds) and
the silence detection switch, which also controls denoising. The batch view shows media time and
counts for completed, skipped, and failed files as the work progresses.
Before preparing Whisper, the desktop checks that each pending file yields
audio and that the transcript can be written beside it. The status line shows
the elapsed time and keeps warnings and errors visible through completion. Click **Read logs** to open the current run log,
including the model source, download activity, preparation, and error details.
**Stop transcription** saves emitted cues and an adjacent `.local-ai-state`
checkpoint. Starting again resumes the selected format when the media and output
still match the checkpoint.

During a model download the frequency display shows a progress bar, the amount
received and a live speed graph. The horizontal line marks average speed since
the current attempt began. **Time left** uses that average and pauses if the
download stalls. Small windows give the download and **Stop** priority.
If you stop, quit, or lose the connection, start the same job again online.
The app resumes the same model from the bytes saved in the Hub cache.
The progress bar includes saved bytes, while speed and time left use only
the current attempt. A server without range support or an OpenVINO file
without a published checksum requires a fresh download of that file.
The frequency display returns after the transfer. Verification and model
initialization have separate status messages. The upstream whisper.cpp model initializer is synchronous;
Stop is checked before and after that call. Inference has abort callbacks.

In `local-preview`, **Start preview** checks media and output locations, decodes and
denoises audio, and shows the waveform, progress, and run log. Preview leaves
transcripts untouched and runs without a model SDK.

### Command line

```powershell
.\local-ai-transcribe.exe movie.mp4
.\local-ai-transcribe.exe first.mp4 second.mp3 recording.wav
.\local-ai-transcribe.exe movie.mp4 --format txt
```

Outputs are written beside each input, with the same basename:

```text
videos/movie.mp4       -> videos/movie.srt
recordings/meeting.wav -> recordings/meeting.srt
videos/movie.mp4       -> videos/movie.txt  (with --format txt)
```

The input files are never changed. Subtitles use UTF-8, sequential cue numbers,
and `HH:MM:SS,mmm` timestamps. `--format srt` is the default. `--format txt` writes
UTF-8 speech segments after a creation/progress header, without cue numbers.
Diagnostics and completion messages go to stderr;
stdout is unused. Paths containing spaces must be quoted. Supply files explicitly;
shell glob expansion is shell-dependent. Use `-R` / `--recursive` for directories.

Each file starts with a separate `Transcribing: <path>` line, followed by its
own progress bar. An interactive terminal shows a native progress bar labeled with
its position in the batch and filename. It advances through processed audio
seconds, including silent windows. When duration metadata is available, it shows
percentage and estimated time remaining; otherwise it shows processed seconds
and elapsed time. Bars are written to stderr and disabled automatically when
stderr is redirected. Verbose logs and errors do not overwrite the progress bar.

After model resolution or downloading, a separate preparation indicator shows
elapsed time while the selected runtime prepares Whisper.
Preparation has no reliable compilation percentage here, so this indicator marks
completion only when the runtime is ready. With redirected stderr, a plain
preparation message is printed instead of the live bar.

Recursively transcribe audio/video files inside one or more directories:

```powershell
.\local-ai-transcribe.exe -R "C:\Videos"
.\local-ai-transcribe.exe --recursive "C:\Videos" "D:\Recordings"
```

Recursive mode requires directories and searches their subdirectories in stable
order. It selects common media extensions case-insensitively (including MP4,
MKV, MOV, AVI, WebM, WAV, MP3, M4A, AAC, FLAC, Ogg, and Opus), ignoring subtitles,
images, and other files. Codec support and the presence of an audio track are
checked during decoding. AAC supports ADTS, LOAS/LATM, and MPEG-4 audio. The run log
identifies rejected packets by stream and available byte offset and timestamp.
The decoder can skip isolated invalid packets and stops after eight consecutive rejections.
Symbolic links within input directories are not followed, and
overlapping roots do not transcribe the same path twice. An unreadable directory
or a scan with no eligible files is reported before loading a model. Direct file
inputs remain supported without `-R`, regardless of their extension.

Each discovered file gets its selected `.srt` or `.txt` beside it. With `--output-dir`, outputs use
that single directory; matching basenames share an output, so later files are
skipped once that output contains text.

The desktop and recursive runs check adjacent transcripts of the selected format.
A completed checkpoint skips the file before model setup. A partial checkpoint
restores the processed media time, cue count and last cue end. The checkpoint
records paths through fingerprints, sizes, modification times, and samples of
the beginning and end of both files. Keep it beside the transcript.

New TXT files begin with three comment lines recording the source filename,
processed-through media timestamp, application version, model, device and audio
settings. The timestamp advances through speech and silence. The model and
settings describe the run that created the header. The app can recover from
this timestamp when the checkpoint is missing and the header matches the source
and its duration. Transcript text follows a blank line.

For older outputs, a strictly ordered SRT can resume at its last cue end when
the duration is known. A TXT can use a matching SRT companion. Otherwise the app
retranscribes from the beginning and compares each existing TXT line with the
recognized segments before appending. A mismatch preserves the original text.
Imported files must be ordinary files, with bounded lines and size, and at least
as recent as the source. Unverified checkpoints are skipped. The decoder reads
forward to the resume point and skips inference for that prefix.

For explicit file inputs without a matching partial checkpoint, when the selected output already contains data, the CLI asks:

```text
File exists: videos/movie.srt
Overwrite? (Y/n)
```

Press Enter or answer `y` / `yes` to replace it, or `n` / `no` to skip that input
and continue the batch. Skipping is not an error. If no answer can be read, the
file is skipped. Use `-y` / `--yes` to overwrite explicit file outputs without asking:

```powershell
.\local-ai-transcribe.exe "C:\Videos\movie.mp4" --yes
```

Explicit overwrites use a same-directory temporary file. Completed runs publish
the replacement, and an intentional stop saves the transcribed portion with its
resume point. An ordinary failure during a fresh replacement preserves the
original. Appending a verified continuation preserves the existing prefix.

To place subtitles in a separate directory:

```powershell
.\local-ai-transcribe.exe movie.mp4 --output-dir subtitles
```

This writes `subtitles/movie.srt`. Exit status is zero only when every input
succeeds; otherwise it is the first file error code, or a model/setup error.
Ctrl+C exits with status 130. Files with no detected speech return an error
without leaving an empty output file.

## Convert existing subtitles to text

The native `srt2txt` companion (`srt2txt.exe` on Windows) runs without Python. It
removes cue numbers, time codes, and basic SRT styling, and joins wrapped caption
lines into one text line per cue. Numeric captions are preserved.

```powershell
.\srt2txt.exe movie.srt
.\srt2txt.exe movie.srt -o movie.txt
.\srt2txt.exe "C:\Videos"
```

On Linux use `./srt2txt` with the same arguments. These commands replace
`python srt2txt.py`; the Python workflow is archived on
[`old/python-prototype`](https://github.com/dyne/local-ai-transcribe/tree/old/python-prototype).
Build the companion with `cmake --build <build-dir> --target srt2txt`
after configuring CMake. Its native tests run through CTest on both platforms.

For a single file, text is printed to stdout unless `-o` specifies a UTF-8 output
file. Empty outputs are replaced; non-empty outputs are preserved.

Passing a folder automatically finds `.srt` files recursively, including uppercase
extensions, and creates a matching `.txt` beside each one. Non-empty `.txt` files
are skipped without asking; empty ones are replaced. Conversion continues after
individual file errors and returns a nonzero exit status if any fail. `-o` is only
available for single-file conversion. The converter is included in release archives.

## Large and long MP4 files

The native FFmpeg decoder reads **only the first audio stream**; video frames are
not decoded. Supported formats depend on its bundled codecs. Files are processed
sequentially using a single shared Whisper runtime.

Audio is decoded in windows of **up to 30 seconds**, denoised and checked for speech,
then resampled to mono float32 at 16 kHz for inference. Cues are written as each
window completes. Memory use for decoded audio and subtitle output stays bounded
by the window size, rather than growing with the duration of the recording.
Digital silence bypasses denoising and inference. If noise reduction encounters
invalid arithmetic or non-finite output, the original valid audio is used for
speech detection and transcription instead; `--verbose` reports the fallback.
There is no application-level file-size or duration limit; codec/container
support, available disk space, and processing time still apply.

Whisper's segment timestamps are shifted onto the original media timeline,
including audio/video start offsets and timestamp gaps. Silent windows advance
the timeline even when no inference runs. The decoder looks ahead by up to one
second and uses the latest qualifying 100 ms pause near the end of each window.
This keeps more speech in each Whisper call when several pauses are available.
When the final window would be very short, it moves the cut earlier to give
Whisper contiguous audio. Source samples occur once, and timestamp gaps and
sample-rate changes start a new run.
SRT hours can exceed 24 for multi-day recordings.

To investigate slow runs, click the desktop status line or run the CLI
with `--verbose`. The desktop log summarizes Whisper calls and time by stage at the
end of the run. It warns when a measurement lasting at least 20 seconds runs
below 0.4x and the legacy Windows app spends at least 80% of that time inside an NPU generation
call. This measures application wall time. Both the
CLI and desktop report damaged audio flagged by FFmpeg and unexpectedly early
audio endings when a reliable stream length is available. For comparisons with the archived Python
CLI, use the same file, device, model snapshot, language, 30-second limit and
silence setting, a warm compilation cache, and a fresh output destination.

```powershell
.\local-ai-transcribe.exe long-recording.mp4 --verbose
.\local-ai-transcribe.exe long-recording.mp4 --chunk-seconds 15
```

`--chunk-seconds` must be greater than 0 and at most 30. Window boundaries can
split speech and lose context, and subtitle accuracy depends on the model and
recording. These are model-predicted segment times, not forced alignment or
word-level timestamps. Use `--no-silence-detect` if speech detection rejects quiet
or sparse speech; this also disables noise reduction.

VAD defaults to mode `1` and a minimum speech ratio of `0.02`, favoring retention
of quiet or sparse dialogue. Override these with `--vad-mode` and
`--vad-min-speech-ratio` when needed.

## Models and devices

```powershell
.\local-ai-transcribe.exe --device list
.\local-ai-transcribe.exe movie.mp4 --device CPU
.\local-ai-transcribe.exe movie.mp4 --model .\ggml-tiny.bin --offline
```

The desktop and CLI try **NPU → GPU → CPU**. Use `--device list` to see
available device types or `--device GPU,CPU` to restrict the order.
Only initialization failures allow retries. A bad model, a cache error or
cancellation stops setup. The run log records the loader and device attempts.

| Hardware | Automatic selection |
| --- | --- |
| Windows x64, supported Intel NPU | OpenVINO GenAI with Whisper Large v3 Turbo INT8 |
| Windows x64, Intel GPU | OpenVINO GenAI with the same export. Multiple Intel GPUs are ordered by reported INT8 throughput when available. |
| Windows x64, dedicated Vulkan GPU | whisper.cpp with Vulkan, preferred over acquiring a new Intel GPU export. A compatible OpenVINO cache takes precedence on Intel. |
| macOS, Apple Silicon or Intel | whisper.cpp with Metal on supported GPUs and Accelerate for CPU work |
| Linux | The static release uses whisper.cpp on CPU. Native builds with the Vulkan SDK can use Vulkan. |
| CPU | Reuse a compatible Windows OpenVINO export when possible, otherwise use whisper.cpp. |

GGML is a file format for Whisper weights. The default whisper.cpp model is
multilingual Large v3 Turbo (1.62 GB). On a cold GPU with less than the
estimated 3000 MiB free, the app prefers Tiny (77.7 MB) if its estimated
273 MiB fits. These are selection hints. They cannot guarantee speed or fit.

Windows recognizes complete Turbo INT8 and Tiny FP16 OpenVINO exports beside
the app or in the shared Hugging Face cache. To use another complete export,
pass its directory or an `OpenVINO/repo` with `--model`. No conversion is
needed. The desktop offers a choice when a compatible older model is present
and a recommended download is available. Offline mode uses cached weights
without asking for an upgrade. Explicit models keep their format and identity
even on fallback. No online update check runs.

`HF_TOKEN` is supported. `--offline` forbids downloads and fails on a miss.
See [GGML identities and cache behavior](tests/reference/ggml-models.md).
Compiled OpenVINO state remains separate under
`%LOCALAPPDATA%\local-ai-transcribe\cache\openvino\<device>`.
The retained `legacy-windows` build still defaults to Tiny on GPU and CPU.
Device visibility and pipeline initialization alone cannot establish
encoder or decoder placement. Hardware qualification remains human-owned.

Options include `--language`, `-R` / `--recursive`, `--no-silence-detect`, the
`--vad-*` controls, and `--verbose`. The Whisper task is always `transcribe`;
translation is not exposed. Segment timestamps are always enabled for SRT output.
Use a multilingual model for non-English transcription; the NPU default uses large-v3-turbo.
Run `--help` for all options.

## Build and local validation

The Linux x86-64 production package uses the pinned Dyne musl toolchain in
isolated CI, with fully static executables and an X11 software-rendered GUI.
See [the Linux release contract](tests/reference/linux-musl-release.md) for
toolchain identity, display/dialog prerequisites and model-free qualification.
Local Linux builds remain the GUI-enabled preview described below.

Build prerequisites are CMake 3.22+, a C++20 compiler, Ninja, bash and make.
Windows builds use an x64 MSVC developer shell, the Windows SDK, and MSYS2 bash,
make and pkgconf.

The retained legacy Windows build entrypoint compiles the desktop/CLI and
companion without tests or packaging:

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

### Linux preview build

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

### Desktop candidate validation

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
[behavior and quality oracle](tests/reference/behavior-v1.md) records the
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

Only the human, after terminal review and outside automation, may use the
following NPU procedure with their audio:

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
The native cutover from `v2.2.0` requires a major bump to `v3.0.0`. Preserve
the `feat(cli)!` commit subject and real `BREAKING CHANGE:` footer when merging,
including a squash merge. Later releases use ordinary Conventional Commit bumps;
a commit range with no version bump skips release creation.

The publisher defaults to a dry run locally. Only the final release job on
`main` gets write access. It checks all eight draft assets against the exact
source and package digests before publishing. Existing tags and assets are
immutable. Matching drafts can resume, and existing public releases are
checked read-only. See [release gates](tests/reference/release-gates.md).
Model-free CI establishes no transcript accuracy or hardware parity.

`--profile --profile-output path.svg` uses the optional native in-process
sampler; no profiler process or Python package is required.

## Migration from Python

Replace `python local-ai-transcribe.py` with the native executable and retain the
same file paths and options. Replace `python srt2txt.py` with `srt2txt`. On Windows:

```powershell
.\local-ai-transcribe.exe movie.mp4
.\local-ai-transcribe.exe -R "C:\Videos" --format txt --offline
.\srt2txt.exe movie.srt -o movie.txt
.\srt2txt.exe "C:\Videos"
```

The Linux source build can preview the same media and run the standalone converter:

```sh
./local-ai-transcribe movie.mp4
./local-ai-transcribe -R "$HOME/Videos" --format txt
./srt2txt movie.srt -o movie.txt
./srt2txt "$HOME/Videos"
```

The `--offline` examples require a previously cached or local model. The native
commands retain recursive discovery, overwrite prompts, SRT/TXT formats, device
selection, model selection and output-directory options. `--profile` uses the
native in-process sampler.

The Python application, PyInstaller files, Python tests and reference capture
tools are preserved on the
[`old/python-prototype`](https://github.com/dyne/local-ai-transcribe/tree/old/python-prototype)
branch. Historical reference reproduction belongs in a separate checkout of
that branch and its Python 3.11 environment.

## License

Copyright (C) 2026 by the Dyne.org Foundation.
Distributed under the Affero GNU General Public License v3.
