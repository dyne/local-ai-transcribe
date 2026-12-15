# v3.3.3 compatibility oracle, version 1

Source: `dyne/local-ai-transcribe` at
`75aec4ff47d1b99c8aff63d0b0a407c395ab05fa`. This records existing behavior
before changing engines. Source pointers below refer to that revision.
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
| Linux preview | No model downloader or inference SDK; never initialize weights or emit transcripts, even with environment/cache present. Reject model/language/device selection (device list reports preview); decode, preprocess, waveform, progress, destination probe still work. srt2txt writes converted output. | `python_audio_parity` (historical test name; native preview, no Python), `desktop_batch_notifications`, SDK contracts: PASS. |

The current Linux Release/Ninja/GUI-on baseline executed **136/136** tests,
0 failed and 0 skipped, on 2026-12-15T22:30:21Z. Exact command:
`ctest --test-dir ../build --no-tests=error --output-on-failure --output-junit ../evidence/l1-record-contracts/preview.xml`
after `cmake --build ../build --parallel 2 --verbose`. The build cache points
to this exact prepared source and pinned FFmpeg prefix; ccache enabled.
Raw logs/JUnit are task evidence, not committed runtime fixtures. These results
establish model-independent behavior only. CI must recapture against the
candidate diff; the original Windows transcription gate is still OPEN.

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

Windows real-window captures and Linux real-window captures remain OPEN. Retain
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
local `-GeneratedOnly` cannot fetch speech or run a model. CI may fetch speech.
No media or model binary is committed.

Freeze these values before output inspection: speech WER <=0.15 and CER
<=0.10, coarse first/last speech boundary error <=1s against the 0..11s
utterance. These accommodate punctuation/case and small-model ASR differences
while rejecting missing clauses. They do not prove word alignment: monotonic,
nonnegative cues within duration and exact timestamp serialization have
independent assertions. Silence and seeded noise allow zero words/cues;
the original CLI returns 2/No speech detected and creates no transcript.
English normalization is NFKC, invariant lowercase, non-letter/non-number runs
to one space; WER uses word edit distance/reference words; CER uses character
edit distance/reference characters after removing spaces. Empty reference
requires empty recognized text (never division by zero). Language tokens are
backend inputs, not words to compare.

Per-clip original-engine CPU envelopes: first run <=300s, subsequent process
with the same isolated compiled-cache directory <=120s, peak working set
<=4096 MiB; subprocess timeout 360s. Model acquisition is measured separately.
These are generous CI safety/regression bounds for 11s tiny-model material,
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

Use the existing pinned Windows MSVC/SDK/FFmpeg build orchestration for the
reference. Hosted `windows-2025` can establish CPU inference only after device
enumeration. Existing `native-preprocessing.yml` currently compiles with
BUILD_TESTING=OFF; it establishes no transcription or CTest result. A dedicated
CI-only reference lane must build the original source at the frozen SHA, fetch
the exact pinned model/corpus in an isolated cache, then run cold/warm offline
CPU transcription and retain results. Match model/settings across reference
and candidate runs. Never execute this lane locally. GPU/NPU reference requires
an explicitly available Windows runner/driver; absent hardware stays OPEN.
No unapproved paid runner or external credential is assumed.

Windows reference measurements, screenshot captures and the candidate CI run
are OPEN until retrievable artifacts identify the exact tested source/tree,
run/attempt/jobs and actual executed counts. Compile-only, zero/all-skipped,
model-cache-hit and library-only results cannot close those gates. CI access is
available; publishing/dispatching the unmerged candidate is root-supervised.
