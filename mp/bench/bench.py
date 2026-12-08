#!/usr/bin/env python3
"""The bench: a server and games played by test scripts, and what each game measured.

    bench.py <game data folder> <name>=<script> [<name>=<script> ...] [--windowed] [--seconds N] [--keep]
             [--ping MS] [--jitter MS] [--loss PERCENT] [--spawn POINTS] [--loadout WEAPONS]
             [--armour N]

Each <name>=<script> starts a game whose player has that name and is played by that script (mp/client/src/client.cpp,
$GTASA_MP_SCRIPT). The games run with no window (the headless build, build/headless-mp) unless --windowed (the
window build, build/macos-mp, side by side, for screenshots). The run ends when every game has quit (a script's
"quit") or after --seconds. Then, for each game, the gap between where it showed the other players and where their
own games had them is printed, grouped by what the other player was doing (the module's reports, every 200 ms).

--ping, --jitter and --loss put a bad network between the games and the server: every datagram, each way, is held
for half the ping plus up to the jitter (so datagrams overtake each other), or lost, PERCENT of them.

--spawn, --loadout and --armour are the server's $SAO_SPAWN, $SAO_LOADOUT and $SAO_ARMOUR (mp/server/src/main.rs):
where players are put in the world, with which weapons and with how much armour.

Then what a player would have seen: each game also traces, every frame and with the computer's clock, where it
has what it simulates and where it shows what the others simulate ($GTASA_MP_TRACE). One game's "shows" against
the other's "has" gives, for each player and vehicle: how far behind in time it's shown ("behind"), and how far
from the path the real one took ("off the path": what's wrong whatever the delay).

Logs stay in the run's folder, printed at the end.
"""
import bisect
import heapq
import os
import random
import re
import select
import shutil
import socket
import subprocess
import sys
import struct
import tempfile
import threading
import time
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def free_port():
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
        probe.bind(("127.0.0.1", 0))
        return probe.getsockname()[1]


class BadNetwork(threading.Thread):
    """Datagrams between the games and the server, held and lost: each game gets a socket of its own to the server."""

    def __init__(self, server, ping, jitter, loss):
        super().__init__(daemon=True)
        self.server, self.delay, self.jitter, self.loss = server, ping / 2000.0, jitter / 1000.0, loss / 100.0
        self.front = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.front.bind(("127.0.0.1", 0))
        self.address = "127.0.0.1:%d" % self.front.getsockname()[1]
        self.backs = {}  # a game's address -> its socket to the server
        self.games = {}  # that socket -> the game's address
        self.held = []  # (when to send, order, socket, datagram, to)
        self.order = 0
        self.passed = self.lost = 0
        self.random = random.Random(1)  # the same bad luck every run

    def hold(self, sock, datagram, to):
        if self.random.random() < self.loss:
            self.lost += 1
            return
        self.passed += 1
        self.order += 1
        when = time.monotonic() + self.delay + self.random.random() * self.jitter
        heapq.heappush(self.held, (when, self.order, sock, datagram, to))

    def run(self):
        while True:
            wait = 0.05
            if self.held:
                wait = max(0.0, min(wait, self.held[0][0] - time.monotonic()))
            ready, _, _ = select.select([self.front] + list(self.games), [], [], wait)
            for sock in ready:
                try:
                    datagram, sender = sock.recvfrom(2048)
                except OSError:
                    continue
                if sock is self.front:
                    back = self.backs.get(sender)
                    if back is None:
                        back = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
                        back.bind(("127.0.0.1", 0))
                        self.backs[sender] = back
                        self.games[back] = sender
                    self.hold(back, datagram, self.server)
                else:
                    self.hold(self.front, datagram, self.games[sock])
            now = time.monotonic()
            while self.held and self.held[0][0] <= now:
                _, _, sock, datagram, to = heapq.heappop(self.held)
                try:
                    sock.sendto(datagram, to)
                except OSError:
                    pass


def read_trace(text):
    """A game's trace: {"has"|"shows": {entity: [(seconds, x, y, z, label)]}}, and the entity that's its player."""
    trace = {"has": {}, "shows": {}}
    for kind, entity, ms, x, y, z, label in re.findall(
        r"^mp: (has|shows) ([pv]\d+) (\d+) (-?[\d.]+) (-?[\d.]+) (-?[\d.]+) ?(\w*)$", text, re.M
    ):
        trace[kind].setdefault(entity, []).append((int(ms) / 1000.0, float(x), float(y), float(z), label))
    return trace


