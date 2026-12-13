"""Capture small FFmpeg/PyAV frame fixtures; reference job only, never native tests."""
from __future__ import annotations

import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys

import av
import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from local_ai.slices.voice.shared.media_decode import decode_audio_frame


def capture(output: Path) -> None:
    output.mkdir(parents=True, exist_ok=True)
    # 1153 samples creates a codec tail and includes integer endpoints/midpoints.
    source = output / "source.f64"
    source.write_bytes(b"".join(struct.pack("<dd", a, b) for a, b in
        [(-1.0, 1.0), (0.0, 0.0), (0.75, -0.5), (1.5, 1.5), (-1.5, -1.5)] * 230 +
        [(0.125, -0.25)] * 3))
    cases = []
    for name, codec, extension in [
        ("unsigned", "pcm_u8", "wav"), ("integer24", "pcm_s24le", "wav"),
        ("integer32", "pcm_s32le", "wav"), ("float32", "pcm_f32le", "wav"),
        ("float64", "pcm_f64le", "wav"), ("delayed-aac", "aac", "m4a"),
        ("delayed-wma", "wmav2", "asf"),
    ]:
        media = output / f"{name}.{extension}"
        subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "f64le", "-ar", "16000", "-ac", "2",
                        "-i", str(source), "-c:a", codec, str(media)], check=True)
        frames = []
        waveform = bytearray()
        drained_frames = 0
        with av.open(str(media)) as container:
            for packet in container.demux(audio=0):
                for frame in packet.decode():
                    mono = decode_audio_frame(frame)
                    waveform.extend(mono.astype("<f4").tobytes())
                    frames.append({"samples": len(mono), "rate": frame.sample_rate,
                                   "format": frame.format.name})
                    drained_frames += int(packet.size == 0)
        raw = output / f"{name}.f32"
        raw.write_bytes(waveform)
        cases.append({"id": name, "file": media.name, "waveform": raw.name, "frames": frames,
                      "drained_frames": drained_frames,
                      "media_sha256": hashlib.sha256(media.read_bytes()).hexdigest(),
                      "waveform_sha256": hashlib.sha256(waveform).hexdigest()})
    # Two tracks with different values/default dispositions test first, not best.
    media = output / "first-stream.mkv"
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "lavfi", "-i",
                    "aevalsrc=0.25:s=16000:d=0.08", "-f", "lavfi", "-i",
                    "aevalsrc=0.75:s=16000:d=0.08", "-map", "0:a", "-map", "1:a",
                    "-c:a", "pcm_f32le", "-disposition:a:0", "0", "-disposition:a:1", "default",
                    str(media)], check=True)
    with av.open(str(media)) as container:
        decoded = [(frame, decode_audio_frame(frame)) for frame in container.decode(audio=0)]
    raw = output / "first-stream.f32"
    raw.write_bytes(b"".join(mono.astype("<f4").tobytes() for _, mono in decoded))
    cases.append({"id": "first-stream", "file": media.name, "waveform": raw.name,
                  "frames": [{"samples": len(mono), "rate": frame.sample_rate,
                              "format": frame.format.name} for frame, mono in decoded],
                  "media_sha256": hashlib.sha256(media.read_bytes()).hexdigest(),
                  "waveform_sha256": hashlib.sha256(raw.read_bytes()).hexdigest()})
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "lavfi", "-i",
                    "color=size=16x16:duration=0.04", "-an", "-c:v", "ffv1",
                    str(output / "no-audio.mkv")], check=True)
    source.unlink()
    (output / "frames.json").write_text(json.dumps({"oracle": "v2.2.0 decode_audio_frame",
        "pyav": av.__version__, "ffmpeg": {k: list(v) for k, v in av.library_versions.items()},
        "cases": cases}, indent=2) + "\n")


def capture_multichannel(output: Path) -> None:
    manifest_path = output / "frames.json"
    manifest = json.loads(manifest_path.read_text())
    for bits, magnitude in [(32, 1e8), (64, 1e17)]:
        name = f"packed-float{bits}-7.1"
        source = output / f"{name}.raw"
        values = [magnitude, -magnitude, 1, 1, -magnitude, magnitude, 1, 1]
        source.write_bytes(struct.pack("<" + ("f" if bits == 32 else "d") * 8, *values) * 64)
        media = output / f"{name}.wav"
        subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", f"f{bits}le", "-ar", "16000",
                        "-ch_layout", "7.1", "-i", str(source), "-c:a", f"pcm_f{bits}le",
                        str(media)], check=True)
        frames = []
        waveform = bytearray()
        with av.open(str(media)) as container:
            for frame in container.decode(audio=0):
                mono = decode_audio_frame(frame)
                assert np.all(mono == 0.5), "Frozen contiguous channel mean changed"
                waveform.extend(mono.astype("<f4").tobytes())
                frames.append({"samples": len(mono), "rate": frame.sample_rate,
                               "format": frame.format.name})
        raw = output / f"{name}.f32"
        raw.write_bytes(waveform)
        manifest["cases"] = [case for case in manifest["cases"] if case["id"] != name]
        manifest["cases"].append({"id": name, "file": media.name, "waveform": raw.name,
            "frames": frames, "media_sha256": hashlib.sha256(media.read_bytes()).hexdigest(),
            "waveform_sha256": hashlib.sha256(waveform).hexdigest()})
        source.unlink()
    manifest["numpy"] = np.__version__
    manifest_path.write_text(json.dumps(manifest, indent=2) + "\n")


if __name__ == "__main__":
    destination = Path(sys.argv[1])
    if "--multichannel-only" not in sys.argv:
        capture(destination)
    capture_multichannel(destination)
