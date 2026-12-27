"""Collect one tested Actions run into release packages with checksums."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("artifacts", type=Path)
parser.add_argument("output", type=Path)
args = parser.parse_args()
args.output.mkdir(parents=True, exist_ok=True)


def copy_one(artifact, pattern, destination):
    matches = sorted((args.artifacts / artifact).glob(pattern))
    if len(matches) != 1:
        raise RuntimeError(f"Expected one {artifact}/{pattern}, found {len(matches)}")
    shutil.copy2(matches[0], args.output / destination)


for architecture in ["x64", "arm64"]:
    root = args.artifacts / f"SatDump-Windows_{architecture}_Portable"
    for required in ["satdump.exe", "satdump-ui.exe", "satdump_core.dll", "satdump_cfg.json", "plugins", "resources", "pipelines"]:
        if not (root / required).exists():
            raise RuntimeError(f"Incomplete portable package: {root / required}")
    shutil.make_archive(str(args.output / f"SatDump-Windows_{architecture}_Portable"), "zip", root)
    copy_one(f"SatDump-Windows_{architecture}_Installer", "SatDump-*.exe", f"SatDump-Windows_{architecture}_Installer.exe")

for ubuntu in ["22.04", "24.04"]:
    copy_one(f"SatDump-Ubuntu-{ubuntu}", "*.deb", f"satdump_ubuntu_{ubuntu}_amd64.deb")
copy_one("SatDump-Pi64-Latest", "*.deb", "satdump_ubuntu_24.04_arm64.deb")
copy_one("SatDump-AppImage", "*.AppImage", "SatDump-x86_64.AppImage")
for architecture in ["Intel", "Silicon"]:
    copy_one(f"SatDump-macOS-{architecture}", "*.dmg", f"SatDump-macOS-{architecture}.dmg")
for abi in ["arm64-v8a", "armeabi-v7a", "x86_64", "x86"]:
    copy_one(f"SatDump-Android-{abi}-unsigned", "*.apk", f"SatDump-Android-{abi}-unsigned.apk")
    copy_one(f"SatDump-Android-{abi}-debug", "*.apk", f"SatDump-Android-{abi}-debug.apk")

files = []
for path in sorted(args.output.iterdir()):
    if path.name in ("manifest.json", "SHA256SUMS"):
        continue
    with path.open("rb") as stream:
        digest = hashlib.file_digest(stream, "sha256").hexdigest()
    files.append({"name": path.name, "bytes": path.stat().st_size, "sha256": digest})
manifest = {
    "commit": os.environ.get("GITHUB_SHA"),
    "run": os.environ.get("GITHUB_RUN_ID"),
    "repository": os.environ.get("GITHUB_REPOSITORY"),
    "android": {
        "unsigned": "Release APKs require the owner's signing key before installation.",
        "debug": "Installable test APKs use the Android debug signing key.",
        "runtime_test": "x86_64 Android API 29 emulator; ARM ABIs checked for ELF architecture and assets.",
    },
    "files": files,
}
(args.output / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
(args.output / "SHA256SUMS").write_text("".join(f"{f['sha256']}  {f['name']}\n" for f in files), encoding="utf-8")
print(f"Collected {len(files)} packages for commit {manifest['commit']}")
