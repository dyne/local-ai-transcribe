## Waveform and audio settings

The desktop now shows the whole audio waveform with a progress marker, highlights
the active window, and reports processing speed. Audio settings remember the
chunk length and silence detection preference. The run log includes stage timings.
Click the output filename to open the live transcript. Stopping saves emitted
cues and a resume checkpoint. TXT headers record the processed-through time,
app version, model, device and audio settings. The batch status includes a compact audio spectrum.

The candidate distribution contains Windows MSVC x64, native macOS Arm64/Intel
and fully static Linux x86-64 musl desktop archives with native CLI/srt2txt and
SHA-256 sidecars. All production artifacts use whisper.cpp CPU; legacy Windows
OpenVINO remains available as a separate reference and rollback installation.
Default source builds remain model-free preview. Existing IR caches are retained
without conversion; production uses the pinned GGML model identities.

Public rollout and inference/parity claims remain held until terminal review,
post-review human qualification of exact artifacts and separate release
authorization. Signing/hardware/minimum-OS and native dialog acceptance remain
separate limits. Follow the compatibility and release-gate guides in the source.
