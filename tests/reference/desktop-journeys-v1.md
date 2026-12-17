# Model-free desktop journeys, version 1

`desktop_application_journeys` compiles the application's actual SDL3 host,
ImGui/ImKit/Clay drawing code, native media/preflight and shared Job into a
separate test executable. Compile-time test hooks supply deterministic chooser
answers, validated output dispatch and a fabricated backend. The installed
application has no test argument/environment route to injected transcription;
Linux local-preview remains unable to initialize weights or emit transcripts.
No model is acquired or initialized by either test route.

The test submits public ImGui pointer/button/wheel events against observed,
fully visible widget rectangles. It drives chooser selection/cancellation,
settings and TXT selection, Start, active PCM waveform/spectrum, Stop, copied
logs, resume, advertised output opening, failed media preflight, recursive
folder filtering and settings reload. Generated 16 kHz PCM and fixed timed cues
exercise the real media/job/output path; they are not an ASR quality result.
The fake adapter never invokes whisper.cpp's model loader or inference API.
Motion verification deliberately injects a 900 ms late UI frame and waits for
the visible waveform to settle at two confirmed seconds. Only after capturing
that baseline does the test permit one more fabricated window to finish.
It observes positive cursor movement toward the new confirmed boundary through
the shared drawing path, then holds the following operation until Stop. This
keeps slow native frames from exhausting a fixed animation interval before
the first screenshot. Traces retain the delay, baseline and observed cursor;
shipping animation timing is unchanged.

The deterministic capture gate requires 1120×740 and 460×740 logical windows,
each at 1× and 2× font scale. Every case retains idle, active, stopped, error, settings and log
PNG framebuffer captures, plus completed and moving-signal captures. JSON
traces record widget rectangles/visibility, original observation times,
window/pixel dimensions, density, SDL video/renderer, source metadata, confirmed
device, progress and signal movement. Each attempt uses a new directory;
failed images/traces remain evidence. A missing case, action, signal, output,
copied log or settings restart fails the test. This is rendered application
interaction, not an operating-system input-device or accessibility test.

CTest uses SDL's dummy video driver and software renderer for deterministic
cross-platform capture without a desktop session. `InvokeModelFreeTests.ps1`
then runs the same matrix in a native SDL session: Linux creates an owned
Xvfb/X11 window through `RunDesktopSession.sh`; Windows/macOS use their native
SDL host and software rendering. No existing user's Linux display is accessed.
Missing Xvfb or an unavailable/failing native session is a failure with retained
diagnostics, never a successful skip. The two routes have separate artifacts
and coverage; dummy captures do not establish native window integration.
Xvfb readiness has a 30-second process-aware deadline and bounded SDL X11
connection/window/renderer probes. The display number alone is insufficient;
per-attempt diagnostics and startup/deadline outcomes remain artifacts.

Native sessions pass `--native-session` to the separate test host. They fit
the requested window within the isolated desktop's usable bounds, preserving
both font scales and all interaction/output assertions. Each capture records
requested dimensions, actual logical/pixel dimensions, display/usable bounds,
density and scale before geometry validation. A native viewport must remain
stable, at least 460×510, and within the requested/display dimensions; a smaller
host viewport is reported as such, never as the exact deterministic matrix.
The host must use X11, Windows or Cocoa; there is no dummy fallback. This does
not alter a user's display resolution or grant a native display capability.

All three desktops, including standard macOS Intel and Arm runners, retain
actual architecture/OS evidence in CI. A runner label alone is not proof of
the architecture that executed the test. Existing macOS executable-location
and process-observer limitations remain owned by L6 and are not bypassed by
launching this test host. The shipped CLI/converter checks and two explicit
macOS exclusions retain their separate evidence and limits.

Native chooser answers and the associated external application are injected
in both automated routes. The application still performs real selected-path
classification, shared recursive filtering, actual media/destination preflight
and transcript-file validation before dispatch. Windows keeps its native
file-or-folder COM chooser; Linux/macOS keep SDL's file/folder dialogs,
preferences use SDL's OS preference path, and opening uses ShellExecuteW or
SDL_OpenURL. Automated captures do not prove an actual OS dialog was accepted
or that an installed external default application opened the transcript.
Those unattended native-dialog/default-application interactions require a
separately observed desktop session; retain absent coverage explicitly.

At narrow sizes the main workspace and long modal content scroll vertically;
long source/status labels scroll horizontally. Compact SRT/TXT and Start/Stop
labels retain their meaning through the surrounding headings. Keep label and
frame padding clearance when changing controls. The pinned Inter font does
not cover every Unicode glyph: UTF-8 path/output identity is independently
tested, while unsupported filename glyphs remain a visual limitation.

Release, actual model quality/performance, NPU/GPU/Metal placement and human
hardware qualification remain outside these injected journeys.
