# Using Local AI Transcribe

## Install

Download your platform archive and the `SHA256SUMS` file from
[GitHub Releases](https://github.com/dyne/local-ai-transcribe/releases/latest).
The desktop archives are
`local-ai-transcribe-windows-x64.zip`, `local-ai-transcribe-macos-arm64.zip`,
`local-ai-transcribe-macos-x86_64.zip`, and
`local-ai-transcribe-linux-x86_64-musl.tar.gz`. See the
[compatibility and rollout guide](tests/reference/compatibility-guide.md) for
native paths, prerequisites, migration and the reversible Windows rollout.
Compare your archive’s SHA-256 digest with its entry in `SHA256SUMS`, then
extract the archive into its own application directory.
Each archive contains `local-ai-transcribe` and `srt2txt` (`.exe` on Windows),
their native libraries, notices, source information and file checksums.
Run the commands from that directory, or use their absolute paths. Python,
PyInstaller, pip and model conversion tools are not required.

```powershell
.\local-ai-transcribe.exe --help
.\local-ai-transcribe.exe --device list
```

The release packages can transcribe on CPU without a GPU or NPU driver.
On Windows, install the matching Intel or Vulkan driver for acceleration.
The Windows production package uses the Intel NPU driver’s compiler and
Level Zero loader. The static Linux release
uses CPU. Default source builds provide a [model-free preview](BUILDING.md#linux-preview-build).

## Create subtitles or text

### Desktop

Open the app without arguments and select **Choose media**. On Windows,
use **Use folder** to include subfolders. On Linux, choose **Media file**
or **Folder**.

Select **SRT subtitles** or **TXT text**, then **Start transcription**.
The app remembers your choice. Click the output filename to open the
transcript in its associated application.

#### Follow a recording

The waveform shows completed audio in green and highlights the current
window. As soon as you select a file, the app reads the container, codec,
channel count, sample rate and, when available, bit depth and bitrate.
**Audio settings** saves your window length (1–30 seconds) and silence
detection preference. Turning off silence detection also disables denoising.

Before loading Whisper, the app checks each file for decodable audio and
tests whether it can write the transcript. During setup you can see which
devices and models it tries. The app confirms the final choice once setup
finishes. **Overall speed** divides the seconds of audio processed by the
elapsed time, including setup.

The batch view counts completed, skipped and failed files. Warnings and
errors stay visible on the status line. Select **Read logs** for details
about the model source, downloads, setup and errors.

#### Stop and resume

**Stop transcription** saves completed cues and a `.local-ai-state` file
beside the transcript. Keep these files together. Start again with the same
media and output format to resume from the last verified checkpoint.

#### Resume a download

During a model download the frequency display shows a progress bar, the amount
received and a live speed graph. The horizontal line marks average speed since
the current attempt began. **Time left** uses that average and pauses if the
download stalls. Small windows give the download and **Stop** priority.
If you stop, quit, or lose the connection, start the same job again online.
The app resumes the same model from the bytes saved in the Hub cache.
The progress bar includes saved bytes, while speed and time left use only
the current attempt. A server without range support or an OpenVINO file
without a published checksum requires a fresh download of that file.
The frequency display returns after the transfer. Verification and model
initialization have separate status messages. The upstream whisper.cpp model initializer is synchronous;
Stop is checked before and after that call. Inference has abort callbacks.

In `local-preview`, **Start preview** checks media and output locations, decodes and
denoises audio, and shows the waveform, progress, and run log. Preview leaves
transcripts untouched and runs without a model SDK.

### Command line

```powershell
.\local-ai-transcribe.exe movie.mp4
.\local-ai-transcribe.exe first.mp4 second.mp3 recording.wav
.\local-ai-transcribe.exe movie.mp4 --format txt
```

Outputs are written beside each input, with the same basename:

```text
videos/movie.mp4       -> videos/movie.srt
recordings/meeting.wav -> recordings/meeting.srt
videos/movie.mp4       -> videos/movie.txt  (with --format txt)
```

The input files are never changed. Subtitles use UTF-8, sequential cue numbers,
and `HH:MM:SS,mmm` timestamps. `--format srt` is the default. `--format txt` writes
UTF-8 speech segments after a creation/progress header, without cue numbers.
Diagnostics and completion messages go to stderr;
stdout is unused. Paths containing spaces must be quoted. Supply files explicitly;
shell glob expansion is shell-dependent. Use `-R` / `--recursive` for directories.

Each file starts with a separate `Transcribing: <path>` line, followed by its
own progress bar. An interactive terminal shows a native progress bar labeled with
its position in the batch and filename. It advances through processed audio
seconds, including silent windows. When duration metadata is available, it shows
percentage and estimated time remaining; otherwise it shows processed seconds
and elapsed time. Bars are written to stderr and disabled automatically when
stderr is redirected. Verbose logs and errors do not overwrite the progress bar.

After model resolution or downloading, a separate preparation indicator shows
elapsed time while the selected runtime prepares Whisper.
Preparation has no reliable compilation percentage here, so this indicator marks
completion only when the runtime is ready. With redirected stderr, a plain
preparation message is printed instead of the live bar.

Recursively transcribe audio/video files inside one or more directories:

```powershell
.\local-ai-transcribe.exe -R "C:\Videos"
.\local-ai-transcribe.exe --recursive "C:\Videos" "D:\Recordings"
```

Recursive mode requires directories and searches their subdirectories in stable
order. It selects common media extensions case-insensitively (including MP4,
MKV, MOV, AVI, WebM, WAV, MP3, M4A, AAC, FLAC, Ogg, and Opus), ignoring subtitles,
images, and other files. Codec support and the presence of an audio track are
checked during decoding. AAC supports ADTS, LOAS/LATM, and MPEG-4 audio. The run log
identifies rejected packets by stream and available byte offset and timestamp.
The decoder can skip isolated invalid packets and stops after eight consecutive rejections.
Symbolic links within input directories are not followed, and
overlapping roots do not transcribe the same path twice. An unreadable directory
or a scan with no eligible files is reported before loading a model. Direct file
inputs remain supported without `-R`, regardless of their extension.

Each discovered file gets its selected `.srt` or `.txt` beside it. With `--output-dir`, outputs use
that single directory; matching basenames share an output, so later files are
skipped once that output contains text.

The desktop and recursive runs check adjacent transcripts of the selected format.
A completed checkpoint skips the file before model setup. A partial checkpoint
restores the processed media time, cue count and last cue end. The checkpoint
records paths through fingerprints, sizes, modification times, and samples of
the beginning and end of both files. Keep it beside the transcript.

New TXT files begin with three comment lines recording the source filename,
processed-through media timestamp, application version, model, device and audio
settings. The timestamp advances through speech and silence. The model and
settings describe the run that created the header. The app can recover from
this timestamp when the checkpoint is missing and the header matches the source
and its duration. Transcript text follows a blank line.

For older outputs, a strictly ordered SRT can resume at its last cue end when
the duration is known. A TXT can use a matching SRT companion. Otherwise the app
retranscribes from the beginning and compares each existing TXT line with the
recognized segments before appending. A mismatch preserves the original text.
Imported files must be ordinary files, with bounded lines and size, and at least
as recent as the source. Unverified checkpoints are skipped. The decoder reads
forward to the resume point and skips inference for that prefix.

When you name a file directly, the CLI asks before replacing a nonempty
transcript unless it can resume from a matching partial checkpoint.

```text
File exists: videos/movie.srt
Overwrite? (Y/n)
```

Press Enter or answer `y` / `yes` to replace it, or `n` / `no` to skip that input
and continue the batch. Skipping is not an error. If no answer can be read, the
file is skipped. Use `-y` / `--yes` to overwrite explicit file outputs without asking:

```powershell
.\local-ai-transcribe.exe "C:\Videos\movie.mp4" --yes
```

Explicit overwrites use a same-directory temporary file. Completed runs publish
the replacement, and an intentional stop saves the transcribed portion with its
resume point. An ordinary failure during a fresh replacement preserves the
original. Appending a verified continuation preserves the existing prefix.

To place subtitles in a separate directory:

```powershell
.\local-ai-transcribe.exe movie.mp4 --output-dir subtitles
```

This writes `subtitles/movie.srt`. Exit status is zero only when every input
succeeds; otherwise it is the first file error code, or a model/setup error.
Ctrl+C exits with status 130. Files with no detected speech return an error
without leaving an empty output file.

## Convert existing subtitles to text

The native `srt2txt` companion (`srt2txt.exe` on Windows) runs without Python. It
removes cue numbers, time codes, and basic SRT styling, and joins wrapped caption
lines into one text line per cue. Numeric captions are preserved.

```powershell
.\srt2txt.exe movie.srt
.\srt2txt.exe movie.srt -o movie.txt
.\srt2txt.exe "C:\Videos"
```

On Linux use `./srt2txt` with the same arguments. These commands replace
`python srt2txt.py`; the Python workflow is archived on
[`old/python-prototype`](https://github.com/dyne/local-ai-transcribe/tree/old/python-prototype).
Build the companion with `cmake --build <build-dir> --target srt2txt`
after configuring CMake. Its native tests run through CTest on all supported platforms.

For a single file, text is printed to stdout unless `-o` specifies a UTF-8 output
file. Empty outputs are replaced; non-empty outputs are preserved.

Passing a folder automatically finds `.srt` files recursively, including uppercase
extensions, and creates a matching `.txt` beside each one. Non-empty `.txt` files
are skipped without asking; empty ones are replaced. Conversion continues after
individual file errors and returns a nonzero exit status if any fail. `-o` is only
available for single-file conversion. The converter is included in release archives.

## Long recordings and slow runs

The native FFmpeg decoder reads **only the first audio stream**; video frames are
not decoded. Supported formats depend on its bundled codecs. Files are processed
sequentially using a single shared Whisper runtime.

Audio is decoded in windows of **up to 30 seconds**, denoised and checked for speech,
then resampled to mono float32 at 16 kHz for inference. Cues are written as each
window completes. Memory use for decoded audio and subtitle output stays bounded
by the window size, rather than growing with the duration of the recording.
Digital silence bypasses denoising and inference. If noise reduction encounters
invalid arithmetic or non-finite output, the original valid audio is used for
speech detection and transcription instead; `--verbose` reports the fallback.
There is no application-level file-size or duration limit; codec/container
support, available disk space, and processing time still apply.

Whisper's segment timestamps are shifted onto the original media timeline,
including audio/video start offsets and timestamp gaps. Silent windows advance
the timeline even when no inference runs. The decoder looks ahead by up to one
second and uses the latest qualifying 100 ms pause near the end of each window.
This keeps more speech in each Whisper call when several pauses are available.
When the final window would be very short, it moves the cut earlier to give
Whisper contiguous audio. Source samples occur once, and timestamp gaps and
sample-rate changes start a new run.
SRT hours can exceed 24 for multi-day recordings.

To investigate slow runs, click the desktop status line or run the CLI
with `--verbose`. The desktop log summarizes Whisper calls and time by stage at the
end of the run. It warns when a measurement lasting at least 20 seconds runs
below 0.4x and the legacy Windows app spends at least 80% of that time inside an NPU generation
call. This measures application wall time. Both the
CLI and desktop report damaged audio flagged by FFmpeg and unexpectedly early
audio endings when a reliable stream length is available. For comparisons with the archived Python
CLI, use the same file, device, model snapshot, language, 30-second limit and
silence setting, a warm compilation cache, and a fresh output destination.

```powershell
.\local-ai-transcribe.exe long-recording.mp4 --verbose
.\local-ai-transcribe.exe long-recording.mp4 --chunk-seconds 15
```

`--chunk-seconds` must be greater than 0 and at most 30. Window boundaries can
split speech and lose context, and subtitle accuracy depends on the model and
recording. These are model-predicted segment times, not forced alignment or
word-level timestamps. Use `--no-silence-detect` if speech detection rejects quiet
or sparse speech; this also disables noise reduction.

VAD defaults to mode `1` and a minimum speech ratio of `0.02`, favoring retention
of quiet or sparse dialogue. Override these with `--vad-mode` and
`--vad-min-speech-ratio` when needed.

## Models and devices

```powershell
.\local-ai-transcribe.exe --device list
.\local-ai-transcribe.exe movie.mp4 --device CPU
.\local-ai-transcribe.exe movie.mp4 --model .\ggml-tiny.bin --offline
```

The desktop and CLI try **NPU → GPU → CPU**. Use `--device list` to see
available device types or `--device GPU,CPU` to restrict the order.
Only initialization failures allow retries. A bad model, a cache error or
cancellation stops setup. The run log records the loader and device attempts.

| Hardware | Automatic selection |
| --- | --- |
| Windows x64, supported Intel NPU | OpenVINO GenAI with Whisper Large v3 Turbo INT8 |
| Windows x64, Intel GPU | OpenVINO GenAI with the same export. Multiple Intel GPUs are ordered by reported INT8 throughput when available. |
| Windows x64, dedicated Vulkan GPU | whisper.cpp with Vulkan, preferred over acquiring a new Intel GPU export. A compatible OpenVINO cache takes precedence on Intel. |
| macOS, Apple Silicon or Intel | whisper.cpp with Metal on supported GPUs and Accelerate for CPU work |
| Linux | The static release uses whisper.cpp on CPU. Native builds with the Vulkan SDK can use Vulkan. |
| CPU | Reuse a compatible Windows OpenVINO export when possible, otherwise use whisper.cpp. |

GGML is a file format for Whisper weights. The default whisper.cpp model is
multilingual Large v3 Turbo (1.62 GB). On a cold GPU with less than the
estimated 3000 MiB free, the app prefers Tiny (77.7 MB) if its estimated
273 MiB fits. These are selection hints. They cannot guarantee speed or fit.

Windows recognizes complete Turbo INT8 and Tiny FP16 OpenVINO exports beside
the app or in the shared Hugging Face cache. To use another complete export,
pass its directory or an `OpenVINO/repo` with `--model`. No conversion is
needed. The desktop offers a choice when a compatible older model is present
and a recommended download is available. Offline mode uses cached weights
without asking for an upgrade. Explicit models keep their format and identity
even on fallback. No online update check runs.

`HF_TOKEN` is supported. `--offline` forbids downloads and fails on a miss.
See [GGML identities and cache behavior](tests/reference/ggml-models.md).
Compiled OpenVINO state remains separate under
`%LOCALAPPDATA%\local-ai-transcribe\cache\openvino\<device>`.
The retained `legacy-windows` build still defaults to Tiny on GPU and CPU.
Device visibility and pipeline initialization alone cannot establish
encoder or decoder placement. Hardware qualification remains human-owned.

Options include `--language`, `-R` / `--recursive`, `--no-silence-detect`, the
`--vad-*` controls, and `--verbose`. The Whisper task is always `transcribe`;
translation is not exposed. Segment timestamps are always enabled for SRT output.
Use a multilingual model for non-English transcription; the NPU default uses large-v3-turbo.
Run `--help` for all options.

## Migration from Python

Replace `python local-ai-transcribe.py` with the native executable and retain the
same file paths and options. Replace `python srt2txt.py` with `srt2txt`. On Windows:

```powershell
.\local-ai-transcribe.exe movie.mp4
.\local-ai-transcribe.exe -R "C:\Videos" --format txt --offline
.\srt2txt.exe movie.srt -o movie.txt
.\srt2txt.exe "C:\Videos"
```

The Linux source build can preview the same media and run the standalone converter:

```sh
./local-ai-transcribe movie.mp4
./local-ai-transcribe -R "$HOME/Videos" --format txt
./srt2txt movie.srt -o movie.txt
./srt2txt "$HOME/Videos"
```

The `--offline` examples require a previously cached or local model. The native
commands retain recursive discovery, overwrite prompts, SRT/TXT formats, device
selection, model selection and output-directory options. `--profile` uses the
native in-process sampler.

The Python application, PyInstaller files, Python tests and reference capture
tools are preserved on the
[`old/python-prototype`](https://github.com/dyne/local-ai-transcribe/tree/old/python-prototype)
branch. Historical reference reproduction belongs in a separate checkout of
that branch and its Python 3.11 environment.
