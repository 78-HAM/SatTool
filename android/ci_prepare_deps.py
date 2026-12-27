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
in_sqlite = False
for line in source.splitlines():
    if line == "build_sqlite() {":
        in_sqlite = True
    elif in_sqlite and line == "}":
        in_sqlite = False
    match = re.fullmatch(r"build_\w+ (armeabi-v7a|arm64-v8a|x86|x86_64)", line)
    if match:
        if match[1] != args.abi:
            continue
        selected += 1
    line = line.replace("http://www.fftw.org/", "https://www.fftw.org/").replace("`nproc`", "2")
    if in_sqlite and line.startswith("    cmake $(get_cmake_command $1)"):
        # sqlite3-cmake probes GNU strerror_r with check_c_source_runs, which
        # cannot run while cross compiling Android. Android uses the POSIX API.
        line = line.replace("cmake $(get_cmake_command $1)", "cmake $(get_cmake_command $1) -DHAVE_GNU_STRERROR_R=0")
    lines.append(line)
if selected != 12:
    raise RuntimeError(f"Expected 12 dependency builds in the pinned script, found {selected}")
args.output.write_text("set -Eeuo pipefail\n" + "\n".join(lines) + "\n", encoding="utf-8", newline="\n")
print(f"Prepared {selected} dependency builds for {args.abi}: {args.output}")
