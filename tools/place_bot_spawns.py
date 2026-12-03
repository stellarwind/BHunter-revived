"""Author seven open, separated bot starts per shipped level and verify their collision clearance."""

import argparse
import json
import math
import os
from pathlib import Path
import re
import struct
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
ENTRY = "bot-spawns.txt"


def build_probe(cc, output):
    sources = re.findall(r'"(src/[^"\n]+\.c)"', (ROOT / "tools/build_server.py").read_text())
    sources = [name for name in sources if name not in {"src/server/bh_server_main.c", "src/Math/bh_random.c"}]
    windows = os.name == "nt"
    architecture = [] if windows else ["-m32", "-march=i686", "-mfpmath=387", "-include", "src/Platform/bh_linux_compat.h"]
    libraries = ["-lwinmm", "-lws2_32"] if windows else ["-lm"]
    if not windows:
        sources.append("src/Math/bh_random.c")
    output.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run([cc, "-std=gnu23", "-O2", "-flto", "-fno-strict-aliasing", "-fwrapv",
        "-ffunction-sections", "-fdata-sections", "-DBH_SERVER_HEADLESS", *architecture,
        "-I", "third_party/enet/include", "tools/bot_spawn_probe.c", *sources,
        *[str(path) for path in (ROOT / "third_party/enet").glob("*.c")
          if path.stem not in {"unix", "win32"} or path.stem == ("win32" if windows else "unix")],
        "-Wl,--gc-sections", *libraries, "-o", str(output)], cwd=ROOT, check=True)


def read_package(path):
    data = path.read_bytes()
    count, = struct.unpack_from("<I", data)
    if count > (len(data) - 4) // 256:
        raise ValueError(f"Invalid package directory: {path}")
    entries = {}
    for i in range(count):
        name, begin, end = struct.unpack_from("<248sII", data, 4 + 256 * i)
        name = name.split(b"\0", 1)[0].decode("ascii")
        if name in entries or not 4 + 256 * count <= begin <= end <= len(data):
            raise ValueError(f"Invalid package entry: {path}: {name}")
        entries[name] = data[begin:end]
    return entries


def write_package(path, entries):
    offset = 4 + 256 * len(entries)
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as output:
        temporary = Path(output.name)
        output.write(struct.pack("<I", len(entries)))
        for name, data in entries.items():
            output.write(struct.pack("<248sII", name.encode("ascii"), offset, offset + len(data)))
            offset += len(data)
        for data in entries.values():
            output.write(data)
    try:
        if read_package(temporary) != entries:
            raise ValueError(f"Package verification failed: {path}")
        temporary.replace(path)
    finally:
        temporary.unlink(missing_ok=True)


def select_points(stdout):
    candidates = []
    for line in stdout.splitlines():
        if not line.startswith("POINT "):
            continue
        _, x, y, z, yaw, clearance, room, human, model = line.split()
        candidates.append(dict(position=[float(x), float(y), float(z)], yaw=float(yaw),
            clearance=float(clearance), room=int(room), human_distance=float(human), model=model))
    chosen = []
    for _ in range(7):
        available = [point for point in candidates
                     if all(math.dist(point["position"], other["position"]) >= 80 for other in chosen)]
        if not available:
            raise ValueError("Not enough open, separated route-room positions for seven bot starts")
        def score(point):
            separation = min((math.dist(point["position"], other["position"]) for other in chosen), default=0)
            return point["clearance"] * 2 + min(separation, 600) * .15
        chosen.append(max(available, key=score))
    return chosen


def metadata(points):
    lines = ["BH_BOT_SPAWNS 1", "# x y z yaw_degrees; seven reusable bot-only starts"]
    for point in points:
        x, y, z = point["position"]
        lines.append(f"{x:.6f} {y:.6f} {z:.6f} {point['yaw']:.6f}")
    return ("\n".join(lines) + "\n").encode("ascii")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default=os.environ.get("BH_GCC", "gcc"))
    parser.add_argument("--base-archive", type=Path, default=ROOT / "GAME_DATA/Bhunter.bin")
    parser.add_argument("--verify-only", action="store_true")
    parser.add_argument("--runs", type=int, default=1)
    parser.add_argument("--ticks", type=int, default=900)
    parser.add_argument("maps", nargs="*")
    args = parser.parse_args()
    if args.runs < 1 or args.ticks < 300:
        parser.error("--runs must be positive and --ticks must be at least 300")
    out = ROOT / "build_server/bot-spawn-authoring"
    probe = out / ("bot-spawn-probe.exe" if os.name == "nt" else "bot-spawn-probe")
    build_probe(args.cc, probe)
    maps = [ROOT / "levels" / (name + ".bhlevel") for name in args.maps] if args.maps else sorted((ROOT / "levels").glob("*.bhlevel"))
    planned = {}
    if not args.verify_only:
        for path in maps:
            result = subprocess.run([str(probe), str(args.base_archive), str(path)], cwd=ROOT,
                                    capture_output=True, text=True, check=True)
            points = select_points(result.stdout)
            entries = read_package(path)
            entries[ENTRY] = metadata(points)
            # Validate the completed package before replacing the shipped map.
            candidate = out / path.name
            write_package(candidate, entries)
            subprocess.run([str(probe), str(args.base_archive), str(candidate), "--verify"], cwd=ROOT, check=True)
            planned[path] = (points, entries)
        for path, (points, entries) in planned.items():
            before = read_package(path)
            write_package(path, entries)
            after = read_package(path)
            if {k: v for k, v in before.items() if k != ENTRY} != {k: v for k, v in after.items() if k != ENTRY}:
                raise ValueError(f"Existing level content changed: {path}")
            print(f"{path.stem}: seven bot starts; clearance {min(p['clearance'] for p in points):.2f}+; human separation {min(p['human_distance'] for p in points):.2f}+", flush=True)
        (out / "placements.json").write_text(json.dumps({path.stem: points for path, (points, _) in planned.items()}, indent=2) + "\n")
    else:
        for path in maps:
            for run in range(args.runs):
                seed = (12345 + run * 2654435761) & 0xFFFFFFFF
                print(f"{path.stem}: run {run + 1}, seed {seed}", flush=True)
                subprocess.run([str(probe), str(args.base_archive), str(path), "--verify", str(seed), str(args.ticks)],
                               cwd=ROOT, check=True)


if __name__ == "__main__":
    main()
