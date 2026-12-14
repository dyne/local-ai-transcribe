"""Capture timestamp/policy edge cases with the unchanged v2.2.0 Python code.

Run with Python 3.11 from the repository root. Native tests only read the JSON;
neither an interpreter nor a model is needed to replay it.
"""
from __future__ import annotations

import copy
import hashlib
import io
import json
from pathlib import Path
import sys
from types import SimpleNamespace

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from local_ai.slices.voice.shared.audio_processing import AudioPreprocessor
from local_ai.slices.voice.shared.transcript_policy import should_suppress_transcript
from local_ai.slices.voice.transcribe_file.subtitles import SubtitleCue, SrtWriter, TxtWriter, result_to_cues

VAD = dict(min_speech_frames=3, min_speech_ratio=0.2, min_utterance_ms=180)
STATS = dict(last_speech_frames=2, last_total_frames=10, last_max_run=2, last_was_hangover=False)


def number(value):
    return float(value) if isinstance(value, str) else value


def window(text="hello", segments=None, *, offset=0, duration=3, stats=None, vad=None, enabled=True, kept=True):
    return dict(text=text, segments=segments if segments is not None else [[0, 1, text]],
                start=offset, duration=duration, stats=dict(STATS if stats is None else stats),
                vad=dict(VAD if vad is None else vad), silence_detect=enabled, kept=kept)


def capture(case):
    case = copy.deepcopy(case)
    case["expected"] = {}
    for kind, Writer in (("srt", SrtWriter), ("txt", TxtWriter)):
        output = io.StringIO()
        writer = Writer(output)
        error = None
        try:
            if "raw_cues" in case:
                for a, b, text in case["raw_cues"]:
                    writer.write(SubtitleCue(number(a), number(b), text))
            else:
                for w in case["windows"]:
                    if not w["kept"]:
                        continue
                    pp = AudioPreprocessor(nr=object(), vad=object(), vad_mode=1, hangover_ms=300, **w["vad"], **w["stats"]) if w["silence_detect"] else None
                    suppressed = should_suppress_transcript(w["text"].strip(), pp)
                    w["suppressed"] = suppressed
                    if suppressed:
                        continue
                    result = SimpleNamespace(texts=[w["text"]], chunks=[SimpleNamespace(start_ts=number(a), end_ts=number(b), text=t) for a, b, t in w["segments"]])
                    for cue in result_to_cues(result, offset=w["start"], duration=w["duration"]):
                        writer.write(cue)
        except (ValueError, OverflowError) as exc:
            error = str(exc)
        case["expected"][kind] = dict(bytes=output.getvalue(), count=writer.count, error=error)
    return case


