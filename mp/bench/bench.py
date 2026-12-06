#!/usr/bin/env python3
"""The bench: a server and games played by test scripts, and what each game measured.

    bench.py <game data folder> <name>=<script> [<name>=<script> ...] [--windowed] [--seconds N] [--keep]

Each <name>=<script> starts a game whose player has that name and is played by that script (mp/client/src/client.cpp,
$GTASA_MP_SCRIPT). The games run with no window (the headless build, build/headless-mp) unless --windowed (the
window build, build/macos-mp, side by side, for screenshots). The run ends when every game has quit (a script's
"quit") or after --seconds. Then, for each game, the gap between where it showed the other players and where their
own games had them is printed, grouped by what the other player was doing (the module's reports, every 200 ms).

Logs stay in the run's folder, printed at the end.
"""
import os
import re
import shutil
import socket
import subprocess
import sys
import struct
import tempfile
import time
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def free_port():
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
        probe.bind(("127.0.0.1", 0))
        return probe.getsockname()[1]


def ppm_to_png(path):
    """A script's "shot" is a binary PPM: written again as a PNG beside it, which everything opens."""
    with open(path, "rb") as file:
        fields = file.read().split(None, 4)
    if len(fields) < 5 or fields[0] != b"P6":
        return None
    width, height, pixels = int(fields[1]), int(fields[2]), fields[4]
    rows = b"".join(b"\0" + pixels[y * width * 3 : (y + 1) * width * 3] for y in range(height))

    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))

    png = path[:-4] + ".png"
    with open(png, "wb") as file:
        file.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)))
        file.write(chunk(b"IDAT", zlib.compress(rows, 6)) + chunk(b"IEND", b""))
    os.remove(path)
    return png


def main():
    arguments = sys.argv[1:]
    windowed = "--windowed" in arguments
    seconds = 180
    if "--seconds" in arguments:
        seconds = int(arguments[arguments.index("--seconds") + 1])
    players = [a.split("=", 1) for a in arguments if "=" in a and not a.startswith("--")]
    data = next((a for a in arguments if os.path.isdir(a)), None)
    if not players or data is None:
        sys.exit(__doc__)

    build = "macos-mp" if windowed else "headless-mp"
    game = os.path.join(ROOT, "build", build, "gtasa-pc.app", "Contents", "MacOS", "gtasa-pc")
    server = os.path.join(ROOT, "mp", "target", "release", "sao-server")
    for needed in (game, server):
        if not os.path.exists(needed):
            sys.exit("bench: missing %s: build it first (mp/README.md)" % needed)

    run = tempfile.mkdtemp(prefix="sao-bench-")
    address = "127.0.0.1:%d" % free_port()
    server_log = open(os.path.join(run, "server.log"), "w")
    processes = [subprocess.Popen([server, address], stdout=server_log, stderr=subprocess.STDOUT)]
    time.sleep(0.3)
    games = []
    for index, (name, script) in enumerate(players):
        user = os.path.join(run, name)
        os.makedirs(user)
        environment = dict(
            os.environ,
            GTASA_MP_SERVER=address,
            GTASA_MP_NAME=name,
            GTASA_MP_SCRIPT=os.path.abspath(script),
            GTASA_MP_REPORT_MS="200",
            GTASA_MP_RUN=run,
            GTASA_USER_DIR=user,
            GTASA_PORT_SELECT="skip",
            GTASA_PORT_WINDOWED="1",
            GTASA_PORT_PLAY="1",
            GTASA_PORT_NO_MESSAGE_BOX="1",
            ALSOFT_DRIVERS="null",
            SDL_VIDEO_WINDOW_POS="%d,40" % (index * 820),
        )
        log = open(os.path.join(run, name + ".log"), "w")
        games.append(subprocess.Popen([game, "--data", data], env=environment, stdout=log, stderr=subprocess.STDOUT))
    deadline = time.time() + seconds
    while time.time() < deadline and any(g.poll() is None for g in games):
        time.sleep(0.5)
    timed_out = [players[i][0] for i, g in enumerate(games) if g.poll() is None]
    for process in games + processes:
        if process.poll() is None:
            process.terminate()
    time.sleep(1.5)
    for process in games + processes:
        if process.poll() is None:
            process.kill()

    status = 0
    for name, _ in players:
        text = open(os.path.join(run, name + ".log"), errors="replace").read()
        print("== %s" % name)
        for problem in re.findall(r"^(?:signal .*|mp: script: not done.*|.*[Aa]ssert.*)$", text, re.M):
            print("   PROBLEM: %s" % problem)
            status = 1
        # "mp: gap <id> <metres> <what the other player was doing>"
        groups = {}
        for gap, doing in re.findall(r"^mp: gap \d+ ([\d.]+) (.*)$", text, re.M):
            groups.setdefault(doing, []).append(float(gap))
        for doing, gaps in groups.items():
            gaps.sort()
            print(
                "   %-34s %4d reports  mean %.2f m  median %.2f  95%% %.2f  worst %.2f"
                % (doing, len(gaps), sum(gaps) / len(gaps), gaps[len(gaps) // 2], gaps[int(len(gaps) * 0.95)], gaps[-1])
            )
        if not groups:
            print("   no gap reported")
    if timed_out:
        print("bench: still running after %d s, stopped: %s" % (seconds, ", ".join(timed_out)))
        status = 1
    shots = [ppm_to_png(os.path.join(run, name)) for name in sorted(os.listdir(run)) if name.endswith(".ppm")]
    for shot in shots:
        if shot:
            print("bench: shot %s" % shot)
    print("bench: logs in %s" % run)
    if "--keep" not in arguments and status == 0 and not windowed:
        shutil.rmtree(run, ignore_errors=True)
        print("bench: (removed: nothing went wrong; --keep keeps them)")
    sys.exit(status)


if __name__ == "__main__":
    main()
