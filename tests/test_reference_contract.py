"""Frozen v2 oracle replay. No inference, network, export or SDK required."""
import hashlib
import io
import json
from pathlib import Path
from types import SimpleNamespace

import numpy as np
import pytest

from local_ai.slices.voice.shared import audio_processing as ap
from local_ai.slices.voice.shared.media_decode import iter_media_chunks
from local_ai.slices.voice.shared.transcript_policy import should_suppress_transcript
from local_ai.slices.voice.transcribe_file.subtitles import SrtWriter, TxtWriter, result_to_cues
from tools.reference.capture import compare

FIXTURES = Path(__file__).parent / "fixtures/reference"
ORACLE = FIXTURES / "oracle"
CORPUS = json.loads((FIXTURES / "corpus.json").read_text())
RESULTS = {case["id"]: case for case in json.loads((ORACLE / "results.json").read_text())}
BOUNDS = json.loads((FIXTURES / "acceptance.json").read_text())


@pytest.mark.parametrize("case", CORPUS["cases"], ids=lambda case: case["id"])
def test_frozen_waveforms_and_decisions(case):
    path = FIXTURES / case["file"]
    assert hashlib.sha256(path.read_bytes()).hexdigest() == case["sha256"]
    pp = ap.create_audio_preprocessor(case["silence_detect"], **case.get("vad", {}))
    chunks = list(iter_media_chunks(path, chunk_seconds=case["chunk_seconds"]))
    expected = RESULTS[case["id"]]["windows"]
    assert len(chunks) == len(expected)
    for chunk, window in zip(chunks, expected):
        assert (chunk.sample_rate, chunk.start_seconds, chunk.total_seconds) == (
            window["rate"], window["start"], window["total"])
        processed = ap.preprocess_audio(chunk.audio, chunk.sample_rate, pp, False, 0, lambda *_: None)
        final, _ = ap.ensure_sample_rate(processed, chunk.sample_rate, False, 0, lambda *_: None)
        assert bool(final.size) == window["kept"]
        if pp:
            assert {key: getattr(pp, key) for key in window["stats"]} == window["stats"]
        for stage, actual in (("decoded", chunk.audio), ("gated", processed), ("resampled", final)):
            metadata = window["stages"][stage]
            frozen = np.fromfile(ORACLE / metadata["file"], dtype="<f4")
            assert frozen.size == actual.size == metadata["samples"]
            error = actual.astype(np.float64) - frozen.astype(np.float64)
            if error.size:
                assert np.max(np.abs(error)) <= BOUNDS["samples"]["maximum_absolute_error"]
                assert np.sqrt(np.mean(error ** 2)) <= BOUNDS["samples"]["rms_error"]


@pytest.mark.parametrize("case", CORPUS["cases"], ids=lambda case: case["id"])
def test_frozen_segments_serialize_on_original_clock(case):
    srt, txt = io.StringIO(), io.StringIO()
    sw, tw = SrtWriter(srt), TxtWriter(txt)
    pp = ap.create_audio_preprocessor(case["silence_detect"], **case.get("vad", {}))
    reference = RESULTS[case["id"]]
    for window in reference["windows"]:
        if not window["kept"]:
            continue
        if pp:
            for key, value in window["stats"].items():
                setattr(pp, key, value)
        suppressed = should_suppress_transcript(window["text"], pp)
        assert suppressed == window["suppressed"]
        if not suppressed:
            segments = [SimpleNamespace(start_ts=s["start"], end_ts=s["end"], text=s["text"])
                        for s in window["segments"]]
            result = SimpleNamespace(text=window["text"], chunks=segments)
            for cue in result_to_cues(result, offset=window["start"], duration=window["duration"]):
                sw.write(cue)
                tw.write(cue)
    assert srt.getvalue() == reference["srt"] == (ORACLE / f"{case['id']}.srt").read_text()
    assert txt.getvalue() == reference["txt"] == (ORACLE / f"{case['id']}.txt").read_text()


def test_waveform_manifest_is_complete_and_intact(tmp_path):
    compare(ORACLE, ORACLE, tmp_path / "comparison.json")
    result = json.loads((tmp_path / "comparison.json").read_text())
    assert result["cases"] == len(CORPUS["cases"])
    assert result["waveform_comparisons"] > 0
    assert result["max_variation"] == result["rms_variation"] == 0


def test_comparison_rejects_modified_waveform(tmp_path):
    import shutil
    copy = tmp_path / "copy"
    shutil.copytree(ORACLE, copy)
    waveform = next(copy.glob("*.f32"))
    waveform.write_bytes(b"corrupt")
    with pytest.raises(AssertionError, match="integrity failure"):
        compare(ORACLE, copy, tmp_path / "comparison.json")
