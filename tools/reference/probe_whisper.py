"""Opt-in v2 inference observation on frozen audio, outside native delivery.

Run only after native build/testing/diagnostics have finished. This does not
recapture or overwrite the frozen oracle and is not a replacement parity gate.
"""
from __future__ import annotations

import argparse
import array
import hashlib
import importlib.metadata
import json
from pathlib import Path
import platform
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--model", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    if sys.version_info[:2] != (3, 11) or sys.byteorder != "little":
        raise RuntimeError("Reference observation requires little-endian Python 3.11")
    oracle = json.loads((ROOT / "tests/fixtures/reference/oracle/environment.json").read_text())
    for name, digest in oracle["oracle_sources"].items():
        if sha(ROOT / name) != digest:
            raise RuntimeError(f"v2 source changed: {name}")
    for name, digest in oracle["model_files"].items():
        if sha(args.model / name) != digest:
            raise RuntimeError(f"Model changed: {name}")
    versions = {name: importlib.metadata.version(name)
                for name in ("openvino", "openvino-genai", "openvino-tokenizers", "numpy")}
    for name, version in versions.items():
        if version != oracle["packages"][name]:
            raise RuntimeError(f"Package differs: {name} {version}")
    expected = next(case for case in json.loads((ROOT / "tests/fixtures/native-whisper/expected.json").read_text())
                    if case["id"] == "speech-48000_0")
    audio_path = ROOT / "tests/fixtures/reference/oracle" / expected["audio"]
    if sha(audio_path) != expected["audio_sha256"]:
        raise RuntimeError("Frozen audio changed")
    audio = array.array("f", audio_path.read_bytes())
    args.output.mkdir(parents=True, exist_ok=False)
    from local_ai.infrastructure.openvino.whisper import _create_pipeline
    import openvino as ov
    import openvino_genai as genai
    core = ov.Core()
    cpu_defaults = {name: str(core.get_property("CPU", name)) for name in
                    ("INFERENCE_PRECISION_HINT", "EXECUTION_MODE_HINT", "PERFORMANCE_HINT",
                     "INFERENCE_NUM_THREADS", "NUM_STREAMS")}
    identity = dict(python=sys.version, platform=platform.platform(), packages=versions,
                    openvino_version=ov.get_version(), genai_version=genai.get_version(),
                    cpu=core.get_property("CPU", "FULL_DEVICE_NAME"),
                    cpu_core_defaults=cpu_defaults,
                    cpu_capabilities=core.get_property("CPU", "OPTIMIZATION_CAPABILITIES"),
                    model_repo=oracle["model_repo"], model_revision=oracle["model_revision"],
                    model_files=oracle["model_files"], audio_sha256=sha(audio_path),
                    scope="Same-host v2 _create_pipeline on frozen audio; separate Python wheel runtime, not the native SDK")
    (args.output / "identity.json").write_text(json.dumps(identity, indent=2) + "\n", encoding="utf-8")
    for name, cache_name in (("default-cold-1", "first"), ("default-warm-1", "first"), ("default-cold-2", "second")):
        cache = args.output / "private-cache" / cache_name
        cache.mkdir(parents=True, exist_ok=True)
        pipe = _create_pipeline(args.model, "CPU", cache)
        defaults = pipe.get_generation_config()
        result = pipe.generate(list(audio), task="transcribe", language="<|en|>", return_timestamps=True)
        observation = dict(text=result.texts[0], matches_frozen_text=result.texts[0].strip() == expected["text"],
                           generation_defaults={name: getattr(defaults, name) for name in
                                                ("do_sample", "num_beams", "temperature", "rng_seed", "max_new_tokens")},
                           segments=[dict(start=float(chunk.start_ts), end=float(chunk.end_ts), text=chunk.text)
                                     for chunk in (result.chunks or [])])
        (args.output / f"{name}.json").write_text(json.dumps(observation, indent=2) + "\n", encoding="utf-8")
        print(name, json.dumps(observation, ensure_ascii=False))


if __name__ == "__main__":
    main()