def place_at(path, times, when):
    """Where a traced entity was at `when`, between its two frames around it; None if it wasn't traced then."""
    index = bisect.bisect_left(times, when)
    if index == 0 or index == len(path):
        return None
    before, after = path[index - 1], path[index]
    if after[0] - before[0] > 0.25:
        return None  # a hole in the trace: another game had it, or it was gone
    t = (when - before[0]) / (after[0] - before[0])
    return [before[i] + (after[i] - before[i]) * t for i in (1, 2, 3)], before[4]


def seen(shows, has):
    """One entity as a game showed it against the game that had it: per frame shown, (label, metres from where
    the real one was at that moment, seconds behind, metres off the real one's path)."""
    times = [sample[0] for sample in has]
    results = []
    for when, x, y, z, label in shows[::3]:
        now = place_at(has, times, when)
        if now is None:
            continue

        def off(behind):
            real = place_at(has, times, when - behind)
            if real is None:
                return None
            return ((real[0][0] - x) ** 2 + (real[0][1] - y) ** 2 + (real[0][2] - z) ** 2) ** 0.5

        # how far behind it's shown: the delay at which the real one's path comes nearest
        best, best_off = 0.0, off(0.0)
        for step in range(-5, 61):
            distance = off(step * 0.01)
            if distance is not None and distance < best_off - 1e-4:
                best, best_off = step * 0.01, distance
        results.append((label or now[1], off(0.0), best, best_off))
    return results


