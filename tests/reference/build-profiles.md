# Build profile boundary

The default is `TRANSCRIBE_PROFILE=local-preview` on every OS. The named
`local-preview` and `production` configure/build presets use separate trees
and explicitly select TRANSCRIBE_BUILD_GUI=ON.
`production` includes a portable whisper.cpp CPU fallback. `legacy-windows`
preserves the previous OpenVINO runtime and package entrypoint, selected
explicitly by BuildAndPackage.ps1. OS conditions still select filesystem,
terminal, picker, TLS and DLL services.

Preview neither fetches nor links whisper.cpp, ggml or OpenVINO and does not
build native-model-fetch, including on Windows. The existing CliRuntimeFactory
and CliRuntime remain the injected execution seam. Production links whisper
statically and reports whisper_version when its factory is requested.
That common CLI/desktop factory verifies the selected GGML identity, reports
the name/path to diagnostics and the desktop observer, then constructs one C API
model context per batch. A fresh inference state belongs to each file.
Production help describes compiled loaders and exact model selection.
Windows x64 includes the matched OpenVINO GenAI SDK and can use existing
exports. Windows CI uses a pinned Vulkan SDK in copy-only mode for shader
compilation. Vulkan is delay-loaded from the host driver. macOS enables
Metal with embedded shaders and Accelerate. Non-static Linux builds enable
Vulkan when the SDK, glslc and SPIRV-Headers are available. The static musl
release excludes dynamic backends. Offline mode forbids downloads. Preview never links this production setup/transport.
No model or cache can turn preview into
production. Cached-model adversarial validation uses the required Linux
`preview_cached_models_inert` test. It populates a synthetic complete export
layout plus a fake ggml sentinel in an isolated child HOME and HF/XDG cache
roots. Additional cases clear explicit HF/XDG cache hints and populate the
default HOME/.cache/huggingface/hub layout. No real weights are present.
The fallback positive control verifies that root and the active seccomp denial
and syscall counters. The initial CLI task across exec must make zero network
syscalls and zero cache opens. Ptrace does not audit spawned threads/processes;
the seccomp outbound denial remains inherited by all descendants. Dependency
exclusion separately prevents a preview inference backend.
Setup flags fail before the injected factory can be requested.
The same test exercises deterministic native cancellation, restart, preflight
failure continuation, existing output preservation and probe/checkpoint cleanup.
The existing desktop, injected-cue/resume, waveform, SSG, converter and synthetic
loopback downloader cases remain required.

## Source and advisory observation

On 2026-12-16 UTC, the upstream codeload archive was available for whisper.cpp
v1.9.6 commit `96ec4d9823e9d0211944172da35f9f29134af990`.
Archive SHA256:
`4d46e659151f31535b3947e322a58b0c604d3cbe93dfb284294e989a19d25ad7`.
CMake requires this hash. Source, weights and fixtures have separate identities.
Upstream examples, server, tests, downloader, CoreML and the whisper.cpp
OpenVINO bridge are disabled. Windows uses the GenAI pipeline directly.
GGML_NATIVE is OFF; no application-wide host ISA flag is
added.

