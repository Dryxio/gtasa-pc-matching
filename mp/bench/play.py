#!/usr/bin/env python3
"""Starts a server with the test commands and games in windows side by side, to play by hand.

    play.py <game data folder> [<players, 2>] [--spawn "x,y,z,heading;..."]

The games are named A, B…; each keeps its settings in its own folder. Click a window to play in it; T opens the
chat, where /help lists the commands (/weapons, /veh infernus, /tp B, /skin 105…). Stops everything when one game is
closed, or at Ctrl-C.
"""
import os, socket, subprocess, sys, tempfile, time

def main():
    arguments = sys.argv[1:]
    here = os.path.dirname(os.path.abspath(__file__))
    root = os.path.dirname(os.path.dirname(here))
    data = arguments[0]
    count = int(arguments[1]) if len(arguments) > 1 and arguments[1].isdigit() else 2
    spawn = arguments[arguments.index("--spawn") + 1] if "--spawn" in arguments else \
        "2495,-1668,13.4,0;2491,-1668,13.4,0;2487,-1668,13.4,0;2483,-1668,13.4,0"
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
        probe.bind(("127.0.0.1", 0))
        address = "127.0.0.1:%d" % probe.getsockname()[1]
    run = tempfile.mkdtemp(prefix="sao-play-")
    server = subprocess.Popen(
        [os.path.join(root, "mp", "target", "release", "sao-server"), address],
        env=dict(os.environ, SAO_SPAWN=spawn,
                 SAO_GAMEMODE=os.environ.get("SAO_GAMEMODE", os.path.join(root, "mp", "gamemodes", "freeroam", "main.ts"))),
        stdout=open(os.path.join(run, "server.log"), "w"), stderr=subprocess.STDOUT)
    time.sleep(0.3)
    game = os.path.join(root, "build", "macos-mp", "gtasa-pc.app", "Contents", "MacOS", "gtasa-pc")
    screen = int(os.environ.get("SAO_PLAY_WIDTH", "1512"))
    width = screen // count
    height = width * 3 // 4
    games = []
    for index in range(count):
        name = chr(ord("A") + index)
        user = os.path.join(run, name)
        os.makedirs(user)
        environment = dict(
            os.environ, GTASA_MP_SERVER=address, GTASA_MP_NAME=name, GTASA_USER_DIR=user, GTASA_PORT_SELECT="skip",
            GTASA_PORT_WINDOWED="1", GTASA_PORT_PLAY="1", GTASA_PORT_NO_MESSAGE_BOX="1",
            GTASA_PORT_WINDOW="%d,60,%d,%d" % (index * width, width, height))
        if index:  # one game's sound is enough
            environment["ALSOFT_DRIVERS"] = "null"
        games.append(subprocess.Popen([game, "--data", data], env=environment,
                                      stdout=open(os.path.join(run, name + ".log"), "w"), stderr=subprocess.STDOUT))
    print("play: %d games on %s, logs in %s" % (count, address, run), flush=True)
    try:
        while all(g.poll() is None for g in games):
            time.sleep(0.5)
    except KeyboardInterrupt:
        pass
    for process in games + [server]:
        if process.poll() is None:
            process.terminate()

main()
