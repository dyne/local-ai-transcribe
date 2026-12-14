"""Capture additional adapter-only cases through unchanged v2.2.0; no model.

Run with the reference Python 3.11 environment from the repository root.
Native CMake/CTest only reads the committed results and never runs this script.
"""
from __future__ import annotations

import hashlib
import json
from pathlib import Path
import subprocess
import sys

import numpy as np

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from local_ai.slices.voice.shared import audio_processing as ap

ORACLE = "3e86d0db23a8f42580f4ea04369cd675ec6446da"
FIXTURES = ROOT / "tests/fixtures"
OUTPUT = FIXTURES / "preprocess"


def sha(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main() -> None:
    if sys.version_info[:2] != (3, 11):
        raise RuntimeError("The reference requires Python 3.11")
    subprocess.run(["git", "diff", "--exit-code", ORACLE, "--", "local_ai"],
                   cwd=ROOT, check=True, stdout=subprocess.DEVNULL)
    OUTPUT.mkdir(exist_ok=True)
    oracle = FIXTURES / "reference/oracle"
    np.fromfile(oracle / "stereo-44100-0-decoded.f32", dtype="<f4")[:1001].tofile(
        OUTPUT / "tail-44100.input.f32")
    np.array([np.nan, np.inf, -np.inf, .25, -.25], dtype="<f4").tofile(
        OUTPUT / "nonfinite.input.f32")
    cases = [
        ("custom-all", True, dict(vad_mode=3, min_speech_frames=8, min_speech_ratio=.15,
                                 min_utterance_ms=240, hangover_ms=90),
         [("../reference/oracle/speech-0-decoded.f32", 16000, 0., 6.)]),
        ("skip-then-44100", True, {},
         [("../reference/oracle/silence-0-decoded.f32", 16000, 2., 13.25),
          ("../reference/oracle/stereo-44100-0-decoded.f32", 44100, 7.25, 13.25)]),
        ("reset-first", True, dict(min_utterance_ms=210),
         [("../reference/oracle/hangover-0-decoded.f32", 16000, 0., 6.)]),
        ("reset-second", True, dict(min_utterance_ms=210),
         [("../reference/oracle/hangover-1-decoded.f32", 16000, 0., .21)]),
        ("tail-bypass-44100", False, {}, [("tail-44100.input.f32", 44100, 9.5, None)]),
        ("nonfinite-bypass", False, {}, [("nonfinite.input.f32", 8000, -0.5, None)]),
    ]
    records = []
    for name, enabled, settings, inputs in cases:
        pp = ap.create_audio_preprocessor(enabled, **settings)
        windows = []
        for i, (filename, rate, start, total) in enumerate(inputs):
            source = OUTPUT / filename
            audio = np.fromfile(source, dtype="<f4")
            gated = ap.preprocess_audio(audio, rate, pp, False, 0, lambda *_: None)
            final, _ = ap.ensure_sample_rate(gated, rate, False, 0, lambda *_: None)
            target = OUTPUT / f"{name}-{i}.output.f32"
            final.astype("<f4").tofile(target)
            stats = ({k: getattr(pp, k) for k in ("last_speech_frames", "last_total_frames",
                     "last_max_run", "last_was_hangover", "hangover_frames")} if pp else None)
            windows.append(dict(rate=rate, start=start, duration=audio.size / rate, total=total,
                                kept=bool(final.size), stats=stats, stages=dict(
                                    decoded=dict(file=filename, samples=int(audio.size), sha256=sha(source)),
                                    resampled=dict(file=target.name, samples=int(final.size), sha256=sha(target)))))
        records.append(dict(id=name, silence_detect=enabled, vad=settings, windows=windows))
    metadata = dict(oracle=ORACLE, source=sha(ROOT / "local_ai/slices/voice/shared/audio_processing.py"),
                    reference_environment="../reference/oracle/environment.json",
                    generator="tools/reference/capture_preprocess.py", cases=records)
    (OUTPUT / "results.json").write_text(json.dumps(metadata, indent=2, sort_keys=True) + "\n")
    print(f"Captured {len(records)} adapter cases / {sum(len(c['windows']) for c in records)} windows")


if __name__ == "__main__":
    main()
