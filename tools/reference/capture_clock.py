"""Freeze synthetic window-clock cases through the unchanged v2 iterator."""
from __future__ import annotations

import hashlib
import json
from pathlib import Path
import sys
from types import SimpleNamespace

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from local_ai.slices.voice.shared.media_decode import iter_media_chunks


class Frame:
    def __init__(self, rate, time, count, value):
        self.sample_rate, self.time = rate, time
        self.audio = np.full(count, value, dtype=np.float32)
        self.layout = SimpleNamespace(nb_channels=1)

    def to_ndarray(self):
        return self.audio


class Container:
    def __init__(self, origin, frames, duration):
        self.start_time, self.frames, self.duration = int(origin * 1_000_000), frames, duration

    def __enter__(self):
        return self

    def __exit__(self, *args):
        pass

    def decode(self, audio):
        assert audio == 0
        return iter(self.frames)


def capture(output):
    output.mkdir(parents=True, exist_ok=True)
    cases = [
        ("partial-split", 1, 0, None, [(4, None, 11, .25)]),
        ("origin-gap", 30, 5, 50_000_000, [(4, 7, 2, .25), (4, 12, 2, .5)]),
        ("missing-pts-rate", 30, 5, None, [(4, 7, 4, .25), (4, None, 4, .5), (8, None, 4, .75)]),
        ("initial-missing-pts", 1, 5, None, [(4, None, 4, .25), (4, None, 2, .5)]),
        ("threshold-10ms", 30, 0, None,
         [(1000, 0, 1, .25), (1000, .011, 1, .5), (1000, .022001, 1, .75)]),
        ("threshold-one-sample", 30, 0, None,
         [(4, 0, 1, .25), (4, .5, 1, .5), (4, 1.00001, 1, .75)]),
        ("backward-gap", 30, 0, None, [(4, 5, 2, .25), (4, 2, 2, .5)]),
        ("negative-start", 1, 5, None, [(4, 4, 6, .25)]),
        ("fractional-ceiling", .1, 0, None, [(3, None, 3, .25)]),
        ("rate-transition", .001, 0, None, [(44100, None, 45, .25), (48000, None, 49, .5)]),
        ("empty-skipped", 1, 0, 2_000_000, [(0, None, 0, .25), (4, None, 8, .5)]),
    ]
    index = []
    def token(value):
        return "none" if value is None else repr(value)
    for name, seconds, origin, duration, descriptions in cases:
        frames = [Frame(*description) for description in descriptions]
        container = Container(origin, frames, duration)
        windows = list(iter_media_chunks(Path("synthetic"), chunk_seconds=seconds,
                                        open_container=lambda path: container))
        lines = [f"{seconds} {origin} {token(None if duration is None else duration / 1e6)}", str(len(frames))]
        for frame in frames:
            lines.append((f"{frame.sample_rate} {token(frame.time)} {frame.audio.size} " +
                         " ".join(repr(float(sample)) for sample in frame.audio)).rstrip())
        lines.append(str(len(windows)))
        for window in windows:
            lines.append(f"{window.sample_rate} {window.start_seconds!r} {token(window.total_seconds)} " +
                         f"{window.audio.size} " + " ".join(repr(float(sample)) for sample in window.audio))
        path = output / f"{name}.txt"
        path.write_text("\n".join(lines) + "\n")
        index.append({"id": name, "file": path.name, "sha256": hashlib.sha256(path.read_bytes()).hexdigest()})
    (output / "index.json").write_text(json.dumps({"oracle": "v2.2.0 iter_media_chunks", "cases": index}, indent=2) + "\n")


if __name__ == "__main__":
    capture(Path(sys.argv[1]))
