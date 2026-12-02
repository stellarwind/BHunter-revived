"""Build the SDL-free BHunter dedicated server for 32-bit Windows or Linux."""

import argparse
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

from stage_levels import stage_levels

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default=os.environ.get("BH_GCC", "gcc"))
    parser.add_argument("--output-dir", type=Path, default=ROOT / "build_server")
    args = parser.parse_args()

    windows = os.name == "nt"
    if not windows and not sys.platform.startswith("linux"):
        parser.error("The server build supports Windows and Linux.")
    cc = shutil.which(args.cc)
    if not cc:
        parser.error(f"Compiler not found: {args.cc}")
    target = subprocess.check_output([cc, "-dumpmachine"], text=True).strip()
    expected = r"i[3-6]86-w64-mingw32" if windows else r"(?:i[3-6]86|x86_64)-.*linux-.*"
    if not re.fullmatch(expected, target):
        parser.error(f"An x86 {'32-bit MinGW-w64' if windows else 'Linux'} compiler is required. Found {target}.")

    enet = ROOT / "third_party/enet"
    platform = "win32" if windows else "unix"
    architecture = [] if windows else [
        "-m32", "-march=i686", "-mfpmath=387", "-include", "src/Platform/bh_linux_compat.h",
    ]
    linux_sources = [] if windows else ["src/Math/bh_random.c"]
    libraries = ["-lwinmm", "-lws2_32"] if windows else ["-lm"]
    out = (ROOT / args.output_dir).resolve()
    out.mkdir(parents=True, exist_ok=True)
    executable = out / ("BHunter-server.exe" if windows else "BHunter-server")
    with TemporaryDirectory(dir=out) as scratch:
        candidate = Path(scratch) / executable.name
        subprocess.run(
            [
                cc, "-std=gnu23", "-O2", "-flto", "-fno-strict-aliasing", "-fwrapv",
                "-ffunction-sections", "-fdata-sections", "-DBH_SERVER_HEADLESS", *architecture,
                "-I", str(enet / "include"),
                "src/server/bh_server_main.c", "src/server/bh_server_session.c", "src/server/bh_server_traffic.c",
                "src/server/bh_server_bots.c", "src/server/bh_server_bot_world.c",
                "src/Network/bh_network_game.c", "src/Network/bh_network_world.c", "src/Network/bh_network_world_load.c",
                "src/Network/bh_network_codec.c", "src/Assets/bh_level_records.c", "src/Assets/bh_vfile.c",
                "src/Game/Scripts/bh_script_args.c",
                "src/Math/bh_fp.c", "src/Math/bh_math.c", "src/Math/bh_position.c", "src/Math/bh_rotation.c",
                "src/Math/bh_round.c", "src/Camera/bh_axis_snap.c", "src/Camera/bh_camera_curve.c",
                "src/Game/Actors/bh_actor_pursuit_route.c", "src/Game/Actors/bh_actor_route.c",
                "src/Network/bh_bot_controller.c", "src/Network/bh_network_bot_weapon_sim.c",
                "src/Network/bh_network_bot_actor_simulation.c",
                "src/Physics/bh_physics_response.c",
                "src/Game/Entities/bh_entities.c", "src/Game/Entities/bh_entity_collision.c",
                "src/Game/Weapons/bh_target_steering.c",
                "src/Graphics/Models/bh_geometry.c", "src/Graphics/Models/bh_geometry_radius.c",
                "src/Physics/bh_collision_model.c", "src/Physics/bh_collision_query.c",
                "src/World/bh_bsp.c", "src/World/bh_portals.c", "src/World/bh_world_query.c",
                "src/World/bh_scene.c", "src/World/bh_segment_query.c", "src/World/bh_world_geometry.c",
                "src/World/bh_world_segment.c", "src/World/Routes/bh_navigation.c", "src/World/Routes/bh_route_choice.c",
                "src/World/Routes/bh_route_curve_length.c", "src/World/Routes/bh_route_guided.c",
                "src/World/Routes/bh_route_query.c",
                *linux_sources,
                *(str(enet / f"{name}.c") for name in (
                    "callbacks", "compress", "host", "list", "packet", "peer", "protocol", platform,
                )),
                "-Wl,--gc-sections", *libraries, "-o", str(candidate),
            ],
            cwd=ROOT, check=True,
        )
        candidate.replace(executable)
    stage_levels(out)
    print(f"Built {executable}")


if __name__ == "__main__":
    main()
