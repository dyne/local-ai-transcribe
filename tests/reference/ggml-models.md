# Verified GGML identities

`native/ggml_models.*` provides discovery and verification for the shared
engine adapter. The whisper.cpp adapter uses GGML on CPU, Metal or Vulkan. Preview
remains inert and legacy Windows keeps its OpenVINO resolver and device defaults.

Both supported models are multilingual F16, MIT licensed, from
[`ggerganov/whisper.cpp`](https://huggingface.co/ggerganov/whisper.cpp/tree/5359861c739e955e79d9a303bcbc70fb988958b1)
at immutable revision `5359861c739e955e79d9a303bcbc70fb988958b1`.
The immutable Hub API (`revision/<sha>?blobs=true`) supplied file sizes and
LFS SHA-256 metadata on 2026-12-16. No weights were downloaded to calculate hashes.

| Tier | File | Bytes | SHA-256 |
| --- | --- | ---: | --- |
| Quality/default | ggml-large-v3-turbo.bin | 1624555275 | 1fc70f774d38eb169993ac391eea357ef47c88757ef72ee5943879b7e8e2bc69 |
| Small | ggml-tiny.bin | 77691713 | be07e048e1e599ad46341c8d2a135645097a538221678b7acdd1b1919c6e1b21 |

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
Windows routes complete OpenVINO exports and OpenVINO/repo selections
to GenAI. Other loaders reject these formats and preserve the original cache.
A cold GPU reporting enough space for Tiny but less than the Turbo estimate
prefers Tiny. Explicit models always override this heuristic.

The default quality tier checks its bundled exact filename,
then the shared Hub cache. After a pinned snapshot miss, implicit selection
checks the repository's digest-named blob and previous revision snapshots for
the same file. Each candidate must pass the same repository containment,
header, length and SHA-256 checks. No refs or links are rewritten.
The desktop can also reuse verified Tiny on a Turbo miss. Online, the user
chooses whether to use Tiny or download Turbo. Offline, Tiny is reused directly.
If this loader cannot use an existing OpenVINO export, the desktop offers to
download Turbo or cancel. Explicit files take precedence, and explicit Hub
identities select only the pinned snapshot/file. A corrupt selected artifact
fails without trying another tier/revision. Cache symlinks may resolve to blobs
within the same repository cache; broken links/escapes fail. Explicit local
symlinks resolve to canonical regular files. Offline misses identify required
weights and never fetch anything. Online misses acquire only that immutable
revision/file through the existing Hub transport; no metadata sibling scan or
automatic online model substitution occurs. `HF_TOKEN` is sent only to the exact Hub
origin and stripped on cross-origin signed redirects. Diagnostics/progress
contain safe origins or pinned filenames, never tokens or signed URLs.

Each repository has a bounded, cancellable OS lock. A waiting client rechecks
the verified cache after acquiring it, so simultaneous clients share one fetch.
Transfers have finite connect/total timeouts and retry limits. On a stop or
interruption, the repository's `.native-downloads` directory retains partial
files keyed by revision, filename and expected digest. They cannot satisfy
offline discovery. The next online request for the same file asks for the
remaining bytes, including after a process restart. Only a matching HTTP 206
Content-Range can extend the prefix. HTTP 200 replaces it, and an invalid or
rejected range triggers a bounded retry from zero. A completed file awaiting
verification needs no new transfer. Size, GGML magic and SHA-256 are verified
before a flushed file is atomically promoted into the pinned snapshot.
A failed integrity check discards the corrupt file. Old versions' anonymous
staging directories are ignored.
Cancellation is checked during transfers, lock/retry waits and streaming hashes.
Failures leave existing weights/refs/sidecars intact and a later run can retry.
Weights live only under snapshots; this downloader creates no accelerator or
compiled state and does not change mutable Hub refs. Existing blob symlinks are
supported, while unsafe snapshot directory symlinks fail before publication.

The resolver returns name, canonical path, selector and verified digest.
Production `native_runtime_factory` calls `production_setup_factory`, which
resolves the actual request through this resolver, updates the desktop
selected-model callback and logs the verified name/path, then invokes the
explicit engine builder. Ordinary CLI diagnostics include the selected path.
Legacy/missing identity errors occur before engine construction. Resolver tests
leave the builder unbound and retain their refusal-before-initialization check;
adapter tests provide a synthetic backend through the same setup factory and
shared media job. Preview does not link this setup factory into the application
and cannot acquire weights. All supervised
tests use synthetic bytes and loopback transport, including cancellation,
timeout, corrupt transfers and two native concurrent clients. Two cases run
the production setup factory's default resolver/downloader composition with
only a synthetic manifest and loopback options injected; they verify progress,
selected name/path, engine refusal and cancellation before selection.
The serial Unicode-child case isolates argument round-trip from cache locking.
Windows fixture clients use the same wide entrypoint and explicit UTF-8 argument
conversion as the app. Concurrent-client failures retain both exit codes and
bounded per-child diagnostics; success records both exits and the verified cache
digest. Two native clients and the single-fetch assertion remain required.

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
