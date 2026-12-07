#!/usr/bin/env python3
"""The launcher's whole chain on this machine: a directory of games, a release, game servers that announce
themselves, and a launcher that installs the game, joins and plays.

    launcher.py serve [--key <release key>]
        A directory on 127.0.0.1:7780 with two games (freeroam and BUST), a server of each, and a release of the
        game as it is built here on 127.0.0.1:7781: what a launcher built with no other default looks at. Open
        mp/launcher/target/release/bundle/macos/San Andreas Online.app and play. Until Ctrl-C.

    launcher.py test <game data folder> [--key <release key>]
        The same with the launcher's command line, in a folder of its own, checked step by step: the game is
        installed from the release, the catalogue lists both games, a player is sent to a party, the real game
        starts there and the directory counts it, an update is taken, one that isn't what was signed is refused and
        the launcher replaces itself. Ends with `launcher: ok`, or what went wrong.

The release key (`sao-release keygen`) is the one whose public half the launcher was built with
(mp/launcher/release.pub): by default ~/.sao-release.key. Only who holds it can make a release a launcher takes,
which is the point; without it, build the launcher with a `release.pub` of your own key to run this.
"""
import http.server, json, os, shutil, socket, subprocess, sys, tempfile, threading, time, urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
MP = os.path.join(ROOT, "mp")
LAUNCHER = os.path.join(MP, "launcher", "target", "release")
GAME_APP = os.path.join(ROOT, "build", "macos-mp", "gtasa-pc.app")
running = []


def free_port(kind=socket.SOCK_STREAM):
    with socket.socket(socket.AF_INET, kind) as probe:
        probe.bind(("127.0.0.1", 0))
        return probe.getsockname()[1]


def start(arguments, log, **environment):
    process = subprocess.Popen(arguments, env=dict(os.environ, **environment), stdout=open(log, "w"),
                               stderr=subprocess.STDOUT)
    running.append(process)
    return process


def ask(url, body=None, method=None):
    request = urllib.request.Request(url, data=None if body is None else json.dumps(body).encode(), method=method)
    with urllib.request.urlopen(request, timeout=5) as answer:
        return json.load(answer)


def until(what, check, seconds=60):
    end = time.time() + seconds
    while time.time() < end:
        try:
            value = check()
            if value:
                return value
        except Exception:
            pass
        time.sleep(0.5)
    raise SystemExit("launcher: FAILED, never saw: " + what)


def protocol():
    for line in open(os.path.join(MP, "core", "src", "proto.rs")):
        if line.startswith("pub const PROTOCOL_VERSION"):
            return int(line.split("=")[1].strip(" ;\n"))
    raise SystemExit("launcher: no protocol version in mp/core/src/proto.rs")


def serve_folder(folder, port):
    handler_class = type("Quiet", (http.server.SimpleHTTPRequestHandler,), {
        "log_message": lambda *a: None, "__init__": lambda self, *a, **k: http.server.SimpleHTTPRequestHandler.__init__(self, *a, directory=folder, **k)})
    server = http.server.ThreadingHTTPServer(("127.0.0.1", port), handler_class)
    threading.Thread(target=server.serve_forever, daemon=True).start()


