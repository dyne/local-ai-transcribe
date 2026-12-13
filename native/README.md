# Native Whisper SDK experiment

`native-whisper-probe` is the first native target. It accepts a bounded,
already-preprocessed 16 kHz mono float32 window and returns raw Whisper text
and timestamped segments as JSON. Media decoding, preprocessing, transcript
suppression, model downloads and application CLI behavior belong to later
targets. The existing v2 application remains unchanged.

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

For a direct Linux run, provide the SDK runtime and TBB loader paths:

```sh
LD_LIBRARY_PATH="$native_sdk_root/runtime/lib/intel64:$native_sdk_root/runtime/3rdparty/tbb/lib" \
  build/native-probe/native-whisper-probe --model /absolute/export \
  --audio tests/fixtures/reference/oracle/speech-0-resampled.f32 \
  --cache /absolute/isolated-cache --language '<|en|>'
```
