# AGENTS.md

## Supported platforms

This repository builds **local-ai-transcribe**, a C++20 desktop and command-line
application, and its native `srt2txt` companion. CMake's `TRANSCRIBE_PROFILE`
selects inference independently of the host OS. `local-preview` is the default
on all hosts; `production` explicitly builds pinned whisper.cpp CPU.
`legacy-windows` retains the existing Windows x64 OpenVINO entrypoint during
migration; `BuildAndPackage.ps1` selects it explicitly.
The human validates real transcripts and device behavior after terminal review,
against the reviewed SHA and exact artifacts.
The model-free desktop journey target shares the SDL3 host and drawing code,
with compile-time-only picker/opener/fabricated-runtime hooks. Never expose
those hooks through shipped arguments/environment. Dummy-renderer CTest and
native-window session evidence are separate; retain the exact 1120/460-wide,
1x/2x capture matrix and observed architecture. Native OS dialog acceptance
and an associated external application are not proven by injected dispatch.

Linux is a model-free development preview. It exercises the GUI and CLI entry
points, file discovery, early audio and destination checks, FFmpeg decoding,
SSG denoising and speech detection, the waveform, progress, and the run log.
Preview checks destination access with a temporary file, cleans it up, and
leaves existing or prospective transcripts untouched. The standalone
`srt2txt` converter still works on both platforms.

Keep the profile boundary in CMake and `native/native_job.cpp`. Preview
configuration must work without the OpenVINO SDK and must omit the production
model-fetch executable. The preview app must reject model and device selection
(`--device list` remains an inert query), language and `--offline` setup flags,
and must never construct an inference pipeline, download a model, or emit a
transcript. Independent output tests use injected cues. The Hub tests use
synthetic files over loopback HTTP and reject non-loopback redirects on Linux.
Use those fixtures for downloader coverage. The separate Linux x86-64 release
uses the pinned Dyne musl action in isolated CI; never build production locally.
See `tests/reference/linux-musl-release.md`. Its GUI, CLI entrypoint and
companion must be fully static: reject every packaged ELF with PT_INTERP or
DT_NEEDED, and reject shared libraries/plugins. Keep the CPU engine and software
X11 renderer independent of dlopen backends. Local work remains GUI ON preview
and host-independent contract checks; no real models run locally or in CI.

## Scope and approach

Prefer existing algorithms and simple feature boundaries. Do not add
dependencies unless requested.

Use pragmatic VSA + REPR + ports/adapters: keep batch orchestration, runtime
policy, model resolution, decoding, preprocessing and output cohesive. Avoid
adding infrastructure or abstractions without a concrete need.

## Entrypoints and boundaries

- `native/main.cpp`: no arguments open the desktop, arguments use the CLI.
- `native/cli.*`, `native/native_job.*`: batch discovery and execution, early probe callbacks, and the shared native audio pipeline.
- `native/desktop/`: SDL3 rendering, Clay layout, ImKit controls, native source pickers, and the waveform icon. The job worker sends stage, progress, and completed-window data to the UI thread.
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

On Windows, **Choose media** uses the system file picker with an audio/video
filter and **Use folder**. Detect the selected path type and reuse the CLI media
extension list. On Linux the single control offers the system file or folder
picker. The desktop validates decodable audio and the actual transcript
destination before runtime creation. Preserve exact filesystem error details
in the run log and continue batches with the valid files.

Size action buttons from their rendered text and frame padding in both dimensions.
Check label clearance in a real window at minimum width and larger display scales.
The status line keeps errors ahead of warnings and warnings ahead of routine
activity through the end of the run. “Read logs” opens the current session log. Keep download
progress separate from OpenVINO's load or compile status. A model cache hit
does not establish an OpenVINO compiled cache hit. The clickable run log is
bounded in RAM, resets on Start, and is copyable. Never expose Hub credentials
or signed download URLs in diagnostics. When adjusting the app mark, keep the
header geometry, SDL window icon, and embedded multi-size Windows ICO aligned.

## Invariants

- Configure, compile, test, profile and package native delivery without Python.
  Use the pinned native SDK and source dependencies; no Python SDK extraction,
  model conversion, embedded interpreter or Python helper process is permitted.
- Preserve OpenVINO GenAI behavior in `legacy-windows`; production whisper.cpp
  runtime integration follows the profile boundary milestone. Keep audio mono
  float32 at 16000 Hz. Production uses the in-process whisper.cpp C API;
  supervised validation injects a backend and never initializes real weights.
