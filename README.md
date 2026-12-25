# Local AI Transcribe

Turn audio and video into subtitles or plain text on your computer.
Local AI Transcribe is free software by [Plan-B.foundation](https://plan-b.foundation).
Your recordings stay on your machine. The first run may need to download
a Whisper model.

[Run the hardware check and share your results](HARDWARE-TESTING.md).

## Transcribe a recording

1. [Download your platform archive and the `SHA256SUMS` file](https://github.com/dyne/local-ai-transcribe/releases/latest)
   for Windows x64, macOS (Apple Silicon or Intel) or Linux x86-64.
   Verify the checksum and extract the archive into its own folder.
2. Open **Local AI Transcribe** and select **Choose media**. Pick a file
   or a folder to include its subfolders.
3. Choose **SRT subtitles** or **TXT text**, then **Start transcription**.

For `movie.mp4`, look for `movie.srt` or `movie.txt` beside the original.
To resume after stopping, keep the transcript and its `.local-ai-state`
file together and start again with the same format.

## Command line

Run these examples from the folder containing the executables. On Windows,
use `.\local-ai-transcribe.exe` and `.\srt2txt.exe`.

```sh
./local-ai-transcribe movie.mp4
./local-ai-transcribe -R "My recordings" --format txt
./srt2txt movie.srt -o movie.txt
```

Use `--offline` to prevent downloads. You’ll need a local or cached model
for transcription. The subtitle converter works without a model.

The [user guide](GUIDE.md) covers installation, devices, model downloads,
overwrite prompts and troubleshooting. See [platform requirements](tests/reference/compatibility-guide.md)
for drivers and macOS executable paths.

## Build and local validation

The default CMake build previews media without loading a model or writing
transcripts. Follow the [build instructions](BUILDING.md) to compile the
preview or run the model-free tests. For packaged builds, use the revision
in `SOURCES.txt` to open `BUILDING.md` in the matching source tree. Real-model accuracy and
hardware performance still need human verification.

## License

Copyright (C) 2026-2027 Denis Roio, [Plan-B foundation](https://plan-b.foundation)

[GNU Affero General Public License, version 3](COPYING) · [Notices](NOTICE.txt)
