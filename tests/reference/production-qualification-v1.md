# Human production qualification, version 1

Owner: **the human, after terminal whole-branch review**. All results below are
**pending human validation**. Assistants and automatic/manual CI workflows must
not acquire weights, initialize a model or execute transcription. A successful
schema/comparator fixture or injected application test is not a real inference
result. Qualification tools stay in the source checkout, outside distributed
binaries. Public release and inference/parity claims remain held until the
human records successful qualification of the reviewed source and exact assets.

## Source, artifacts and models

Keep the accepted full SHA, package/application/companion SHA256, GUI-enabled
production profile, toolchain/dependency versions and pinned whisper.cpp source
`96ec4d9823e9d0211944172da35f9f29134af990`. The offset advisory remains unresolved
upstream; bounded caller input and zero backend offset are no upstream fix.
Read `build-profiles.md` before qualification and record that exposure decision.

Both CPU model tiers must be qualified on each OS. Their Hub repository is
`ggerganov/whisper.cpp`, immutable revision
`5359861c739e955e79d9a303bcbc70fb988958b1`, format multilingual GGML F16:

| Tier | File | Bytes | SHA256 |
| --- | --- | ---: | --- |
| Small/explicit | ggml-tiny.bin | 77691713 | be07e048e1e599ad46341c8d2a135645097a538221678b7acdd1b1919c6e1b21 |
| Shipping/default | ggml-large-v3-turbo.bin | 1624555275 | 1fc70f774d38eb169993ac391eea357ef47c88757ef72ee5943879b7e8e2bc69 |

Only the human separately obtains and verifies these exact weights after
terminal review. Record acquisition duration/network/cache separately from ASR.
No weight hash here came from a supervised download. Explicit model selection
must never fall back to another tier. Keep original OpenVINO exports separate.

| OS | Tiny | Turbo | Current qualification limits |
| --- | --- | --- | --- |
| Windows x64 | Pending | Pending | CPU only in this profile; retained legacy OpenVINO is a separate reference. |
| Linux x64 | Pending | Pending | Use the production artifact; local-preview cannot transcribe. |
| macOS / actual artifact architecture | Blocked/pending | Blocked/pending | Non-help application setup currently fails executable-location lookup. Do not bypass it or call a library/example to claim application qualification. L6 owns the platform service. |

The model-free macOS suite executes the same injected shared-job contracts;
`cli_executable_location` and `installed_process_observation` remain explicit
unexecuted exclusions, bound to source hashes and baseline diagnostics. Their
absence prevents a whole-application/macOS installed-runtime claim. Update the
matrix only after those platform blockers are independently resolved.

## Matched reference and measurements

Use the released original-engine capture procedure in `behavior-v1.md` against
`75aec4ff47d1b99c8aff63d0b0a407c395ab05fa`, with its frozen original model in
`corpus-v1.json`. The guarded Windows reference tools remain human-only. Compare
tiny CPU against the original tiny CPU on the same physical machine, same
source fixtures and settings. Qualify turbo independently against the same
frozen quality criteria; a different-capacity model does not establish a
like-for-like speedup over tiny. Cross-OS results record their own hardware;
do not label different machines matched performance comparisons.

For every process record OS/version, architecture, CPU/hardware, thread count,
device CPU, engine/model identities, artifact hashes and original UTC times.
Use transcribe-only task, automatic language or the fixture's explicit code,
30-second windows, default SSG/silence detection and both SRT/TXT formats.
Record any diagnostic `--no-silence-detect` or short-window case separately.

Cold means the first process with a fresh application/cache state and the
already verified weights present. Warm means the next process with those same
weights and cache. It does not mean OS page caches were flushed or that a
compiled cache was hit. Execute measured runs offline after acquisition, with
network denial where available. Hash cache inventories before/after and confirm
no acquisition happened. Measure wall duration including setup, and report
RTF = elapsed seconds / source duration; report acquisition separately.