- Always use Whisper's `transcribe` task; do not expose translation options.
- `-R` / `--recursive` takes directories and discovers eligible media recursively,
  with case-insensitive extensions and no duplicate paths from overlapping roots.
- Decode and preprocess before final resampling.
- Explicit `--model` must never silently fall back to a different model.
- Production resolves the pinned multilingual GGML turbo/tiny manifest through
  the shared CLI/desktop setup factory and verifies bytes before engine
  initialization. Online cache misses fetch only the exact pinned file;
  `--offline` and Hub offline environment settings forbid acquisition.
  Report discovery/fetching/verification/ready/failure separately from engine
  preparation. Honor cancellation during network, lock waits and hashing.
  Keep weight snapshots, accelerator sidecars and compiled state separate;
  do not convert or mutate old IR caches. Production POSIX uses HTTPS; preview
  fixture transport remains restricted to loopback with no app link.
- `--offline` must never download. Reuse the shared Hugging Face cache first.
- Support `HF_TOKEN`; legacy Windows accepts local OpenVINO exports and org/repo
  IDs, while production accepts exact local GGML files or repo@revision/filename.
- Legacy Windows default devices: NPU,GPU,CPU. Default NPU model:
  OpenVINO/whisper-large-v3-turbo-int8-ov; GPU/CPU: OpenVINO/whisper-tiny-fp16-ov.
  Probe OpenVINO visibility and try available requested device kinds in order
  after initialization failure only; retain CPU's static-property retry. Never
  change an explicit model, fall back outside the requested order, or retry
  after interruption/model-resolution/cache failure. Log each initialization
  failure, fallback, final target and model. Production is CPU only with GPU/NPU
  offload disabled; device listing describes usable build capabilities. An
  OpenVINO target is not measured encoder/decoder placement or acceleration.
  Desktop engine fields use only the post-setup `runtime_ready` notification;
  tentative model/device callbacks update preparation activity/logs. Failed or
  stopped preparation must leave the confirmed engine empty.
- Print selected device and resolved model path to stderr.
- Load one runtime per batch, reset preprocessing per file, continue after file
  errors, and return nonzero if any file fails.
- Model preparation uses an indeterminate display thread, not a percentage.
  Compilation and inference remain in the main process.
- Write UTF-8 output beside each input: `--format srt` (default) produces `.srt`
  subtitles; `--format txt` produces plain `.txt` speech segments without timestamps.
  `--output-dir` is an optional location override. Replace 0-byte outputs without
  asking. Desktop and recursive transcription resume verified partial outputs and
  skip completed checkpoints. Explicit CLI overwrites retain the confirmation and
  `--yes` behavior. Use validated chronological SRT or verified TXT text for
  legacy imports. New TXT headers record creation settings, model, release version
  and a fixed-width media timestamp updated in place. Bound parser inputs and skip only within actual decoded PCM.
- Decode only the first audio stream in bounded windows of at most 30 seconds.
  Allow up to one second of lookahead for quiet cuts and short tails. Preserve
  every source sample once and flush at timestamp or sample-rate discontinuities.
  Do not accumulate complete audio or subtitle history in memory.
- Always request Whisper segment timestamps and preserve the original media
  timeline, including audio/video offsets and skipped silence.
- OpenVINO Whisper reflect padding needs more than half the configured FFT
  length in 16 kHz samples. The default minimum is 201 samples.
  Zero-pad shorter non-empty windows at the inference call. Preserve the decoded
  samples, waveform, progress, and cue bounds on the source timeline.
- whisper.cpp uses a separate 1920-sample minimum: pinned v1.9.6 needs more
  than ten original mel frames to enter decoding. Pad only at the API boundary,
  keep source duration unchanged, and clamp timed segments to that interval.
  Supply validated <=30-second normalized PCM only, backend offset/duration
  zero, VAD off, transcription with timestamps and no prior prompt context.
  Keep the model per batch and recreate inference state per file. The pinned
  offset advisory remains unresolved; these caller constraints are no upstream fix.
- Save emitted cues and an adjacent checkpoint on intentional interruption. Diagnostics go to stderr.
- Production stop tokens and process interruption reach whisper.cpp's encoder
  and graph-abort callbacks. Discard an aborted inference window and replay its
  uncommitted tail on resume; completed earlier cues stay once. Release per-file
  state on success, abort and error. The upstream model initializer has no abort
  callback; stop is checked before and after that synchronous call, never by
  feeding truncated model bytes to its loader.
