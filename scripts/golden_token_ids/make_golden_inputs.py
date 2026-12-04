"""Writes the byte-exact golden tokenizer inputs used by tests/tokenizer/TokenizerTests.cpp.

The inputs are committed under tests/fixtures/golden_token_ids/inputs (marked -text in .gitattributes so
line endings survive checkout). Re-running this script must reproduce them byte for byte.
Usage: python -P scripts/golden_token_ids/make_golden_inputs.py <output-dir>
"""
import pathlib
import sys

BOM = b"\xef\xbb\xbf"

CASES = [
    ("01_prose", "The available inputs do not provide enough evidence, so the shell should preserve uncertainty.\n".encode()),
    ("02_python_indent", (
        "def outer(values):\n"
        "    total = 0\n"
        "    for value in values:\n"
        "        if value > 2:\n"
        "            total += value\n"
        "    return total\n").encode()),
    ("03_tabs", "a\tb\t\tc\n\tindented with tab\n".encode()),
    ("04_repeated_spaces", "alpha    beta  gamma\n   leading and trailing   \n".encode()),
    ("05_blank_lines", "first\n\n\nsecond\n\n".encode()),
    ("06_unicode_punct", "\u201cQuoted\u201d \u2018single\u2019 en\u2013dash em\u2014dash wait\u2026 caf\u00e9 \u00a0nbsp \U0001F600\n".encode()),
    ("07_bom_crlf_cr", BOM + b"line one\r\nline two\rline three\r\r\nend\r\n"),
    ("08_interior_bom", b"start " + BOM + b"middle\n"),
    ("09_no_final_newline", "no final newline here".encode()),
    ("10_newline_only", b"\n"),
    ("11_special_literals", "<bos> hello <eos> <pad> <unk> <|Ryan|> <|Mark-Twain|> <|human|>\n".encode()),
    ("12_yaml", "a:\n  name: x\n  items:\n    - one\n    - two\n".encode()),
    ("13_mixed_ws_edges", "  \t mixed \t \r\n\t\ttrail  \t\n".encode()),
    ("14_empty", b""),
]


def main() -> int:
    out = pathlib.Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    for name, data in CASES:
        (out / f"{name}.txt").write_bytes(data)
    print(f"wrote {len(CASES)} inputs to {out}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
