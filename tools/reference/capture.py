"""Capture the unchanged v2.2.0 oracle; never import this in the native build.

Run from the repository root with Python 3.11. See README.md beside this file.
"""
from __future__ import annotations

import argparse
from dataclasses import asdict
import hashlib
import importlib.metadata
import io
import json
from pathlib import Path
import platform
import subprocess
import sys
from types import SimpleNamespace
import wave

import av
import numpy as np

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from local_ai.infrastructure.openvino.whisper import _create_pipeline
from local_ai.slices.voice.shared import audio_processing as ap
from local_ai.slices.voice.shared.media_decode import decode_audio_frame, iter_media_chunks
from local_ai.slices.voice.shared.transcript_policy import result_to_text, should_suppress_transcript
from local_ai.slices.voice.transcribe_file.subtitles import SrtWriter, TxtWriter, result_to_cues

ORACLE = "3e86d0db23a8f42580f4ea04369cd675ec6446da"
CORPUS = ROOT / "tests/fixtures/reference"


def sha(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def dump(path: Path, value: object) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value, indent=2, sort_keys=True) + "\n", encoding="utf-8")


def write_wave(path: Path, audio: np.ndarray, rate: int) -> None:
    with wave.open(str(path), "wb") as stream:
        stream.setnchannels(1 if audio.ndim == 1 else audio.shape[1])
        stream.setsampwidth(2)
        stream.setframerate(rate)
        stream.writeframes((np.clip(audio, -1, 1) * 32767).astype("<i2").tobytes())


def make_corpus(source: Path) -> None:
    """Materialize all inputs; future captures require no network or synthesizer."""
    CORPUS.mkdir(parents=True, exist_ok=True)
    speech, rate = ap.read_wav_mono_float32(source)
    if rate != 16000:
        raise ValueError("Expected the pinned whisper.cpp 16 kHz sample")
    speech = speech[:6 * rate]
    rng = np.random.default_rng(20261213)
    cases = [
        ("speech", speech, rate, True, 30),
        ("silence", np.zeros(rate, np.float32), rate, True, 30),
        ("weak-noisy", speech * .025 + rng.normal(0, .003, speech.size), rate, True, 30),
        ("stereo-44100", np.stack([speech, speech * .35], axis=1), 44100, True, 30),
        ("speech-48000", speech, 48000, True, 30),
        ("unusual-11025", speech, 11025, True, 30),
        ("short-tail", speech[16000:16369], rate, True, 30),
        ("bypass", speech, rate, False, 30),
        ("hangover", np.concatenate([speech, rng.normal(0, .0001, 3360)]), rate, True, 6),
    ]
    records = []
    for name, audio, output_rate, enabled, window in cases:
        if output_rate != rate:
            audio = (np.stack([ap.resample_audio_linear(audio[:, i], rate, output_rate)
                               for i in range(audio.shape[1])], axis=1)
                     if audio.ndim == 2 else ap.resample_audio_linear(audio, rate, output_rate))
        path = CORPUS / f"{name}.wav"
        write_wave(path, audio, output_rate)
        records.append(dict(id=name, file=path.name, silence_detect=enabled,
                            chunk_seconds=window, sha256=sha(path)))
        if name == "hangover":
            records[-1]["vad"] = {"min_utterance_ms": 210}
    # Matroska preserves an audio offset relative to an earlier video stream.
    offset = CORPUS / "offset.mkv"
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "lavfi", "-i",
                    "color=c=black:s=16x16:r=1:d=9", "-itsoffset", "2", "-i",
                    str(CORPUS / "speech.wav"), "-map", "0:v", "-map", "1:a",
                    "-c:v", "ffv1", "-c:a", "pcm_s16le", "-fflags", "+bitexact",
                    "-flags:v", "+bitexact", "-flags:a", "+bitexact", str(offset)], check=True)
    records.append(dict(id="offset", file=offset.name, silence_detect=True,
                        chunk_seconds=30, sha256=sha(offset)))
    dump(CORPUS / "corpus.json", dict(source=dict(
        url="https://raw.githubusercontent.com/ggml-org/whisper.cpp/v1.7.6/samples/jfk.wav",
        sha256=sha(source), license="US federal government work, public domain (17 USC 105)",
        description="John F. Kennedy inaugural address, 1961-01-20; first six seconds of sample"),
        seed=20261213, generator_ffmpeg=subprocess.check_output(
            ["ffmpeg", "-version"], text=True).splitlines()[0], cases=records))


