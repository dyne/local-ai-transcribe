These UTF-8 fixtures freeze the Python 3.11 v2 `srt2txt.py` output. Regenerate
them only in the separate reference environment with
`python tools/reference/capture_srt2txt.py`. Native CMake and CTest read these
committed files directly without invoking Python.

`entities` covers all 2,231 HTML5 named references, numeric replacements and
removed controls, missing semicolons, unknown references and invalid scalars.
`unicode` covers whitespace, styling, Unicode decimal characters and captions.
`crlf` preserves single CRLF input separators and LF output bytes. The subprocess
test copies it as bytes and checks HEX values before invoking the converter.
The same capture writes `native/srt2txt_data.hpp`, containing HTML5 mappings,
numeric-reference exceptions and Unicode 14 decimal ranges. Existing Unicode
casefold data provides stable recursive discovery ordering.

`tools/reference/check_srt2txt.py --native <absolute-executable>` additionally
runs the unchanged `tests/test_srt2txt.py` cases through the native process.
Its iterable-only streaming case still exercises the Python generator API;
the corresponding native streaming behavior is tested in CTest.
