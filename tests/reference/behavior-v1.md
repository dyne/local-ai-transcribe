# Local AI Transcribe v3.3.3 behavior and quality criteria, version 1

Source: `dyne/local-ai-transcribe` at
`75aec4ff47d1b99c8aff63d0b0a407c395ab05fa`. This guide records how the app behaved
before the engine change. All source references point to that revision.
`corpus-v1.json` freezes quality criteria before candidate transcription.
No media, weights, or frozen generated transcripts belong in Git.

## Public behavior matrix

| Surface | Required behavior | Runnable oracle / baseline result |
| --- | --- | --- |
| Entrypoint | No arguments launch SDL3 desktop; arguments select CLI. `srt2txt` remains a separate standard-library-only program. | `native/main.cpp`, `native/srt2txt_main.cpp`; desktop rendering/picker checks require a real window. |
| CLI options | `-h/--help`, `-R/--recursive`, `-y/--yes`, `--format {srt,txt}`, `--device`, `--model`, `--offline`, `--language`, `--chunk-seconds`, `--silence-detect`, `--no-silence-detect`, `--vad-mode`, `--vad-min-speech-frames`, `--vad-min-speech-ratio`, `--vad-min-utterance-ms`, `--vad-hangover-ms`, `--output-dir`, `--profile`, `--profile-output`, `--verbose`. Legacy `--timestamps` is accepted but not advertised. | `cli_help`, `cli_parse`, `cli_option_values`: PASS. |
| Parsing | Support `--key=value`, unique long-option prefixes, combined short flags and `--` for literal filenames. Missing/unknown/ambiguous options fail before runtime creation. Chunk is finite, >0 and <=30 seconds. Format is case sensitive. Conflicting silence switches fail. | `cli_parse`, `cli_option_values`: PASS. |
| Streams | Help goes to stdout; transcription leaves stdout empty. Diagnostics, devices, model paths, prompt and progress go to stderr. Stdin is only overwrite answers, never streamed media. Redirected stderr has no terminal progress controls. | `cli_help`, `cli_batch`, `cli_overwrite`, `cli_external_signals_and_tty`: PASS. |
| Exit codes | 0 success/intentional skip; 1 empty device list; 2 arguments, file/discovery/decode/output errors or no speech; 3 model resolution/setup; 4 pipeline creation; 5 inference; 6 preprocessing; 130 SIGINT, 143 SIGTERM. Continue remaining files after file errors, preserving the first nonzero batch status. | `native/cli.cpp`, `native/native_job.cpp`; `cli_parse`, `cli_batch`, `cli_lifecycle`, `device_list_empty`: PASS with injected runtimes, not inference. |
| Defaults | SRT; 30s max window; silence detection plus denoising on; VAD defaults from pinned SSG; no forced language unless requested; task always transcribe, segment timestamps always requested. Device order NPU,GPU,CPU. NPU default `OpenVINO/whisper-large-v3-turbo-int8-ov`, GPU/CPU default `OpenVINO/whisper-tiny-fp16-ov`. | `native/cli.hpp`, `native/preprocess.hpp`, `native/runtime_policy.hpp`, `native/models.cpp`, `native/native_job.cpp`; `device_default_*`, `preprocess_contracts`: PASS. |
| Runtime/cache | Print selected device and resolved path. One runtime per batch; preprocessing resets per file. Explicit model never falls back to another model. Offline never downloads; shared HF cache precedes private downloads. Support local exports, org/repo IDs and HF_TOKEN without logging secrets. Device list touches no models/cache. | `models_*`, `hub_*`, `device_*`, `cli_batch`: PASS with injected metadata/files and loopback HTTP. |
| Discovery/paths | Explicit files preserve argument order; recursive mode requires directories, discovers case-insensitive extensions from `media_extensions`, skips symlinks, casefold-sorts each directory, visits each canonical directory once and deduplicates overlapping roots. UTF-8 filenames survive discovery/output/logging. | `cli_recursive`, `cli_unicode_casefold`, `cli_batch`, `models_unicode_paths`, `srt2txt_unicode_paths`: PASS. |
| Destination/overwrite | Outputs beside input, same basename; output-dir overrides directory. Protect source/output aliases, do early input/destination probes before runtime creation. Replace empty outputs. Explicit nonempty output prompts `Overwrite? (Y/n)`; Enter/y/yes approves, n/no/EOF skips, invalid answers reprompt. `--yes` approves explicit overwrite; recursive/desktop still skip completed output. | `cli_overwrite`, `cli_lifecycle`, `cli_profile_alias`, `desktop_batch_notifications`: PASS. |
| File contracts | UTF-8 SRT, LF, sequential cue numbers and `HH:MM:SS,mmm`; TXT header records source/settings/model/version and fixed-width media position, then one speech segment per line. Exact formatting uses injected chronological cues, not model text. Same-directory atomic replacement; ordinary failure preserves old file, intentional stop preserves emitted prefix/checkpoint. | `transcript_incremental_writer`, `cli_batch`, `cli_lifecycle`: PASS with exact fixture bytes. |
| Resume | Desktop/recursive mode resumes verified partial output and skips completed checkpoints. Explicit overwrite choices take precedence; CLI can resume a matching partial checkpoint when not forced. Validate source/output identity, chronological SRT or matching companion TXT; otherwise replay/verify legacy TXT lines. Bound parser inputs; skip only decoded PCM before resume. | `desktop_batch_notifications`: PASS with injected cues and native preview PCM. |
| Decode/timeline | First audio stream only, bounded windows <=30s plus <=1s lookahead; preserve samples once across discontinuities, decode/preprocess before 16kHz mono float resampling. Preserve media offsets/silent gaps; pad nonempty short inference input to minimum FFT size without extending cue bounds. | `media_normalization`, `media_clock_contracts`, `preprocess_contracts`: PASS. |
| srt2txt | UTF-8 streaming conversion; file/stdin/stdout supported; directory input recursive, skips nonempty outputs/replaces empty. Strip supported styling/entities; reject malformed UTF-8/timing and protect existing output on later errors. | 22 `srt2txt_*` cases: PASS. |
| Linux preview | No model downloader or inference SDK; never initialize weights or emit transcripts, even with environment/cache present. Reject model/language/device selection (device list reports preview); decode, preprocess, waveform, progress, destination probe still work. srt2txt writes converted output. | `desktop_batch_notifications`, SDK contracts and model-free built-entrypoint checks. `python_audio_parity` instead covers the pinned SSG native preprocessing fixtures; no Python or model executes. |