Record peak resident bytes using native tools and their units: Windows peak
working set, Linux `/usr/bin/time -v` maximum RSS in KiB multiplied by 1024,
macOS `/usr/bin/time -l` maximum resident bytes. Keep raw tool output/hash and
the exact command. Do not compare Windows working set and POSIX RSS as if they
were identical accounting methods. No Python or upstream CLI substitutes.

## Cases and frozen acceptance criteria

1. **Cold/warm/offline and silence:** run every `corpus-v1.json` clip for each
   tier/format. Preserve the existing per-clip WER <=0.15, CER <=0.10, boundary
   error <=1 second, cold <=300 seconds, warm <=120 seconds, process timeout
   360 seconds and peak <=4096 MiB. Speech must be substantive/nonempty;
   silence/noise must have zero words/cues and the established no-speech outcome.
   The derived RTF limit is the elapsed limit divided by each clip's duration.
   Never lower thresholds after inspecting candidate output.
2. **Formats and metadata:** inspect valid nonnegative, chronological SRT cues
   within the original media timeline, including offsets and gaps. Convert SRT
   with the companion from that exact package; compare normalized speech with
   TXT, then apply the same quality criteria to its speech body. Verify TXT's
   UTF-8 source name, creation version/model/settings and fixed-width media
   position. Existing creation metadata must survive resume/model changes.
   Deterministic serialization byte assertions belong to the injected tests,
   not a frozen model-generated transcript.
3. **Stop/resume:** stop during model preparation, decode, inference and output,
   retaining request/settlement times and emitted prefix/checkpoint hashes.
   The upstream initializer is synchronous with no abort callback; record that
   latency separately. After inference begins, record abort responsiveness,
   retry/resume to completion, and compare words/cues to the uninterrupted run.
   No committed cue may disappear or repeat, and progress cannot skip an
   uncommitted window. Keep failed attempts and bounded timeout observations.
4. **Batch/errors/overwrite:** use at least two valid clips plus corrupt
   AAC/WebM, a missing input and a protected output. Confirm first failure is
   nonzero, valid later files continue, explicit overwrite choices hold,
   verified completed outputs skip, and partial source/output identities remain
   validated. Changed media or edited output cannot authorize a resume seek.
5. **Multilingual:** before running either candidate, the human records and
   freezes two consented CC0 recordings in French and German, with immutable
   audio/reference hashes, language, duration and annotated first/last speech.
   Reference scripts: “Bonjour le monde voici une phrase de référence” and
   “Guten Tag dies ist ein deutscher Beispielsatz”. Freeze provenance and timing
   in the human corpus manifest before decoding. Both use WER <=0.15, CER <=0.10
   and <=1 second boundary error; no post-output adjustment. Run auto language
   and matching explicit/legacy tokens for both tiers. Japanese text is also
   covered by injected UTF-8/comparator fixtures; no Japanese speech result is
   claimed without a separately frozen human corpus.
6. **Short/tails/timeline:** follow the 1/139/200/201-sample, 100–120 ms,
   normal and >30-second multi-window procedure in `build-profiles.md` using
   hashed human fixtures. Preserve source bounds through resampling, offsets,
   rate/timestamp discontinuities and a short final tail. Do not require words
   from silent/subphoneme fragments; reject hallucinated substantive output.

Only the human uses the shipped executable, for example after terminal review:

```
local-ai-transcribe clip.wav --model /verified/ggml-tiny.bin --offline --format srt --yes
```

Use platform-native paths and the exact installed application, then repeat for
TXT and the verified turbo file. Do not launch an unsupported macOS path and
count the setup refusal as a passing ASR case. Retain the blocked matrix row.

## Evidence and decision

Write one completed-process JSON record using
`production-qualification-v1.schema.json`. It requires the exact reviewed
source/package/executable/companion, pinned model/tier, OS/device/hardware,
settings, fixture/reference/cache hashes, commands/stdout/stderr, exit, elapsed,
RTF, peak bytes, normalized words, WER/CER/bounds and output/header evidence.
Use `Measure-ReferenceQuality` from `tools/native/ReferenceQuality.psm1` with
the matching corpus clip, retaining all failures. For TXT retain the original
header/body and comparator input separately. A schema-valid record proves only
its shape, not genuine execution, correct measurements or quality acceptance.

