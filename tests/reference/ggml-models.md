# Verified GGML identities

`native/ggml_models.*` provides discovery and verification for the later shared
engine adapter. Production still refuses runtime creation until L4, preview
remains inert and legacy Windows keeps its OpenVINO resolver and device defaults.

Both supported models are multilingual F16, MIT licensed, from
[`ggerganov/whisper.cpp`](https://huggingface.co/ggerganov/whisper.cpp/tree/5359861c739e955e79d9a303bcbc70fb988958b1)
at immutable revision `5359861c739e955e79d9a303bcbc70fb988958b1`.
The immutable Hub API (`revision/<sha>?blobs=true`) supplied file sizes and
LFS SHA-256 metadata on 2026-12-16. No weights were downloaded to calculate hashes.

| Tier | File | Bytes | SHA-256 |
| --- | --- | ---: | --- |
| Quality/default | ggml-large-v3-turbo.bin | 1624555275 | 1fc70f774d38eb169993ac391eea357ef47c88757ef72ee5943879b7e8e2bc69 |
| Small/explicit | ggml-tiny.bin | 77691713 | be07e048e1e599ad46341c8d2a135645097a538221678b7acdd1b1919c6e1b21 |

Budget the exact disk sizes plus a separate download in progress. Manifest RAM
estimates (3000 MiB turbo, 273 MiB tiny) are planning estimates, not measured
application requirements. The pinned upstream README gives approximately 273 MB
for tiny; turbo's conservative budget needs human measurement. Neither tier
promises acceleration. Engine identity remains separately pinned in
`cmake/Whisper.cmake`; pending advisory qualification stays in `build-profiles.md`.

An explicit local file, including a renamed pinned file, must match a supported
identity's GGML magic, size and streaming SHA-256. Custom/unpinned exports are
unsupported. Exact Hub selection uses `repo@revision/filename`, for example
`ggerganov/whisper.cpp@5359861c739e955e79d9a303bcbc70fb988958b1/ggml-tiny.bin`.
Bare repositories, mutable revisions and directories are rejected: no sibling
is silently selected. URLs are rejected without echoing credentials or queries.
Old explicit OpenVINO IDs/IR paths report precise compatible GGML choices and
leave the old cache intact; no conversion occurs.

The device-independent default quality tier checks its bundled exact filename,
then the shared Hub cache. Explicit files take precedence, and explicit Hub
identities select only the pinned snapshot/file. A corrupt selected artifact
fails without trying another tier/revision. Cache symlinks may resolve to blobs
within the same repository cache; broken links/escapes fail. Explicit local
symlinks resolve to canonical regular files. Offline misses identify required
weights and never fetch anything. Download lifecycle work follows separately.

The resolver returns name, canonical path, selector and verified digest.
Production `native_runtime_factory` calls `production_setup_factory`, which
resolves the actual request through this resolver, updates the desktop
selected-model callback and logs the verified name/path, then refuses engine
creation. The ordinary CLI diagnostic also includes the verified name/path
before the pending-engine refusal. Legacy/missing identity errors occur first.
Tests inject only the manifest/resolver seam and exercise that same factory
through `run_cli` and desktop callbacks. Preview does not link this setup
factory. No setup path acquires weights or initializes an engine.

## Pending human qualification

Only the human, after terminal review, follows `behavior-v1.md` and the existing
corpus/quality thresholds against the reviewed SHA and exact artifacts. Record
model selector/digest, engine revision, hardware/threads, setup and processing
time, peak RAM, offline/warm reuse and output metrics. Compare default turbo and
explicit tiny against L1 on the same corpus/hardware, reporting quality and
speed separately for each tier. Preserve original WER/CER, timing and resume
thresholds; do not lower them for tiny. An unsuitable default requires explicit
review. Model loading, transcription, quality and performance remain unverified
until those human checks; these procedures never run in automated workflows.
