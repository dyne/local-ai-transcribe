"""Compare injected native runtime setup traces with unchanged v2.2.0.

No inference or network is used. Native policy checks still run independently
in CTest without an interpreter; this is development oracle instrumentation.
"""
from __future__ import annotations

from contextlib import ExitStack
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
from types import SimpleNamespace
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
ORACLE = "3e86d0db23a8f42580f4ea04369cd675ec6446da"
sys.path.insert(0, str(ROOT))


def reference(request):
    from local_ai.infrastructure.openvino import runtime_env, whisper
    from local_ai.shared.domain import devices, models
    from local_ai.shared.domain.errors import DeviceListRequested, PipelineSetupError

    output = {"events": []}
    events = output["events"]
    if request.get("operation") == "cache":
        with patch.object(runtime_env, "sys", SimpleNamespace(platform="win32" if request["platform"] == "windows" else "linux")):
            output["cache"] = str(runtime_env.compiled_model_cache_dir(request["device"]))
        return output
    args = SimpleNamespace(device=request.get("preference", "NPU,GPU,CPU"), model=request.get("model"), offline=request.get("offline", False))
    original_model = models.resolve_model_artifact
    original_mkdir = Path.mkdir
    cache_logged = False
    pipeline_count = 0

    def query():
        events.append({"kind": "query"})
        return request["available"]

    def model(**kwargs):
        events.append({"kind": "model", "selected": kwargs["selected_device"], "base": str(kwargs["base_dir"]),
                       "model": str(kwargs["model_arg"]) if kwargs["model_arg"] is not None else None, "offline": kwargs["offline"]})
        if "model_error" in request:
            raise PipelineSetupError(request["model_error"], [])
        return original_model(**kwargs)

    def mkdir(path, *args, **kwargs):
        nonlocal cache_logged
        if path.name in {"CPU", "GPU", "NPU"} and path.parent.name == "openvino" and not cache_logged:
            events.append({"kind": "cache", "path": str(path)})
            cache_logged = True
        return original_mkdir(path, *args, **kwargs)

    class FakePipeline:
        def __init__(self, model_dir, device, **properties):
            nonlocal pipeline_count
            events.append({"kind": "pipeline", "model": model_dir, "device": device, "properties": properties})
            failures = request.get("pipeline_errors", [])
            index = pipeline_count
            pipeline_count += 1
            if index < len(failures) and failures[index]:
                raise RuntimeError(failures[index])

    with ExitStack() as stack:
        stack.enter_context(patch.object(devices, "query_available_devices", query))
        stack.enter_context(patch.object(whisper, "resolve_model_artifact", model))
        stack.enter_context(patch.object(Path, "mkdir", mkdir))
        stack.enter_context(patch.dict(sys.modules, {"openvino_genai": SimpleNamespace(WhisperPipeline=FakePipeline)}))
        try:
            runtime = whisper.create_whisper_runtime(args=args, base_dir=Path(request["base"]), logger=lambda line, *unused: events.append({"kind": "log", "message": line}))
            output.update(status="ready", selection={"requested": list(runtime.preferred_devices), "available": runtime.available_devices, "selected": runtime.selected_device})
            model_path = Path(request["base"]) / models.DEFAULT_MODEL_FOR_DEVICE[runtime.selected_device] if request.get("model") is None else Path(request["model"])
            output["model"] = {"path": str(runtime.model_dir), "source": "bundled" if request.get("model") is None else "local", "repo": models.DEFAULT_MODEL_REPO_FOR_DEVICE[runtime.selected_device] if request.get("model") is None else None}
            pipeline = next(item for item in reversed(events) if item["kind"] == "pipeline")
            output.update(compiled_cache=str(runtime_env.compiled_model_cache_dir(runtime.selected_device)), pipeline_cache=pipeline["properties"]["CACHE_DIR"], static_pipeline=pipeline["properties"].get("STATIC_PIPELINE", False))
            assert runtime.model_dir == model_path
        except DeviceListRequested as listed:
            output.update(status="listed", devices=listed.devices)
        except ValueError as error:
            output.update(status="argument-error", reason=str(error))
        except PipelineSetupError as error:
            output.update(status="error", reason="\n".join([error.reason, *error.details]))
    return output


def normalize(result):
    # Filesystem exception wording comes from different standard libraries.
    # Keep reason and exact cache path, retain raw diagnostics in the report.
    result = json.loads(json.dumps(result))
    if result.get("reason", "").startswith("Cannot create model compilation cache."):
        result["reason"] = "\n".join(result["reason"].splitlines()[:2])
    return result