Missing/blocked cases stay explicit matrix rows with their reason and owner;
never fabricate process metrics or hashes for an unexecuted case. Keep failed
records and original observation times beside successful ones. Human review
checks the actual referenced bytes, both tier matrices, original comparison,
stop/batch results and all limits before signing off the exact artifact/source.
CPU results establish no NPU/GPU/Metal placement or acceleration. This procedure
does not authorize publication, distribution signing or a public release.

## Human accelerator qualification matrix

This matrix is preparation for the human after terminal review, not permission
for assistants or CI to run models. All rows remain pending. The current
production artifact disables whisper.cpp GPU offload and supports CPU only;
its `--device list` describes that usable build capability, not installed host
hardware. OpenVINO enumeration describes plugin/driver visibility; successful
pipeline initialization identifies a requested target, not full graph placement.

| Hardware / profile | Current state | Evidence required before an acceleration/parity claim |
| --- | --- | --- |
| Windows x64, Intel NPU, legacy-windows | Retained reference path; real run pending | Exact reviewed ZIP/executable/DLL hashes, OpenVINO/GenAI/plugin versions, Intel CPU/NPU model and driver; successful explicit NPU initialization plus separately observed encoder and decoder placement. |
| Apple Silicon, Metal, production | Unavailable in this CPU build; pending an authorized accelerated artifact | Exact arm64 artifact and pinned backend/build flags, Metal device/OS/driver identity, usable device enumeration and actual graph placement; never label a CPU run Metal. Existing macOS application blockers remain. |
| Linux, available GPU, production | Unavailable in this CPU build; pending an authorized accelerated artifact | Exact artifact and backend/dependency hashes, GPU vendor/model/driver/runtime, build flags, usable device enumeration, actual encoder/decoder placement and any CPU fallback. Local supervised work stays preview only. |

For every future accelerator artifact, freeze its full source SHA, GUI-enabled
build profile, package/application/companion and all sidecar hashes before any
run. Use the exact GGML files/revision/bytes/hashes above for comparisons when
the format permits. OpenVINO IR is a separate export: freeze the immutable
repository revision and every file hash independently before running. The
original tiny CPU export is pinned in `corpus-v1.json`; that export is not the
NPU turbo default. The NPU export's immutable identity and placement-capable
measurement tool are not supplied by this migration and remain human inputs.
Do not silently substitute default models or treat different weights/precision
as a matched speed comparison.

Retain raw application stderr/session log and independent native backend
profiling/device traces with exact tool versions, commands and UTC times.
Record requested order, enumerated capabilities, each initialization failure,
CPU static-property retry, selected target and resolved model/cache identity.
Record encoder, decoder and transfer/CPU stages separately with the observation
method; mark unobservable placement unknown. Core/plugin defaults or a
`use_gpu` setting alone do not prove execution placement. Never initialize
real weights solely to probe capabilities in supervised validation.

On the same physical machine and matched weights/settings/corpus, measure
offline cold/warm initialization and complete transcription wall time, RTF,
peak memory, stop/resume and the frozen quality limits above; report acquisition
separately. Keep failures and requested-device refusal cases. Test explicit
device requests and requested-order fallback without concealing failures;
record any fallback model change separately. The desktop slow-NPU warning
uses measured in-flight source audio and active inference time only after its
20-second grace period and >=80% inference duty, below 0.4x. It is an observed
session pace warning, not a hardware benchmark or proof of NPU graph placement.
Do not derive it from simulated capability, build flags or unrelated machines.

Missing accelerator artifacts, placement traces or hardware stay blocked/pending
matrix entries. Model-free contracts prove selection/reporting and refusal
semantics only; human evidence establishes actual acceleration and quality.
