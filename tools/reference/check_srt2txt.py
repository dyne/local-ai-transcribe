"""Run the v2 converter tests through a native executable (oracle job only).

The iterable-only streaming unit test stays on the Python API; native CTest
separately verifies incremental emission and cleanup after a later malformed cue.
"""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

import pytest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--native", required=True, type=Path)
    args = parser.parse_args()
    executable = str(args.native.resolve(strict=True))
    root = Path(__file__).resolve().parents[2]
    sys.path.insert(0, str(root))

    def invoke(arguments):
        return subprocess.run([executable, *map(str, arguments)], capture_output=True, encoding="utf-8", check=False)

    def native_main(arguments):
        result = invoke(arguments)
        sys.stdout.write(result.stdout)
        sys.stderr.write(result.stderr)
        # argparse's Python API raises SystemExit for invalid combinations;
        # the native process has the same observable status of 2.
        if result.returncode == 2 and "--output is only supported for a single input file" in result.stderr:
            raise SystemExit(2)
        return result.returncode

    def native_text(source):
        with tempfile.TemporaryDirectory(prefix="srt2txt-oracle-") as temporary:
            path = Path(temporary) / "source.srt"
            path.write_bytes(source.lstrip("\ufeff").encode("utf-8"))
            result = invoke([path])
            if result.returncode:
                raise ValueError(result.stderr)
            return result.stdout

    class NativeBridge:
        def pytest_collection_modifyitems(self, items):
            for item in items:
                item.module.main = native_main
                item.module.srt_to_text = native_text

    return pytest.main([str(root / "tests/test_srt2txt.py"), "-q"], plugins=[NativeBridge()])


if __name__ == "__main__":
    raise SystemExit(main())
