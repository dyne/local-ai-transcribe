# AGENTS.md

## Scope and approach

This repository builds **local-ai-transcribe**, a C++20 desktop and command-line
application, and its native `srt2txt` companion. Prefer existing algorithms and simple
feature boundaries. Do not add dependencies unless requested.

Use pragmatic VSA + REPR + ports/adapters: keep batch orchestration, runtime
policy, model resolution, decoding, preprocessing and output cohesive. Avoid
adding infrastructure or abstractions without a concrete need.

## Entrypoints and boundaries

- `native/main.cpp`, `native/cli.*`, `native/native_job.*`: native entrypoint, shared batch execution and inference.
- `native/desktop/`: SDL3 and Dear ImGui desktop workspace over the shared batch.
- `native/runtime_policy.*`, `native/openvino_runtime.*`: device/setup boundaries.
- `native/models.*`, `native/hub_download.*`: native cache and HTTPS download.
- `native/media_decode.*`, `native/preprocess.*`: FFmpeg and SSG adapters.
- `native/transcript.*`, `native/transcript_output.*`: policy and atomic output.
- `native/srt2txt*`: standalone UTF-8 streaming companion.
- `cmake/`, `tools/native/`: native dependency acquisition/build/package flow.
- `old/python-prototype` branch: archived Python application and reference
  capture tooling; keep Python code out of the native source and delivery.

Keep the desktop workspace focused on local files. Browser UI, microphone
streaming, Documents, and OCR are out of scope.

## Invariants

- Configure, compile, test, profile and package native delivery without Python.
  Use the pinned native SDK and source dependencies; no Python SDK extraction,
  model conversion, embedded interpreter or Python helper process is permitted.
- Keep inference on OpenVINO GenAI and audio mono float32 at 16000 Hz.
- Always use Whisper's `transcribe` task; do not expose translation options.
- `-R` / `--recursive` takes directories and discovers eligible media recursively,
  with case-insensitive extensions and no duplicate paths from overlapping roots.
- Decode and preprocess before final resampling.
- Explicit `--model` must never silently fall back to a different model.
- `--offline` must never download. Reuse the shared Hugging Face cache first.
- Support `HF_TOKEN`, local OpenVINO exports, and Hugging Face org/repo model IDs.
- Default devices: NPU,GPU,CPU. Default NPU model:
  OpenVINO/whisper-large-v3-turbo-int8-ov; GPU/CPU: OpenVINO/whisper-tiny-fp16-ov.
- Print selected device and resolved model path to stderr.
- Load one runtime per batch, reset preprocessing per file, continue after file
  errors, and return nonzero if any file fails.
- Model preparation uses an indeterminate display thread, not a percentage.
  Compilation and inference remain in the main process.
- Write UTF-8 output beside each input: `--format srt` (default) produces `.srt`
  subtitles; `--format txt` produces plain `.txt` speech segments without timestamps.
  `--output-dir` is an optional location override. Replace 0-byte outputs without
  asking. Recursive mode always skips non-empty outputs, even with `--yes`, and
  avoids loading the model if all outputs exist. Explicit file inputs ask
  `Overwrite? (Y/n)` for non-empty output; Enter means yes, No skips without error.
  `-y` / `--yes` bypasses those prompts. Preserve originals until replacement succeeds.
- Decode only the first audio stream in bounded windows of at most 30 seconds.
  Do not accumulate complete audio or subtitle history in memory.
- Always request Whisper segment timestamps and preserve the original media
  timeline, including audio/video offsets and skipped silence.
- Remove incomplete subtitles on failure or interruption. Diagnostics go to stderr.
- Render native terminal progress on stderr, disabled for redirected output;
  keep progress callbacks independent of terminal presentation in the service.
- Ship the standard-library-only native `srt2txt` companion in release archives.
  Folder input converts SRT files recursively to adjacent TXT files, skipping
  non-empty outputs and replacing empty ones without asking.

## Validation and packaging

Use CMake for native builds, out of source with the pinned SDK/FFmpeg prefixes.
Enable ccache when available. Run `cmake --build <build> --parallel 2 --verbose`.
Optional independent contract checks use `BUILD_TESTING=ON` and
`ctest --test-dir <build> --no-tests=error --output-on-failure`.
Do not add or regenerate committed media, binary or frozen-transcript fixtures.
Functional transcription is tested locally with user-supplied audio.

Packaging changes require `native-package` and `tests/native/InstalledPackage.cmake`
against the extracted archive outside the source tree, with Python absent from
PATH. Keep the two existing archive names and executable names. Preserve matched
GenAI/runtime/tokenizer libraries, device plugins, native codecs, TLS libraries,
notices and source identities. Hardware drivers are system prerequisites.
Never ship `.py`, bytecode, wheels, libpython or an interpreter in binary packages.

GitHub Actions may acquire the pinned OpenVINO SDK and FFmpeg/source build
dependencies to compile the Windows x64 app and companion. Use
`tools/native/BuildAndPackage.ps1 -BuildOnly` with `BUILD_TESTING=OFF` for PRs.
On pushes to main and manual release-workflow dispatch, reuse the Windows build
with mutually exclusive `-PackageOnly`. Build `native-package`, stamp the exact
checkout SHA, and retain the Windows ZIP plus checksum in one SHA-named workflow
artifact. Package-only mode skips CTest, installed checks and smoke.
Do not download models or run inference in hosted CI. Keep PR checks compile-only.

The first public release is Windows-only. Run `BuildAndPackage.ps1` locally
with its Work directory outside the source tree. Its default NPU smoke requires
explicit `-InputFile`, the extracted executable and a cached NPU snapshot.
`-ExpectedTranscriptFile` is optional for manual smoke runs; when supplied,
enforce exact UTF-8 bytes. Record offline and warm cache reuse, package-only
application libraries and no Python. `-Validation ModelIndependent` skips NPU
inference. Use `tools/native/SmokeNpu.ps1` for standalone NPU evidence.

The main release workflow uses pinned ietf-tools/semver-action with full tags and
the exact event SHA. PR version previews are read-only. Require a major
v2.2.0 -> v3.0.0 cutover with a real BREAKING CHANGE footer; later no-bump ranges
skip releases. Only the main publisher has contents:write. Before any writes,
verify the ZIP checksum and embedded source SHA. Create an exact lightweight
tag, upload to a draft, verify both assets, then publish. Never overwrite tags
or assets. Matching drafts may resume; an existing public release is read-only.
User-supplied local NPU validation precedes the user's merge; CI does not run it.
Keep GNUmakefile and README aligned. Keep Linux source build support; defer Linux
packaging and validation until a future Linux release. Historical reference
recapture belongs to the archived `old/python-prototype` branch in a separate
Python 3.11 environment. Preserve historical source identity manifests.

Untracked models, tools, and runtime data are user-owned. Do not remove them as
part of implementation cleanup.