The upstream repository advisory page listed no published maintainer advisories,
but that is not a clean vulnerability result. The
[GitHub advisory GHSA-wvfj-wp4h-3vf2](https://github.com/advisories/GHSA-wvfj-wp4h-3vf2)
and [Debian CVE-2026-150756 record](https://security-tracker.debian.org/tracker/CVE-2026-150756)
report an offset_t out-of-bounds read through v1.9.6 in whisper_encode_internal,
described through whisper-server; a patched version is unknown. The shared
library contains this function even though the server is disabled. This
source pin is unchanged. The root refreshed advisory status on 2026-12-16;
no upstream fix was established. The application now calls
`whisper_full_with_state` only with validated nonempty mono float 16 kHz PCM
of 1920..480000 samples, `offset_ms=0`, `duration_ms=0` (the complete supplied
window), default model audio context, no token timestamps and backend VAD off.
It never calls the public encode/parallel APIs with an external offset.
At this ceiling the original mel length and internal seek arithmetic stay
within a single bounded window. The encoder's `i0/i1` code still lacks a lower
offset clamp; caller restrictions do not repair that library or establish
that other call paths are safe. Remaining library exposure and any future
offset/audio-context options require a separate security assessment.
Do not treat disabled server targets as proof the library is unaffected.
No inference/parity or release qualification is established.

## Bounded decode adapter

`native/whisper_backend.cpp` owns the C API model context and per-file state;
the shared job still owns decode, preprocessing, source offsets and outputs.
No complete media track or subtitle history is retained. Calls transcribe with
segment timestamps, disable cross-window prompt context and initial prompts,
and let automatic language detection continue through transcription rather
than returning after detection. Legacy `<|en|>`-style tokens map to the C API
language code. Backend results are limited to 4096 segments and 1 MiB text per
window, converted from centiseconds once, and clipped by existing output policy
to the unpadded source interval.

Pinned source inspection: `src/whisper.cpp` lines 3256–3276 adds 30 seconds of
internal mel padding and clamps short reflect input; lines 7038–7048 computes
original frame count and rejects <10 frames; lines 7215–7217 exits when <=10
remain. The original frame count is `1 + (n_samples - 200)/160` using integer
division, so the existing 201-sample legacy minimum still produces no decode
iteration. The production adapter pads short nonempty windows to 1920 samples
(120 ms, 11 original mel frames). This is a source-derived call minimum;
real-model short/tail quality remains pending human validation. Padding does
not alter samples, waveform/progress, source duration or cue bounds.

Five injected `whisper_adapter_*` cases exercise empty/gated silence,
1/139/200/201-sample and other short inputs, ceiling/tail, nonzero offsets,
gaps/rate changes/resampling, malformed ranges/samples/results, languages,
blank/repeated/multilingual UTF-8 output, exact SRT/TXT bytes, corrupt AAC/WebM,
batch/file ownership and initialization errors. They exercise the same setup
and job through an explicit synthetic backend. They do not execute the C API
with real weights; production CI compilation separately checks that API usage.
Preview's application factory remains inert and never selects this injected
test seam from arguments, environment or cache state.

## Cancellation and checkpoint compatibility

The production C API receives the same stop/signal predicate as the shared job
through `encoder_begin_callback` and `abort_callback`. A cancelled call can
return zero with partial upstream results; the adapter checks stop again and
discards that uncommitted window. Previous completed cues are committed with an
adjacent checkpoint, and resume decodes the remaining source samples from that
durable boundary. The per-file inference state is released on every return,
abort or error. Model initialization has no upstream abort callback: stop is
checked before and after that synchronous initializer. The loader never fakes
EOF/truncation to force cancellation; real initialization/abort responsiveness
remains pending human qualification.

For completed Whisper calls the output boundary is the full bounded cue batch,
not an individual segment. The optional `CliRuntime.transcribe_windows` route
checks Stop before delivery, writes all already-decoded cues, then advances the
source position to that raw window end before observing a newly requested Stop.
This keeps the next inference call's PCM/context unchanged when a window has
multiple segments. The checkpoint uses the completed source boundary rather
than a rounded last-cue end. Legacy and existing individual-cue injected runtimes
continue through their original callback route. A failure during batch output,
header patching or cue notification abandons the current output transaction;
an existing verified prefix/checkpoint is preserved and a fresh incomplete
output is removed. No incomplete batch is committed as a resumable prefix.

Checkpoint version 1 stays compatible across engine/model changes because it
identifies source/output paths, bytes, file clocks and fingerprints plus cue and
source progress, not backend prompt or tensor state. A verified prefix is kept
byte-for-byte; only remaining audio uses the current engine/model. Existing TXT
headers keep their creation model/settings and update only the fixed-width
source position. Legacy SRT/TXT import validation is unchanged; headerless TXT
without timestamps still requires matching replay against decoded text, and a
mismatch preserves the original. Changed media, edited outputs, format/path
mismatches, malformed/oversized timestamps and invalid checkpoints cannot
authorize seeking. The same progress bounds apply before a new checkpoint is
written. Completed verified outputs, including empty SRT from gated silence,
skip setup; empty output without a verified complete checkpoint is replaced.
Explicit overwrite choices retain precedence.

Resume copies the verified prefix into a same-directory staging file under the
existing file lock, checking cancellation every 64 KiB. Header patches and new
cues affect only staging until commit. On Windows the writable prefix handle
is closed after staging and before final identity validation/replacement;
delete sharing alone does not permit the legacy rename API to replace an open
target ([Windows rename rules](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/ntifs/ns-ntifs-_file_rename_information)).
POSIX keeps its advisory lock through the rename. Output fingerprints are checked again
before replacement and source identity remains bound to the checkpoint, so a failed stream, cancelled copy or changed target
cannot publish a partial cue over the original prefix. Ordinary failures of an
explicit replacement keep the previous target. Resumable decode/inference
failures may save completed windows and a partial checkpoint before continuing
the batch; the original failure code remains nonzero. An output write failure
never commits a bad stream. Atomic output and checkpoint replacement remain
separate operations; these checks do not claim a power-loss-atomic pair.

Ten `whisper_cancel_*` tests use exact injected phase boundaries without
timing sleeps: preparation before/inside creation, decode, inference, before
output and after a finished cue, then resume versus uninterrupted SRT/TXT.
They assert that aborted result text is absent, source progress never passes
the completed prefix, file/backend resources settle, staging files are removed,
and model changes retain original header/text. Further cases cover gated
silence and empty outputs, partial batches and failed explicit overwrites,
malformed checkpoints, changed media/edited output, failed staged writes/header
patches, copy interruption and externally replaced targets. Existing desktop
tests continue to cover legacy SRT, headerless TXT replay and TXT companion
imports. No actual model or C API inference executes in these tests.
The multi-cue regression emits distinct segment text dependent on PCM length,
stops after the first cue and requires the complete batch/source boundary plus
byte-equivalent uninterrupted/resumed SRT and TXT. It also injects output failure
between cues for fresh and resumed outputs and verifies rollback/retry equivalence.

### Human short/normal/multi-window check (pending)

After terminal review, the human records the reviewed source SHA, shipped
GUI-enabled executable and companion hashes, OS/toolchain, CPU/threads, engine
revision, exact tiny and turbo model selectors/hashes and input file hashes.
Run the installed executable's CLI entrypoint offline with each verified tier,
first SRT and then TXT, using the existing `behavior-v1.md` corpus/comparator
and unchanged quality, timing and memory thresholds. For example, outside any
supervised or CI session:

```
local-ai-transcribe clip.wav --model /verified/ggml-tiny.bin --offline --format srt --yes
```

Include (1) short nonempty source/tail fixtures around 1/139/200/201 samples
and the 100–120 ms backend boundary, preserving their recorded sample counts;
(2) normal speech and silence/noise; and (3) speech longer than 30 seconds with
a final short tail, nonzero media audio offset, a timestamp gap, changed source
sample rates and known multilingual reference text. Use `--no-silence-detect`
as an additional short-input diagnostic and record it separately from default
SSG settings. Check for crashes, blank/repeated hallucinations, valid source
bounds, exact source progress and expected meaningful reference speech rather
than requiring words from subphoneme or silent fragments. Compare both formats
and verify TXT using the same shipped `srt2txt` companion. Capture commands,
exits, original UTC times, output hashes/cues, WER/CER, tail/boundary errors,
cold/warm duration and peak memory. A failure remains a failed human gate; the
source-derived 1920 minimum and injected tests cannot establish real quality.

## Automated coverage

The inherited exact Linux preview and legacy Windows GUI-enabled model-free
inventories and macOS baseline diagnostics remain required. Production adds
GUI-enabled Linux, macOS and Windows lanes. CLI and converter help come
from each same desktop build. BUILD_TESTING is ON in these production lanes.
Each runs BuildProductionProfile.ps1, the full applicable inventory/JUnit gate,
synthetic comparator/fixture/qualification-schema checks, and
tests/native/BuildProfile.cmake:

1. Inspect the graph for whisper/ggml-cpu and platform loaders. Reject
   model-fetch, server and upstream CLI targets.
2. Launch staged application --help with production identity.
3. Launch staged srt2txt --help.
4. Inspect the staged file inventory for weights, Python and inference tools.

Linux and Windows production lanes additionally launch the staged executable
with synthetic missing, legacy IR and invalid-GGML files (seven total checks).
Each must report the actionable identity error before the pending engine
refusal and leave transcripts absent. The graph requires the production
factory's shared resolver link. Five synthetic factory CTest cases also
exercise successful resolution, CLI diagnostics and desktop observers before
the pending refusal. No valid real weights are supplied. On macOS, the known
executable-location blocker prevents non-help entrypoint setup until L6;
its four-check staging portion records this unsupported setup launch explicitly.
The separate CTest portion still requires all 198 applicable injected/model-free
tests out of 200 registered, including all shared-job decoder/output/cancellation
cases. Only `cli_executable_location` and `installed_process_observation` are
explicitly excluded with source-bound reasons/owners, never counted as passes.
Linux production executes 201 CTests; Windows executes 198. The preview-only
cached-model guard remains required in Linux preview, not production.
See `ci-baseline.md` for exact inventories and evidence boundaries.

The Linux preview lane runs the same four checks with a forbidden production
graph and preview help identity. Capture graph, inventory, stdout/stderr,
source SHA, toolchain/cache, FFmpeg and whisper source identities.
The shared checker reads TRANSCRIBE_FFMPEG_ROOT from the candidate cache and
sets the codec search path for both library inspection and staged launches
(PATH, DYLD_LIBRARY_PATH or LD_LIBRARY_PATH). It rejects unresolved libraries.
Installation replaces the build RPATH; a passing build-tree help command
therefore cannot substitute for this staged check.
Staged launches use the explicit FFmpeg runtime prefix; relocatable archive
qualification remains a later packaging gate. macOS executable-location and
Linux /proc sampling blockers remain documented by the unchanged baseline
diagnostic; successful help does not resolve them or qualify other app flows.
All model weights, real transcription and accelerator checks remain exclusively
human-owned after terminal review.

The versioned three-OS/two-tier human handoff and completed-process evidence
schema are in `production-qualification-v1.md`. Its synthetic schema/multilingual
comparator fixtures run automatically; the human speech/model procedures do not.

The Apple desktop enables Objective-C and Objective-C++ at the application
directory before adding SDL/ImKit, so dependency compile/archive rules are
available to all consumers. Native resume metadata retains decimal file-clock
ticks in the existing checkpoint format, including signed 128-bit libc++ ticks;
it does not narrow timestamps or change epochs/units. File fingerprints still
bind checkpoints to the canonical media and output paths. Synthetic tests
exercise signed limits, malformed/mismatched ticks and moved-media rejection.
