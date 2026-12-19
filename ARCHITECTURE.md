# Architecture

local-ai-transcribe is a native desktop and command-line app for local media.
Production selects OpenVINO or whisper.cpp and writes SubRip subtitles or plain
text beside the input. The development preview runs the media workflow without activating
Whisper or publishing transcripts.

- `native/main.cpp`, `native/native_job.cpp`: executable composition and shared
  media pipeline with profile-selected inference.
- `native/whisper_runtime.*`, `native/whisper_backend.cpp`: bounded window and
  language validation, C API model/state ownership and centisecond conversion.
- `native/desktop/`: SDL3, Clay and ImKit workspace, native pickers, a worker, and
  an in-memory run log.
- `native/cli.*`: validation, one-runtime batch execution and terminal display.
- `native/hardware_selection.cpp` chooses between OpenVINO, Metal, Vulkan and
  CPU using detected devices, the requested order and model compatibility.
- `native/runtime_policy.*` handles OpenVINO setup and the CPU property retry.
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

A batch constructs one Whisper runtime and processes input paths
in order. The desktop probes pending inputs and output locations before runtime
creation. Linux preview processes the same media windows and displays the same
audio telemetry. Model selection and transcript publication require production
or legacy Windows.
Recursive input directories are scanned for eligible media extensions; overlapping
roots are deduplicated before runtime creation. Whisper always transcribes.
Each file gets a new preprocessor so VAD/hangover state cannot leak between files.
whisper.cpp keeps one model context per batch and recreates inference state per
file. Each bounded call disables backend VAD, translation, prior prompts and
cross-window text context. The source clock belongs to the job, so backend
offset/duration remain zero. Nonempty inputs below 1920 samples are zero-padded
only for that call; output stays within the unpadded source interval. This
minimum follows pinned mel/decode-loop source, not a real-model observation.
Native FFmpeg decodes the first audio stream into bounded windows of at most 30 seconds.
It does not decode video. Frame presentation timestamps are normalized to the
container timeline, preserving A/V offsets and timestamp discontinuities.

Each window is denoised and speech-gated before final resampling. Silence does
not compress the media timeline. Whisper is always called with segment timestamps.
Local segment times are clipped to the window and shifted to the media position;
an open-ended last segment ends at the window boundary. SRT serialization rounds
to milliseconds, keeps cues ordered and non-overlapping, and writes immediately.

Stop commits emitted cues and records a source/output-bound checkpoint.
The desktop and recursive runs skip verified complete outputs, continue matching
partials, and can import ordered SRT or verify a TXT prefix before appending.
Output timing is applied only to actual decoded buffers. Linked resume targets
are rejected. Explicit CLI overwrite choices use same-directory replacement.
Model setup failures stop the batch. Independent windows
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

`cmake/Packaging.cmake` installs the two public executables. Windows packaging
stages the matched runtime DLLs beside the executables. The optional
device-driver stack (including Level Zero) is supplied by the operating system.
SSG/FFTW and curl are compiled from pinned source; FFmpeg is an audio-only native
source build. Archive manifests identify every bundled file and source revision.
Required PR checks run GUI-enabled preview/legacy inventories, production
on the three OS families/four architectures, native diagnostics and independent
clean installed jobs. Linux distribution uses the pinned Dyne static-x11 action;
local Linux remains preview. `Model-free required` also depends on the exact
release matrix, which joins archive/source identities, CTest/JUnit and inventory
hashes, native GUI captures, GitHub artifact IDs/digests and installed receipts
from the same source/run/attempt. All checks use synthetic or injected inputs.
The legacy `BuildAndPackage.ps1` compile/package-only modes remain explicit
tools and cannot satisfy release qualification. Test-only observers never enter
the shipped packages. Real-model smoke tools remain human-only after terminal
review; no supervised or CI command acquires or initializes weights.

The previous public release is Windows-only. A read-only version job uses pinned
ietf-tools/semver-action against the exact event SHA and highest reachable stable
tag. The native cutover requires v2.2.0 -> v3.0.0 with BREAKING CHANGE; subsequent
no-bump ranges skip candidate release creation. The main release workflow builds
the complete versioned candidate but holds publication, with no write-enabled
job. The retained publisher defaults to dry-run and requires an immutable matrix,
terminal review, later human qualification and later separate authorization.
Only a separately authorized publication could create an exact lightweight tag,
resume a matching draft, verify all eight archive/checksum assets, and publish.
Conflicting identities fail; public releases stay read-only. Source/artifact
change invalidates approval digests. Windows rollback selects a retained previous
installation without rewriting tags, models or transcripts. See
`tests/reference/release-gates.md` and `tests/reference/compatibility-guide.md` for the evidence
contract, OS/signing limits and pending real quality/hardware checks.

The Python application, PyInstaller spec and reference capture tools are
archived on the `old/python-prototype` branch. Historical reference reproduction
uses that branch in a separate Python 3.11 environment. The native source tree
contains no media or frozen transcript corpus.
