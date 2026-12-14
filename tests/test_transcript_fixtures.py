"""Keep the edge fixture's bytes/errors bound to the frozen Python contract."""
import hashlib
import json
from pathlib import Path

import pytest

from tools.reference.capture_transcripts import cases

ROOT = Path(__file__).resolve().parents[1]
DOCUMENT = json.loads((ROOT / "tests/fixtures/transcript/cases.json").read_text(encoding="utf-8"))
OBSERVED = {case["id"]: case for case in cases()}


@pytest.mark.parametrize("case", DOCUMENT["cases"], ids=lambda case: case["id"])
def test_transcript_edge_fixture(case):
    assert case == OBSERVED[case["id"]]


def test_transcript_reference_modules_are_frozen():
    assert DOCUMENT["oracle"] == "3e86d0db23a8f42580f4ea04369cd675ec6446da"
    for path, digest in DOCUMENT["sources"].items():
        assert hashlib.sha256((ROOT / path).read_bytes()).hexdigest() == digest
