# Native Whisper SDK experiment

`native-whisper-probe` is the first native target. It accepts a bounded,
already-preprocessed 16 kHz mono float32 window and returns raw Whisper text
and timestamped segments as JSON. Media decoding, preprocessing, transcript
suppression, model downloads and application CLI behavior belong to later
targets. The existing v2 application remains unchanged.

## Native preprocessing dependency

`cmake/SpectralSpeechGate.cmake` downloads and verifies SSG v0.1.0 at
`3980b27756b6eb705663a5919e55f76ac13598f7` and FFTW 3.3.10, then builds
both from source with the application's C/C++ toolchain. FFTW uses double
precision; its source archive SHA256 is
`56c932549852cddcfafdab3820b0200c7742675be92179e59e6215b340e26467`.
The SSG archive SHA256 is
`76cc590f8b784ecedeca64bec287f53a65614a1ccced17b6985f29d3f703e631`.
The `transcribe-preprocess` target links the upstream public
`spectral_speech_gate::spectral_speech_gate` target. No sibling checkout,
prebuilt musl archive, system FFTW, or Python interpreter is used. Initial
configuration needs HTTPS access to the pinned source archives.

The dependency consumer can be built independently of OpenVINO and FFmpeg:

```sh
cmake -S . -B build/native-preprocessing -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DTRANSCRIBE_PREPROCESS_ONLY=ON -DBUILD_TESTING=ON \
  -DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache
cmake --build build/native-preprocessing --parallel 2 --verbose
ctest --test-dir build/native-preprocessing --no-tests=error --verbose
cmake --install build/native-preprocessing --prefix build/preprocessing-install
```

Omit the launcher options if ccache is unavailable. On Windows, use the Visual
Studio generator with `-A x64`, and `--config Release` / `-C Release` for build,
install and CTest. The full application build includes these same dependency
targets. `native-ssg-consumer` exercises the public header and bypass contract.
Upstream `python_audio_parity` is a C++ executable: it reads the committed
16-case corpus, requires exact decisions, sample lengths and speech statistics,
and checks maximum absolute sample error ≤1e-6 and per-window RMS error ≤1e-7.
The corpus is checked to contain 16 cases at configuration time. Its historical
name describes the fixture oracle, not a runtime dependency.

`.github/workflows/native-preprocessing.yml` defines Linux x64 glibc and Windows
x64 MSVC consumer builds and runs the native tests with an interpreter-free
PATH. It uploads CTest logs, the installed libraries/consumer and upstream
notices, and `preprocessing-versions.txt` containing both source identities.
This workflow does not publish releases or tags. A workflow definition and
local Linux results do not establish Windows execution; completion of this
platform gate requires successful jobs for the actual candidate on both OSes.

## Model selection and shared cache

`transcribe-models` validates the same ten files as the v2 resolver. Explicit
local paths take precedence and fail with ordered missing-file diagnostics when
incomplete. Explicit `org/repo` selections keep their identity. With no model,
NPU selects `OpenVINO/whisper-large-v3-turbo-int8-ov` and GPU/CPU select
`OpenVINO/whisper-tiny-fp16-ov`: the resolver tries the export beside the
executable, then the shared Hub cache. Within a repository cache it prefers a
valid `refs/main`, then valid snapshots by descending directory modification
time, skipping stale refs, partial exports and broken blob links. Both Hub
relative blob links and Windows plain-file snapshots work.

The cache-root order is `HF_HUB_CACHE`, `HUGGINGFACE_HUB_CACHE`, `HF_HOME/hub`,
then `~/.cache/huggingface/hub`. Empty overrides are ignored. `--offline`,
`HF_HUB_OFFLINE` and the Hub-compatible `TRANSFORMERS_OFFLINE` prevent transfers.
Hub truth values are `1`, `ON`, `YES`, `TRUE` without case sensitivity; the first
nonempty offline environment variable wins. Online cache hits also make no
transfer requests. The injected download boundary receives `HF_TOKEN` before
`HUGGINGFACE_HUB_TOKEN` and runs only on an online cache miss. Application CLI
integration remains separate work.

