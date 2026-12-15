## Transcription fix

Very short decoded audio windows now receive silence padding before they reach
Whisper. This prevents a short tail in a file such as an Opus/WebM recording
from aborting the transcript. Subtitle times still use the original audio.

This release includes the Windows x64 ZIP and its SHA-256 checksum. Extract the
ZIP before running the executable. Linux source builds provide model-free media
preview for development. Whisper inference and model downloads run on Windows.