def bring_up(run, directory_port, releases_port):
    """The directory, its two games, a server of each. Returns the directory's address."""
    directory = "http://127.0.0.1:%d" % directory_port
    start([os.path.join(MP, "target", "release", "sao-directory"), "127.0.0.1:%d" % directory_port,
           os.path.join(run, "directory")], os.path.join(run, "directory.log"))
    until("the directory", lambda: ask(directory + "/v1/health")["ok"], 10)
    games = [
        ("freeroam", {"title": "Freeroam", "tagline": "The whole map, every vehicle, no rule", "genre": "freeroam",
                      "description": "Grove Street to Las Venturas. /help in the chat lists what you can ask for.",
                      "tags": ["relaxed"], "author": "San Andreas Online"}, os.path.join(MP, "gamemodes", "freeroam", "main.ts")),
        ("bust", {"title": "BUST", "tagline": "One runs, one chases, ninety seconds", "genre": "chase",
                  "description": "A one-on-one chase, and time trials against the best run's ghost.",
                  "tags": ["1v1", "time trials"], "author": "San Andreas Online"}, os.path.join(MP, "gamemodes", "bust", "main.ts")),
    ]
    ports = {}
    for name, fields, gamemode in games:
        made = ask(directory + "/v1/games", fields)
        ports[made["id"]] = free_port(socket.SOCK_DGRAM)
        start([os.path.join(MP, "target", "release", "sao-server"), "127.0.0.1:%d" % ports[made["id"]]],
              os.path.join(run, "server-%s.log" % name), SAO_DIRECTORY=directory, SAO_GAME=made["id"],
              SAO_GAME_KEY=made["key"], SAO_GAMEMODE=gamemode,
              SAO_SPAWN="2495,-1668,13.4,0;2491,-1668,13.4,0;2487,-1668,13.4,0;2483,-1668,13.4,0")
    until("both games' parties", lambda: all(game["parties"] == 1 for game in ask(directory + "/v1/games")["games"]), 20)
    return directory, ports


def pack(key, release, *what):
    made = subprocess.run([os.path.join(LAUNCHER, "sao-release"), "pack", key, release, *what], capture_output=True, text=True)
    if made.returncode:
        raise SystemExit("launcher: FAILED to pack a release: " + made.stderr)


def cli(home, *arguments, fails=False):
    done = subprocess.run([os.path.join(LAUNCHER, "sao-launcher-cli"), *arguments], env=dict(os.environ, SAO_HOME=home),
                          capture_output=True, text=True)
    if (done.returncode != 0) != fails:
        raise SystemExit("launcher: FAILED, `%s` %s:\n%s%s" % (" ".join(arguments), "passed" if fails else "failed", done.stdout, done.stderr))
    return done.stdout + done.stderr