The current Linux Release/Ninja/GUI-on baseline executed **136/136** tests,
0 failed and 0 skipped, on 2026-12-15T22:30:21Z. Exact command:
`ctest --test-dir ../build --no-tests=error --output-on-failure --output-junit ../evidence/l1-record-contracts/preview.xml`
after `cmake --build ../build --parallel 2 --verbose`. The build cache points
to this exact prepared source and pinned FFmpeg prefix; ccache enabled.
Raw logs/JUnit are task evidence, not committed runtime fixtures. These results
establish model-independent behavior only. Supervised local and CI validation
uses injected outputs and synthetic fixtures, never real model acquisition,
initialization or transcription. Actual Windows reference/candidate quality,
timing and memory measurements are pending human validation after terminal
review. Those pending results are not supervised test passes.

## Desktop settings and screenshot oracle

The GUI shares `run_batch` through `native/desktop/job.cpp`. Windows Choose
media opens the native audio/video picker, including Use folder; Linux offers
Media file/Folder. Cancel keeps the selection. Controls disable during a run;
Stop requests cancellation and settles the worker. The output link opens the
associated application. Keep waveform/source metadata, completed/active audio,
elapsed time, batch saved/skipped/error counts, speed including setup, and
the selected device/full model. The footer prioritizes errors, then warnings,
then routine activity through completion. Read logs opens the session log;
the copyable RAM log resets on Start and is bounded to 512 x 4096-byte entries.
Download progress and compile/load status are distinct.

`native/desktop/app.cpp` stores `srt|txt`, chunk seconds (1..30), and the
silence-detection Boolean under SDL's `local-ai/transcribe/format` preferences
directory. Invalid settings use defaults; selection/device/model are not stored.

No baseline screenshots are present in v3.3.3. The following captures are
required reference artifacts, not claimed executed by headless unit tests:

| Capture | View/action | Acceptance |
| --- | --- | --- |
| idle/settings | Fresh launch, source picker, Audio settings, format persistence after restart | Correct native dialog, labels, 1..30 slider, default SRT/30/on; no clearance clipping. |
| active/stopped | Unicode source, waveform, Start then Stop, Read logs | Responsive window, correct source/time/model/status; stopped prefix retained on Windows, preview emits no output on Linux. |
| complete/error | Completed file and mixed valid/invalid folder | Counts and clickable output/log; error remains above warnings/activity. |
| sizes | Each preceding view at minimum 460x510 logical size, 100% and 200% display scales | Buttons fit rendered labels and padding; status/source remain readable; header/icon geometry matches. |

Windows and Linux real-window captures remain pending human validation. Retain
OS/scale/window-size/source SHA and image hashes with each artifact. A virtual
framebuffer capture cannot prove Windows native picker behavior.

