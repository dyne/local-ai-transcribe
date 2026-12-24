# Test Local AI Transcribe on your hardware

Run these commands from the source checkout that includes the test script.
You'll need PowerShell 7 and an extracted release or a built executable.
Use the same short recording and exact model when comparing machines.

## Quick configuration check

Run this on each machine, even if you have no model cached. It saves the OS,
architecture, build profile, compiled backends, and enumerated devices.

```powershell
$app = '/path/to/local-ai-transcribe'
pwsh -NoProfile -File tools/native/SmokeNpu.ps1 -Executable $app -Evidence ./hardware-results
```

On Windows, set `$app` to the extracted `local-ai-transcribe.exe`. On macOS,
use the executable inside `Local AI Transcribe.app/Contents/MacOS/`.
Keep the path in quotes if it contains spaces.

GNU Make runs the same check.

```sh
make test-hardware HARDWARE_EXE="/path/to/local-ai-transcribe"
```

## Test transcription on one device

After review, use an audio clip you can share and a model already on the machine.
Run from an interactive shell with the production executable. The test runs
offline and requests one device at a time.

```powershell
pwsh -NoProfile -File tools/native/SmokeNpu.ps1 `
  -Executable $app -Evidence ./hardware-results `
  -InputFile ./speech.wav -Device GPU -Model '/path/to/ggml-tiny.bin' `
  -ValidateCacheReuse -HumanQualification
```

| What to check | Device and model |
| --- | --- |
| CPU baseline | `CPU` with the same GGML file |
| macOS Metal | `GPU` with GGML |
| Windows Vulkan | `GPU` with GGML |
| Linux Vulkan | `GPU` with GGML in a Vulkan-enabled native production build. The static release supports CPU. |
| Windows Intel OpenVINO GPU | `GPU` with a complete OpenVINO export directory |
| Windows Intel NPU | `NPU` with a complete OpenVINO export directory. You can also omit `-Model` and pass `-HubCache` with the default NPU model already cached. |

`-ValidateCacheReuse` repeats the test in the same isolated runtime cache
and compares transcript bytes. The two timings include application setup.
Device selection and timings alone cannot establish where individual model
operations ran.

## Share a result

- Paste the short console summary, including failures.
- Include the app version and archive name, the CPU/GPU/NPU model, and the
  driver version for the device you tested.
- For transcription, include the model name or revision and the clip duration.
  Tell us whether the transcript looked right and whether any cues were missing.
- For failures, include the relevant `device-list.stderr` or
  `transcription.stderr` from the evidence folder printed by the command.

Each run gets its own folder with `result.json` and logs. Review these
before sharing them. They can contain local paths and transcript text.
