`cases.json` records 47 policy, mapping and serialization edge cases from the
unchanged v2.2.0 Python implementation. Regenerate with Python 3.11:

```sh
.venv/bin/python tools/reference/capture_transcripts.py
```

The file records the oracle commit and SHA-256 of both reference modules.
Nonfinite timestamp inputs use JSON strings (`nan`, `inf`, `-inf`). Expected
UTF-8 SRT/TXT bytes, cue counts and mapping errors are captured independently
for each format. The native test checks both formats and suppression decisions.
It also runs the ten existing frozen media cases through real SSG preprocessing
before replaying their captured Whisper result, comparing serialized bytes from
`reference/oracle/results.json`. No model or Python runtime is needed in CI.
