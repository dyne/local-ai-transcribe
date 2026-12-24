# Historical desktop installation checks

For current builds, see [release gates](release-gates.md). The manual
`installed-artifacts.yml` workflow checks only the archived L6 packages.
Each Windows x64, macOS Arm64, macOS Intel and Linux x86-64 job downloads
its archive and installs it in the runner’s temporary directory, outside
the checkout and build directories. No job builds or installs an inference
backend separately.
Only Linux's owned Xvfb display is provisioned. Hosted images may contain
Python and SDKs; application children receive an empty environment plus explicit
OS/display prerequisites, isolated homes and offline flags. Their PATH has no
Python/backend directories and all library search overrides are absent.
A small validation-only OS observer is compiled with the hosted MSVC or Clang
toolchain; it links only standard/system libraries and is never shipped.

The initial qualification consumes source merge
`02103d515850dae18f04ccdf8e68d062065c974e`, tree
`2587b58e7e3280f568c589a2e15c96692cae1e40`. This is the accepted L6 tree,
also retained at milestone commit `e952f48c1e392f76293f1a101ffc00526507fddd`.
The qualifier checkout is recorded separately: running a newer test script does
not turn these archives into artifacts built from the newer source.

| Artifact | Build run | Archive SHA-256 |
| --- | --- | --- |
| `local-ai-transcribe-linux-x86_64-musl.tar.gz` | 49880558795 attempt 1 | `999218a428b150a2e99a5a1baf6c29d10befe076aead9fcc967b95819c1f8454` |
| `local-ai-transcribe-windows-x64.zip` | 49880558627 attempt 1 | `8db8ebe3ab0efb19275dad1817f0bac6f71dc067c77ab22115a83f346a3cd11b` |
| `local-ai-transcribe-macos-arm64.zip` | 49880558627 attempt 1 | `a83077568048c2f3dbf866471c77a5b59ba263e07c89b8e41d9e2030be662d72` |
| `local-ai-transcribe-macos-x86_64.zip` | 49880558627 attempt 1 | `c404aa2369e3b557e7574cd3df02ecaee5ea86826908570d98fb7757504d0ed4` |

`QualifyInstalledArtifact.ps1` verifies the archive digest and sidecar, exact
embedded source/platform/profile, every installed checksum and complete file
inventory, notices and dependency source identities. It rejects interpreter and
model payloads, duplicate/traversing paths and escaping links. It executes help,
CPU device listing, companion help, exact synthetic UTF-8 conversion and a
three-second idle launch of the actual shipped GUI after native preference
directory readiness, with a 30-second startup deadline. It never starts a job or
loads a model. Linux rechecks every installed ELF for x86-64, no PT_INTERP,
DT_NEEDED or GLIBC requirements and rejects shared libraries/plugins; the
software X11/XWayland, external dialog provider and host CA contract remains in
the installed RUNTIME.txt. macOS repeats strict nested and bundle signature
verification and rejects external non-system loader paths. L6's native owned
dependency closure/architecture checks and sampled module observations remain
separate retained evidence, bound by these unchanged executable digests.

The installed SDL icon/header mark and Windows embedded ICO are from the same
L6 binaries covered by the package-asset capture matrix (1120/460 wide, 1x/2x).
The clean job establishes idle GUI startup; it does not repeat those injected
journeys or prove native picker acceptance, associated-app dispatch, Dock icon
integration or a human display assessment. There is no separate macOS Finder
icon asset in the current app bundle.

Settings use SDL3 `SDL_GetPrefPath("local-ai", "transcribe")/format` (Windows
Roaming AppData, macOS Application Support, Linux XDG data home). The idle
launch requires the GUI to create the directory; an existing directory cannot
satisfy this gate. On Windows/macOS, `installed_preferences_probe.cpp` queries
the same `SHGetFolderPathW(CSIDL_APPDATA | CSIDL_FLAG_CREATE)` or
`NSSearchPathForDirectoriesInDomains(NSApplicationSupportDirectory, NSUserDomainMask, YES)`
base API as pinned SDL3 under the identical empty child environment. The
observer creates no `local-ai/transcribe` directory. This avoids inferring
native paths from the qualifier's .NET profile APIs or HOME/AppData variables.
Windows can resolve Roaming under the redirected USERPROFILE; macOS can use
the runner account's actual Application Support directory. Linux uses the
explicit XDG data home. Record the observed native base and GUI readiness.
Before GUI launch, move any existing `local-ai/transcribe` directory to a
unique sibling backup. After launch, rename the newly created directory to a
unique sibling, restore the previous directory even on failure, copy only the
new observation to `preferences-observed`, remove its temporary sibling, and
remove a newly created empty `local-ai` parent. Do not edit preference contents.
Renames stay on the native profile volume even when runner.temp is elsewhere;
the recorded transaction paths permit recovery if copying evidence fails.
These temporary runner-account directory changes are separate from isolated model/cache roots. Persistence
and controls retain L6's injected GUI test coverage. Model cache precedence is
`HF_HUB_CACHE`, `HUGGINGFACE_HUB_CACHE`, `HF_HOME/hub`, then the user
`~/.cache/huggingface/hub`; accelerator/compiled caches remain separate.
No cache acquisition, real-model reuse or inference is tested here.

`InstalledContent.ps1 -Work <fresh directory>` exercises synthetic valid,
tampered, extra/missing, duplicate/unsafe, wrong-source, wrong-notice,
interpreter and missing-license records without executing any platform binary.
`InstalledPreferences.ps1 -Work <fresh directory>` additionally checks new and
preexisting paths, cleanup/restoration after failed launch, and rejection when
only an unrelated directory appears, using synthetic directories and settings.

Retain each clean-job `summary.json`, output/error files, static ELF or Mach-O
and signature facts, synthetic companion bytes and user-directory list beside
the original L6 full CTest/JUnit and GUI captures. Missing/expired build
artifacts fail qualification; rebuilding locally is not a substitute.
All jobs use ordinary hosted runners; execution establishes only the observed
runner OS/architecture, not every supported minimum OS or physical hardware.
Windows signing, macOS Developer ID/notarization/Gatekeeper, native dialog and
real display acceptance remain pending. CPU model acquisition, both model tiers,
real SRT/TXT quality/timing/memory, cold/warm/offline reuse, stop/resume and batch
parity require the human after terminal review on these exact identities.
Optional acceleration has no shipping capability or passing hardware claim.
The pinned whisper.cpp offset advisory remains unresolved; caller constraints
are no upstream fix. No advisory reproduction or real weights are authorized.