- Whisper output uses a complete decoded window as its stop/checkpoint boundary.
  After one stop check, write its bounded cue batch and raw source-window end
  before observing another stop; never resume inside that batch at a cue end.
  Output/header/observer failure during delivery abandons the current output
  transaction and keeps any prior verified prefix/checkpoint. Legacy and older
  injected individual-cue runtimes retain their existing callback semantics.
- Resume preserves the v1 source/output-bound checkpoint across engine/model
  selection changes; only remaining audio uses the current selection. Keep the
  original TXT creation header and imported prefix bytes. Standalone legacy TXT
  must still match re-decoded text before appending. Stage resumed writes/header
  updates beside the output with bounded copying; failed writes keep the verified
  prefix. Commit completed windows/checkpoint for resumable file failures and
  continue the batch, while failed explicit replacements keep their old target.
- Render native terminal progress on stderr, disabled for redirected output;
  keep progress callbacks independent of terminal presentation in the service.
- Ship the standard-library-only native `srt2txt` companion in release archives.
  Folder input converts SRT files recursively to adjacent TXT files, skipping
  non-empty outputs and replacing empty ones without asking.

## Validation and packaging

Use an x64 MSVC developer shell and the pinned SDK/FFmpeg build orchestration
on Windows. On Linux, configure out of source against the pinned FFmpeg prefix
with `-DTRANSCRIBE_FFMPEG_ROOT=<prefix>`. Enable ccache when available. Run
`cmake --build <build> --parallel 2 --verbose` and
`ctest --test-dir <build> --no-tests=error --output-on-failure`.
`BUILD_TESTING=ON` includes the independent contracts. Preview-only
`BUILD_TESTING=OFF` omits the Hub fixture transport and its TLS dependencies.
Use `TRANSCRIBE_BUILD_GUI=ON` for current builds, tests, packaging and
qualification. Exercise CLI arguments and `srt2txt` from that same build.
The lower-level CMake GUI option remains for compatibility; do not offer or
run a separate CLI-only configuration in this workflow.
Use a fresh preview build directory when working from an older Linux build
that previously included inference binaries.
Do not add or regenerate committed media, binary or frozen-transcript fixtures.
All supervised validation, locally and in CI, is model-free. Never acquire,
initialize or run real weights for testing, installed checks or accelerator smoke.
Use injected outputs and synthetic fixtures. Real-model quality/performance
qualification is pending human validation after terminal review; it is not an
automatic test gate or a passing inference/parity claim.

Packaging changes require `native-package` and `tests/native/InstalledPackage.cmake`
against the extracted archive outside the source tree, with Python absent from
PATH. Keep the Windows ZIP name and both executable names. Preserve matched
GenAI/runtime/tokenizer libraries, device plugins, native codecs, TLS libraries,
notices and source identities. Hardware drivers are system prerequisites.
Never ship `.py`, bytecode, wheels, libpython or an interpreter in binary packages.