`download_hub_export` uses pinned libcurl 8.24.0 and nlohmann JSON 3.12.0.
`cmake/HubDownload.cmake` verifies both source archive hashes, builds static
libcurl with Schannel on Windows or OpenSSL on Linux, and retains dependency
notices and `hub-download-versions.txt`. Linux builds need OpenSSL development
headers/libraries; Windows uses native BCrypt for file digests. The upstream
[curl CMake guide](https://curl.se/docs/install.html) and
[Hub API](https://huggingface.co/docs/hub/api) describe the source interfaces.

The downloader resolves `main` once to an immutable commit and requests every
file listed in that revision, including auxiliary files with UTF-8 names and
interior spaces. Repo IDs retain their stricter syntax. It checks lengths,
available LFS SHA256 and Git blob SHA1 digests, and rejects unsafe components,
Windows forbidden/reserved names and ASCII case collisions. It also checks the
actual staged namespace for aliases before writing, so Unicode case aliases on
a Windows volume cannot overwrite an already verified file. Files stream into
private staging directories.
Transient HTTP/partial-transfer failures have bounded retries. Redirects use
fresh handles and attach the bearer only at the exact Hub origin; URL userinfo,
non-HTTPS production requests and token control characters are rejected.
The explicit test transport allows HTTP only on loopback addresses.

An OS file lock coordinates native processes per repository. Only fully verified
snapshots are renamed into place, followed by atomic replacement of `refs/main`.
Existing valid snapshots survive failures. Existing partial snapshots are
preserved under a backup name when replaced. POSIX snapshots use relative links
to content-addressed blobs; Windows publishes ordinary files. Crash leftovers
remain unreferenced staging data, rather than published partial exports.
The development probe exercises this resolver without Python or OpenVINO:

```sh
build/native-preprocessing/native-model-fetch --repo OpenVINO/whisper-tiny-fp16-ov --cache /absolute/owned/hub --trace
```

`--trace` prints only response origins, status and byte counts, never bearer
tokens or signed URL queries. `--offline` reuses that cache. The existing native
workflow runs controlled C++ HTTP fixtures for authentication, redirects,
retry, integrity failures, concurrent processes and publication without an
interpreter. Filter them with `ctest --test-dir build/native-preprocessing -R '^hub_'`.
Linux additionally builds the uninstalled `deny-network-run` development helper,
which applies a child-only kernel filter for network-denied smoke checks.

These tests build in the preprocessing-only configuration without OpenVINO,
FFmpeg, a model or an interpreter. The existing Linux/Windows workflow includes
them in its interpreter-free CTest step. Run just resolver contracts with:

```sh
ctest --test-dir build/native-preprocessing -R '^models_' --no-tests=error --output-on-failure
```

For development, `tools/reference/compare_models.py NATIVE_TEST_EXECUTABLE NEW_WORK_DIR`
checks that the Python model/error sources still match v2.2.0, seeds owned dummy
exports and compares native results against the actual Hub local-only lookup
and v2 resolver. It covers warm/offline reuse, refs, partial exports, blob links,
file copies, cache overrides and controlled transfer requests. Its Python and
Hub dependencies stay outside CMake and the native runtime. Synthetic exports
prove selection and diagnostics; they do not prove inference or HTTP transfer.

## Runtime selection and pipeline configuration

`transcribe-runtime-policy` preserves the v2 setup order: enumerate devices,
resolve the model, prepare a compilation cache, then construct the pipeline.
`list` returns the enumerated names before model lookup, environment/cache
lookup or compilation. Preference strings accept only `NPU`, `GPU`, `CPU` or
`list`, without case sensitivity. Empty comma fields are ignored and order is
retained. A reported device such as `GPU.0` satisfies the `GPU` preference and
selects the base kind, so the existing device-specific model defaults apply.

Compilation caches stay separate from the Hub cache. Windows uses
`LOCALAPPDATA/local-ai-transcribe/cache/openvino/DEVICE`, falling back to
`~/AppData/Local`; other hosts use
`XDG_CACHE_HOME/local-ai-transcribe/openvino/DEVICE`, falling back to `~/.cache`.
The first constructor receives `STATIC_PIPELINE=true` and `CACHE_DIR`. Only a
failure on the selected `CPU` retries: on CPU again, omitting `STATIC_PIPELINE`
and using `CACHE_DIR/fallback`. GPU/NPU failures do not select another device.

The SDK adapter and `native-whisper-probe` share this policy. The development
`native-runtime-probe --device list` lists names on stderr;
`native-runtime-probe --offline` prepares the default available runtime and
reports the resolved model/cache configuration. `--describe` records native
SDK/plugin versions and device/driver properties without loading a model.
Build these targets with the pinned SDK configuration below. The injected
`device-config-test` runs in the existing no-model Windows/Linux CI job and
requires no SDK or interpreter. `tools/reference/compare_devices.py` compares
selection, setup order, constructor arguments and cache paths against unchanged
v2.2.0 using synthetic pipelines; it is development-only Python instrumentation.

## Ordered preprocessing adapter

`FilePreprocessor` wraps one SSG instance per file. `preprocess_file` accepts a
lazy decoded-window source (the application supplies `MediaReader::next`),
calls preprocessing once per window and calls its inference callback once for
each non-empty result. The callback receives SSG's final 16 kHz samples directly;
the adapter performs no additional interpolation. It borrows each result only
until the callback returns, retaining no file history.

`PreparedWindow` carries the original start, duration computed from source
sample count/rate, source rate, optional progress total, SSG speech statistics
and noise-reduction status, and effective settings. `silence_detect` maps the
silence switch; `vad.mode`, `vad.min_speech_frames`, `vad.min_speech_ratio`,
`vad.min_utterance_ms` and `vad.hangover_ms` map the five VAD flags. These values
are passed unchanged to SSG, including bypass's v2 behavior of ignoring unused
VAD validation. Progress reports each window's original start and end, including
skipped windows. SSG construction/processing failures become
`PreprocessingError` with exit code 6; decoder, inference and progress errors
retain their original exception types for the later CLI boundary.

The dependency-only CI runs `preprocess-adapter-test`: ten frozen L1 cases
(eleven windows), six supplemental v2 cases (seven windows), error/settings
contracts and two consecutive files. It compares all kept/skipped decisions,
lengths and statistics exactly, waveforms within the fixed bounds, and progress
and inference-call counts on the original timeline. Supplemental cases cover
all five custom VAD values, a skipped window before 44.1 kHz speech with a gap,
fresh-file hangover reset, a partial bypass tail and non-finite sanitation.
`python_audio_parity` and the public consumer remain in this same CI job.
The full build additionally runs `preprocess-media-test` on all ten L1 files
through the current FFmpeg reader. These tests use no model. Filter them with
`ctest --test-dir build/native-probe -R '^preprocess_' --no-tests=error --verbose`.
The dependency-only job replays committed decoder output; FFmpeg and Whisper
integration run in the full native build.

## Media decoding and timeline

`transcribe-media` now provides a streaming first-audio-track reader and a
frame normalization function. It owns FFmpeg resources through RAII, receives
all frames from each packet and drains the decoder at EOF. It supports packed
and planar unsigned 8-bit, signed 16/32/64-bit, float32 and float64 samples.
Channels are averaged before float32 conversion, integer scaling and clipping,
matching v2; NaNs remain available for the later sanitation stage. Each returned
frame owns only its mono samples.
Contiguous channel means retain NumPy 2.2.6's pairwise reduction order, while
multi-sample planar means retain channel-by-channel accumulation. The adapted
reduction's BSD notice is in `native/third-party/NUMPY-LICENSE.txt` and must
accompany distributions containing it.

`MediaReader` returns lazy mono windows of at most 30 seconds. It subtracts the
container origin from frame timestamps, advances absent timestamps from the
previous frame end, and flushes before a sample-rate change or a gap larger
than `max(0.01, 1/rate)` seconds. Partial tails and source offsets remain intact.
Each chunk carries the first audio track's end time relative to the origin,
falling back to container duration when track duration is unavailable, or an
unknown total. This metadata supports progress without scanning all audio.
An injected decoded-frame source exercises missing timestamps and rate changes.
The production reader owns its FFmpeg input and closes it when stopped early.

Native builds also require FFmpeg development headers and shared libraries
(`libavformat`, `libavcodec`, `libavutil`) with the AVChannelLayout API (FFmpeg
5 or newer). Supply an SDK prefix through `CMAKE_PREFIX_PATH` when they are
outside the default compiler search paths. Linux decoding was checked with
FFmpeg 7.1.5 (libavformat 61.7.103, libavcodec 61.19.101, libavutil 59.39.100).
The reference job uses PyAV's FFmpeg 8 libraries; the committed PCM frame
lengths and samples meet the same acceptance bounds through both versions.
`ctest --test-dir build/native-probe -R '^media_' --output-on-failure` exercises
normalization, per-frame reference lengths and sample errors, codec tails,
first-track selection, and invalid inputs without Python or a model.
Window tests also compare exact L1 starts, rates, duration and decoded samples,
plus synthetic clock fixtures captured through v2.2.0. A native memory test
creates and removes sparse 60-second and 7200-second PCM files, checks every
sample/window, and on Linux compares peak RSS with an 8 MiB growth bound for
the 120-fold input increase. Windows RSS measurement remains unavailable in
this harness; Windows execution has not been observed.

The probe starts with the export's generation configuration, then sets the
`transcribe` task, segment timestamps, and an optional language. It first passes
`STATIC_PIPELINE=true` and `CACHE_DIR`. Only the exact `CPU` device retries after
failure, on CPU again, without the static property and with `CACHE_DIR/fallback`.
Attempts and errors go to stderr. Input must contain 1–480000 finite samples in
headerless IEEE 754 little-endian float32 form.

## Pinned native SDKs

`cmake/NativeSDK.cmake` pins the official Linux x64 Ubuntu 24.04 and Windows x64
archives, including their SHA256 values. Each archive supplies matched GenAI
2026.5.1.0, runtime 2026.5.1 and tokenizers 2026.5.1.0. See the
[official archive installation guide](https://docs.openvino.ai/2026/get-started/install-openvino/install-openvino-genai.html).
The source identity and hardware observations are recorded in
`tests/fixtures/native-whisper/observed.json`.

`AcquireNativeSDK.cmake` uses CMake's native HTTPS download and checksum support.
It extracts only `runtime` and `docs/licensing`; Python bindings, samples and
wheels are excluded. It accepts a pre-downloaded archive through
`-DNATIVE_SDK_ARCHIVE=/absolute/archive`, verifies it, and refuses an archive with
a different hash. It also refuses to overwrite an existing unmarked SDK.
Successful extraction retains upstream license and third-party notices.

From the repository root, Linux requires CMake 3.22+, Ninja, a C++20 compiler
and the SDK's native host prerequisites (including `libOpenCL.so.1` on the
observed host). With ccache installed:

```sh
cmake -DNATIVE_SDK_PLATFORM=linux_x64 \
  -DNATIVE_SDK_DESTINATION="$PWD/build/native-sdk" -P cmake/AcquireNativeSDK.cmake
native_sdk_root="$PWD/build/native-sdk/openvino_genai_ubuntu24_2026.5.1.0_x86_64"
cmake -S . -B build/native-probe -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_COMPILER_LAUNCHER=ccache \
  -DCMAKE_PREFIX_PATH="$native_sdk_root/runtime/cmake" \
  -DTRANSCRIBE_REFERENCE_MODEL=/absolute/path/to/local/export
cmake --build build/native-probe --verbose
ctest --test-dir build/native-probe --output-on-failure
```

Use the frozen export revision
`OpenVINO/whisper-tiny-fp16-ov@44662d68573bd732e50fc295d1c1ec47e77f67df`
for parity tests. Leave `TRANSCRIBE_REFERENCE_MODEL` unset for the three
model-independent tests. CMake does not download a model. Its exact-version
package requirements and exported OpenVINO `Runtime`/`Threading` targets keep
the native ABI and bundled TBB consistent. CTest supplies the SDK library paths.

The corresponding Windows recipe, from a Visual Studio C++ tools environment:

```powershell
cmake -DNATIVE_SDK_PLATFORM=windows_x64 -DNATIVE_SDK_DESTINATION=C:/native-sdk -P cmake/AcquireNativeSDK.cmake
cmake -S . -B build/native-probe -A x64 -DCMAKE_PREFIX_PATH=C:/native-sdk/openvino_genai_windows_2026.5.1.0_x86_64/runtime/cmake -DTRANSCRIBE_REFERENCE_MODEL=C:/models/export
cmake --build build/native-probe --config Release
ctest --test-dir build/native-probe -C Release --output-on-failure
```

Windows archive hash, CRC, version declarations, DLL presence and native-only
extraction have been checked on Linux. Windows configure/build/inference and
GPU/NPU hardware behavior remain unobserved. These are instructions for later
platform validation, not evidence that a Windows package has run.

## Observed comparison

The Linux experiment used the same Ryzen CPU, immutable export, raw resampled
window bytes, SDK release and generation settings as the separate v2 oracle.
All nine retained reference windows matched text and exact segment timestamps;
optional automatic language matched the English speech window too. Tests also
check waveform hashes, loaded SDK versions, the rejected static property, an
isolated populated CPU fallback cache, malformed audio, non-CPU failures without
retry, and rejected SDK hashes. No Python interpreter is used by CMake or CTest.

The native archive uses C++11 ABI=1; the Python reference wheel uses ABI=0.
Both were observed with the same inference results. The native source compiled
through ccache with GCC 14.2.0, CMake 3.31.6 and C++20. Configure/build/test
succeeded with a PATH containing only native tools. A probe installed outside
the source tree also matched with `PATH=/nonexistent`; loader captures showed
the native runtime, GenAI, tokenizers and CPU plugin, with zero Python libraries.
This verifies the probe with an external SDK, not a finished application package.

## Native batch CLI

The full build also produces `local-ai-transcribe`. Its file, recursive,
overwrite, SRT/TXT and device/model options follow the v2.2.0 CLI contract:

```sh
build/native-probe/local-ai-transcribe speech.wav --device CPU \
  --model /absolute/export --offline --language '<|en|>'
```

Use the SDK loader paths shown below for a direct run. One runtime serves the
batch; preprocessing belongs to each file. Outputs are UTF-8 with LF endings,
existing files survive failed replacements, and diagnostics/progress use stderr.
The `cli_*` dependency-light tests exercise the production CLI engine through a
test adapter as subprocesses. With `TRANSCRIBE_REFERENCE_MODEL` set, the ten
`cli_cpu_*` cases additionally compare real SRT/TXT output with the frozen oracle.

`--profile` enables optional in-process operation sampling at 100 Hz and writes
an SVG to `--profile-output` or `profiles/<timestamp>.svg`. It samples the active
operation and process CPU time, without collecting call stacks or attaching a
debugger. This backend needs no perf/ptrace privileges. Configure with
`-DTRANSCRIBE_NATIVE_PROFILING=OFF` to disable it; requesting profiling then
prints a warning and transcription continues. This is source-level CLI
validation; distribution packaging remains separate.

For a direct Linux run, provide the SDK runtime and TBB loader paths:

```sh
LD_LIBRARY_PATH="$native_sdk_root/runtime/lib/intel64:$native_sdk_root/runtime/3rdparty/tbb/lib" \
  build/native-probe/native-whisper-probe --model /absolute/export \
  --audio tests/fixtures/reference/oracle/speech-0-resampled.f32 \
  --cache /absolute/isolated-cache --language '<|en|>'
```
