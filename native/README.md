# Native implementation

The public executables are `local-ai-transcribe` and the standard-library-only
`srt2txt` companion. See [the build and validation instructions](../README.md#build-and-local-validation)
and [architecture](../ARCHITECTURE.md) for usage and module boundaries.

The Windows app is C++20. It uses the matched OpenVINO GenAI/runtime/
tokenizer SDK pinned by `cmake/NativeSDK.cmake`, an audio-only FFmpeg source
build, SSG/FFTW preprocessing, and native libcurl/JSON downloads. CMake verifies
the pinned source/archive hashes. Configuration, compilation and delivery
require no Python. Linux builds exercise the same FFmpeg, SSG, desktop, and
CLI workflow as a model-free preview. OpenVINO and the production downloader
are Windows-only targets. Linux Hub fixtures communicate over loopback HTTP.

## Models and runtime

`transcribe-models` validates complete OpenVINO Whisper exports. An explicit
local path takes precedence; an explicit `org/repo` retains its identity.
NPU defaults to `OpenVINO/whisper-large-v3-turbo-int8-ov`; GPU/CPU default to
`OpenVINO/whisper-tiny-fp16-ov`. Resolution checks exports beside the executable,
then the shared Hugging Face cache, before downloading on an online cache miss.
An explicit model never silently falls back.

Cache roots are `HF_HUB_CACHE`, `HUGGINGFACE_HUB_CACHE`, `HF_HOME/hub`, then
`~/.cache/huggingface/hub`. The resolver prefers a valid `refs/main`, then valid
snapshots by descending modification time, skipping incomplete exports and
broken links. Windows plain-file snapshots and POSIX blob links are supported.
`HF_TOKEN` takes precedence over `HUGGINGFACE_HUB_TOKEN`.
`--offline`, `HF_HUB_OFFLINE` and `TRANSFORMERS_OFFLINE` prevent transfers.

The downloader resolves an immutable revision, verifies available file digests,
streams to private staging, and atomically publishes complete snapshots.
Repository locks coordinate processes. It rejects unsafe names and staged
namespace collisions. Authentication stays at the Hub origin and is omitted
from diagnostics.

Runtime setup enumerates devices, resolves the model, prepares the compilation
cache and constructs one pipeline per batch. Default device order is
`NPU,GPU,CPU`. Only CPU retries pipeline construction after a static pipeline
failure, on CPU with the fallback cache directory. Whisper always uses the
`transcribe` task and segment timestamps.

## Media and output

FFmpeg decodes only the first audio stream. `MediaReader` returns bounded
windows of at most 30 seconds, preserving original timing, offsets and gaps.
Each file gets a fresh SSG preprocessor. Denoising and speech gating precede
final mono float32 resampling to 16000 Hz. Progress callbacks do not depend on
the terminal renderer.

Transcript writers emit SRT or plain TXT incrementally. Atomic output
replacement preserves the original until success; errors remove incomplete
output and allow the next file in the batch. The companion streams UTF-8 SRT
conversion independently of OpenVINO.

## Development checks

`BUILD_TESTING=ON` enables existing independent CLI, resolver, Hub, runtime
policy, preprocessing, transcript, converter and media contracts. The
`TRANSCRIBE_PREPROCESS_ONLY=ON` variant remains available for source development
without OpenVINO or FFmpeg. There is no committed media or expected-transcript
corpus. Test real transcription locally with user-supplied audio.

GitHub Actions compiles the Windows x64 app and companion through
`BuildAndPackage.ps1 -BuildOnly` for PRs. Main pushes reuse it with `-PackageOnly`
to retain a Windows ZIP and checksum stamped with the checkout SHA. Hosted CI
does not download models or run inference. Use the Linux source build for preview.
Local `SmokeNpu.ps1` requires `-InputFile` and optionally checks exact expected
TXT bytes. The release workflow previews Conventional Commit versions on PRs;
main publishes the Windows ZIP only after checksum/source verification, using
an exact tag and verified draft assets. Model validation remains local.