def main():
    arguments = sys.argv[1:]
    key = arguments[arguments.index("--key") + 1] if "--key" in arguments else os.path.expanduser("~/.sao-release.key")
    for needed in [os.path.join(MP, "target", "release", name) for name in ("sao-directory", "sao-server")] + \
            [os.path.join(LAUNCHER, name) for name in ("sao-release", "sao-launcher-cli")] + [GAME_APP, key]:
        if not os.path.exists(needed):
            raise SystemExit("launcher: %s isn't there (mp/README.md, The launcher and the directory: building)" % needed)
    run = tempfile.mkdtemp(prefix="sao-launcher-")
    release = os.path.join(run, "release")
    version = "%d.1" % protocol()
    try:
        if arguments[:1] == ["serve"]:
            directory, _ = bring_up(run, 7780, 7781)
            pack(key, release, "--game", GAME_APP, version, str(protocol()))
            serve_folder(release, 7781)
            print("launcher: directory %s, releases http://127.0.0.1:7781/manifest.json (game %s), logs in %s" % (directory, version, run), flush=True)
            while all(process.poll() is None for process in running):
                time.sleep(0.5)
            raise SystemExit("launcher: something stopped, see " + run)
        if arguments[:1] != ["test"] or len(arguments) < 2:
            raise SystemExit(__doc__)
        data = arguments[1]
        directory_port, releases_port = free_port(), free_port()
        directory, ports = bring_up(run, directory_port, releases_port)
        serve_folder(release, releases_port)
        home = os.path.join(run, "home")
        os.makedirs(home)
        json.dump({"data": data, "name": "Tester", "directory": directory, "windowed": True,
                   "releases": "http://127.0.0.1:%d/manifest.json" % releases_port}, open(os.path.join(home, "settings.json"), "w"))

        # nothing released yet: nothing to install, and said so
        assert "http 404" in cli(home, "update", fails=True)
        pack(key, release, "--game", GAME_APP, version, str(protocol()))
        assert "installed, protocol %d" % protocol() in cli(home, "update")
        assert "up to date" in cli(home, "update")
        print("launcher: game %s installed from the release" % version, flush=True)

        listed = cli(home, "games")
        assert "freeroam" in listed and "bust" in listed, listed
        assert cli(home, "join", "freeroam").strip() == "127.0.0.1:%d" % ports["freeroam"]
        assert cli(home, "join", "bust").strip() == "127.0.0.1:%d" % ports["bust"]
        assert "gone" in cli(home, "join", "nothing", fails=True)
        print("launcher: the catalogue lists both games, and sends a player to each one's party", flush=True)

        game = subprocess.Popen([os.path.join(LAUNCHER, "sao-launcher-cli"), "play", "freeroam"],
                                env=dict(os.environ, SAO_HOME=home, ALSOFT_DRIVERS="null", GTASA_PORT_WINDOW="40,80,640,480"),
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        running.append(game)
        counted = lambda: [g for g in ask(directory + "/v1/games")["games"] if g["id"] == "freeroam"][0]["players"] == 1
        until("the real game counted as a player of freeroam", counted, 90)
        print("launcher: the real game started, joined freeroam's party, and the catalogue counts 1 player", flush=True)
        subprocess.run(["pkill", "-f", os.path.join(home, "game")])
        game.wait(timeout=20)
        until("the player gone from the catalogue", lambda: not counted(), 40)

        # an update is taken; one whose archive isn't what was signed is refused, and what is installed stays
        newer = "%d.2" % protocol()
        pack(key, release, "--game", GAME_APP, newer, str(protocol()))
        assert "game %s installed" % newer in cli(home, "update")
        assert not os.path.exists(os.path.join(home, "game", version))
        spoiled = "%d.3" % protocol()
        pack(key, release, "--game", GAME_APP, spoiled, str(protocol()))
        with open(os.path.join(release, "game-%s.zip" % spoiled), "ab") as archive:
            archive.write(b"x")
        assert "not the package" in cli(home, "update", fails=True)
        assert json.load(open(os.path.join(home, "game", "current.json")))["version"] == newer
        manifest = os.path.join(release, "manifest.json")
        text = open(manifest).read()
        open(manifest, "w").write(text.replace(spoiled, "%d.9" % protocol()))
        assert "signature" in cli(home, "update", fails=True)
        open(manifest, "w").write(text)
        print("launcher: update %s taken; a spoiled archive and a changed manifest refused, %s kept" % (newer, newer), flush=True)

        # the launcher replaces itself
        bundle = os.path.join(LAUNCHER, "bundle", "macos", "San Andreas Online.app")
        if os.path.exists(bundle):
            installed = os.path.join(run, "Applications", "San Andreas Online.app")
            fresh = os.path.join(run, "fresh", "San Andreas Online.app")
            shutil.copytree(bundle, installed, symlinks=True)
            shutil.copytree(bundle, fresh, symlinks=True)
            open(os.path.join(fresh, "Contents", "Resources", "newer"), "w").write("99.0")
            subprocess.run(["codesign", "--force", "--deep", "-s", "-", fresh], capture_output=True)
            pack(key, release, "--launcher", fresh, "99.0")
            assert "launcher 99.0 installed" in cli(home, "self-update", installed)
            assert os.path.exists(os.path.join(installed, "Contents", "Resources", "newer"))
            verified = subprocess.run(["codesign", "--verify", "--deep", installed], capture_output=True)
            print("launcher: the launcher's bundle replaced by 99.0%s" % ("" if verified.returncode else ", its signature whole"), flush=True)
        else:
            print("launcher: no bundle built (npx @tauri-apps/cli build in mp/launcher/app): self-update not run", flush=True)
        print("launcher: ok", flush=True)
    finally:
        for process in running:
            if process.poll() is None:
                process.terminate()
        if "--keep" not in arguments and arguments[:1] == ["test"]:
            shutil.rmtree(run, ignore_errors=True)


main()
