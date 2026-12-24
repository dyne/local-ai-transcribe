# Model-free CI baseline

`model-free.yml` runs for pull requests, manual dispatch, and reusable calls.
On `main`, `build-and-release.yaml` calls it only when version resolution
selects a release candidate. An unversioned PR or manual model-free run
calls the reusable Windows workflow and requires Linux GUI-enabled
suites plus macOS dependency diagnostics. The same application
artifact supplies desktop and CLI entrypoints, with its companion srt2txt.
The final **Model-free required** status rejects failed, skipped or cancelled
required jobs.
Pull requests that change code or packaging inputs require GUI-enabled production builds for Ubuntu, Windows,
Intel macOS, and static Linux musl. The installed checks cover Windows,
Intel macOS, and Linux musl. Manual and release qualification also run
the native Arm64 build on `macos-26` and clean installation on `xcode-27`.
Those runs require the exact source, CTest, native GUI, archive, and
installed matrix for all four targets before `Model-free required` succeeds.
PRs limited to `GUIDE.md`, `HARDWARE-TESTING.md`, or Markdown under
`tests/reference/` run a diff check for whitespace errors. The required
status still runs. Changes to `README.md`, `BUILDING.md`, notices,
licenses, workflows, or release inputs use the full PR checks. Manual and
versioned release runs always use their normal matrix.

The model-free scope and pending runtime/security qualifications
are recorded in [build-profiles.md](build-profiles.md).

Require **Model-free required** in branch protection to enforce these
checks on merges. The workflow leaves repository settings unchanged.
A compile-only or package-only run cannot qualify a release.

Versioned runs omit Windows legacy, Linux preview, standard
Ubuntu production and macOS diagnostics. They also omit the synthetic
installation and release fixtures. All four shipping targets still require
their full production suites, native captures, clean installation checks
and a single matrix for the exact source, run and attempt.

All build and test jobs are read-only. Only the final release job on `main`
has `contents: write` and `actions: read`. Checkout does not retain Git
credentials. Each matrix job uses its own runner-temp build/cache/fixture and
evidence directories; no shared workflow cache can import another candidate's
test results. Only pinned source/SDK dependencies are acquired. No workflow
fetches model weights or calls human qualification tools.
The historical L6 installed-artifact workflow is dispatch-only. Its frozen
artifact successes never establish release eligibility for another source.
See [current-source release gates](release-gates.md).

## Exact inventory

`tests/native/ctest-inventory.json` lists every existing test identity. Changes
to that file require an explicit coverage decision. The baseline is application
v3.3.3, SHA `75aec4ff47d1b99c8aff63d0b0a407c395ab05fa`.

| Target/profile | CTest identities required | Built entrypoint checks | Coverage |
| --- | ---: | ---: | --- |
| Linux x64 local-preview, GUI ON | 202 | 4 | Full preview inventory; actual CLI help/preview and converter. |
| Windows x64/MSVC legacy-windows, GUI ON | 198 | 3 | Full legacy model-free inventory; actual CLI help and converter. |
| Linux x64 production, GUI ON | 201 | 3 | Full production model-free inventory; preview-only cached-model guard does not register. |
| Windows x64/MSVC production, GUI ON | 198 | 3 | Full production model-free inventory; no real-model transcription. |
| macOS Intel/Arm production, GUI ON | 200 | 3 | Full exact injected/model-free inventory, native services, production package/entrypoint checks; no inference/parity claim. |
| macOS baseline diagnostic lane | 0 application-suite tests | Diagnostic probe only | Requires the native executable-location service; separate from full production CTest execution. |

