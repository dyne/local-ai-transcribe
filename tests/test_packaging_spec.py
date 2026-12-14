"""Keep CLI packaging independent of removed application services."""

from pathlib import Path
import runpy
import sys
from types import ModuleType, SimpleNamespace


def test_spec_collects_only_transcription_runtime(monkeypatch):
    collected = []
    analyses = []
    executables = []
    hooks = ModuleType("PyInstaller.utils.hooks")
    hooks.collect_data_files = lambda name: collected.append(("data", name)) or []
    hooks.collect_dynamic_libs = lambda name: collected.append(("binary", name)) or []
    monkeypatch.setitem(sys.modules, "PyInstaller.utils.hooks", hooks)

    def analysis(scripts, **kwargs):
        analyses.append((scripts, kwargs))
        return SimpleNamespace(pure=[], scripts=scripts, binaries=[], datas=[])

    runpy.run_path("local-ai-transcribe.spec", init_globals={
        "Analysis": analysis,
        "PYZ": lambda pure: pure,
        "EXE": lambda *args, **kwargs: executables.append(kwargs),
    })
    assert analyses[0][0] == ["local-ai-transcribe.py"]
    assert executables[0]["name"] == "local-ai-transcribe"
    for package in ("openvino", "openvino_genai", "openvino_tokenizers", "hf_xet"):
        assert ("data", package) in collected
        assert ("binary", package) in collected
    assert "webrtcvad" in analyses[0][1]["hiddenimports"]
    assert "hf_xet" in analyses[0][1]["hiddenimports"]
    assert "tqdm" in analyses[0][1]["hiddenimports"]
    assert analyses[0][1]["datas"] == []
    assert "fastapi" in analyses[0][1]["excludes"]
    assert "torch" in analyses[0][1]["excludes"]


def test_release_and_make_use_native_distribution_pipeline():
    workflow = Path(".github/workflows/build-and-release.yaml").read_text(encoding="utf-8")
    makefile = Path("GNUmakefile").read_text(encoding="utf-8")
    native = Path(".github/workflows/native-preprocessing.yml").read_text(encoding="utf-8")
    builder = Path("tools/native/BuildAndPackage.ps1").read_text(encoding="utf-8")
    assert not Path(".github/workflows/native-distributions.yml").exists()
    assert "native-package" in makefile
    assert "tools/native/BuildAndPackage.ps1" in makefile
    assert "windows-2025" in native and "ubuntu-24.04" in native
    assert "-DTRANSCRIBE_PREPROCESS_ONLY=ON" in native
    for hosted in (workflow, native):
        for local_only in ("AcquireNativeSDK", "AcquireReferenceModel", "DiagnoseWhisper.ps1",
                           "probe_whisper.py", "actions/setup-python", "target native-package"):
            assert local_only not in hosted
    assert "InstalledPackage.cmake" in builder
    assert "--no-tests=error" in builder and "--output-junit" in builder
    assert "Python is visible on the native build PATH" in builder
    assert "$env:GITHUB_ACTIONS" in builder
    for text in (workflow, makefile):
        for removed in ("uvicorn", "faiss", "pywebview", "sounddevice", "frontend", "npm"):
            assert removed not in text
        assert "PyInstaller" not in text
    assert 'continue-on-error' not in native


def test_release_is_held_until_local_artifact_verification_exists():
    workflow = Path(".github/workflows/build-and-release.yaml").read_text(encoding="utf-8")
    assert "branches: [main]" in workflow
    assert "contents: read" in workflow
    assert "held:" in workflow
    assert "contents: write" not in workflow
    assert "git tag" not in workflow and "git push" not in workflow
    assert "action-gh-release" not in workflow
