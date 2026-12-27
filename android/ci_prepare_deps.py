"""Prepare the pinned dependency builder for one Android ABI."""
import argparse
from pathlib import Path
import re

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("abi", choices=["armeabi-v7a", "arm64-v8a", "x86", "x86_64"])
parser.add_argument("output", type=Path)
args = parser.parse_args()
source = (Path(__file__).parent / "deps" / "build.sh").read_text(encoding="utf-8")
lines = []
selected = 0
for line in source.splitlines():
    match = re.fullmatch(r"build_\w+ (armeabi-v7a|arm64-v8a|x86|x86_64)", line)
    if match:
        if match[1] != args.abi:
            continue
        selected += 1
    lines.append(line.replace("http://www.fftw.org/", "https://www.fftw.org/").replace("`nproc`", "2"))
if selected != 12:
    raise RuntimeError(f"Expected 12 dependency builds in the pinned script, found {selected}")
args.output.write_text("set -Eeuo pipefail\n" + "\n".join(lines) + "\n", encoding="utf-8", newline="\n")
print(f"Prepared {selected} dependency builds for {args.abi}: {args.output}")
