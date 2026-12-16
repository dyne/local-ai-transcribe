# Native application platform ledger

Source inventory: [whisper.cpp v1.9.6 README, lines 30–39](https://github.com/ggml-org/whisper.cpp/blob/96ec4d9823e9d0211944172da35f9f29134af990/README.md#whispercpp).
The upstream library lists Mac Intel/Arm, iOS, Android, Java, Linux/FreeBSD,
WebAssembly, Windows MSVC/MinGW, Raspberry Pi and Docker. Its examples are not
application ports. The application lanes below use the existing shared native
job, SDL3 desktop, filesystem/cache/checkpoint policies and native companion.

All target qualification here is model-free. Synthetic matrices exercise the
linked GGML CPU backend without creating a Whisper context or loading weights.
Injected cue tests exercise the real media, output, stop/resume and synthetic
offline-cache paths. Real media/model quality, speed, memory sufficiency on
physical boards and accelerator placement remain human qualification after
terminal review. Staging with an explicit codec search path does not qualify
relocatable installed packaging.

| Environment / selected ABI | Toolchain, TLS and GUI | Required runnable evidence | Current gate |
| --- | --- | --- | --- |
| Windows x64 MSVC | MSVC C++20/UCRT; BCrypt + Schannel; SDL3/Win32 + COM media/folder picker | Existing native `windows-2025` production lane; 199 CTests, 7 staged checks, same-build CLI/companion and native window captures | Exact candidate CI required |
| Windows x64 MinGW | MSYS2 UCRT64 GCC; native PE/UCRT, UTF-16 `wmain`; BCrypt + Schannel; same Win32/COM picker | `native-extended.yml` MinGW lane: 199 CTests, 7 staged checks and native window captures; retain GCC/package versions, FFmpeg options and compile commands | Exact candidate CI required; compilation alone cannot pass |
| macOS Intel x86_64 | Apple Clang/libc++; OpenSSL; SDL3/Cocoa, dyld executable path and libproc observer | Existing `macos-26-intel` production lane: all 201 CTests, 7 staged checks, CLI/companion and native window captures; no platform exclusions | Exact candidate CI required |
| macOS Arm arm64 | Apple Clang/libc++; OpenSSL; same Cocoa/dyld/libproc paths | Existing `macos-latest` production lane: all 201 CTests, 7 staged checks and native window captures; record observed architecture | Exact candidate CI required |
| Linux x86_64 | GCC/libstdc++/glibc; OpenSSL; SDL3 X11/Wayland dependencies, owned Xvfb for native-window tests | Preview 202 CTests locally; production 202 CTests in CI; staged entrypoints, native captures and companion | Current dirty candidate local-preview evidence and exact candidate CI required |
| FreeBSD 14.3 x86_64 | Clang/libc++19 with `-fexperimental-library` for standard C++20 cancellation; configure-time compile/link preflight; OpenSSL; SDL3/X11, owned Xvfb; sysctl executable path and libutil process/VM map observer | `native-extended.yml` boots a real FreeBSD kernel under QEMU VM on standard Ubuntu runner: 201 CTests, 7 staged checks, CLI/companion and native X11 captures | Exact candidate VM CI required; runner/image/package provisioning failures remain completion dependencies |
| Raspberry Pi / Linux AArch64 | GCC/glibc; Armv8-A/NEON CPU baseline suitable for Pi 3 Cortex-A53 ISA; OpenSSL; SDL3/X11 | `native-extended.yml` runs the full 202-test Linux production application suite, staged checks and native X11 captures in AArch64 Ubuntu under QEMU `cortex-a53`; HWCAP probe must reject newer FP16-vector/dot-product/SVE features | Exact candidate emulated CI required; no physical Pi execution, board-driver, memory or real-ASR claim; 32-bit ARM ABI unqualified |
| iOS / Android / WebAssembly | Platform entrypoint, document storage and worker adapters | Simulator/emulator/browser application output and reopen contracts | Separate L6.2 gate; not implemented or claimed by native lanes |
| Java / Docker delivery | JVM bridge / GUI-enabled Linux container | Existing job output/cache/cancellation with mounted media/output | Separate L6.3 gate; QEMU build container above is a CI environment, not this application deliverable |

The native lanes use standard public GitHub-hosted runners and an open-source
FreeBSD VM action, with no paid runner or external credential. Their availability
is established only when a job actually runs. Action revisions are pinned; guest
OS/package and compiler versions are retained with each run. Provisioning,
architecture emulation, native OS execution, physical hardware and actual
acceleration are different observations.

The x86-64 CPU build uses the ABI's SSE2 baseline. Upstream's optional AVX,
AVX2, FMA, F16C, BMI2, SSE4.2, AVX512 and AMX defaults are explicitly disabled;
`GGML_NATIVE=OFF` alone would still enable several of them. Linux AArch64 uses
`GGML_CPU_ARM_ARCH=armv8-a`. FFmpeg builds pinned native shared codecs with
network and external codec autodetection disabled. SSG, its WebRTC VAD and
double-precision FFTW build from pinned sources with the consumer toolchain.

CI artifacts bind the source revision, exact registered/JUnit inventory, codec,
TLS and GUI dependency identities, staged behavior and application output.
`RunPortableSuite.cmake` supplies the exact inventory gate on FreeBSD and the
emulated Linux target without adding PowerShell to either delivery. Missing
tests, nonzero exits, failed/skipped test cases or subcases and incorrect
identities fail qualification. No runner gap is converted into an exclusion.

The Cortex-A53 lane explicitly allows 900 seconds for the complete native
rendered session after its original run exhausted the ordinary 180-second
outer allowance. `RunDesktopSession.sh` accepts this override only with an
explicit CI flag and bounds it to 180–900 seconds; ordinary sessions retain
180 seconds. The 40-second fixture and 45-second per-step deadlines, all four
journeys and the full capture matrix remain required. `session.json` records
the selected allowance. Journey progress and capture traces are flushed before
completion, with partial runs marked `exit=-1`, so failure artifacts retain the
last observed state. After the container exits, CI makes only retained evidence
and profile diagnostics readable by the host uploader. This handoff cannot
turn a failed application/test step into a pass.

MinGW's libstdc++16 Windows implementation does not supply symlink creation
and treats `lstat` as `stat`. The application therefore uses native UTF-16
handle-based canonical paths and reparse-tag link status on MinGW for cache
boundaries, recursive discovery, source identity and output protection. Other
toolchains retain their standard filesystem implementation. Test fixtures use
real Windows symbolic links and directory `FILETIME` updates; they retain all
link/escape/cache-order assertions and require successful execution in CI.
Diagnostic comparisons normalize native separators while preserving UTF-8.
The recorded MSYS2 GCC16 configuration defaults to `nocona`; the MinGW CI
build explicitly passes `-march=x86-64` to C/C++ and FFmpeg so the compiler
default does not silently raise the selected SSE2 baseline.

The FreeBSD guest trusts only the exact SSHFS source checkout through scoped
Git process configuration. It writes no system/global trust configuration.
Environment/identity diagnostics precede revision discovery, and the exact
revision plus diagnostics are exported on failure from the native work tree.
