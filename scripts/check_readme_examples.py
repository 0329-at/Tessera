#!/usr/bin/env python3

"""Compile and run every C++ example in the README pair."""

from pathlib import Path
import argparse
import os
import re
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parent.parent
CPP_BLOCK = re.compile(r"^```cpp\s*\n(.*?)^```\s*$", re.MULTILINE | re.DOTALL)


def read_blocks(path: Path) -> list[str]:
    text = path.read_text(encoding="utf-8").replace("\r\n", "\n")
    return [match.group(1).rstrip("\n") for match in CPP_BLOCK.finditer(text)]


def run(command: list[str]) -> subprocess.CompletedProcess[str]:
    result = subprocess.run(command, cwd=ROOT, text=True, capture_output=True)
    if result.returncode != 0:
        print(f"Command failed: {' '.join(command)}", file=sys.stderr)
        print(result.stdout, file=sys.stderr)
        print(result.stderr, file=sys.stderr)
        raise SystemExit(result.returncode)
    return result


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", default="g++")
    parser.add_argument("--show-output", action="store_true")
    args = parser.parse_args()

    chinese = read_blocks(ROOT / "README.zh-CN.md")
    english = read_blocks(ROOT / "README.md")
    if chinese != english:
        raise SystemExit("README.md and README.zh-CN.md C++ examples differ")
    if not chinese:
        raise SystemExit("No C++ examples found in README.zh-CN.md")

    with tempfile.TemporaryDirectory(prefix="tessera-readme-") as directory:
        for index, source in enumerate(chinese, start=1):
            base = Path(directory) / f"example_{index}"
            source_path = base.with_suffix(".cpp")
            executable = base.with_suffix(".exe" if os.name == "nt" else "")
            source_path.write_text(source + "\n", encoding="utf-8")
            run(
                [
                    args.compiler,
                    "-std=c++26",
                    "-freflection",
                    "-O2",
                    "-Wall",
                    "-Wextra",
                    "-Wpedantic",
                    "-Werror",
                    "-I",
                    str(ROOT / "include"),
                    "-I",
                    str(ROOT),
                    str(source_path),
                    "-lstdc++exp",
                    "-o",
                    str(executable),
                ]
            )
            result = run([str(executable)])
            if args.show_output:
                print(result.stdout, end="")
            print(f"README example {index}/{len(chinese)}: passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
