# Linux x86-64 static desktop release

The Linux release uses [dyne/musl-action](https://github.com/dyne/musl-action) at commit
`abc4ba007dfe8305b78ca772445db4418090e64f`, profile `static-x11`, and SDK
`v4.0.0`. The standard x86-64 archive SHA256 is
`53d059be3b7ade7411c402fc57319400971490b4d4bc9b433a6f52e059c111ac`.
The action checks the release checksum manifest and supplied digest, checks
compiler target identities, relocates target package metadata, and exposes
the CC/CXX paths used by `BuildMuslRelease.sh`. The upstream action provisions
its SDK with Python; application compilation, tests and packaging use native
tools. No interpreter is shipped.

The action's settings.cmake confines include/library/package searches and
pkg-config to its musl target and sysroot. Application libraries, pinned
FFmpeg, FFTW, SSG, curl, JSON and whisper.cpp are built with that ABI. The SDK
supplies static OpenSSL and X11/XCB dependencies and their notices. The x86-64
baseline uses generic CPU flags with GGML optional x86 extensions disabled.
All inference remains CPU-only, with dynamic backend loading disabled.
Static FFmpeg imports declare the avformat → avcodec → swresample → avutil
dependency graph (Opus selects swresample), followed by system math/thread
support. A standalone contract builds and runs six tiny static host archive
consumers, including the direct-avutil media-test order, and rejects an
intentionally incorrect order. It compiles no application or production library.
The SDK also contains FFmpeg9 headers. In this variant a regular interface
target exports the pinned7 headers as ordinary includes ahead of the generic
SDK system directory. C/C++ synthetic header-layout contracts cover direct and
transitive consumers. Before compiling production, CI audits every generated
compile entry whose source includes FFmpeg headers and requires that precedence;
its source hashes and complete compile commands are retained with the evidence.

The SDK's prebuilt SDL3 disables document dialogs. This application instead
builds its existing pinned SDL3 source with dialogs enabled and uses the SDK's
DyneX11 CMake targets for the full static X11/XCB link closure. SDL loadso,
audio, joystick, HID, DBus, IBus, Fcitx, udev, Wayland, OpenGL, GLES, Vulkan and
GPU rendering are disabled. The application explicitly selects software
rendering. An external X11 server (X.Org, XWayland or Xvfb) and access to its
Unix socket are runtime requirements. SDL document dialogs require a host
provider such as zenity; SDL URL/file opening uses host desktop facilities.
Those external desktop programs are not bundled library/plugin backends.
Native dialog acceptance and file associations require separate human checks.

The archive includes fonts, application/assets licenses, SDK notices, source
pins, exact revision, display requirements, per-ELF facts/hashes and a full
file checksum manifest. It also includes X11 locale/Compose data; set
`XLOCALEDIR` to the extracted `share/X11/locale` when using that data. HTTPS
uses the host CA store. No weights, shared libraries, plugins or interpreter
are included. `StaticElf.cmake` rejects non-x86-64 files, PT_INTERP, DT_NEEDED
and GLIBC version dependencies; packaging scans every ELF and rejects shared
library/plugin filenames. Standalone synthetic contracts prove static
acceptance and rejection of dynamic/malformed files without running fixtures.

CI builds GUI ON production and runs the exact Linux model-free inventory
(201 tests) with the SDK absent from PATH and LD_LIBRARY_PATH unset. The same
GUI build supplies CLI and srt2txt. Existing injected-output/synthetic-cache
tests cover the shared pipeline without acquiring or initializing weights.
An external owned Xvfb runs the native rendered journeys. The extracted
archive runs help/device-list/companion checks with no SDK or library search
environment. A bounded idle launch exercises the shipped GUI on Xvfb; the
separate injection-enabled test executable then renders the shared production
SDL/app code with extracted package fonts. That executable is a validation
artifact and is never shipped in the release archive. The companion must emit
exact UTF-8 bytes from synthetic SRT. Installed-artifact qualification in L7
and real-model quality/performance checks remain distinct later gates.

`BuildMuslRelease.sh` rejects non-CI execution. Local checks use only GUI ON
local-preview and host-independent syntax, integrity and synthetic ELF tests.
Windows/macOS packaging is a separate milestone. Extended native targets are
outside this desktop release scope.
