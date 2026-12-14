# local-ai-transcribe

Create **SRT subtitles or plain text beside your local audio/video files**, using OpenVINO
GenAI Whisper on NPU, GPU, or CPU. Audio is decoded and processed on the machine.
Network access is needed only to download a missing model; `--offline` prohibits
downloads.

This is a file-only application. No desktop/browser UI, microphone recording,
Documents RAG, or OCR services are required.

## Install

The first public release is Windows-only. Extract
`local-ai-transcribe-windows-x64.zip` into a writable application directory.
Each archive contains `local-ai-transcribe` and `srt2txt` (`.exe` on Windows),
their native libraries, notices, source information and file checksums.
Run the commands from that directory, or use their absolute paths. Python,
PyInstaller, pip and model conversion tools are not required.

```powershell
.\local-ai-transcribe.exe --help
.\local-ai-transcribe.exe --device list
```

Linux source builds remain supported; packaging and validation of
`local-ai-transcribe-linux-x64.tar.gz` are deferred until a future Linux release.
For Linux builds use `./local-ai-transcribe` and `./srt2txt`. The Linux build
targets x64 systems with glibc 2.39 or newer (Ubuntu 24.04), and uses the system
CA trust store for HTTPS. Windows requires x64 Windows 10/11 or Windows Server.
GPU/NPU use also requires the appropriate Intel device drivers; the NPU stack
requires the native Level Zero loader. Device plugins are bundled; hardware
drivers remain system prerequisites. CPU operation does not require GPU/NPU
drivers. Inference and package validation run locally; hosted checks use no
OpenVINO SDK or models. Models are downloaded separately, or reused from an existing cache.

## Create subtitles or text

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
UTF-8 speech text only, one segment per line, without time codes or cue numbers.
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
elapsed time while OpenVINO loads and compiles Whisper for the selected device.
OpenVINO does not expose a compilation percentage here, so this indicator marks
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
checked during decoding. Symbolic links within input directories are not followed, and
overlapping roots do not transcribe the same path twice. An unreadable directory
or a scan with no eligible files is reported before loading a model. Direct file
inputs remain supported without `-R`, regardless of their extension.

Each discovered file gets its selected `.srt` or `.txt` beside it. With `--output-dir`, outputs use
that single directory; matching basenames share an output, so later files are
skipped once that output contains text.

Empty (0-byte) output files are always replaced without asking. In recursive
mode, non-empty outputs are always skipped, including when `--yes` is set.
Only the selected format matters: an existing `.srt` does not prevent producing
`.txt`, and vice versa. If every output is complete, the model is not loaded.

For explicit file inputs, when the selected output already contains data, the CLI asks:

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

Approved overwrites are generated in a temporary file beside the original and
replace it only after transcription succeeds. A failed file does not prevent
remaining inputs from running. Incomplete outputs are removed after failure or
Ctrl+C; existing output remains intact if replacement fails. Resuming partway
through a file is not implemented.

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

