#!/usr/bin/env python3
"""Rotate the dedicated server through map-playlist.txt at midnight UTC."""

import argparse
from datetime import datetime, timedelta, timezone
import fcntl
import json
import logging
from pathlib import Path
import re
import signal
import subprocess
import tempfile
import threading
import time

SERVICE = "bhunter.service"
SERVER = Path("/opt/bhunter/current/BHunter-server")
ASSETS = Path("/opt/bhunter/shared/GAME_DATA")
OVERRIDE = Path("/etc/systemd/system/bhunter.service.d/20-map-rotation.conf")
PLAYLIST = Path("/home/bhunter-admin/map-playlist.txt")
STATE = Path("/var/lib/bhunter-map-rotation/state.json")
PORT = 27890
LOG = logging.getLogger("bhunter-map-rotation")


def read_playlist(path):
    entries = []
    for number, line in enumerate(path.read_text().splitlines(), 1):
        fields = line.partition("#")[0].split()
        if not fields:
            continue
        if (len(fields) != 3 or not re.fullmatch(r"[a-z0-9][a-z0-9-]*", fields[0]) or
                not re.fullmatch(r"[0-8]", fields[1]) or fields[2] not in ("on", "off")):
            raise ValueError(f"{path}:{number}: expected levelname, 0-8 bots, on/off")
        if not (ASSETS / (fields[0] + ".bhlevel")).is_file():
            raise ValueError(f"{path}:{number}: unknown level {fields[0]}")
        entries.append((fields[0], int(fields[1]), fields[2]))
    if not entries:
        raise ValueError(f"{path}: playlist is empty")
    return entries


def atomic_write(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as stream:
        temporary = Path(stream.name)
        try:
            stream.write(data)
            stream.flush()
            temporary.chmod(0o644)
            temporary.replace(path)
        finally:
            temporary.unlink(missing_ok=True)


def restart_server():
    subprocess.run(["systemctl", "restart", SERVICE], check=True)
    deadline = time.monotonic() + 12
    while time.monotonic() < deadline:
        pid = subprocess.check_output(
            ["systemctl", "show", SERVICE, "--property=MainPID", "--value"], text=True,
        ).strip()
        if pid.isdigit() and int(pid) > 1:
            sockets = subprocess.check_output(["ss", "-H", "-lunp"], text=True)
            if f"pid={pid}," in sockets:
                return
        time.sleep(.25)
    raise RuntimeError(f"{SERVICE} did not open its UDP socket")


def rotate(playlist_path, state_path, now):
    today = now.astimezone(timezone.utc).date().isoformat()
    state = json.loads(state_path.read_text()) if state_path.exists() else {}
    # A daemon restart or backward clock adjustment must not rotate twice.
    if state.get("day", "") >= today:
        return False
    entries = read_playlist(playlist_path)
    index = (state.get("index", -1) + 1) % len(entries)
    level, bots, traffic = entries[index]
    previous = OVERRIDE.read_bytes() if OVERRIDE.exists() else None
    config = (
        "# Managed by bhunter-map-rotation. Edit map-playlist.txt instead.\n"
        f"[Unit]\nDescription=BHunter Dedicated Server ({level})\n\n[Service]\nExecStart=\n"
        f"ExecStart={SERVER} --level {level} --bots {bots} --asset-dir {ASSETS} --port {PORT}\n"
    ).encode()
    atomic_write(OVERRIDE, config)
    try:
        subprocess.run(["systemctl", "daemon-reload"], check=True)
        restart_server()
        atomic_write(state_path, (json.dumps({"day": today, "index": index, "level": level}) + "\n").encode())
    except (OSError, subprocess.SubprocessError, RuntimeError):
        if previous is None:
            OVERRIDE.unlink(missing_ok=True)
        else:
            atomic_write(OVERRIDE, previous)
        subprocess.run(["systemctl", "daemon-reload"], check=True)
        restart_server()
        raise
    LOG.info("Started %s with %d bots; traffic=%s recorded, traffic override unsupported", level, bots, traffic)
    return True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--playlist", type=Path, default=PLAYLIST)
    parser.add_argument("--state", type=Path, default=STATE)
    parser.add_argument("--check", action="store_true", help="Validate the playlist without changing the server")
    parser.add_argument("--once", action="store_true", help="Apply today's rotation if due, then exit")
    args = parser.parse_args()
    logging.basicConfig(level=logging.INFO, format="%(asctime)s UTC %(levelname)s %(message)s")
    logging.Formatter.converter = time.gmtime
    if args.check:
        for level, bots, traffic in read_playlist(args.playlist):
            print(f"{level} {bots} {traffic}")
        return
    args.state.parent.mkdir(parents=True, exist_ok=True)
    with args.state.with_suffix(".lock").open("w") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        stopped = threading.Event()
        for sig in (signal.SIGTERM, signal.SIGINT):
            signal.signal(sig, lambda *_: stopped.set())
        while not stopped.is_set():
            now = datetime.now(timezone.utc)
            try:
                rotate(args.playlist, args.state, now)
            except (OSError, ValueError, subprocess.SubprocessError, RuntimeError):
                if args.once:
                    raise
                LOG.exception("Rotation failed; preserving the previous map and retrying in 60 seconds")
                stopped.wait(60)
                continue
            if args.once:
                return
            midnight = (now + timedelta(days=1)).replace(hour=0, minute=0, second=0, microsecond=0)
            # Recheck the clock at least once a minute to handle clock corrections.
            stopped.wait(min(60, max(0, (midnight - datetime.now(timezone.utc)).total_seconds())))


if __name__ == "__main__":
    main()
