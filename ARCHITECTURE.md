# Architecture

local-ai-transcribe is a file-only OpenVINO Whisper CLI that creates SubRip
subtitles or plain text beside each local media file. It avoids an application server, UI
framework, or service container.

- `native/main.cpp`: executable composition and real per-file transcription.
- `native/cli.*`: validation, one-runtime batch execution and terminal display.
- `native/runtime_policy.*`: model/device selection and CPU pipeline fallback.
- `native/models.*`, `native/hub_download.*`: shared-cache resolution and native
  HTTPS downloads with integrity checks, atomic snapshots and offline policy.
- `native/openvino_runtime.*`: matched native GenAI pipeline construction.
- `native/media_decode.*`: first-stream FFmpeg decoding and original clock.
- `native/preprocess.*`: SSG denoising, VAD/hangover and 16 kHz resampling.
- `native/transcript.*`, `native/transcript_output.*`: timestamp policy,
  streaming SRT/TXT serialization and atomic output replacement.
- `native/srt2txt*`: independent native streaming subtitle converter.

The per-file use case accepts a cue output callback. The CLI supplies an SRT
or TXT writer according to `--format` (SRT by default). The service never collects
the full transcript or audio track.

A batch constructs one Whisper runtime and processes input paths in order.
Model preparation finishes before the file loop; no file recreates the pipeline.
Recursive input directories are scanned for eligible media extensions; overlapping
roots are deduplicated before runtime creation. Whisper always transcribes.
Each file gets a new preprocessor so VAD/hangover state cannot leak between files.
Native FFmpeg decodes the first audio stream into bounded windows of at most 30 seconds.
It does not decode video. Frame presentation timestamps are normalized to the
container timeline, preserving A/V offsets and timestamp discontinuities.

Each window is denoised and speech-gated before final resampling. Silence does
not compress the media timeline. Whisper is always called with segment timestamps.
Local segment times are clipped to the window and shifted to the media position;
an open-ended last segment ends at the window boundary. SRT serialization rounds
to milliseconds, keeps cues ordered and non-overlapping, and writes immediately.

File failures remove incomplete output and allow the batch to continue. Existing
outputs of 0 bytes are replaced without asking. Recursive batches skip non-empty
outputs in the selected format, even with `--yes`; an all-skipped batch returns
before loading the model. Explicit inputs require confirmation (default Yes) for
non-empty outputs, unless `-y` / `--yes` is set. Declined or unanswered prompts
skip the file. Replacements use a temporary file in the same directory and
replace the original only after success.
Model setup failures stop the batch. Resume is
not implemented; failed or interrupted files must restart. Independent windows
can split utterances and lose cross-window context.

Preserved invariants:

- OpenVINO GenAI executes on NPU/GPU/CPU.
- Explicit model selection never silently falls back.
- Offline mode never downloads; cached snapshots precede downloads.
- Model artifacts are validated before runtime construction.
- Compiled OpenVINO artifacts persist in a user cache, separated by device;
  cache settings remain enabled in the CPU pipeline fallback. OpenVINO owns
  artifact keys and compatibility checks.
- Inference audio is mono float32 at 16000 Hz.
- Decoded audio and subtitle memory remain bounded by the processing window.
- Default output replaces the input extension with `.srt` beside the input.
- `--format txt` writes one plain speech segment per line to a matching `.txt`.
- UTF-8 transcription content goes to disk; diagnostics go to stderr.

The standalone native `srt2txt` utility converts existing SRT files using only
the C++ standard library. It removes indices, time codes, and basic styling, and joins
wrapped caption lines. Single-file input prints to stdout or writes with `-o`.
Folder input recursively converts SRT files to adjacent TXT files, skipping
non-empty outputs and replacing empty outputs atomically. Each file streams
independently, and conversion continues after individual failures.

The CLI uses native terminal progress; the transcription service reports
timeline progress through a callback without depending on terminal presentation.
Duration metadata is read during decoding, without an extra pass through media.
Preparation display and optional profiling run on native threads. Downloading,
compilation and inference require no helper process or interpreter.

`cmake/Packaging.cmake` installs the two public executables and stages the matched
runtime dependency closure. Linux executables locate sibling `lib/` libraries
using an install RPATH; Windows DLLs sit beside the executables. The optional
device-driver stack (including Level Zero) is supplied by the operating system.
SSG/FFTW and curl are compiled from pinned source; FFmpeg is an audio-only native
source build. Archive manifests identify every bundled file and source revision.
Hosted PR checks build only the OpenVINO-independent preprocessing/contracts
variant on both targets. Resolver and Hub cases use synthetic files and loopback
servers; no OpenVINO SDK or real model enters GitHub Actions. Local
`tools/native/BuildAndPackage.ps1` builds the full application, runs the
model-independent CTest suite, packages and exercises each extracted archive outside the
source tree. Test-only process probes record module paths, child observations
and resident memory without entering the package. `SmokeNpu.ps1` records local
device enumeration, actual offline NPU selection, snapshot revision when known,
and exact confirmed transcription for the NPU release accuracy gate. Strict CPU
parity remains an opt-in diagnostic. The first public release is Windows-only.
Automatic tagging and publication remain held; future Windows publication requires
the exact source SHA, Windows archive hash, extracted NPU and installed-check
evidence. Linux build support and hosted checks remain available; Linux packaging
and validation are deferred until a future Linux release.

The Python application, PyInstaller spec and reference capture tools are archived
on the `old/python-prototype` branch. Reference reproduction uses that branch in
a separate Python 3.11 environment. Frozen fixtures remain here and carry SDK/model
identities and exact CPU output bounds; native CTest reads them directly.
