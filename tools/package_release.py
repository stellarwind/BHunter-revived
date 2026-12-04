"""Package the Windows client, Linux client and Linux server for an existing release."""

import argparse
import hashlib
import io
import json
from pathlib import Path
import re
import tarfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
LAUNCHER = b'''#!/bin/sh
set -eu
cd -- "$(dirname -- "$0")"
mkdir -p -- settings
export LD_LIBRARY_PATH="$PWD/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export SDL_VIDEODRIVER=x11
exec ./BHUNTER --asset-dir "$PWD" --settings-dir "$PWD/settings" "$@" > "$PWD/last-run.log" 2>&1
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--version", required=True)
    parser.add_argument("--windows-runtime", type=Path, default=ROOT / "build")
    parser.add_argument("--linux-runtime", type=Path, required=True,
                        help="Directory containing BHUNTER, BHunter-server, LICENCES and libSDL3.so.0")
    parser.add_argument("--output-dir", type=Path)
    args = parser.parse_args()
    if not re.fullmatch(r"\d+\.\d+\.\d+", args.version):
        parser.error("Expected a version such as 0.5.5")
    windows = args.windows_runtime.resolve()
    cache = ROOT / "build-cache/gcc" / hashlib.sha256(str(windows).encode()).hexdigest()[:12]
    record = json.loads((cache / "build.json").read_text())
    if not record.get("passed") or record.get("debugging") or record.get("symbols"):
        parser.error("Build the Windows release first")
    if record["executable_sha256"] != hashlib.sha256((windows / "BHUNTER.exe").read_bytes()).hexdigest():
        parser.error("Windows executable differs from its build record")
    for name, digest in record["sources"].items():
        if hashlib.sha256((ROOT / name).read_bytes()).hexdigest() != digest:
            parser.error(f"Source changed since build: {name}")
    linux = args.linux_runtime.resolve()
    for name in ("BHUNTER", "BHunter-server", "libSDL3.so.0"):
        header = (linux / name).read_bytes()[:20]
        if header[:6] != b"\x7fELF\x01\x01" or header[18:20] != b"\x03\x00":
            parser.error(f"Expected a 32-bit x86 Linux runtime: {linux / name}")
    out = args.output_dir or ROOT / "dist" / ("v" + args.version)
    out.mkdir(parents=True, exist_ok=True)
    levels = sorted((ROOT / "levels").glob("*.bhlevel"))
    name = "BHunter-" + args.version
    archive = out / (name + "-windows-x86.zip")
    with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED) as bundle:
        for member in ("BHUNTER.exe", "SDL3.dll", "LICENCES"):
            bundle.write(windows / member, name + "/" + member)
        for level in levels:
            bundle.write(level, name + "/GAME_DATA/" + level.name)
    files = [archive]
    for platform, members in (
        ("linux-x86", [("BHUNTER", linux / "BHUNTER", 0o755),
                       ("lib/libSDL3.so.0", linux / "libSDL3.so.0", 0o755),
                       ("LICENCES", linux / "LICENCES", 0o644), ("run.sh", LAUNCHER, 0o755)]),
        ("linux-server-x86", [("BHunter-server", linux / "BHunter-server", 0o755),
                              ("LICENCES", linux / "LICENCES", 0o644)]),
    ):
        prefix = name + "-" + platform
        archive = out / (prefix + ".tar.gz")
        members += [("GAME_DATA/" + level.name, level, 0o644) for level in levels]
        with tarfile.open(archive, "w:gz") as bundle:
            for member, source, mode in members:
                data = source if isinstance(source, bytes) else source.read_bytes()
                info = tarfile.TarInfo(prefix + "/" + member)
                info.size, info.mode = len(data), mode
                bundle.addfile(info, io.BytesIO(data))
        files.append(archive)
    for archive in files:
        checksum = hashlib.sha256(archive.read_bytes()).hexdigest()
        archive.with_name(archive.name + ".sha256").write_bytes(f"{checksum}  {archive.name}\n".encode("ascii"))
        print(f"{archive.name}: {checksum}")


if __name__ == "__main__":
    main()