The common set has 195 identities: ten injected cancellation/recovery, five injected whisper adapter, 22 srt2txt, 34 legacy model-resolution, 20 GGML identity, 5 shared model-free production setup, 19 GGML lifecycle, 28 legacy synthetic
loopback Hub, 32 injected device-policy, 11 CLI contracts, plus nine decoder,
preprocessing, transcript, process-observation and dependency checks. POSIX adds
two model-cache symlink tests; Linux adds the real signal/TTY process test and
`preview_cached_models_inert`. The latter runs only the local-preview profile;
production lanes have BUILD_TESTING ON and also perform their separate model-free
profile checks. Current suites always include `desktop_pcm_waveform`,
`desktop_batch_notifications` and `desktop_application_journeys`. The latter
requires four rendered injected application journeys and a 24-state capture
matrix; the gate additionally executes native-window journeys separately from
CTest's dummy renderer. See [desktop evidence boundaries](desktop-journeys-v1.md).
Historical L1 Linux GUI ON/OFF counts were
136/134; earlier L2 CLI-only Linux135/Windows131 results describe those prior
candidates. From the GUI-only scope revision forward, no separate CLI-only
build/test lane is required or offered. The low-level CMake option is retained
for compatibility. Windows
does not register the POSIX model-link tests or Linux-only TTY test; those are
explicit platform inventory differences, not skipped passes. The existing
`srt2txt_symlinks` and symlink subcases must actually execute: unavailable link
privileges produce a failing gate, not a silent coverage waiver.

The Linux cached-model guard reuses `deny-network-run` to enforce seccomp
outbound denial and audits the initial exec task with ptrace (Linux kernel 5.3+).
Its positive control proves that the denial and request/cache-open counters
execute. It launches the actual preview artifact against synthetic media and
an isolated child HOME and fake HF/XDG caches, plus fallback cases with no
explicit cache hints; checks rejected setup flags, inert device listing,
preflight errors, unchanged outputs and probe/checkpoint cleanup; and exercises
native stop/restart with deterministic window callbacks. Unavailable tracing
or filtering fails the guard rather than skipping coverage. The counters cover
the initial exec task, not spawned threads/processes; seccomp outbound denial
remains inherited by all descendants. The separate 28
synthetic loopback Hub tests retain their existing loopback/redirect policy.

`python_audio_parity` is the pinned SSG dependency's **native** `audio_parity`
executable over its bundled PCM input/output fixtures. Its historical name
does not mean Python executes, and it does not test the application's preview.
The source archive pin covers the fixture manifest and data. A missing fixture
fails this test; no media or reference regeneration is needed. Application
preview coverage comes from `desktop_batch_notifications` and the Linux built
entrypoint check. Model-resolution/Hub files contain synthetic data, not weights.

## Gate and evidence

`InvokeModelFreeTests.ps1` verifies BUILD_TESTING=ON, GUI setting, source root and
source revision and profile from the CMake cache. Schema version 2 separates
registered and applicable/executed inventories. It compares
`ctest --show-only=json-v1` with every exact registered identity before executing
the full applicable suite:

```text
ctest --test-dir <build> --no-tests=error --output-on-failure --output-junit <evidence>/ctest.xml
```

The gate compares JUnit names/counts with the same inventory, rejects duplicates,
missing/extra identities, nonzero CTest exit, failures, disabled/not-run/skipped
tests, and explicit SKIP subcase markers. It then executes the built app's help,
converter help and an exact UTF-8 conversion fixture. Linux local-preview also decodes and
preprocesses generated silence through the actual preview CLI and asserts that
it leaves transcripts absent. Production entrypoint checks never receive
transcribable media or valid weights. Windows receives no media/model argument.
These are model-free application checks, not inference or desktop rendering.

Linux consumers propagate the application's transitive FFmpeg RPATH policy,
so libavcodec resolves libswresample from the pinned SDK rather than a host
library or a missing default path. The gate records `ldd` output and requires
the pinned libswresample path. Windows standalone entrypoints reuse CTest's
validated SDK/TBB/FFmpeg DLL search paths (FFmpeg only in production). macOS
reuses the imported FFmpeg DYLD search directory for CTest and same-build
entrypoints. Help's native exit code is retained
even when the loader produces no stdout/stderr. Resume checks retain the exact
LF assertion and independently verify that an imported CRLF prefix survives
continuation byte-for-byte; Windows text-mode fixture translation is not used
as an LF reference.

