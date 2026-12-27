"""Check that an APK contains the requested ABI, native libraries and assets."""
import argparse
from pathlib import Path
import struct
from zipfile import ZipFile

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("apk", type=Path)
parser.add_argument("abi", choices=["armeabi-v7a", "arm64-v8a", "x86", "x86_64"])
args = parser.parse_args()
machines = {"armeabi-v7a": (1, 40), "arm64-v8a": (2, 183), "x86": (1, 3), "x86_64": (2, 62)}
with ZipFile(args.apk) as apk:
    corrupt = apk.testzip()
    if corrupt:
        raise RuntimeError(f"Corrupt APK entry: {corrupt}")
    names = apk.namelist()
    abis = {name.split("/")[1] for name in names if name.startswith("lib/") and name.endswith(".so")}
    if abis != {args.abi}:
        raise RuntimeError(f"Expected only ABI {args.abi}, found {sorted(abis)}")
    for library in ["libandroid_imgui.so", "libsatdump_core.so", "libsatdump_interface.so"]:
        apk.getinfo(f"lib/{args.abi}/{library}")
    for name in names:
        if name.startswith("lib/") and name.endswith(".so"):
            header = apk.read(name)[:20]
            if header[:4] != b"\x7fELF" or header[5] != 1:
                raise RuntimeError(f"Invalid ELF header: {name}")
            if (header[4], struct.unpack_from("<H", header, 18)[0]) != machines[args.abi]:
                raise RuntimeError(f"Wrong native architecture: {name}")
    # SatDump's configuration uses JSON comments; compare the packaged source
    # bytes instead of sending it through a strict JSON parser.
    configuration = Path(__file__).resolve().parents[1] / "satdump_cfg.json"
    if apk.read("assets/satdump_cfg.json") != configuration.read_bytes():
        raise RuntimeError("Packaged configuration differs from this source revision")
    for directory in ["assets/resources/", "assets/pipelines/"]:
        if not any(name.startswith(directory) and not name.endswith("/") for name in names):
            raise RuntimeError(f"Missing assets: {directory}")
print(f"PASS: {args.apk.name}: {args.abi} ELF libraries, resources, pipelines and configuration")
