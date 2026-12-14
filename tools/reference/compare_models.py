"""Compare native selection with unchanged v2.2.0 using owned synthetic caches.

This development-only check uses the real Hub local-only snapshot lookup, then
the v2 fallback search. Online transfers are controlled stubs; it never sends
network requests or exposes ambient credentials. CTest itself needs no Python.
"""
from __future__ import annotations

import argparse
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
ORACLE = "3e86d0db23a8f42580f4ea04369cd675ec6446da"
sys.path.insert(0, str(ROOT))


@contextmanager
def working_directory(path):
    previous = Path.cwd()
    os.chdir(path)
    try:
        yield
    finally:
        os.chdir(previous)


def compare(probe: Path, work: Path):
    import huggingface_hub
    from local_ai.shared.domain import models
    from local_ai.shared.domain.errors import PipelineSetupError

    sources = {}
    for relative in ("local_ai/shared/domain/models.py", "local_ai/shared/domain/errors.py"):
        original = subprocess.check_output(["git", "show", f"{ORACLE}:{relative}"], cwd=ROOT)
        if (ROOT / relative).read_bytes() != original:
            raise RuntimeError(f"Oracle source changed: {relative}")
        sources[relative] = hashlib.sha256(original).hexdigest()
    work.mkdir(parents=True, exist_ok=False)
    local_snapshot = huggingface_hub.snapshot_download
    cases = ["bundled-cpu", "bundled-gpu", "bundled-npu", "explicit-local", "invalid-local",
             "repo-shaped-local", "warm-online", "warm-offline", "npu-cache", "explicit-cache",
             "refs-main", "stale-ref", "partial-ref", "newest-partial", "copies",
             "offline-default-miss", "offline-repo-miss", "online-default-miss", "online-npu-miss",
             "online-explicit-miss", "missing-local", "hf-cache", "legacy-cache", "hf-home", "home",
             "primary-token", "legacy-token", "parent-local-invalid", "parent-local-valid",
             "unicode-local", "unicode-invalid", "unicode-cache"]
    if os.name != "nt":
        cases += ["blob-links", "broken-links"]
    results = []
    for case in cases:
        root = work / case
        root.mkdir()
        base = root / "bin"
        model = None
        device = "NPU" if case in {"bundled-npu", "npu-cache", "online-npu-miss"} else "GPU" if case == "bundled-gpu" else "CPU"
        repo = models.DEFAULT_MODEL_REPO_FOR_DEVICE[device]
        offline = case in {"warm-offline", "offline-default-miss", "offline-repo-miss", "broken-links"}
        env = {key: "" for key in ("HF_HUB_CACHE", "HUGGINGFACE_HUB_CACHE", "HF_HOME", "HF_TOKEN",
                                   "HUGGINGFACE_HUB_TOKEN", "HF_HUB_OFFLINE", "TRANSFORMERS_OFFLINE")}
        env.update(HOME=str(root / "home"), USERPROFILE=str(root / "home"))
        if case in {"hf-cache", "legacy-cache", "hf-home", "home"}:
            if case == "hf-cache":
                env.update(HF_HUB_CACHE=str(root / "primary"), HUGGINGFACE_HUB_CACHE=str(root / "legacy"), HF_HOME=str(root / "hf-home"))
            if case == "legacy-cache":
                env.update(HUGGINGFACE_HUB_CACHE=str(root / "legacy"), HF_HOME=str(root / "hf-home"))
            if case == "hf-home":
                env["HF_HOME"] = str(root / "hf-home")
        else:
            env["HF_HUB_CACHE"] = str(root / "hub")
        if case == "unicode-cache":
            env["HF_HUB_CACHE"] = str(root / "cache-\u00e8")
        if case == "primary-token":
            env.update(HF_TOKEN="synthetic-primary", HUGGINGFACE_HUB_TOKEN="synthetic-legacy")
        if case == "legacy-token":
            env["HUGGINGFACE_HUB_TOKEN"] = "synthetic-legacy"
        with patch.dict(os.environ, env), working_directory(root):
            cache = models.hf_cache_root()

            def export(path):
                path.mkdir(parents=True, exist_ok=True)
                for name in models.REQUIRED_OPENVINO_WHISPER_FILES:
                    (path / name).write_text("synthetic oracle export", encoding="utf-8")
                return path

            def snapshot(selected_repo, revision, valid=True):
                path = cache / ("models--" + selected_repo.replace("/", "--")) / "snapshots" / (revision * 40)
                if valid:
                    export(path)
                else:
                    path.mkdir(parents=True)
                os.utime(path, (int(revision) * 1000, int(revision) * 1000))
                return path

            downloaded = export(root / "remote-export")
            if case.startswith("bundled-"):
                export(base / models.DEFAULT_MODEL_FOR_DEVICE[device])
                snapshot(repo, "1")
            elif case in {"explicit-local", "invalid-local", "repo-shaped-local"}:
                local = export(root / "custom" / "model")
                if case == "invalid-local":
                    (local / "openvino_encoder_model.bin").unlink()
                model = "custom/model" if case == "repo-shaped-local" else str(local)
                snapshot(repo, "1")
            elif case in {"parent-local-invalid", "parent-local-valid"}:
                (root / "org").mkdir()
                model = "org/.."
                if case == "parent-local-valid":
                    export(root)
            elif case in {"unicode-local", "unicode-invalid"}:
                local = export(root / "mod\u00e8le \u65e5\u672c")
                model = str(local)
                if case == "unicode-invalid":
                    (local / "config.json").unlink()
            elif case in {"warm-online", "warm-offline", "npu-cache", "hf-cache", "legacy-cache", "hf-home", "home", "unicode-cache"}:
                snapshot(repo, "1")
            elif case == "explicit-cache":
                snapshot(repo, "1")
                model = "custom/selected"
                snapshot(model, "2")
            elif case in {"refs-main", "stale-ref", "partial-ref", "newest-partial"}:
                old = snapshot(repo, "1")
                snapshot(repo, "2")
                revision = "1" if case == "refs-main" else "4"
                if case in {"partial-ref", "newest-partial"}:
                    snapshot(repo, "3", valid=False)
                    revision = "3"
                if case != "newest-partial":
                    ref = old.parent.parent / "refs" / "main"
                    ref.parent.mkdir()
                    ref.write_text(revision * 40, encoding="utf-8")
            elif case in {"copies", "blob-links", "broken-links"}:
                path = snapshot(repo, "1")
                blobs = path.parent.parent / "blobs"
                blobs.mkdir()
                for name in models.REQUIRED_OPENVINO_WHISPER_FILES:
                    blob = blobs / name
                    (path / name).rename(blob)
                    if case == "copies":
                        (path / name).write_bytes(blob.read_bytes())
                    else:
                        (path / name).symlink_to(Path("../../blobs") / name)
                if case == "broken-links":
                    (blobs / "openvino_encoder_model.xml").unlink()
            elif case in {"offline-repo-miss", "online-explicit-miss"}:
                snapshot(repo, "1")
                export(base / models.DEFAULT_MODEL_FOR_DEVICE[device])
                model = "custom/missing"
            elif case == "missing-local":
                model = str(root / "missing")

            requests = []

            def hub(**kwargs):
                if kwargs.get("local_files_only"):
                    return local_snapshot(**kwargs, cache_dir=cache)
                requests.append(kwargs["repo_id"])
                assert kwargs["token"] == models.huggingface_token()
                return str(downloaded)

            with patch.object(huggingface_hub, "snapshot_download", hub):
                try:
                    artifact = models.resolve_model_artifact(model_arg=model, selected_device=device, base_dir=base, offline=offline)
                    expected = [artifact.path.as_posix(), artifact.source, artifact.repo_id or "", str(len(requests))]
                    expected_error = None
                except PipelineSetupError as error:
                    expected = [str(len(requests))]
                    expected_error = "\n".join([error.reason, *error.details])
            process = subprocess.run([str(probe), "--resolve", str(base), device, str(int(offline)), model if model is not None else "-", str(downloaded)],
                                     capture_output=True, text=True, env=dict(os.environ))
            actual_error = process.stderr.rstrip("\n") if process.returncode else None
            assert process.returncode == (1 if expected_error else 0), (case, process.stderr)
            assert process.stdout.splitlines() == expected, (case, expected, process.stdout)
            assert actual_error == expected_error, (case, expected_error, actual_error)
            results.append({"case": case, "passed": True, "transferRequests": len(requests),
                            "outcome": "error" if expected_error else artifact.source})
    report = {"oracle": ORACLE, "sources": sources, "probeSha256": hashlib.sha256(probe.read_bytes()).hexdigest(),
              "passed": len(results), "failed": 0, "skipped": 0, "cases": results,
              "coverage": "synthetic files; actual Hub local-only lookup; controlled transfer boundary, no HTTPS or inference"}
    (work / "comparison.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(f"{len(results)} oracle/native model cases passed; 0 failed; 0 skipped")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("probe", type=Path)
    parser.add_argument("work", type=Path)
    args = parser.parse_args()
    compare(args.probe.resolve(), args.work.resolve())