The POSIX signal test keeps its original external-SIGINT prompt/active checks,
exit130, original-output/profile assertions and five-second settlement limits.
It also injects SIGINT during prompt flush to exercise cancellation before an
input read starts. The CLI polls standard input and rechecks cancellation rather
than entering a blocking line read after a signal was already handled. This is
not a longer test timeout or a prompt deadline. Future settlement failures retain
the phase, bounded PTY tail and available kernel wait state in CTest diagnostics.
Redirected-input checks cover multiple answers, an unterminated affirmative at
EOF, empty EOF, and a hard read error after a partial affirmative. Only actual
EOF can complete a partial answer; an I/O failure cannot authorize overwrite.
The EIO injector is linked only into Linux test drivers, not the application.

Each profile retains summary.json, full inventory, expected identities, JUnit,
CTest stdout/stderr, LastTest/LastTestsFailed logs, CMake cache/compiler metadata,
dependency identities, and entrypoint outputs. The workflow retains configure
diagnostics and pinned FFmpeg build options too. Build/setup failures remain job
failures even when no JUnit exists; no zero-execution pass is inferred. Artifact
names contain platform/GUI, checkout SHA and attempt; GitHub run/job identity
and original result times must accompany any acceptance report.

Additional model-free checks run before each Windows/Linux build:

- `ReferenceQuality.ps1`: synthetic SRT quality/timing/comparator regressions.
- `ReferenceFixtures.ps1`: deterministic silence/noise hashes, integrity errors,
  human-tool refusal before side effects, and workflow entrypoint inspection.
- `CTestGate.ps1`: exact/zero/missing/duplicate inventories, exits, failures,
  skips/subcase skips and contradictory counts. Its real negative CMake project
  runs a deliberately missing fixture and verifies that the failed CTest/JUnit
  cannot pass the gate even if a caller reports exit zero. That one intentional
  failure is regression evidence for the gate, not a production-suite pass.

## macOS diagnostics and qualification limits

`MacBaselineDiagnostics.ps1` records OS/architecture and native build tools, then compiles and executes the dyld executable-location probe. The production lanes require all 200 registered model-free tests on native Arm64 and Intel runners, with no exclusions. The libproc observer must detect/reject a real child and observe modules/resident memory on long probes. No real weights are initialized.

The same standard production jobs create Windows/macOS archives and retain package hashes, source/compiler/architecture metadata, native rendered journeys and extracted CLI/companion checks. See [desktop package contracts](desktop-packages.md). Native dialog acceptance, external file associations and real-model qualification remain distinct human checks.

The Arm64 package job uses `macos-26` and the clean installation uses `xcode-27`. Intel packaging and the independent diagnostic use `macos-26-intel`. In historical run 49855189347, Arm package job 153624884274 was canceled at 2026-12-16T17:23:38Z without a runner or steps, while the separate Arm diagnostic had acquired a runner. The diagnostic moved to Intel while full native package tests remained on both architectures. Earlier `macos-latest` jobs 153603716676 and 153603717216 in run 49849266543 were also queue-only cancellations. These observations establish no package source/test failure. GitHub lists both as [standard hosted runners](https://docs.github.com/en/actions/reference/runners/github-hosted-runners#standard-github-hosted-runners-for-public-repositories). No larger/paid runner is selected; native scheduling and execution remain required evidence. In run 49867867099, macos-15 job 153669832915 canceled at 2026-12-16T18:23:10Z, and retry 153684644621 again canceled at 18:42:48Z; both had runner_id 0 and no steps. The `macos-26` route also failed to acquire a runner in PR #24. The Arm build uses the image-default Xcode 26 and retains the native cancellation preflight. The 15.0 deployment target is build metadata; this route establishes no macOS 15 runtime execution.

Hosted CPU compilation and synthetic checks establish no real ASR quality,
performance, GPU/NPU execution, physical acceleration or real-window behavior.
All real-model results remain pending human qualification after terminal review;
the candidate checklist/evidence schema is in `production-qualification-v1.md`,
with unchanged original thresholds in `behavior-v1.md`/`corpus-v1.json`.
