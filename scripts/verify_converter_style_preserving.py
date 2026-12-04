"""Cross-check tokenizer_convert_tool.exe against Python SentencePiece for run3_style_preserving_v1.

Read-only with respect to production data: every input is a scratch COPY (fixtures are generated, prose
samples are byte slices copied out of the Floor20 shards) and every converter output goes under --scratch.
No production shard, token file or manifest is written.

Checks
  1. Fixtures x all conversion modes, NEW converter on tokenizer-v0002:
       converter ids == sp.encode(normalize_style_preserving(raw))   (whole-file encode, Python SentencePiece)
       sp.decode(converter ids) == normalize_style_preserving(raw)    (exact round-trip)
  2. Same fixtures through the OLD converter (optional) to document the defect.
  3. Floor20 prose samples (scratch copies), v0002: NEW converter vs Python, NEW vs OLD converter, and
     OLD converter vs a Python emulation of the legacy per-line normalizer.
  4. Legacy compatibility: tokenizer-v0001 (english_project_v1), NEW vs OLD converter must be byte-identical.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
from array import array
from pathlib import Path

import sentencepiece as spm

BOM = "﻿"

MODES = [
    # label, parallel-mode, section-count, worker-count
    ("files-w1-s20", "files", 20, "1"),
    ("files-w4-s20", "files", 20, "4"),
    ("files-w2-s1", "files", 1, "2"),
    ("files-w2-s3", "files", 3, "2"),
    ("files-auto-s20", "files", 20, "auto"),
    ("sections-w1-s1", "sections", 1, "1"),
    ("sections-w4-s3", "sections", 3, "4"),
    ("sections-w4-s7", "sections", 7, "4"),
    ("sections-auto-s20", "sections", 20, "auto"),
]


def normalize_style_preserving(text: str) -> str:
    if text.startswith(BOM):
        text = text[1:]
    return text.replace("\r\n", "\n").replace("\r", "\n")


def normalize_legacy_line(line: str) -> str:
    """Python port of the frozen C++ english_project_v1 NormalizeForTokenizer (per converter line)."""
    s = line
    if s.startswith(BOM):
        s = s[1:]
    s = s.replace("\r\n", "\n").replace("\r", "\n").replace("\t", " ")
    for a, b in (("‘", "'"), ("’", "'"), ("“", '"'), ("”", '"'),
                 ("–", "-"), ("—", " - "), ("…", "...")):
        s = s.replace(a, b)
    out: list[str] = []
    prev_space = False
    prev_newline = False
    for ch in s:
        if ch == "\n":
            while out and out[-1] == " ":
                out.pop()
            if not prev_newline:
                out.append("\n")
            prev_space = False
            prev_newline = True
            continue
        if ch in " \t\n\v\f\r":  # std::isspace in the "C" locale, byte-wise on UTF-8
            if not prev_space and not prev_newline:
                out.append(" ")
                prev_space = True
            continue
        out.append(ch)
        prev_space = False
        prev_newline = False
    return "".join(out).strip(" \n")


def legacy_converter_text(raw: str) -> str:
    # std::getline on '\n', legacy-normalize each line, join with '\n', no final newline.
    lines = raw.split("\n")
    if raw.endswith("\n"):
        lines = lines[:-1]
    return "\n".join(normalize_legacy_line(line) for line in lines)


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def read_ids(path: Path) -> list[int]:
    a = array("H")
    a.frombytes(path.read_bytes())
    if sys.byteorder != "little":
        a.byteswap()
    return a.tolist()


def make_shim(root: Path, source_dir: Path) -> Path:
    shim = root / "manifests" / "tokenizer"
    shim.mkdir(parents=True, exist_ok=True)
    for name in ("shared_tokenizer.model", "shared_tokenizer.manifest.json"):
        shutil.copyfile(source_dir / name, shim / name)
    return root


def run_converter(exe: Path, env: dict, inp: Path, out: Path, tok_root: Path, mode: str, sections: int,
                  workers: str) -> dict:
    if out.exists():
        shutil.rmtree(out)
    cmd = [str(exe), "--input-root", str(inp), "--output-root", str(out), "--tokenizer-root", str(tok_root),
           "--parallel-mode", mode, "--section-count", str(sections), "--worker-count", workers,
           "--progress-interval-seconds", "60", "--no-resume", "--stop-on-failure"]
    if workers == "auto":
        cmd += ["--cpu-mode", "full"]
    proc = subprocess.run(cmd, env=env, capture_output=True, text=True, encoding="utf-8", errors="replace")
    if proc.returncode != 0:
        raise RuntimeError(f"converter failed ({proc.returncode}): {' '.join(cmd)}\n{proc.stdout[-2000:]}\n{proc.stderr[-2000:]}")
    manifest = json.loads((out / "token_manifest.json").read_text(encoding="utf-8"))
    return manifest


def first_divergence(a: list[int], b: list[int]) -> int:
    for i, (x, y) in enumerate(zip(a, b)):
        if x != y:
            return i
    return -1 if len(a) == len(b) else min(len(a), len(b))


def build_fixtures(dest: Path, python_lib: Path) -> dict[str, bytes]:
    sections = "".join(
        ("\n" if i % 5 == 0 else "") + " " * ((i % 4) * 4) + f"section line {i}" + ("  " if i % 3 == 0 else "") + "\n"
        for i in range(23))
    fixtures: dict[str, str] = {
        "python_nested": (
            "class Outer:\n    def method(self, values):\n        for value in values:\n"
            "            if value:\n                yield value  # four levels\n\n\n"
            "def main():\n    return [x for x in Outer().method([1, 0, 2])]\n"),
        "tabs_and_spaces": "\tleading tab\n\t\tdouble tab\ninner\ttab\tcolumns\n  two  spaces   three    four\nmixed \t \tspace-tab\n",
        "blank_and_trailing": "trailing spaces   \ntrailing tab\t\n\n\n\nafter three blank lines\n   \n\t\nend  ",
        "unicode_punctuation": "“curly double” and ‘single’ en–dash em—dash ellipsis… nbsp x café \U0001F642\n",
        "crlf_and_cr": BOM + "first line\r\n    indented crlf  \r\n\r\nlone cr\rnext\r\r\nend crlf\r\n",
        "bom_only_at_start": BOM + "starts with bom\nmiddle " + BOM + "bom stays\n" + BOM + "line-start bom stays\n",
        "no_final_newline": "    indented\nlast line without newline",
        "final_lone_cr": "line\rlast\r",
        "only_newlines": "\n\n\n",
        "section_boundaries": sections,
    }
    data = {name: text.encode("utf-8") for name, text in fixtures.items()}
    for stdlib_name in ("textwrap.py", "argparse.py"):
        src = (python_lib / stdlib_name).read_bytes()
        stem = stdlib_name.replace(".py", "")
        data[f"stdlib_{stem}_lf"] = src.replace(b"\r\n", b"\n")
        data[f"stdlib_{stem}_crlf"] = src.replace(b"\r\n", b"\n").replace(b"\n", b"\r\n")
    dest.mkdir(parents=True, exist_ok=True)
    for name, raw in data.items():
        (dest / f"{name}.txt").write_bytes(raw)
    return data


def sample_floor20(dest: Path, floor20_root: Path, shard_ids: list[int], sample_bytes: int) -> dict[str, bytes]:
    dest.mkdir(parents=True, exist_ok=True)
    samples: dict[str, bytes] = {}
    for sid in shard_ids:
        shard = floor20_root / f"shard-{sid:06d}.txt"
        size = shard.stat().st_size
        with shard.open("rb") as f:
            for where, offset in (("head", 0), ("mid", size // 2)):
                f.seek(offset)
                blob = f.read(sample_bytes + (1 << 16))
                if offset:
                    blob = blob[blob.index(b"\n") + 1:]
                blob = blob[:sample_bytes]
                blob = blob[: blob.rindex(b"\n") + 1]  # line-aligned, keeps the final newline
                name = f"floor20_{sid:06d}_{where}"
                samples[name] = blob
                (dest / f"{name}.txt").write_bytes(blob)
    return samples


def characterize_legacy_changes(raw: str) -> dict:
    lines = raw.split("\n")
    if raw.endswith("\n"):
        lines = lines[:-1]
    c = {"lines": len(lines), "lines_changed_by_legacy": 0, "curly_quotes": 0, "en_em_dash": 0, "ellipsis": 0,
         "tab": 0, "repeated_space": 0, "leading_or_trailing_space": 0, "bom": 0, "cr": 0}
    for line in lines:
        if normalize_legacy_line(line) != line:
            c["lines_changed_by_legacy"] += 1
        c["curly_quotes"] += any(q in line for q in "‘’“”")
        c["en_em_dash"] += ("–" in line) or ("—" in line)
        c["ellipsis"] += "…" in line
        c["tab"] += "\t" in line
        c["repeated_space"] += "  " in line
        c["leading_or_trailing_space"] += line != line.strip(" \t")
        c["bom"] += BOM in line
        c["cr"] += "\r" in line
    c["file_ends_with_newline"] = raw.endswith("\n")
    return c


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--new-exe", required=True, type=Path)
    ap.add_argument("--old-exe", type=Path)
    ap.add_argument("--v0002-dir", required=True, type=Path)
    ap.add_argument("--v0001-dir", required=True, type=Path)
    ap.add_argument("--vcpkg-bin", required=True, type=Path)
    ap.add_argument("--scratch", required=True, type=Path)
    ap.add_argument("--python-lib", type=Path, default=Path(sys.base_prefix) / "Lib")
    ap.add_argument("--floor20-root", type=Path)
    ap.add_argument("--floor20-shards", default="0,1,50,100,150,190")
    ap.add_argument("--sample-bytes", type=int, default=2_000_000)
    ap.add_argument("--result-json", required=True, type=Path)
    args = ap.parse_args()

    env = dict(os.environ)
    env["PATH"] = str(args.vcpkg_bin) + os.pathsep + env.get("PATH", "")
    scratch = args.scratch
    if scratch.exists():
        shutil.rmtree(scratch)
    scratch.mkdir(parents=True)

    sp2 = spm.SentencePieceProcessor(model_file=str(args.v0002_dir / "shared_tokenizer.model"))
    tok2 = make_shim(scratch / "tok_v0002", args.v0002_dir)
    tok1 = make_shim(scratch / "tok_v0001", args.v0001_dir)

    result: dict = {
        "sentencepiece_python": spm.__version__,
        "new_exe": {"path": str(args.new_exe), "sha256": sha256_file(args.new_exe)},
        "old_exe": {"path": str(args.old_exe), "sha256": sha256_file(args.old_exe)} if args.old_exe else None,
        "v0002_model_sha256": sha256_file(args.v0002_dir / "shared_tokenizer.model"),
        "v0001_model_sha256": sha256_file(args.v0001_dir / "shared_tokenizer.model"),
        "fixture_checks": [], "old_fixture_checks": [], "prose": [], "legacy_v0001": [],
    }
    failures = 0

    # 1. Fixtures x modes, new converter, v0002.
    fx_in = scratch / "fixtures_in"
    fixtures = build_fixtures(fx_in, args.python_lib)
    expected = {}
    for name, raw in fixtures.items():
        norm = normalize_style_preserving(raw.decode("utf-8"))
        expected[name] = (norm, sp2.encode(norm, out_type=int))
    for label, mode, sections, workers in MODES:
        out = scratch / "fx_out" / label
        manifest = run_converter(args.new_exe, env, fx_in, out, tok2, mode, sections, workers)
        assert manifest.get("normalizer_name") == "run3_style_preserving_v1", manifest.get("normalizer_name")
        for name in fixtures:
            ids = read_ids(out / "tokens" / f"{name}.tokens.bin")
            norm, want = expected[name]
            ok_ids = ids == want
            ok_rt = sp2.decode(ids) == norm
            failures += (not ok_ids) + (not ok_rt)
            result["fixture_checks"].append({"mode": label, "fixture": name, "tokens": len(ids),
                                             "ids_equal_python": ok_ids, "exact_round_trip": ok_rt})
        shutil.rmtree(out)

    # 2. Old converter on the same fixtures (documents the defect; not counted as failure).
    if args.old_exe:
        out = scratch / "fx_out_old"
        run_converter(args.old_exe, env, fx_in, out, tok2, "files", 20, "1")
        for name, raw in fixtures.items():
            ids = read_ids(out / "tokens" / f"{name}.tokens.bin")
            norm, want = expected[name]
            legacy_ids = sp2.encode(legacy_converter_text(raw.decode("utf-8")), out_type=int)
            result["old_fixture_checks"].append({
                "fixture": name, "old_tokens": len(ids), "python_style_preserving_tokens": len(want),
                "ids_equal_python": ids == want, "exact_round_trip": sp2.decode(ids) == norm,
                "ids_equal_legacy_emulation": ids == legacy_ids})
        shutil.rmtree(out)

    # 3. Floor20 prose samples.
    if args.floor20_root:
        shard_ids = [int(x) for x in args.floor20_shards.split(",") if x]
        pr_in = scratch / "prose_in"
        samples = sample_floor20(pr_in, args.floor20_root, shard_ids, args.sample_bytes)
        new_out = scratch / "prose_new"
        run_converter(args.new_exe, env, pr_in, new_out, tok2, "sections", 20, "auto")
        old_out = scratch / "prose_old"
        if args.old_exe:
            run_converter(args.old_exe, env, pr_in, old_out, tok2, "sections", 20, "auto")
        for name, raw in samples.items():
            text = raw.decode("utf-8")
            norm = normalize_style_preserving(text)
            want = sp2.encode(norm, out_type=int)
            new_ids = read_ids(new_out / "tokens" / f"{name}.tokens.bin")
            row = {"sample": name, "bytes": len(raw), "new_tokens": len(new_ids),
                   "new_ids_equal_python": new_ids == want, "new_exact_round_trip": sp2.decode(new_ids) == norm,
                   "characterization": characterize_legacy_changes(text)}
            failures += (not row["new_ids_equal_python"]) + (not row["new_exact_round_trip"])
            if args.old_exe:
                old_ids = read_ids(old_out / "tokens" / f"{name}.tokens.bin")
                legacy_ids = sp2.encode(legacy_converter_text(text), out_type=int)
                row.update({
                    "old_tokens": len(old_ids),
                    "old_equals_new": old_ids == new_ids,
                    "old_equals_legacy_emulation": old_ids == legacy_ids,
                    "token_delta_new_minus_old": len(new_ids) - len(old_ids),
                    "new_without_final_newline_equals_old": new_ids[:-1] == old_ids,
                    "first_divergence_index": first_divergence(old_ids, new_ids),
                })
            result["prose"].append(row)

        # 4. Legacy v0001 compatibility: new vs old converter byte-identical (prose + fixtures).
        if args.old_exe:
            for label, inp in (("prose", pr_in), ("fixtures", fx_in)):
                for mode, sections, workers in (("files", 20, "2"), ("sections", 20, "auto")):
                    o_new = scratch / f"v1_new_{label}_{mode}"
                    o_old = scratch / f"v1_old_{label}_{mode}"
                    m_new = run_converter(args.new_exe, env, inp, o_new, tok1, mode, sections, workers)
                    run_converter(args.old_exe, env, inp, o_old, tok1, mode, sections, workers)
                    assert m_new.get("normalizer_name") == "english_project_v1"
                    for f in sorted((o_old / "tokens").glob("*.tokens.bin")):
                        same = f.read_bytes() == (o_new / "tokens" / f.name).read_bytes()
                        failures += not same
                        result["legacy_v0001"].append({"set": label, "mode": mode, "file": f.name,
                                                       "byte_identical": same})
                    shutil.rmtree(o_new)
                    shutil.rmtree(o_old)
        shutil.rmtree(new_out, ignore_errors=True)
        shutil.rmtree(old_out, ignore_errors=True)

    result["failures"] = failures
    args.result_json.parent.mkdir(parents=True, exist_ok=True)
    args.result_json.write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(f"fixture checks: {len(result['fixture_checks'])}  prose samples: {len(result['prose'])}  "
          f"legacy v0001 files: {len(result['legacy_v0001'])}  failures: {failures}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