def cases():
    cases = []
    def add(name, *windows):
        cases.append(dict(id=name, windows=list(windows)))
    for word in (".", ",", "?", "!", "...", "you", "uh", "um", "hmm", "hm", " ( [ ? ] ) ", "\u3000YoU\u00a0"):
        add("weak-" + str(len(cases)), window(word))
    add("not-common", window("thank you"))
    add("unicode-punctuation-not-common", window("…", stats={**STATS, "last_was_hangover": True}))
    add("hangover", window("UH", stats={**STATS, "last_speech_frames": 80, "last_total_frames": 100, "last_max_run": 70, "last_was_hangover": True}))
    add("strong", window("you", stats={**STATS, "last_speech_frames": 80, "last_total_frames": 100, "last_max_run": 70}))
    add("bypass", window("you", enabled=False, stats={**STATS, "last_was_hangover": True}))
    add("zero-counter", window("you", stats={**STATS, "last_total_frames": 0, "last_was_hangover": True}))
    add("ratio-boundary", window("um", stats={**STATS, "last_speech_frames": 7, "last_total_frames": 25, "last_max_run": 7}))
    add("ratio-above", window("um", stats={**STATS, "last_speech_frames": 7, "last_total_frames": 24, "last_max_run": 7}))
    add("run-duration-boundary", window("hm", stats={**STATS, "last_speech_frames": 8, "last_max_run": 4}))
    add("run-above", window("hm", stats={**STATS, "last_speech_frames": 8, "last_max_run": 5}))
    add("duration-above", window("hm", stats={**STATS, "last_speech_frames": 9, "last_max_run": 4}))
    add("configured-thresholds", window("uh", vad=dict(min_speech_frames=1, min_speech_ratio=0, min_utterance_ms=0)))
    add("ceil-utterance", window("uh", vad=dict(min_speech_frames=0, min_speech_ratio=0.7, min_utterance_ms=31), stats={**STATS, "last_speech_frames": 3, "last_max_run": 3}))
    add("whole-window-policy", window("real speech", [[0, 1, "you"], [1, 2, "real speech"]], stats={**STATS, "last_was_hangover": True}))
    add("policy-before-mapping", window("you", []))
    whitespace = "".join(chr(c) for c in [*range(9, 14), *range(0x1c, 0x21), 0x85, 0xa0, 0x1680, *range(0x2000, 0x200b), 0x2028, 0x2029, 0x202f, 0x205f, 0x3000])
    add("unicode-whitespace", window("speech", [[0, 1, whitespace + "héllo" + whitespace + "世界🙂" + whitespace], [1, 2, "\u200bzero\ufeffwidth"], [2, 3, whitespace]]))
    add("clamp-open", window(segments=[[-2, 1, "start"], [1, -1, "open"], [4, 5, "past"], [0, 1, " "]], duration=2))
    add("any-negative-end-open", window(segments=[[0.5, -0.01, "open"]], offset=3600))
    add("negative-offset", window(segments=[[0, 0.25, "gone"], [0, 1, "clip"]], offset=-0.5))
    add("reversed-zero-intervals", window(segments=[[1, 1, "zero"], [2, 1, "reversed"], [0, 1, "kept"]]))
    add("missing-timestamps", window("hello", []))
    add("empty-result", window("", []))
    add("whitespace-result", window(whitespace, []))
    for value in ("nan", "inf", "-inf"):
        for field in (0, 1):
            segment = [0, 1, "bad"]
            segment[field] = value
            add("nonfinite-" + str(len(cases)), window(segments=[[0, 1, "valid before bad"], segment]))
    add("empty-nonfinite-ignored", window("", [["nan", "inf", whitespace]]))
    add("skipped-source-clock", window("", [], offset=0, duration=30, kept=False), window("later", offset=3600, duration=2))
    add("same-window-counters", window("you", stats={**STATS, "last_speech_frames": 90, "last_total_frames": 100, "last_max_run": 90}), window("you", offset=3, stats={**STATS, "last_was_hangover": True}), window("real speech", offset=6))
    add("long-duration", window("long", offset=100 * 3600, duration=3600, segments=[[1.2345, -1, "100 hours"]]))
    add("rounding-overlap", window(segments=[[0.0005, 0.0015, "ties"], [0.0015, 0.0025, "sub-ms"], [0.0025, 0.0035, "ties again"], [0, 0.002, "already ended"], [0.9996, 2.1, "one second"], [2, 3, "overlap"]]))
    cases.append(dict(id="raw-writer", raw_cues=[[-1, -0.1, "negative"], [-1, 0.0015, " clip "], [0.0025, 0.0035, "hello\nworld"], [0.0045, 0.0055, "\u00a0"], [1, 2, " repeated "], [2, 3, " repeated "]]))
    return [capture(case) for case in cases]


if __name__ == "__main__":
    sources = {
        "local_ai/slices/voice/shared/transcript_policy.py": "e844f5f0b8b3d4d7a30dc21873fcf3f8887298fe04e4af56c80239e4a457ad03",
        "local_ai/slices/voice/transcribe_file/subtitles.py": "cd8548c4e24adbc6ddef6e74d213018568a3806e2aa5c44408f821849b7bc28a",
    }
    for path, digest in sources.items():
        if hashlib.sha256((ROOT / path).read_bytes()).hexdigest() != digest:
            raise RuntimeError(f"Reference module differs from v2.2.0: {path}")
    if sys.version_info[:2] != (3, 11):
        raise RuntimeError("Capture requires Python 3.11")
    document = dict(oracle="3e86d0db23a8f42580f4ea04369cd675ec6446da", python="3.11",
                    sources=sources, cases=cases())
    output = ROOT / "tests/fixtures/transcript/cases.json"
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(json.dumps(document, indent=2, ensure_ascii=False, allow_nan=False) + "\n", encoding="utf-8")
    print(f"Captured {len(document['cases'])} cases in {output}")