## Corpus and quality criteria

`corpus-v1.json` pins separately the source revision, asset revision, model
revision, file length/hash, language/reference and per-clip thresholds. The two
public-domain JFK excerpts exercise speech PCM and compressed media; they are
not a multilingual qualification corpus. The JFK Library identifies the 1961
White House Signal Agency source as public domain. The generated three-second
PCM silence and seeded noise fixtures contain no third-party content and are
dedicated to CC0-1.0. `PrepareReferenceCorpus.ps1` verifies every fixture hash;
supervised local/CI `-GeneratedOnly` cannot fetch speech or run a model. Fetched
speech and real-model qualification belong to the human after terminal review.
No media or model binary is committed.

Freeze these values before output inspection: speech WER <=0.15 and CER
<=0.10, coarse first/last speech boundary error <=1s against the 0..11s
utterance. These accommodate punctuation/case and small-model ASR differences
while rejecting missing clauses. They do not prove word alignment: monotonic,
nonnegative cues within duration and exact timestamp serialization have
independent assertions. Silence and seeded noise have zero-word/zero-cue
acceptance criteria; these are not established outcomes for either fixture.
When the original CLI genuinely detects no speech, its contract is exit 2,
`No speech detected`, and no transcript. Fixture qualification remains pending
post-review human validation; the manifest thresholds and capture criterion
are unchanged.