def store_audio(output: Path, stem: str, values: np.ndarray) -> dict:
    audio = np.asarray(values, dtype="<f4").reshape(-1)
    path = output / f"{stem}.f32"
    audio.tofile(path)
    return dict(file=path.name, samples=int(audio.size), sha256=sha(path),
                peak=float(np.max(np.abs(audio))) if audio.size else 0,
                rms=float(np.sqrt(np.mean(audio.astype(np.float64) ** 2))) if audio.size else 0)


def capture(model: Path, output: Path, cache: Path) -> None:
    if sys.version_info[:2] != (3, 11):
        raise RuntimeError("The v2 oracle requires Python 3.11")
    subprocess.run(["git", "diff", "--exit-code", ORACLE, "--", "local_ai",
                    "local-ai-transcribe.py"], cwd=ROOT, check=True, stdout=subprocess.DEVNULL)
    corpus = json.loads((CORPUS / "corpus.json").read_text())
    output.mkdir(parents=True, exist_ok=False)
    cache.mkdir(parents=True, exist_ok=True)
    pipe = _create_pipeline(model, "CPU", cache)
    generation = dict(task="transcribe", language="<|en|>", return_timestamps=True)
    packages = dict(sorted((d.metadata["Name"], d.version) for d in importlib.metadata.distributions()))
    import openvino as ov
    environment = dict(python=sys.version, platform=platform.platform(), packages=packages,
                       ffmpeg_libraries=av.library_versions, device="CPU",
                       cpu=ov.Core().get_property("CPU", "FULL_DEVICE_NAME"),
                       openvino=ov.get_version(), model_repo="OpenVINO/whisper-tiny-fp16-ov",
                       model_revision=model.name, model_files={p.name: sha(p) for p in sorted(model.iterdir())
                                                              if p.is_file()},
                       generation=generation, oracle=ORACLE,
                       oracle_sources={str(p.relative_to(ROOT)): sha(p)
                                       for p in sorted((ROOT / "local_ai").rglob("*.py"))})
    dump(output / "environment.json", environment)
    results = []
    for case in corpus["cases"]:
        path = CORPUS / case["file"]
        if sha(path) != case["sha256"]:
            raise RuntimeError(f"Input changed: {path}")
        pp = ap.create_audio_preprocessor(case["silence_detect"], **case.get("vad", {}))
        frames = []
        with av.open(str(path)) as container:
            for frame in container.decode(audio=0):
                decoded = decode_audio_frame(frame)
                frames.append(dict(time=frame.time, rate=frame.sample_rate,
                                   samples=int(decoded.size), format=frame.format.name,
                                   layout=frame.layout.name,
                                   sha256=hashlib.sha256(decoded.astype("<f4").tobytes()).hexdigest()))
        srt, txt = io.StringIO(), io.StringIO()
        sw, tw = SrtWriter(srt), TxtWriter(txt)
        windows = []
        for i, chunk in enumerate(iter_media_chunks(path, chunk_seconds=case["chunk_seconds"])):
            stem = f"{case['id']}-{i}"
            stages = {"decoded": store_audio(output, stem + "-decoded", chunk.audio)}
            stages["sanitized"] = store_audio(output, stem + "-sanitized", ap.sanitize_audio(
                chunk.audio, context="decode", verbose=False, start=0, logger=lambda *_: None))
            reductions = []
            if pp:
                import noisereduce
                def reduce_noise(**kwargs):
                    reduced = noisereduce.reduce_noise(**kwargs)
                    reductions.append(np.asarray(reduced))
                    return reduced
                pp.nr = SimpleNamespace(reduce_noise=reduce_noise)
            logs = []
            processed = ap.preprocess_audio(chunk.audio, chunk.sample_rate, pp, False, 0,
                                            lambda message, *_: logs.append(message))
            if reductions:
                stages["reduced"] = store_audio(output, stem + "-reduced", reductions[0])
            stages["gated"] = store_audio(output, stem + "-gated", processed)
            audio, _ = ap.ensure_sample_rate(processed, chunk.sample_rate, False, 0, lambda *_: None)
            stages["resampled"] = store_audio(output, stem + "-resampled", audio)
            stats = ({name: getattr(pp, name) for name in (
                "last_speech_frames", "last_total_frames", "last_max_run", "last_was_hangover",
                "hangover_frames")} if pp else None)
            text, segments, cues, suppressed = None, [], [], False
            if audio.size:
                result = pipe.generate(audio.tolist(), **generation)
                text = result_to_text(result).strip()
                segments = [dict(start=float(c.start_ts), end=float(c.end_ts), text=c.text)
                            for c in result.chunks or ()]
                suppressed = should_suppress_transcript(text, pp)
                if not suppressed:
                    cues = result_to_cues(result, offset=chunk.start_seconds,
                                          duration=chunk.audio.size / chunk.sample_rate)
                    for cue in cues:
                        sw.write(cue)
                        tw.write(cue)
            windows.append(dict(start=chunk.start_seconds, rate=chunk.sample_rate,
                                duration=chunk.audio.size / chunk.sample_rate,
                                total=chunk.total_seconds, kept=bool(audio.size), stats=stats,
                                stages=stages, logs=logs, text=text, segments=segments,
                                suppressed=suppressed, cues=[asdict(cue) for cue in cues]))
        (output / f"{case['id']}.srt").write_text(srt.getvalue(), encoding="utf-8")
        (output / f"{case['id']}.txt").write_text(txt.getvalue(), encoding="utf-8")
        results.append(dict(id=case["id"], frames=frames, windows=windows,
                            srt=srt.getvalue(), txt=txt.getvalue()))
    dump(output / "results.json", results)


