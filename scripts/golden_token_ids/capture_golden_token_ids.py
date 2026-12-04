"""Captures golden token IDs by running a reference Release tokenizer_inspect_tool.exe on each golden input.

Reference builds (see docs/run3-tokenizer-v0002-integration.md):
  tokenizer-v0001 (english_project_v1)       -> Release build of trained_tokenizer 4684fc4
  tokenizer-v0002 (run3_style_preserving_v1) -> Release build of codex/run3-tokenizer-v0002 12a71ed
Both reference inspect tools take only --model-path / --text-file and call SharedTokenizer::Encode.

Usage:
  python -P capture_golden_token_ids.py --inspect-exe <exe> --model <shared_tokenizer.model>
      --inputs <dir> --label <text> --output <tsv> [--dll-dir <vcpkg bin>]
Output TSV: '#' header lines (provenance), then 'case<TAB>count<TAB>space-separated ids'.
"""
import argparse
import hashlib
import os
import pathlib
import subprocess
import sys


def sha256(path: pathlib.Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--inspect-exe", required=True)
    parser.add_argument("--model", required=True)
    parser.add_argument("--inputs", required=True)
    parser.add_argument("--label", required=True)
    parser.add_argument("--output", required=True)
    parser.add_argument("--dll-dir")
    args = parser.parse_args()

    exe = pathlib.Path(args.inspect_exe)
    model = pathlib.Path(args.model)
    env = dict(os.environ)
    if args.dll_dir:
        env["PATH"] = args.dll_dir + os.pathsep + env.get("PATH", "")

    lines = [
        f"# label: {args.label}",
        f"# inspect_exe_sha256: {sha256(exe)}",
        f"# model_sha256: {sha256(model)}",
        "# format: case<TAB>token_count<TAB>token_ids",
    ]
    for input_path in sorted(pathlib.Path(args.inputs).glob("*.txt")):
        completed = subprocess.run(
            [str(exe), "--model-path", str(model), "--text-file", str(input_path)],
            capture_output=True, env=env, check=False)
        if completed.returncode != 0:
            sys.stderr.write(completed.stderr.decode("utf-8", "replace"))
            raise SystemExit(f"inspect failed for {input_path.name} (exit {completed.returncode})")
        token_lines = [line for line in completed.stdout.split(b"\n") if line.startswith(b"token_ids:")]
        if len(token_lines) != 1:
            raise SystemExit(f"expected exactly one token_ids line for {input_path.name}, got {len(token_lines)}")
        ids = token_lines[0][len(b"token_ids:"):].strip().split()
        ids = [int(value) for value in ids]
        lines.append(f"{input_path.stem}\t{len(ids)}\t{' '.join(str(value) for value in ids)}")

    pathlib.Path(args.output).write_bytes(("\n".join(lines) + "\n").encode("utf-8"))
    print(f"{args.label}: {len(lines) - 4} cases -> {args.output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
