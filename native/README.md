# Native implementation

Run `local-ai-transcribe` without arguments for the desktop or pass files
and options on the command line. The separate `srt2txt` converter needs only
the C++ standard library. See the [user guide](../GUIDE.md),
[build instructions](../BUILDING.md) and [architecture](../ARCHITECTURE.md).

CMake verifies the pinned sources for FFmpeg, SSG, FFTW, curl and JSON.
The default preview exercises the media pipeline without a model. Production
includes whisper.cpp on CPU and can use Metal, Vulkan or OpenVINO on
supported hardware. See [model selection](../GUIDE.md#models-and-devices)
and the [GGML manifest](../tests/reference/ggml-models.md).

## Legacy Windows models and runtime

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
corpus.

Use the [model-free checks](../tests/reference/ci-baseline.md) for development.
They cover all four release targets. CI verifies the packages and checksums
before [publishing a release](../tests/reference/release-gates.md).
Only a human may run the [real-model checks](../tests/reference/production-qualification-v1.md)
after review, outside CI and supervised sessions.