Historical observation: the superseded reference workflow for now-closed
[draft PR #17](https://github.com/dyne/local-ai-transcribe/pull/17) reached real
inference after the stop request. In
[run 49666934909, job 152980408754](https://github.com/dyne/local-ai-transcribe/actions/runs/49666934909/job/152980408754),
the log at 2026-12-15T22:53:50Z recorded
`Reference exit mismatch: noise-pcm-cold, got 0, expected 2`; the job concluded
failure at 22:53:56Z. This establishes an exit-code mismatch, not which words
or cues were emitted. The run belongs to the old candidate and removed
workflow; it is historical failure evidence, not a current qualification pass.

English normalization is NFKC, invariant lowercase, non-letter/non-number runs
to one space; WER uses word edit distance/reference words; CER uses character
edit distance/reference characters after removing spaces. Empty reference
requires empty recognized text (never division by zero). Language tokens are
backend inputs, not words to compare.

Per-clip original-engine CPU envelopes: first run <=300s, subsequent process
with the same isolated compiled-cache directory <=120s, peak working set
<=4096 MiB; subprocess timeout 360s. Model acquisition is measured separately.
These are generous human qualification bounds for 11s tiny-model material,
not a cross-backend speed promise. Record actual cold/warm duration, peak
memory, selected device, cache tree before/after, model/file hashes, normalized
words, SRT cues, WER/CER/boundary error, command/exit, OS/CPU/toolchain/SDK and
timestamps. A warm run does not by itself prove a compiled-cache hit; an empty
initial cache does not flush the OS file cache. Compare backend performance
only within matched hardware/profile/settings, separately from quality/files.
Threshold changes require a version/rationale change, never adjustment to
make an observed candidate pass.

## Backend-specific inputs and remaining reference gates

| Old input/behavior | Migration decision / compatibility boundary |
| --- | --- |
| OpenVINO XML/BIN export directory; OpenVINO org/repo IDs | Not GGML/GGUF weights. Preserve explicit-input failure, never reinterpret/fall back silently; document unsupported exports separately. |
| NPU/GPU/CPU and qualified OpenVINO device IDs | Backend-specific. Keep preference/selection contract; expose only actual supported devices in the new engine. No hosted CPU result establishes GPU/NPU execution. |
| `<\|en\|>` language token | Old OpenVINO spelling; adapt explicitly to engine language codes while preserving transcribe-only semantics. |
| OpenVINO static/dynamic retry, FFT reflect padding, compiled caches | Backend mechanics, not portable quality contracts. Keep source audio/timeline and explicit failure semantics; report model-cache and compiled-cache hits separately. |
| HF OpenVINO snapshots/defaults and HF_TOKEN | Cache identity and offline/no-fallback are public; model artifact format/default identity changes need explicit documented policy. |

The former compile-only Windows PR check is replaced by the Windows/Linux
GUI-enabled gates in `model-free.yml`, using BUILD_TESTING=ON and an exact
executed inventory. See `ci-baseline.md` for platform differences, diagnostic
limits and evidence. Package-only release builds remain separate. Automated runtime contracts use
injected cues, loopback metadata/files and synthetic PCM. No workflow invokes
the real-model tools; they reject CI and supervised sessions even with an
explicit human switch. `ReferenceFixtures.ps1` checks those rejection paths
using nonexistent executable/input paths, verifies no evidence/work directories
were created, checks every workflow for qualification entrypoints, and generates
only deterministic synthetic WAV files. `ReferenceQuality.ps1` measures
synthetic SRT text and tests wrong/missing words, timing and hallucinations.

## Human qualification after terminal review

The current three-OS/two-tier candidate checklist and required evidence schema
are in `production-qualification-v1.md`. The original-engine capture below
remains the frozen Windows reference procedure.

Owner: the human. Status: **pending human validation**, with no actual
transcription, quality or performance result claimed. Assistants must not run,
schedule or dispatch these procedures locally or in CI. A manual workflow
trigger is not an allowed substitute for the human's independent Windows shell.
The human keeps these measurements separate from automated test evidence and
holds inference/parity claims until qualification passes.

1. After terminal review, retain the accepted full SHA and exact production
   artifact SHA256 hashes. Use a clean oracle checkout at that SHA. Preserve a
   separate clean original-engine checkout at
   `75aec4ff47d1b99c8aff63d0b0a407c395ab05fa`. Use Windows x64, MSVC and the
   pinned native SDK/FFmpeg versions; no Python. Record OS, CPU/device/driver,
   toolchain and dependency versions. The original OpenVINO model repository,
   immutable snapshot, corpus identities and original settings are frozen in
   `corpus-v1.json`. Do not loosen thresholds after viewing either output.
2. In an independent developer shell, build the original with its
   `BuildAndPackage.ps1 -BuildOnly -Revision <original-sha> -Work <outside-source>`.
   This step does not run inference. Open a fresh independent PowerShell 7 shell
   afterward, because the build script restricts its process PATH. Record the
   executable hash and build provenance. Resolve runtime DLL directories from
   that build's SDK and FFmpeg prefix; retain full paths in the human record.
3. Only the human runs the following **after** terminal review. The script
   verifies clean original/oracle SHA identities, fetches hash-checked fixtures
   and the pinned original model, enumerates CPU, then runs eight cold/warm
   offline clip checks. Evidence must be a new directory outside either source.

   ```powershell
   # Human-owned command; never an assistant or CI test command.
   $reviewed = '<full terminal-reviewed SHA>'
   $work = 'C:/qualification/original-build'
   $runtime = @(Get-ChildItem "$work/sdk", "$work/ffmpeg/install" -Recurse -Filter '*.dll' | ForEach-Object DirectoryName | Select-Object -Unique)
   ./tools/native/CaptureReference.ps1 -Executable "$work/build/local-ai-transcribe.exe" -BaselineSource C:/qualification/original-source -Evidence C:/qualification/original-results -RuntimeDirectories $runtime -OracleRevision $reviewed -HumanQualification
   ```

4. Qualify the exact reviewed candidate artifact on the same corpus and physical
   machine. Record the candidate engine/model format, immutable model revision
   and all blob hashes separately: OpenVINO exports cannot be passed to
   whisper.cpp. Candidate tiny/turbo identities are frozen in
   `production-qualification-v1.md`; their real-model results remain pending,
   never inferred from the original snapshot.
   Match model size/quantization, language `en`, transcribe-only task, timestamps,
   30s chunks, silence detection and SRT output. Use a fresh isolated application
   cache for each clip's first process, then the same cache for its second;
   run offline after separately recorded acquisition. Record commands, exits,
   UTF-8 output/hash, normalized words, WER/CER, chronological cue/timing error,
   cold/warm seconds, peak working set and cache before/after. Evaluate each SRT
   with `Measure-ReferenceQuality` from `ReferenceQuality.psm1` and its matching
   manifest clip; keep formatting assertions independent of ASR text.
5. Record every clip/device outcome and failures, not just averages. Attach
   original observation times, exact artifact/source/model/settings identities,
   schema-versioned `reference.json`, per-process JSON/stdout/stderr, SRT hashes,
   cache observations and screenshots to the human qualification record. Mark
   missing devices, measurements and candidate model identity pending. CPU
   evidence cannot prove GPU/NPU execution. Physical GPU/NPU need their matching
   Windows hardware/drivers; human-only `SmokeNpu.ps1 -HumanQualification` can
   retain NPU evidence. No paid runner or external credentials are assumed.

No human real-model result exists yet. Synthetic comparator success, a build,
a model-cache hit or a library-only result does not establish actual inference
or cross-backend parity. Supervised review can finish with the human validation
handoff pending, as directed; pending outcomes remain explicit afterward.
