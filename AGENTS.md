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
- `.py` entrypoints, `local_ai/`, and `.spec`: separate Python 3.11 v2 oracle;
  never import, generate with, or package them in native delivery.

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
pinned SDK/FFmpeg prefixes and `TRANSCRIBE_REFERENCE_MODEL` for real inference.
Enable ccache when available. Run `cmake --build <build> --parallel 2 --verbose`
and `ctest --test-dir <build> --no-tests=error --output-on-failure`.

Packaging changes require `native-package` and `tests/native/InstalledPackage.cmake`
against the extracted archive outside the source tree, with Python absent from
PATH. Keep the two existing archive names and executable names. Preserve matched
GenAI/runtime/tokenizer libraries, device plugins, native codecs, TLS libraries,
notices and source identities. Hardware drivers are system prerequisites.
Never ship `.py`, bytecode, wheels, libpython or an interpreter in binary packages.

`tools/native/BuildAndPackage.ps1` and the reusable native-distributions workflow
run both platforms. Keep GNUmakefile and README aligned. Native fixtures are
committed reference bytes; use `-text` Git attributes for serialized SRT/TXT,
and construct explicit newline fixtures with binary copies, not host text writes.
Reference-only checks use Python 3.11 in a separate environment (`make reference-test`);
they do not substitute for native or extracted-artifact tests.

Untracked models, tools, and runtime data are user-owned. Do not remove them as
part of implementation cleanup.
