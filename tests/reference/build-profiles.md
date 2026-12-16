# Build profile boundary

The default is `TRANSCRIBE_PROFILE=local-preview` on every OS. The named
`local-preview` and `production` configure/build presets use separate trees
and explicitly select TRANSCRIBE_BUILD_GUI=ON.
`production` is explicit and CPU-only at this milestone. `legacy-windows`
preserves the previous OpenVINO runtime and package entrypoint, selected
explicitly by BuildAndPackage.ps1. OS conditions still select filesystem,
terminal, picker, TLS and DLL services.

Preview neither fetches nor links whisper.cpp, ggml or OpenVINO and does not
build native-model-fetch, including on Windows. The existing CliRuntimeFactory
and CliRuntime remain the injected execution seam. Production links whisper
statically and reports whisper_version when its interim factory is requested.
That common CLI/desktop factory verifies the selected GGML identity, reports
the name/path to diagnostics and the desktop observer, then refuses engine
creation before any model initialization. Shared real engine integration is L4.
Interim production help describes exact local/pinned-Hub model verification
and offline resolution while explicitly refusing inference; it advertises no
legacy formats or device defaults. Online misses may acquire only the exact
pinned file, with HTTPS and credential-safe redirects; offline never fetches.
Legacy Windows is preserved. Preview never links this production setup/transport.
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
Server, upstream examples/tests/downloader, CoreML/OpenVINO and accelerator
backends are disabled. GGML_NATIVE is OFF; no application-wide host ISA flag is
added.

The upstream repository advisory page listed no published maintainer advisories,
but that is not a clean vulnerability result. The
[GitHub advisory GHSA-wvfj-wp4h-3vf2](https://github.com/advisories/GHSA-wvfj-wp4h-3vf2)
and [Debian CVE-2026-150756 record](https://security-tracker.debian.org/tracker/CVE-2026-150756)
report an offset_t out-of-bounds read through v1.9.6 in whisper_encode_internal,
described through whisper-server; a patched version is unknown. The shared
library contains this function even though the server is disabled. This
milestone performs no model initialization or inference. Before integrating
inference, assess the API path and offset bounds and refresh upstream fixes.
Do not treat disabled server targets as proof the library is unaffected.
No inference/parity or release qualification is established.

## Automated coverage

The inherited exact Linux preview and legacy Windows GUI-enabled model-free
inventories and macOS baseline diagnostics remain required. Production adds
three GUI-enabled CPU lanes: Linux/macOS/Windows. CLI and converter help come
from each same desktop build. BUILD_TESTING is OFF in these production
lanes; they do not represent a full application-suite pass. Each runs
BuildProductionProfile.ps1 and tests/native/BuildProfile.cmake:

1. Inspect the graph for whisper/ggml-cpu and absence of legacy runtime,
   model-fetch/server/upstream CLI targets.
2. Launch staged application --help with production identity.
3. Launch staged srt2txt --help.
4. Inspect the staged file inventory for weights, Python and inference tools.

Linux and Windows production lanes additionally launch the staged executable
with synthetic missing, legacy IR and invalid-GGML files (seven total checks).
Each must report the actionable identity error before the pending engine
refusal and leave transcripts absent. The graph requires the production
factory's shared resolver link. Four synthetic factory CTest cases also
exercise successful resolution, CLI diagnostics and desktop observers before
the pending refusal. No valid real weights are supplied. On macOS, the known
executable-location blocker prevents non-help entrypoint setup until L6;
its four-check production lane establishes resolver compilation/graph only,
and records this unsupported launch coverage explicitly.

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

The Apple desktop enables Objective-C and Objective-C++ at the application
directory before adding SDL/ImKit, so dependency compile/archive rules are
available to all consumers. Native resume metadata retains decimal file-clock
ticks in the existing checkpoint format, including signed 128-bit libc++ ticks;
it does not narrow timestamps or change epochs/units. File fingerprints still
bind checkpoints to the canonical media and output paths. Synthetic tests
exercise signed limits, malformed/mismatched ticks and moved-media rejection.
