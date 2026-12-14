# AGENTS.md

## Scope and approach

This repository builds **local-ai-transcribe**, a C++20 CLI and native `srt2txt`
companion for local audio/video files. Prefer existing algorithms and simple
feature boundaries. Do not add dependencies unless requested.

Use pragmatic VSA + REPR + ports/adapters: keep batch orchestration, runtime
policy, model resolution, decoding, preprocessing and output cohesive. Avoid
adding infrastructure or abstractions without a concrete need.

## Entrypoints and boundaries

- `native/main.cpp`, `native/cli.*`: public native entrypoint and batch execution.
- `native/runtime_policy.*`, `native/openvino_runtime.*`: device/setup boundaries.
- `native/models.*`, `native/hub_download.*`: native cache and HTTPS download.
- `native/media_decode.*`, `native/preprocess.*`: FFmpeg and SSG adapters.
- `native/transcript.*`, `native/transcript_output.*`: policy and atomic output.
- `native/srt2txt*`: standalone UTF-8 streaming companion.
- `cmake/`, `tools/native/`: native dependency acquisition/build/package flow.
- `old/python-prototype` branch: archived Python application and reference
  capture tooling; keep Python code out of the native source and delivery.

Desktop/browser UI, microphone streaming, Documents, and OCR are intentionally
out of scope. Do not restore these dependencies for file transcription.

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

Use CMake/CTest for native behavior. Configure an out-of-source build with the
pinned SDK/FFmpeg prefixes. Leave `TRANSCRIBE_REFERENCE_MODEL` empty for the
model-independent release suite; set it only for optional strict CPU diagnostics.
Enable ccache when available. Run `cmake --build <build> --parallel 2 --verbose`
and `ctest --test-dir <build> --no-tests=error --output-on-failure`.

Packaging changes require `native-package` and `tests/native/InstalledPackage.cmake`
against the extracted archive outside the source tree, with Python absent from
PATH. Keep the two existing archive names and executable names. Preserve matched
GenAI/runtime/tokenizer libraries, device plugins, native codecs, TLS libraries,
notices and source identities. Hardware drivers are system prerequisites.
Never ship `.py`, bytecode, wheels, libpython or an interpreter in binary packages.

GitHub Actions must not acquire OpenVINO SDKs or real models, run inference,
or build application archives. Keep its Windows/Linux checks on the
`TRANSCRIBE_PREPROCESS_ONLY=ON` variant; cache/Hub cases use synthetic fixtures.
The first public release is Windows-only. Run `tools/native/BuildAndPackage.ps1`
locally on Windows with its Work directory outside the source tree. Its default NPU release check uses the
extracted executable, pinned cached NPU snapshot and exact confirmed UTF-8 TXT
fixture for `speech-48000.wav`. Require offline and warm cache reuse, package-only
application libraries and no Python. Keep strict CPU/installed comparisons as
explicit `-Validation CPU` diagnostics; their mismatches remain diagnostic
failures and do not gate release accuracy. `-Validation ModelIndependent` supports
Linux source builds without an NPU. Keep Linux build support and hosted checks;
defer Linux packaging and validation until a future Linux release.
Use `tools/native/SmokeNpu.ps1` for the NPU evidence. Automatic tagging and
publication stay held. Future Windows publication requires verification of the
exact source SHA, Windows archive hash, extracted NPU and installed-check evidence.
Keep GNUmakefile and README aligned. Native fixtures are
committed reference bytes; use `-text` Git attributes for serialized SRT/TXT,
and construct explicit newline fixtures with binary copies, not host text writes.
Reference recapture belongs to the archived `old/python-prototype` branch in a
separate Python 3.11 environment; it does not substitute for native or
extracted-artifact tests. Preserve committed native fixture bytes and historical
source identity manifests when updating the native branch.

Untracked models, tools, and runtime data are user-owned. Do not remove them as
part of implementation cleanup.
