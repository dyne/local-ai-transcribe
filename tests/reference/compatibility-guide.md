# Desktop compatibility and reversible rollout

Production uses one in-process whisper.cpp CPU engine behind the existing SDL3
desktop, CLI and native `srt2txt`. All four candidate builds enable the GUI;
passing arguments selects the CLI in that same application. No Python,
interpreter, model conversion tool or upstream example executable is required.
Real-model equivalence to the previous Windows release is pending human
qualification after terminal review. Automatic release checks cover packaging
and model-free behavior.

| Candidate | Application and companion | Runtime contract and observed limits |
| --- | --- | --- |
| Windows MSVC x64 | `local-ai-transcribe-windows-x64.zip`; `local-ai-transcribe.exe`, `srt2txt.exe` | Owned codec/MSVC libraries included; CPU needs no Intel GPU/NPU driver. Hosted Windows 2025 execution does not establish every Windows 10/11 installation. Unsigned; signing/SmartScreen acceptance pending. |
| macOS Arm64 | `local-ai-transcribe-macos-arm64.zip` | Native hosted Arm runner; Arm deployment target 15.0, runtime checks on the actual hosted macOS 26 image. Minimum-OS acceptance remains untested. |
| macOS Intel x86-64 | `local-ai-transcribe-macos-x86_64.zip` | Native hosted Intel runner; actual toolchain/minimum-OS load commands retained. No Rosetta or universal-binary substitution. |
| Linux x86-64 musl | `local-ai-transcribe-linux-x86_64-musl.tar.gz`; `local-ai-transcribe`, `srt2txt` | Approved pinned `dyne/musl-action` static-x11 toolchain; every ELF has no interpreter/shared dependency. Software X11 renderer; XWayland supplies Wayland display access. Host X11 socket, CA store and external dialog provider remain prerequisites. |

On macOS both executables are in
`Local AI Transcribe.app/Contents/MacOS`; fonts/notices and owned frameworks are
inside the bundle. Open the app normally or invoke its executable by that path
with CLI arguments. Dylib paths are bundle-relative; signatures are ad hoc.
Developer ID/notarization, quarantine/Gatekeeper and native dialog/file-association
acceptance are pending. The SDL window/header mark is present; there is no
separate Finder/Dock icon asset in this bundle.

The Linux **local-preview** source build remains model-free and cannot become a
transcriber through cached weights or environment variables. Production Linux
distribution builds are isolated CI work only; there is no separate CLI-only,
GPU, extended, Arm Linux or other desktop release in this matrix. See
[the static Linux contract](linux-musl-release.md) for bundled X11 locale data,
CA/display/dialog prerequisites and the exact action/toolchain identities.

## Behavior and model migration

Retain local file/folder discovery, recursive case-insensitive extensions,
stable batch order, early audio/destination validation, one model per batch,
bounded 30-second source windows, SSG/speech detection, SRT/TXT, overwrite
confirmation, adjacent outputs and verified resume. The desktop retains its
waveform, progress, format/audio settings, errors, bounded copyable log and Stop.
The native companion keeps streaming UTF-8 conversion. Model-free tests cover
deterministic behavior with injected cues; those checks establish no recognized
speech quality, speed, memory or accelerator parity.

Production accepts pinned multilingual GGML tiny or large-v3-turbo F16, with
turbo the shipping default. A local file or immutable supported Hub selector is
explicit. Existing OpenVINO IR paths/repository IDs are incompatible: retain
them intact, choose the documented GGML tier, and acquire it separately only
during the human qualification. The desktop asks before downloading Turbo
when it finds only an older default OpenVINO export. It can reuse a verified
Tiny model on request, or automatically when offline and Turbo is missing.
Explicit selections never change tiers. The app does not convert IR files.
The old tiny CPU and NPU int8 turbo exports are distinct reference models; a
different size/precision or machine is not a matched speed comparison.

The production artifact exposes CPU only. NPU/GPU/Metal requests do not create
an accelerated capability. Legacy Windows retains its OpenVINO requested-order
behavior as a separate reference. Hardware drivers, backend availability and
graph placement are separate facts; enumeration or selected target is no proof
of acceleration. Existing accelerator qualification remains pending in
[the human matrix](production-qualification-v1.md#human-accelerator-qualification-matrix).

Weight cache precedence remains `HF_HUB_CACHE`, `HUGGINGFACE_HUB_CACHE`,
`HF_HOME/hub`, then the user `.cache/huggingface/hub`. Keep weight snapshots,
accelerator sidecars and compiled state separate. Leave the legacy Windows
`%LOCALAPPDATA%/local-ai-transcribe/cache/openvino/<device>` cache intact.
`--offline` forbids acquisition; a verified weight-cache hit does not prove a
compiled cache hit. Desktop preferences remain SDL's `local-ai/transcribe/format`
under Roaming AppData, macOS Application Support or Linux XDG data home.

Whisper outputs, chunk boundaries, languages and memory/performance can differ.
Model initialization is synchronous upstream; Stop is checked around that call,
while inference has abort callbacks. Resume retains a verified prior prefix and
original TXT creation metadata even when engine/model changes; only remaining
audio uses the new model. A resumed mixed-model file cannot establish full-file
model parity. Keep source/output/checkpoint copies before changing versions.
The recorded upstream offset advisory remains unresolved in the pinned source;
caller bounds and zero offsets are no upstream fix.

## Human handoff and rollout

After terminal whole-branch review, freeze the exact source SHA and immutable
four-artifact matrix, application/companion hashes, model revisions/hashes,
corpus/reference hashes, toolchains and original observation times. Use the
shipped application and both tiers on each native architecture. Follow
[the versioned qualification procedure](production-qualification-v1.md) for:

1. Acquisition and verified cold/warm/offline reuse with cache inventories.
2. SRT/TXT quality, silence/noise, timestamps/offsets/tails and multilingual
   French/German fixtures frozen before running; numeric WER/CER/boundary limits.
3. Peak memory, RTF and wall time on recorded hardware; matched original tiny
   CPU comparisons and separately assessed shipping turbo.
4. Stop during setup/decode/inference/output, settlement latency, transactional
   resume, batch continuation, overwrite and protected/corrupt input behavior.
5. Real OS dialogs, associated applications, display scales, minimum OSes and
   signing/quarantine acceptance; CPU results establish no NPU/GPU/Metal result.

No assistant or CI acquires, initializes or runs weights. Human records remain
pending until performed, reviewed and bound to the exact candidate. A valid
JSON record or a synthetic positive dry run proves neither execution nor human
authority. [Release gates](release-gates.md) publish the checked packages
automatically, independently of these real-model measurements.

Roll out Windows side by side with the known prior Windows v3.3.3 release
(source `75aec4ff47d1b99c8aff63d0b0a407c395ab05fa`) until parity is proven.
Retain its original archive/checksum, install directory, IR cache and shortcut.
Use separate output locations or copies of transcripts/checkpoints for trials.
Revert the launcher/PATH/shortcut to that retained installation if qualification
fails; preserve candidate evidence and new GGML cache for investigation. Never
overwrite a release/tag, rewrite model caches, or assume an older executable
can safely undo a transcript already changed by another engine. Resume only
after the chosen version validates the copied source/output/checkpoint.