def contacts(traces):
    """Two vehicles of two games that came close: what each game saw of the two together.

    A game has its own vehicle and shows the other's. "Apart" is how far the two games disagree on where one car
    is from the other, at the same moment: zero when both players see the same crash. "Ghost" is how far each
    game shows the other's car from where that car's own game has it. "Nearest" is the least distance between
    the two cars' centres in each game (a car through the other shows as one game's far under the other's), and
    "fastest" the fastest a shown car moved from one frame to the next against the real one's top speed (a jump
    of the shown car is a speed no car has)."""
    lines = []
    names = sorted(traces)
    for i, a in enumerate(names):
        for b in names[i + 1 :]:
            for va, own_a in traces[a]["has"].items():
                for vb, own_b in traces[b]["has"].items():
                    if va[0] != "v" or vb[0] != "v" or vb not in traces[a]["shows"] or va not in traces[b]["shows"]:
                        continue
                    shown_b, shown_a = traces[a]["shows"][vb], traces[b]["shows"][va]
                    paths = [own_a, shown_b, shown_a, own_b]  # a's car and b's in a's game, then in b's
                    times = [[sample[0] for sample in path] for path in paths]
                    frames = []
                    for sample in own_a:
                        places = [place_at(path, when, sample[0]) for path, when in zip(paths, times)]
                        if all(places):
                            frames.append((sample[0],) + tuple(place[0] for place in places))

                    def far(p, q):
                        return ((p[0] - q[0]) ** 2 + (p[1] - q[1]) ** 2 + (p[2] - q[2]) ** 2) ** 0.5

                    # a script's warp puts a car somewhere at once: what counts starts a second after the last
                    warped = [
                        after[0]
                        for before, after in zip(frames, frames[1:])
                        if after[0] - before[0] < 0.1 and max(far(before[1], after[1]), far(before[4], after[4])) > 3.0
                    ]
                    if warped:
                        frames = [f for f in frames if f[0] > warped[-1] + 1.0]
                    if not frames:
                        continue

                    close = [f[0] for f in frames if min(far(f[1], f[2]), far(f[3], f[4])) < 7.0]
                    if not close:
                        continue
                    first, last = close[0], close[-1]
                    window = [f for f in frames if first - 0.3 <= f[0] <= last + 1.5]
                    apart = sorted(
                        far([f[2][k] - f[1][k] for k in range(3)], [f[4][k] - f[3][k] for k in range(3)]) for f in window
                    )
                    ghost_a = max(far(f[1], f[3]) for f in window)  # a's car as b shows it
                    ghost_b = max(far(f[2], f[4]) for f in window)
                    off = [f[0] for f in window if max(far(f[1], f[3]), far(f[2], f[4])) > 0.25]
                    settled = (off[-1] - first) if off else 0.0

                    def fastest(index):
                        best = 0.0
                        for before, after in zip(window, window[1:]):
                            if 0.004 < after[0] - before[0] < 0.1:
                                best = max(best, far(before[index], after[index]) / (after[0] - before[0]))
                        return best

                    lines.append(
                        "   %s's %s and %s's %s, close for %.1f s: apart %.2f m median, %.2f at 95%%, %.2f worst, %.2f "
                        "at the end"
                        % (a, va, b, vb, last - first, apart[len(apart) // 2], apart[int(len(apart) * 0.95)], apart[-1],
                           far([window[-1][2][k] - window[-1][1][k] for k in range(3)],
                               [window[-1][4][k] - window[-1][3][k] for k in range(3)]))
                    )
                    lines.append(
                        "      ghost: %s's car in %s's game %.2f m worst, %s's in %s's %.2f; both within 0.25 m again "
                        "%.2f s after they came close" % (a, b, ghost_a, b, a, ghost_b, settled)
                    )
                    lines.append(
                        "      nearest: %.2f m in %s's game, %.2f in %s's;  fastest: %s's car %.0f m/s real, %.0f shown; "
                        "%s's %.0f real, %.0f shown"
                        % (min(far(f[1], f[2]) for f in window), a, min(far(f[3], f[4]) for f in window), b,
                           a, fastest(1), fastest(3), b, fastest(4), fastest(2))
                    )
    return lines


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

    def option(name):
        return float(arguments[arguments.index(name) + 1]) if name in arguments else 0.0

    ping, jitter, loss = option("--ping"), option("--jitter"), option("--loss")

    run = tempfile.mkdtemp(prefix="sao-bench-")
    port = free_port()
    address = "127.0.0.1:%d" % port
    server_log = open(os.path.join(run, "server.log"), "w")
    server_environment = dict(os.environ)
    for name, variable in (("--spawn", "SAO_SPAWN"), ("--loadout", "SAO_LOADOUT"), ("--armour", "SAO_ARMOUR"),
                           ("--time", "SAO_TIME"), ("--weather", "SAO_WEATHER")):
        if name in arguments:
            server_environment[variable] = arguments[arguments.index(name) + 1]
    processes = [
        subprocess.Popen([server, address], env=server_environment, stdout=server_log, stderr=subprocess.STDOUT)
    ]
    time.sleep(0.3)
    network = None
    if ping or jitter or loss:
        network = BadNetwork(("127.0.0.1", port), ping, jitter, loss)
        network.start()
        address = network.address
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
            GTASA_MP_TRACE="1",
            GTASA_USER_DIR=user,
            GTASA_PORT_SELECT="skip",
            GTASA_PORT_WINDOWED="1",
            GTASA_PORT_PLAY="1",
            GTASA_PORT_NO_MESSAGE_BOX="1",
            ALSOFT_DRIVERS="null",
            SDL_VIDEO_WINDOW_POS="%d,40" % (index * 820),
        )
        # the games' identities, kept from one run to the next ($SAO_BENCH_IDENTITIES, a folder): without it each
        # run's games are new players
        if os.environ.get("SAO_BENCH_IDENTITIES"):
            environment["GTASA_MP_IDENTITY"] = os.path.join(os.environ["SAO_BENCH_IDENTITIES"], name + ".key")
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
        # weapons, health and death: what this game was told and what it reported
        fights = [
            ("put in the world", r"^mp: put in the world"),
            ("hits on a player", r"^mp: hit player"),
            ("things thrown", r"^mp: threw weapon"),
            ("seen thrown", r"^mp: player \d+ threw weapon \d+$"),
            ("fight commands", r"^mp: own fight command"),
            ("reloads", r"^mp: own reload"),
            ("reloads seen", r"^mp: player \d+ reloads"),
            ("fired from a vehicle", r"^mp: own fire from a vehicle"),
            ("seen firing from a vehicle", r"^mp: player \d+ fires from a vehicle"),
            ("in the head", r"^mp: in the head"),
            ("hits on a vehicle", r"^mp: hit vehicle"),
            ("own vehicle hit", r"^mp: vehicle \d+ hit by player"),
            ("went off", r"^mp: weapon \d+ went off"),
            ("hurt by a player's fire or gas", r"^mp: hurt by player"),
            ("times hurt by a player", r"^mp: health \d+, by player [1-9]"),
            ("deaths it was told of", r"^mp: player \d+ died"),
        ]
        counts = [(what, len(re.findall(pattern, text, re.M))) for what, pattern in fights]
        if any(count for what, count in counts[1:]):
            print("   " + ";  ".join("%s: %d" % entry for entry in counts))
            healths = re.findall(r"^mp: own health (\d+), weapon (\d+)$", text, re.M)
            print("   own health, weapon: " + " ".join("%s/%s" % entry for entry in healths[:40]))
            armours = re.findall(r"^mp: own armour (\d+)$", text, re.M)
            if armours != ["0"]:
                print("   own armour: " + " ".join(armours[:40]))
            weapons = re.findall(r"^mp: hit player \d+ with weapon (\d+)$", text, re.M)
            if weapons:
                print("   hit with weapons: " + " ".join("%s x%d" % (w, weapons.count(w)) for w in sorted(set(weapons), key=int)))
            for line in re.findall(r"^mp: player \d+ died, by player \d+'s weapon \d+$", text, re.M)[:6]:
                print("   " + line[4:])
        # vehicles' damage: what this game had or showed last, for each vehicle
        damage = {}
        for vehicle, side, what in re.findall(r"^mp: vehicle (\d+) (has|shows): (.*)$", text, re.M):
            damage[vehicle] = (side, what, damage.get(vehicle, (0, 0, 0))[2] + 1)
        for vehicle, (side, what, changes) in sorted(damage.items()):
            if changes > 1:
                print("   vehicle %s, %s at the end (%d changes): %s" % (vehicle, side, changes, what))
    # what a player would have seen: each game's "shows" against the "has" of the game that had it
    traces = {name: read_trace(open(os.path.join(run, name + ".log"), errors="replace").read()) for name, _ in players}
    for name, _ in players:
        groups = {}
        for entity, shows in traces[name]["shows"].items():
            for other, trace in traces.items():
                if other != name and entity in trace["has"]:
                    kind = "player" if entity[0] == "p" else "vehicle"
                    for label, now, behind, off in seen(shows, trace["has"][entity]):
                        if kind == "player" and label in ("car", "door"):
                            continue  # sat in a vehicle or at its door: the vehicle is the measure
                        groups.setdefault("%s, %s" % (kind, label), []).append((now, behind, off))
        if groups:
            print("== %s saw" % name)
        for what, results in sorted(groups.items()):
            behind = sorted(r[1] for r in results)
            off = sorted(r[2] for r in results)
            now = sorted(r[0] for r in results)
            print(
                "   %-16s %5d frames  behind %3.0f ms median, %3.0f at 95%%;  off the path %.2f m median, %.2f at 95%%, "
                "%.2f worst;  from where it really was %.2f m median, %.2f at 95%%"
                % (
                    what,
                    len(results),
                    behind[len(behind) // 2] * 1000,
                    behind[int(len(behind) * 0.95)] * 1000,
                    off[len(off) // 2],
                    off[int(len(off) * 0.95)],
                    off[-1],
                    now[len(now) // 2],
                    now[int(len(now) * 0.95)],
                )
            )
    # what each player's body was at (jump, climb, swim...) in its own game and in the others', in seconds of the run
    bodies = []
    for name, _ in players:
        text = open(os.path.join(run, name + ".log"), errors="replace").read()
        for side, entity, ms, body in re.findall(r"^mp: body (has|shows) (p\d+) (\d+) (\w+)$", text, re.M):
            bodies.append((int(ms), entity, name, side, body))
    if bodies:
        bodies.sort()
        start = bodies[0][0]
        print("== bodies")
        for ms, entity, name, side, body in bodies:
            print("   %7.2f  %s %-5s %-6s in %s" % ((ms - start) / 1000.0, entity, side, body, name))
    # and which way the vehicles pointed: shown against real, at the same moment
    yaws = {}
    for name, _ in players:
        text = open(os.path.join(run, name + ".log"), errors="replace").read()
        for kind, entity, ms, yaw in re.findall(r"^mp: yaw (has|shows) (v\d+) (\d+) (-?[\d.]+)$", text, re.M):
            yaws.setdefault((name, kind, entity), []).append((int(ms) / 1000.0, float(yaw)))
    for (name, kind, entity), shows in sorted(yaws.items()):
        if kind != "shows":
            continue
        for (other, other_kind, other_entity), has in yaws.items():
            if other == name or other_kind != "has" or other_entity != entity:
                continue
            times = [sample[0] for sample in has]
            turned = []
            for when, yaw in shows:
                index = bisect.bisect_left(times, when)
                if 0 < index < len(has) and has[index][0] - has[index - 1][0] < 0.25:
                    turned.append(abs((yaw - has[index][1] + 180.0) % 360.0 - 180.0))
            if turned:
                turned.sort()
                print(
                    "   %s saw vehicle %s pointing %.1f degrees off (median), %.1f at 95%%, %.1f worst"
                    % (name, entity[1:], turned[len(turned) // 2], turned[int(len(turned) * 0.95)], turned[-1])
                )
    # and how they were tilted (a bike's lean, a wheelie): shown against real, at the same moment
    tilts = {}
    for name, _ in players:
        text = open(os.path.join(run, name + ".log"), errors="replace").read()
        for kind, entity, ms, pitch, roll in re.findall(
            r"^mp: tilt (has|shows) (v\d+) (\d+) (-?[\d.]+) (-?[\d.]+)$", text, re.M
        ):
            tilts.setdefault((name, kind, entity), []).append((int(ms) / 1000.0, float(pitch), float(roll)))
    for (name, kind, entity), shows in sorted(tilts.items()):
        if kind != "shows":
            continue
        for (other, other_kind, other_entity), has in tilts.items():
            if other == name or other_kind != "has" or other_entity != entity:
                continue
            times = [sample[0] for sample in has]
            for axis, what in ((1, "nose up"), (2, "leant")):
                off = []
                for sample in shows:
                    index = bisect.bisect_left(times, sample[0])
                    if 0 < index < len(has) and has[index][0] - has[index - 1][0] < 0.25:
                        off.append(abs(sample[axis] - has[index][axis]))
                real = [abs(sample[axis]) for sample in has]
                if off and max(real) > 3.0:
                    off.sort()
                    print(
                        "   %s saw vehicle %s %s (to %.0f degrees in its own game) %.1f degrees off (median), %.1f at "
                        "95%%, %.1f worst"
                        % (name, entity[1:], what, max(real), off[len(off) // 2], off[int(len(off) * 0.95)], off[-1])
                    )
    # and their moving parts: shown against real at the same moment, for those that moved
    parts = {}
    for name, _ in players:
        text = open(os.path.join(run, name + ".log"), errors="replace").read()
        for kind, entity, ms, values in re.findall(r"^mp: parts (has|shows) (v\d+) (\d+) ([-\d. ]+)$", text, re.M):
            parts.setdefault((name, kind, entity), []).append((int(ms) / 1000.0,) + tuple(map(float, values.split())))
    names = (
        ("engine speed", "", 1.0),
        ("landing gear", " (0 down, 1 up)", 1.0),
        ("moving part", " (of 1)", 1.0 / 20000.0),
        ("turret turn", " degrees", 57.29578),
        ("turret lift", " degrees", 57.29578),
        ("nitro", " (0 off, 1 on)", 1.0),
        ("towed vehicle", " (1 when not the same one)", 0.0),
    )
    for (name, kind, entity), shows in sorted(parts.items()):
        if kind != "shows":
            continue
        for (other, other_kind, other_entity), has in parts.items():
            if other == name or other_kind != "has" or other_entity != entity:
                continue
            times = [sample[0] for sample in has]
            for axis, (what, unit, scale) in enumerate(names, 1):
                off = []
                for sample in shows:
                    index = bisect.bisect_left(times, sample[0])
                    if 0 < index < len(has) and has[index][0] - has[index - 1][0] < 0.25:
                        if scale:
                            off.append(abs(sample[axis] - has[index][axis]) * scale)
                        else:
                            off.append(float(sample[axis] != has[index][axis]))
                real = [sample[axis] for sample in has]
                if off and max(real) != min(real):
                    mean = sum(off) / len(off)
                    off.sort()
                    print(
                        "   %s saw vehicle %s's %s (%.2f to %.2f in its own game) %.2f%s off (mean), %.2f at 95%%, "
                        "%.2f worst"
                        % (
                            name, entity[1:], what, min(real) * (scale or 1.0), max(real) * (scale or 1.0), mean, unit,
                            off[int(len(off) * 0.95)], off[-1],
                        )
                    )
    met = contacts(traces)
    if met:
        print("== contacts")
        print("\n".join(met))
    if network:
        print(
            "bench: network: ping %.0f ms, jitter %.0f ms, loss %.0f%%: %d datagrams passed, %d lost"
            % (ping, jitter, loss, network.passed, network.lost)
        )
    if timed_out:
        print("bench: still running after %d s, stopped: %s" % (seconds, ", ".join(timed_out)))
        status = 1
    shots = [ppm_to_png(os.path.join(run, name)) for name in sorted(os.listdir(run)) if name.endswith(".ppm") and not re.search(r"-f\d+\.ppm$", name)]  # a film's frames stay as they are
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
