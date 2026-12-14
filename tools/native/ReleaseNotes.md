## Breaking changes

BREAKING CHANGE: Python entrypoints and the PyInstaller distribution are replaced
by the native `local-ai-transcribe` and `srt2txt` executables. Extract the Windows
ZIP and run the executables directly; no Python installation is required.

The historical Python application and capture tools remain on the
[`old/python-prototype` branch](https://github.com/dyne/local-ai-transcribe/tree/old/python-prototype).

With an existing cached model, for example:

```powershell
.\local-ai-transcribe.exe movie.mp4 --offline
.\srt2txt.exe movie.srt -o movie.txt
```

The default device order is NPU, GPU, CPU. NPU uses
`OpenVINO/whisper-large-v3-turbo-int8-ov`; GPU/CPU use
`OpenVINO/whisper-tiny-fp16-ov`. An online cache miss downloads the selected model;
`HF_TOKEN` is supported. Offline mode requires a complete local or cached export.

This release contains the Windows x64 ZIP and its SHA-256 checksum. Hardware
drivers remain system prerequisites. Linux source builds remain supported;
Linux release archives are deferred. CI verifies the archive hash and source
revision without downloading models or running inference.