def compare(probe, work):
    from local_ai.shared.domain.models import REQUIRED_OPENVINO_WHISPER_FILES

    sources = {}
    for path in ["local_ai/shared/domain/devices.py", "local_ai/shared/domain/models.py", "local_ai/shared/domain/errors.py", "local_ai/infrastructure/openvino/runtime_env.py", "local_ai/infrastructure/openvino/whisper.py"]:
        original = subprocess.check_output(["git", "show", f"{ORACLE}:{path}"], cwd=ROOT)
        assert (ROOT / path).read_bytes() == original, path
        sources[path] = hashlib.sha256(original).hexdigest()
    work.mkdir(parents=True, exist_ok=False)
    cases = [
        ("default-npu", {"available": ["NPU", "GPU", "CPU"]}),
        ("qualified-npu", {"available": ["NPU.0", "GPU.0", "CPU"]}),
        ("qualified-gpu", {"available": ["GPU.0", "CPU"]}),
        ("qualified-cpu", {"available": ["CPU.1"]}),
        ("cpu-first", {"available": ["NPU", "GPU", "CPU"], "preference": "cpu,gpu,npu"}),
        ("duplicate-order", {"available": ["GPU.0", "CPU"], "preference": " gpu,,CPU,gpu,"}),
        ("list", {"preference": " list ", "available": ["GPU.0", "CPU"], "model": "missing/model", "forbid_environment": True}),
        ("list-empty", {"preference": "list", "available": [], "forbid_environment": True}),
        ("no-devices", {"available": []}),
        ("unavailable", {"available": ["GPUX", "CPU"], "preference": "NPU,GPU"}),
        ("empty", {"preference": " , , "}),
        ("unsupported", {"preference": "gpu,tpu,list"}),
        ("qualified-preference-rejected", {"preference": "GPU.0"}),
        ("cpu-static", {}),
        ("cpu-retry", {"pipeline_errors": ["Unsupported property STATIC_PIPELINE by CPU plugin"]}),
        ("cpu-both-fail", {"pipeline_errors": ["static rejected", "fallback rejected"]}),
        ("gpu-no-retry", {"available": ["GPU.0", "CPU"], "pipeline_errors": ["GPU rejected"]}),
        ("npu-no-retry", {"available": ["NPU.0", "GPU.0", "CPU"], "pipeline_errors": ["NPU rejected"]}),
        ("npu-bounds", {"available": ["NPU.0", "CPU"], "pipeline_errors": ["Upper bounds were not specified"]}),
        ("model-before-cache", {"model_error": "forced model failure"}),
        ("cache-failure", {"cache_failure": True}),
        ("unicode-cache", {"unicode_cache": True}),
    ]
    cases += [(f"cache-{platform}-{device}-{fallback}", {"operation": "cache", "platform": platform, "device": device, "fallback": fallback})
              for platform in ["windows", "posix"] for device in ["CPU", "GPU", "NPU"] for fallback in [False, True]]
    records = []
    for name, changes in cases:
        root = work / name
        root.mkdir()
        base = root / "bundle"
        for directory in ["whisper-tiny-fp16-ov", "whisper-large-v3-turbo-int8-ov"]:
            path = base / directory
            path.mkdir(parents=True)
            for file in REQUIRED_OPENVINO_WHISPER_FILES:
                (path / file).write_text("fixture")
        environment = {"HOME": str(root / "home"), "USERPROFILE": str(root / "home"), "HF_HUB_CACHE": str(root / "hub"), "HF_HOME": str(root / "hf-home"), "XDG_CACHE_HOME": str(root / "xdg"), "LOCALAPPDATA": str(root / "local"), "HF_TOKEN": "", "HUGGINGFACE_HUB_TOKEN": ""}
        if changes.get("fallback"):
            environment.update(XDG_CACHE_HOME="", LOCALAPPDATA="")
        if changes.get("unicode_cache"):
            environment.update(XDG_CACHE_HOME=str(root / "cache-\u00e8 \u65e5\u672c"), LOCALAPPDATA=str(root / "cache-\u00e8 \u65e5\u672c"))
        if changes.get("cache_failure"):
            (root / "blocked").write_text("not a directory")
            environment.update(XDG_CACHE_HOME=str(root / "blocked"), LOCALAPPDATA=str(root / "blocked"))
        request = {"base": str(base), "available": ["CPU"], "environment": environment, **changes}
        with patch.dict(os.environ, environment), patch.object(Path, "home", lambda: root / "home"):
            expected = reference(request)
        input_path = root / "request.json"
        input_path.write_text(json.dumps(request))
        process = subprocess.run([str(probe), "--inspect", str(input_path)], text=True, capture_output=True, check=True)
        actual = json.loads(process.stdout)
        assert normalize(actual) == normalize(expected), (name, expected, actual)
        records.append({"case": name, "passed": True, "reference": expected, "native": actual})
    result = {"oracle": ORACLE, "sources": sources, "probeSha256": hashlib.sha256(probe.read_bytes()).hexdigest(), "passed": len(records), "failed": 0, "skipped": 0, "normalization": "Only OS/filesystem exception tail wording is omitted from equality; raw diagnostics retained", "cases": records}
    (work / "comparison.json").write_text(json.dumps(result, indent=2) + "\n")
    print(f"{len(records)} v2/native device, cache and pipeline trace cases passed; 0 failed; 0 skipped")


if __name__ == "__main__":
    compare(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve())