GitHub Actions may acquire the pinned OpenVINO SDK and FFmpeg/source build
dependencies to compile the Windows x64 app and companion. PRs run
`model-free.yml`, which requires Windows and Linux GUI-enabled suites and
macOS baseline diagnostics. Windows reuses `native-preprocessing.yml` with
`BuildAndPackage.ps1 -TestOnly`, `BUILD_TESTING=ON` and `-Gui ON`.
`-TestOnly` returns after the model-free gate, before packaging or NPU validation.
`-BuildOnly` remains an explicit compile-only tool, not a passing test result.
The model-free workflow also requires production CPU GUI-enabled builds
on Linux, macOS and Windows. These invoke `BuildProductionProfile.ps1` and
`tests/native/BuildProfile.cmake` for graph/library, staged-help/content checks
and BUILD_TESTING=ON full applicable model-free CTest through
`InvokeModelFreeTests.ps1`. Linux production excludes the preview-only cache
guard by profile. macOS executes all 200 registered identities, including
native dyld executable-location and libproc process-observation contracts.
All injected adapter/cancellation cases remain required on every OS.
They load no model. Their explicit FFmpeg search environment
does not establish relocatable packaging; the standalone macOS executable
diagnostic and the Windows/macOS production archive checks remain required.
Windows production retains `local-ai-transcribe-windows-x64.zip`. Native macOS
Arm64/Intel jobs produce architecture-specific ZIPs containing an app bundle
and the matching CLI/companion. Owned dylibs are relocated and signed ad hoc;
Developer ID/notarization and public distribution remain outside supervised
model-free packaging. See `tests/reference/desktop-packages.md`.
The required model-free workflow reuses the static Linux musl build/clean job
and three independent Windows/macOS clean installed jobs, then produces the exact
source/CTest/native GUI/archive/installed release matrix. Consume only artifacts
from the same source/run/attempt; historical L6 installed checks are dispatch-only
and cannot qualify another source. Keep artifact IDs/digests and archive SHA,
full CTest/JUnit and GUI captures bound to reviewed bytes. Main release candidates
require all four shipping targets with the intended version configured before
building, their full production tests and fresh installed checks. Keep preview,
legacy, standard Ubuntu production and baseline diagnostics in the unversioned
suite. Compile/package-only modes cannot satisfy release qualification.
No workflow may acquire real model weights or execute transcription. Keep
`CaptureReference.ps1` and `SmokeNpu.ps1` outside all automatic workflows and
supervised test commands. The human-owned post-review procedure is recorded
in `tests/reference/behavior-v1.md`, with immutable model/corpus identities and
quality thresholds in `corpus-v1.json`. The tools require explicit
`-HumanQualification` and reject CI and supervised sessions before acquisition
or executable launch. Never bypass these guards from an assistant.
`InvokeModelFreeTests.ps1` verifies the exact platform/GUI inventory before
CTest and checks JUnit identities, failures, skips and skipped subcases afterward.
The versioned candidate checklist/evidence schema is in
`tests/reference/production-qualification-v1.md`. Its schema/comparator tests
use synthetic records/text only; a valid record never proves human execution.
Linux preview also requires `preview_cached_models_inert`: seccomp outbound
denial, an initial-task syscall audit of actual CLI calls with isolated HOME
and fake/fallback caches, and native stop/restart. Ptrace counters exclude
spawned tasks; seccomp outbound denial remains inherited by descendants.
Filtering/tracing unavailability is a failing prerequisite, never a skipped pass.
Zero tests, missing fixtures or any unexpected inventory cannot pass. Read
`tests/reference/ci-baseline.md` for counts, diagnostic limits and evidence.
The `Model-free required` status fails unless all required lanes succeed.
Pending human results remain separate from supervised review. Hold public
release and inference/parity claims requiring those results until the human
qualifies the reviewed source and exact artifacts on the required hardware.

The human may run the Windows-only `BuildAndPackage.ps1` after terminal review,
outside automation with `-HumanQualification` and Work outside the source tree.
Its default NPU smoke requires
explicit `-InputFile`, the extracted executable and a cached NPU snapshot.
`-ExpectedTranscriptFile` is optional for manual smoke runs; when supplied,
enforce exact UTF-8 bytes. Record offline and warm cache reuse, package-only
application libraries and no Python. `-Validation ModelIndependent` skips NPU
inference. Use `tools/native/SmokeNpu.ps1` for standalone NPU evidence.

The main release workflow uses pinned ietf-tools/semver-action with full tags and
the exact event SHA. PR version previews are read-only. Require a major
v2.2.0 -> v3.0.0 cutover with a real BREAKING CHANGE footer; later no-bump ranges
skip candidate releases. No configured workflow has a publication job or write
permission. The retained publisher defaults to local dry-run, requiring the full
exact matrix plus terminal review, later human qualification and still later
separate explicit release authorization. Synthetic fixtures never authorize
publication. Only a separately authorized invocation could verify current CI,
all four archive/checksum pairs and source identities, create an exact lightweight
tag, upload to a draft, verify all eight assets, then publish. Never overwrite tags
or assets. Matching drafts may resume; an existing public release is read-only.
The human CPU reference does not establish NPU behavior. NPU validation
requires a Windows machine and driver; absent hardware stays pending human
validation. Manual smoke tooling is never part of supervised execution.
Keep GNUmakefile and README aligned with Windows releases and Linux preview.
Read `tests/reference/release-gates.md` and `tests/reference/compatibility-guide.md` for the
versioned evidence inputs, pending real-model/hardware checks and reversible
side-by-side Windows rollout. Do not invoke publication during supervised work.
Historical reference
recapture belongs to the archived `old/python-prototype` branch in a separate
Python 3.11 environment. Preserve historical source identity manifests.

Untracked models, tools, and runtime data are user-owned. Do not remove them as
part of implementation cleanup.