def compare(first: Path, second: Path, report: Path) -> None:
    a = json.loads((first / "results.json").read_text())
    b = json.loads((second / "results.json").read_text())
    if a != b:
        raise AssertionError("Discrete decisions, stage metadata, texts or serialized cues differ")
    if json.loads((first / "environment.json").read_text()) != json.loads((second / "environment.json").read_text()):
        raise AssertionError("Reference environments differ")
    expected = {stage["file"]: stage for case in a for window in case["windows"]
                for stage in window["stages"].values()}
    for directory in (first, second):
        if {p.name for p in directory.glob("*.f32")} != expected.keys():
            raise AssertionError(f"Missing or extra waveform artifacts: {directory}")
        for name, stage in expected.items():
            path = directory / name
            if sha(path) != stage["sha256"] or path.stat().st_size != stage["samples"] * 4:
                raise AssertionError(f"Waveform integrity failure: {path}")
    differences = []
    for path in sorted(first.glob("*.f32")):
        x, y = np.fromfile(path, dtype="<f4"), np.fromfile(second / path.name, dtype="<f4")
        if x.shape != y.shape:
            raise AssertionError(f"Length differs: {path.name}")
        delta = x.astype(np.float64) - y.astype(np.float64)
        if np.any(delta):
            raise AssertionError(f"Reference waveform differs: {path.name}")
        differences.append(dict(file=path.name, samples=int(x.size),
                                maximum=float(np.max(np.abs(delta))) if x.size else 0,
                                rms=float(np.sqrt(np.mean(delta ** 2))) if x.size else 0))
    dump(report, dict(cases=len(a), windows=sum(len(c["windows"]) for c in a),
                      waveform_comparisons=len(differences), max_variation=max(d["maximum"] for d in differences),
                      rms_variation=max(d["rms"] for d in differences),
                      discrete_decisions="exact", serialized_cues="exact", waveforms=differences))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    p = sub.add_parser("corpus")
    p.add_argument("source", type=Path)
    p = sub.add_parser("capture")
    p.add_argument("model", type=Path)
    p.add_argument("output", type=Path)
    p.add_argument("cache", type=Path)
    p = sub.add_parser("compare")
    p.add_argument("first", type=Path)
    p.add_argument("second", type=Path)
    p.add_argument("report", type=Path)
    args = parser.parse_args()
    if args.command == "corpus":
        make_corpus(args.source)
    elif args.command == "capture":
        capture(args.model.resolve(), args.output, args.cache)
    else:
        compare(args.first, args.second, args.report)