Audio is decoded in windows of **30 seconds**, denoised and checked for speech,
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
the timeline even when no inference runs. The final short window is processed.
SRT hours can exceed 24 for multi-day recordings.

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
.\local-ai-transcribe.exe movie.mp4 --model OpenVINO/whisper-small-fp16-ov
.\local-ai-transcribe.exe movie.mp4 --offline --model .\whisper-tiny-fp16-ov
```

The default device order is `NPU,GPU,CPU`, selecting the first available device.
Default models are:

| Selected device | Hugging Face model |
| --- | --- |
| NPU | `OpenVINO/whisper-large-v3-turbo-int8-ov` |
| GPU / CPU | `OpenVINO/whisper-tiny-fp16-ov` |

Models are resolved from local directories or the shared Hugging Face cache
before downloading. `HF_TOKEN` is supported. An explicit model never silently
falls back to a different model. `--offline` fails if the requested/default model
is unavailable locally. Local models must be complete OpenVINO Whisper exports.
Native executables can find default model directories beside themselves.

OpenVINO compilation results are also cached automatically, separately from
the Hugging Face download cache:

- Windows: `%LOCALAPPDATA%\local-ai-transcribe\cache\openvino\<device>`
- Linux: `$XDG_CACHE_HOME/local-ai-transcribe/openvino/<device>`, defaulting to
  `~/.cache/local-ai-transcribe/openvino/<device>`.

The first run compiles the model; later compatible runs can load compiled
artifacts from disk. OpenVINO manages cache keys and compatibility for the model,
device, and compilation settings. Software or driver updates may require
recompilation, and cache hits still require some loading and device initialization.
`--verbose` prints the compilation cache directory. This works with `--offline`
and adds no network access or Python dependencies.

Model loading and compilation happen once per CLI invocation, before any files
are processed. All files in a recursive or explicit batch reuse the same loaded
Whisper pipeline. Each new invocation loads the pipeline again, reusing compatible
compiled artifacts from the disk cache.

During preparation, an interactive terminal shows an animated spinner and elapsed
time, followed by `Model ready (<device>).` on success. OpenVINO does not expose
a reliable compilation percentage. The spinner runs on an in-process display
thread while native compilation continues on the main thread. Redirected stderr
receives plain preparation/readiness messages.

Options include `--language`, `-R` / `--recursive`, `--no-silence-detect`, the
`--vad-*` controls, and `--verbose`. The Whisper task is always `transcribe`;
translation is not exposed. Segment timestamps are always enabled for SRT output.
Use a multilingual model for non-English transcription; the NPU default uses large-v3-turbo.
Run `--help` for all options.

## Validate and package

Build prerequisites are CMake 3.22+, a C++20 compiler, Ninja, bash and make.
Linux additionally needs OpenSSL development files and the native OpenCL ICD
loader (`libssl-dev ocl-icd-libopencl1` on Ubuntu). The loader supplies GenAI's
link dependency and is bundled through the runtime closure; it does not require
GPU hardware or a vendor driver for CPU operation. Windows builds use MSVC
x64 with its SDK and MSYS2 bash/make; no MinGW runtime is added to the application.
PowerShell 7 runs the same orchestration on both targets:

```powershell
./tools/native/BuildAndPackage.ps1 -Work (Join-Path ([IO.Path]::GetTempPath()) 'transcribe-validation') -Revision (git rev-parse HEAD) -HubCache C:/models/huggingface/hub
```

The script downloads SHA-256-pinned native GenAI/runtime/tokenizer archives,
builds the pinned FFmpeg source with the platform C compiler, builds SSG/FFTW,
curl and JSON, runs the full model-independent CTest suite, stages native
dependencies and notices, and tests the extracted archive. The default `NPU`
validation then runs the extracted transcriber against the cached NPU snapshot
`b568445dd5dc8c695bde596f8acbb4694fd6ba64` and `speech-48000.wav`. It requires the
exact UTF-8 TXT bytes `And so, my fellow Americans, ask not what your` followed by
LF, from the confirmed fixture `tests/fixtures/reference/oracle/speech-48000-npu.txt`.
It checks NPU selection and two offline cache invocations with separate outputs,
and samples loaded application libraries and child processes. Its build PATH exposes
native tools and excludes Python. This is a local command; it refuses GitHub
Actions. `-Work` must be outside the source tree, including for extracted-archive
tests. `-Revision` labels the exact source being validated; release archives
require a clean checkout of that SHA. Testing an uncommitted change is allowed,
but its dirty diff must be retained with the evidence. A CTest failure stops
packaging. A failed check after extraction leaves the archive unvalidated. The
NPU model must already be cached; the release
check never downloads it. `-HubCache` selects the shared Hugging Face cache.
Use `-Validation ModelIndependent` on a Linux host without NPU hardware to run
the native suite and installed integrity/help/device-list/converter checks.
Use `-Validation CPU` for optional strict legacy CPU corpus, download, cache and
memory diagnostics; it acquires the frozen CPU export unless `-ReferenceModel`
is supplied. `-ReferenceModel` requires `-Validation CPU`. CPU transcript matches
are not the release accuracy gate. Existing
SDK archives can be reused with `-SdkArchive <absolute-path>`. Windows users
can select MSYS2 with `-MsysRoot <directory>`; run from an x64 MSVC developer shell.

For builds without PowerShell, use `cmake/AcquireNativeSDK.cmake` with
`NATIVE_SDK_PLATFORM=linux_x64|windows_x64` and an absolute
`NATIVE_SDK_DESTINATION`; run `cmake -DDESTINATION=<absolute-prefix>
-P cmake/BuildFFmpeg.cmake`; configure the application with
`CMAKE_PREFIX_PATH=<sdk>/runtime/cmake;<ffmpeg>/install`,
`TRANSCRIBE_NATIVE_SDK_ROOT=<sdk>` and
`TRANSCRIBE_FFMPEG_ROOT=<ffmpeg>/install`. Then run `cmake --build <build>`,
`ctest --test-dir <build> --no-tests=error`, and
`cmake --build <build> --target native-package`. Set
`TRANSCRIBE_REFERENCE_MODEL=<export>` to include real CPU inference tests.
Use the ccache compiler launcher when available. `make build`, `make test` and
`make package` wrap these native CMake targets; pass `CMAKE_OPTIONS` and
`BUILD_DIR` for your SDK paths. `make install` produces the archive for extraction.
`make validate VALIDATION_WORK=/tmp/transcribe-validation` runs the complete local
script with NPU accuracy and extracted-package validation; supply `REVISION`,
`VALIDATION=ModelIndependent` or `VALIDATION=CPU`, and `VALIDATION_OPTIONS` when needed. The
lower-level CMake/Make commands only run tests enabled by their configuration.
Leave `TRANSCRIBE_REFERENCE_MODEL` empty for the release suite; setting it opts
into the strict legacy CPU tests.

FFmpeg 7.1.5 includes native PCM, MP3, AAC, FLAC, Opus, Vorbis, ALAC, AC3/EAC3,
DTS, WMA and AMR decoding in the selected common containers. Its exact build
options, source hash, and LGPL notice are packaged. No external proprietary
codecs or network protocols are enabled. SSG, FFTW, curl, JSON and native runtime
versions, archive hashes, source locations and notices are under
`share/doc/local-ai-transcribe`. Check `SHA256SUMS` and the adjacent archive
`.sha256` file. No model or interpreter is included in either binary archive.

GitHub Actions runs `.github/workflows/native-preprocessing.yml` on Linux and
Windows with `TRANSCRIBE_PREPROCESS_ONLY=ON`: preprocessing, synthetic cache/Hub
fixtures, device policy, transcript, CLI and converter contracts. It never
acquires the OpenVINO SDK, downloads real models, runs inference or builds
application archives. Automatic tagging and publication remain held. Before
future Windows publication, the release workflow must verify the exact source
SHA, Windows archive hash, extracted NPU and installed-check evidence.

Run `BuildAndPackage.ps1` locally on Windows for the first public release. Its
accuracy gate is the installed NPU check above, alongside the model-independent
installed checks. Linux build support and hosted CI remain available; Linux
packaging and validation are deferred until a future Linux release. Any future
Linux NPU claim requires an actual NPU transcript check. Optional strict CPU diagnostics retain the frozen v2
corpus and report their failures independently. Process/module
observations sample every 10 ms and are not a kernel trace of transient processes.
Record the archive hashes, source SHA, model revisions, devices and hardware gaps.

For a repeatable local NPU smoke, use an extracted executable and a cached NPU
export (the appropriate Intel driver must already be installed):

```powershell
./tools/native/SmokeNpu.ps1 -Executable C:/apps/transcribe/local-ai-transcribe.exe -Evidence "$PWD/npu-evidence" -HubCache C:/models/huggingface/hub
```

On Linux pass the Linux executable path. `-Model <export-or-repo>` and
`-InputFile <speech-file>` are optional; defaults use the NPU model and committed
speech fixture. A build-tree executable can use `-RuntimeDirectories <native-DLL-directories>`
on Windows. The command runs `--device list`, then `--device NPU --offline`, on a
Python-free PATH. Each new evidence subdirectory retains raw stdout/stderr,
exit status, actual selected device/model, executable/input/output hashes and
text. Shared-cache snapshot paths supply the observed immutable revision;
unidentified local exports retain an unknown revision. Add `-ExpectedTranscriptFile`
and `-ExpectedModelRevision` to enforce exact bytes and a pinned snapshot;
`-ValidateCacheReuse` repeats offline cache reuse in a fresh output directory.
`-Probe <installed-process-probe>` enforces sampled package-only application
libraries and absence of child processes. `BuildAndPackage.ps1` supplies these
options for the NPU release gate. The system NPU driver compiler loader under
Windows DriverStore is permitted and recorded separately; hardware drivers
remain system prerequisites. The writable evidence
root also holds a reusable compilation cache. A smoke proves NPU execution on
that executable and host; installed integrity checks remain a separate gate.

`--profile --profile-output path.svg` uses the optional native in-process sampler;
no profiler process or Python package is required.

## Migration from Python

Replace `python local-ai-transcribe.py` with the native executable and retain the
same file paths and options. Replace `python srt2txt.py` with `srt2txt`. On Windows:

```powershell
.\local-ai-transcribe.exe movie.mp4
.\local-ai-transcribe.exe -R "C:\Videos" --format txt --offline
.\srt2txt.exe movie.srt -o movie.txt
.\srt2txt.exe "C:\Videos"
```

On Linux:

```sh
./local-ai-transcribe movie.mp4
./local-ai-transcribe -R "$HOME/Videos" --format txt --offline
./srt2txt movie.srt -o movie.txt
./srt2txt "$HOME/Videos"
```

The `--offline` examples require a previously cached or local model. The native
commands retain recursive discovery, overwrite prompts, SRT/TXT formats, device
selection, model selection and output-directory options. `--profile` uses the
native in-process sampler.

The Python application, PyInstaller files, Python tests and fixture capture tools
are preserved on the
[`old/python-prototype`](https://github.com/dyne/local-ai-transcribe/tree/old/python-prototype)
branch. For Python 3.11 reference reproduction, follow that branch's
[reference instructions](https://github.com/dyne/local-ai-transcribe/blob/old/python-prototype/tools/reference/README.md)
in a separate checkout. Frozen fixtures remain in the native tree and record the
exact SDK, model revision and reference bounds; native tests consume their committed bytes directly. CPU
precision can affect exact text: local FP32/BF16 diagnosis changed the frozen
48 kHz case, and requesting BF16 did not reproduce it on a tested FP32-only CPU.
The strict frozen comparator and production device properties remain unchanged.
Run `tools/native/DiagnoseWhisper.ps1 -Work <local-validation-work>` after the
local native build/tests for separate experiments, including after a strict
failure. The archived reference instructions describe separate local Python 3.11
observations; none of these diagnostics run in GitHub Actions.

## License

Copyright (C) 2026 by the Dyne.org Foundation.
Distributed under the Affero GNU General Public License v3.
