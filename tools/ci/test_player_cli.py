#!/usr/bin/env python3
"""The prebuilt player end to end (docs/specs/S30-shipping.md AC1-AC3, AC5), in the no-compiler
image of docker/runtime.Dockerfile:

    tools/build.sh linux                      # the editor install (build/linux/editor-install)
    tools/build.sh players                    # Linux runtimes; PLAYER_PLATFORM=web for the web ones
    tools/build.sh exec runtime python3 tools/ci/test_player_cli.py [--only linux,input-exit,audio,components,variants,web,bundles-web,bundles-off,bundles-lite,model-capacity,fallback]

- linux (AC1): `jasperengine-editor build --platform linux` of tools/fixtures/unified-lighting
  with each Linux backend whose runtime is installed (--backends), timed (R28: <= 20 s with a warm
  cache, reported); the player under Xvfb with --headless --after-ready --quit-after 30
  --fixed-fps 60 --screenshot --fail-on-error exits 0, and its frame matches
  golden/prebuilt-linux-<backend>.png (pngdiff --tolerance 24 --max-fraction 0.01). Content of
  another player exits 5, a bad option 2.
- input-exit (R19, input scripts R26): with --headless --quit-after-input, a missing or malformed --input-script
  exits 10 within 120 s, also with no display; a valid one exits 0 (10 in a variant without input scripts);
  --quit-after 0 exits 2.
- components: tools/fixtures/reflection-parity (every component type, assets missing) built with
  the release player and run headless --after-ready: it gets ready (missing assets are logged, not
  waited for) and exits 0, with no cooked component unknown or unreadable (the release link keeps
  every table and hook).
- web (AC2, S06 AC20/AC21): `build --platform web` with EMSDK unset; the browser gate passes with
  COOP/COEP headers (pthreads player), without them (the service worker isolates the page after
  one reload: pthreads player), without them and with the service worker blocked (single-thread
  player), and a build with Web: Multithreaded off has no -mt files and runs single-thread.
- variants (S34 AC3, AC5): tools/fixtures/unified-lighting (scripts that build meshes: no HTML UI),
  physics-placement (static primitives, no scripts, no physics components, no start scene in its
  project.yaml: no HTML UI, no runtime shader compiler) and the upgrade fixture
  tools/test-projects/upgrade-from-main/project (HTML UI documents without video, physics,
  scripts; its `duration` script property and a `"load"` log label renamed in the copy, as video
  members have those names and a name scan keeps video for them) built for Linux glcore get the player variant their modules
  need (no W-PLAYER-VARIANT), which leaves modules out; physics-placement also with the full
  player and lite3d alone (it takes lite3d, with no warning: no variant of fewer modules is
  missing); built with the full player alone they warn W-PLAYER-VARIANT and use it; each
  variant's build and the full player's run headless to the same frame, pixel for pixel (not
  atmosphere: its clouds differ between two runs of one player).
- titleart-off (S80 AC32, R40; needs cmake: run it in the linux image, tools/build.sh exec linux): the
  engine library configured with -DJASPERENGINE_TITLE_ART=OFF (--titleart-off-build, built when
  absent) holds no engine/core/titleart object and no jasperengine::titleart symbol, builds no
  Clipper2, builds ThorVG only for the HTML UI, and its HarfBuzz keeps HB_NO_DRAW (no hb_draw code).
- model-capacity (S65 AC1, AC2): a script in the prebuilt players loads a model of many nodes and an OBJ of
  more materials than a mesh held, once as it is and once under Engine.startAsyncThread (all a Lua
  script has of a loading thread): every node and material in the Linux players, each frame as the
  other's (pngdiff --tolerance 24 --max-fraction 0.01), and in the web players (pthreads and
  single-thread), by the browser gate.
- bundles-web (docs/specs/content-bundles.md AC12, R32): tools/fixtures/bundles (a menu and a
  download-only minigame bundle), signed with a key made here, built for the web (the pthreads
  player) with base only, and
  its minigame exported for the web; in the browser gate (tools/web/gates/prebuilt-bundles.json) the
  game downloads the bundle with Http.download from another origin (CORS, as a game's server) into
  data://bundles/ (IndexedDB), mounts it and plays its scene, and after a reload finds it there at
  start. With a 4 MiB file in the bundle, the page's memory (measureUserAgentSpecificMemory) and its
  site's storage are printed beside a build that downloads nothing: what a downloaded bundle costs.
- bundles-off (content-bundles.md, Deviations: the S34 module bundles): tools/fixtures/bundles
  without its signing key and bundle definitions, built with the lite release player, which leaves the
  module out; the game runs and its Bundles.list() and Bundles.info() answer not_available.
- bundles-lite: the same fixture with a bundle signing key, whose menu downloads with Http.download, builds with
  lite2d-bundles (the lite2d player with the module), runs, downloads its minigame from the test's server, mounts it
  and plays its scene.
- fallback (AC3): tools/fixtures/prefab-runtime (C++ scripts) reports `method: compile` and
  `compile_reason: C++ scripts (...)`, and here fails with `needs a C++ toolchain`; with
  --method prebuilt it fails listing the reasons.

--write-goldens writes the golden frames instead of comparing (then commit them). Exit 1 on the
first failure, with the log. Standard library only.
"""

from __future__ import annotations

import argparse
import functools
import hashlib
import http.server
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import threading
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
FIXTURES = REPO / "tools" / "fixtures"
sys.path.insert(0, str(REPO / "tools" / "mcp"))
import pngdiff  # noqa: E402


class Failure(Exception):
    pass


def run(args: list[str], *, env: dict | None = None, timeout: float = 900, check: bool = True, cwd: Path | None = None) -> subprocess.CompletedProcess:
    started = time.monotonic()
    result = subprocess.run([str(a) for a in args], cwd=cwd, env=env, capture_output=True, text=True, timeout=timeout)
    result.seconds = time.monotonic() - started  # type: ignore[attr-defined]
    if check and result.returncode != 0:
        raise Failure(f"{' '.join(str(a) for a in args)} exited {result.returncode}\n{result.stdout[-4000:]}\n{result.stderr[-4000:]}")
    return result


def fresh_copy(source: Path, target: Path) -> Path:
    shutil.rmtree(target, ignore_errors=True)
    shutil.copytree(source, target)
    return target


class Xvfb:
    """A virtual X server for the players (--headless keeps the GPU device: D9)."""

    def __enter__(self):
        self.process = None
        if os.environ.get("DISPLAY"):
            return self
        # The helper reports a free display once ready and keeps it until we close stdin.
        self.process = subprocess.Popen([REPO / "tools/with-xvfb.sh", "sh", "-c", 'echo "$DISPLAY"; cat >/dev/null'],
                                        stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        display = self.process.stdout.readline().strip()
        if not display:
            self.process.communicate()
            raise Failure(f"with-xvfb.sh gave no display (exit {self.process.returncode})")
        os.environ["DISPLAY"] = display
        return self

    def __exit__(self, *exc):
        if self.process:
            self.process.communicate()
            os.environ.pop("DISPLAY", None)


def editor_env(players: Path) -> dict:
    env = dict(os.environ)
    env["JASPER_PLAYERS_DIR"] = str(players)
    env.pop("EMSDK", None)
    env["HOME"] = env.get("HOME") or "/tmp"
    return env


def build(editor: Path, players: Path, project: Path, out: Path, platform: str, *extra: str, check: bool = True) -> subprocess.CompletedProcess:
    return run(["dbus-run-session", "--", editor, "build", "--project", project, "--platform", platform, "--out", out, *extra],
               env=editor_env(players), check=check)


def lines(result: subprocess.CompletedProcess, key: str) -> list[str]:
    return [line[len(key) + 2:] for line in result.stdout.splitlines() if line.startswith(key + ": ")]


def check_linux(args, players: Path, out: Path) -> None:
    project = fresh_copy(FIXTURES / "unified-lighting", out / "linux-project")
    goldens = FIXTURES / "unified-lighting" / "golden"
    installed = {p.name for p in players.iterdir()} if players.is_dir() else set()
    backends = [b for b in args.backends.split(",") if f"linux-x64-{b}-release" in installed]
    if not backends:
        raise Failure(f"no Linux player runtime in {players} for {args.backends}: run tools/build.sh players")
    executables: dict[str, Path] = {}
    with Xvfb():
        for backend in backends:
            target = out / f"linux-{backend}"
            result = build(args.editor, players, project, target, "linux", "--backend", backend)
            if lines(result, "method") != ["prebuilt"]:
                raise Failure(f"linux {backend}: not built with the prebuilt player:\n{result.stdout}")
            print(f"ok: linux {backend} built in {result.seconds:.1f} s (R28 budget 20 s on a 4-vCPU runner, warm cache)")
            exe = Path(lines(result, "executable")[0])
            shot = out / f"linux-{backend}.png"
            game = run([exe, "--headless", "--after-ready", "--quit-after", "30", "--fixed-fps", "60", "--screenshot", shot, "--fail-on-error"],
                       cwd=exe.parent, timeout=600, check=False)
            if game.returncode != 0 or not shot.is_file():
                raise Failure(f"linux {backend}: the player exited {game.returncode}\n{game.stdout[-3000:]}\n{game.stderr[-3000:]}")
            # a frame of one colour is nothing drawn over the clear colour: never a pass, nor a golden
            if pngdiff.flat(pngdiff.load(shot), tolerance=8):
                raise Failure(f"linux {backend}: the frame is one colour (nothing drawn): {shot}\n{game.stdout[-3000:]}\n{game.stderr[-3000:]}")
            golden = goldens / f"prebuilt-linux-{backend}.png"
            if args.write_goldens:
                golden.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy(shot, golden)
                print(f"wrote {golden}")
            else:
                if not golden.is_file():
                    raise Failure(f"no golden {golden} (--write-goldens makes it)")
                run([sys.executable, REPO / "tools/mcp/pngdiff.py", shot, golden, "--tolerance", "24", "--max-fraction", "0.01",
                     "--diff", out / f"linux-{backend}-diff.png"])
            print(f"ok: linux {backend} ran and matches its golden")
            # the context it really ran on (Engine's "Graphics:" line): a gles3 player on OpenGL ES
            graphics = next((line for line in (game.stdout + game.stderr).splitlines() if line.startswith("Graphics: ")), "")
            expected = {"glcore": "OpenGL 3.3 core", "gles3": "OpenGL ES", "vulkan": "Vulkan"}[backend]
            if expected not in graphics or (backend == "gles3" and "OpenGL ES 3" not in graphics.split(";")[1]):
                raise Failure(f"linux {backend}: the player ran on another context: {graphics!r}")
            print(f"ok: linux {backend} context: {graphics}")
            executables[backend] = exe

        # the players are different binaries: their own hashes, and the GLES one links libGLESv2
        hashes = {b: hashlib.sha256(p.read_bytes()).hexdigest() for b, p in executables.items()}
        if len(set(hashes.values())) != len(hashes):
            raise Failure(f"two Linux players are the same binary: {hashes}")
        for b, p in executables.items():
            needs_gles = b"libGLESv2.so.2" in p.read_bytes()
            if needs_gles != (b == "gles3"):
                raise Failure(f"linux {b}: {'needs' if needs_gles else 'does not need'} libGLESv2.so.2")
        print("ok: the players are distinct binaries; only gles3 links libGLESv2.so.2: " +
              ", ".join(f"{b} {h[:12]}" for b, h in sorted(hashes.items())))

        # R19: bad options exit 2, content of another player 5
        exe = executables[backends[0]]
        bad = run([exe, "--quit-after", "zero"], cwd=exe.parent, check=False, timeout=60)
        if bad.returncode != 2:
            raise Failure(f"--quit-after zero exited {bad.returncode}, not 2")
        manifest = exe.parent / "content-manifest.json"
        data = json.loads(manifest.read_text())
        data["playerId"] = "linux-x64-other-release"
        manifest.write_text(json.dumps(data))
        other = run([exe, "--headless", "--quit-after", "5"], cwd=exe.parent, check=False, timeout=120)
        if other.returncode != 5:
            raise Failure(f"content of another player exited {other.returncode}, not 5\n{other.stderr[-2000:]}")
        print("ok: exit codes 2 (bad option) and 5 (content of another player)")


def check_input_exit(args, players: Path, out: Path) -> None:
    """R19 with --input-script --quit-after-input (input-recorder-and-input-scripts R26): a file that cannot run fails
    the run during the engine's start, before the window exists, and the player exits 10 at once (#1073: it ran on
    until killed), also with no display; a valid file plays and exits 0 (10 in a variant without input scripts);
    --quit-after 0 exits 2. Every run is bounded, so a player that does not exit is a failure, not a stuck test."""
    installed = {p.name for p in players.iterdir()} if players.is_dir() else set()
    backend = next((b for b in args.backends.split(",") if f"linux-x64-{b}-release" in installed), None)
    if not backend:
        raise Failure(f"no Linux player runtime in {players} for {args.backends}: run tools/build.sh players")
    project = fresh_copy(FIXTURES / "unified-lighting", out / "input-exit-project")
    result = build(args.editor, players, project, out / f"input-exit-{backend}", "linux", "--backend", backend)
    # a compiled game would test the editor's engine sources, not the player
    if lines(result, "method") != ["prebuilt"]:
        raise Failure(f"input-exit: not built with the prebuilt player:\n{result.stdout}")
    exe = Path(lines(result, "executable")[0])
    scripts = out / "input-exit-scripts"
    scripts.mkdir(parents=True, exist_ok=True)
    malformed = scripts / "malformed.input.json"
    malformed.write_text("{ not json")
    valid = scripts / "valid.input.json"
    valid.write_text(json.dumps({"format": "jasperengine-input", "version": 1, "kind": "script",
                                 "events": [{"type": "wait", "frames": 5}]}))
    has_scripts = "inputscripts" not in lines(result, "left_out")[0].split()
    script_args = ["--headless", "--quit-after-input", "--fixed-fps", "60", "--input-script"]
    cases = [("a missing file", [*script_args, scripts / "missing.input.json"], 10, True),
             ("a malformed file", [*script_args, malformed], 10, True),
             ("a missing file and no display", [*script_args, scripts / "missing.input.json"], 10, False),
             ("a valid file", [*script_args, valid], 0 if has_scripts else 10, True),
             ("--quit-after 0", ["--headless", "--quit-after", "0"], 2, True)]
    failures = []
    with Xvfb():
        for what, game_args, expected, display in cases:
            env = dict(os.environ)
            if not display:
                env.pop("DISPLAY", None)
            try:
                game = run([exe, *game_args], cwd=exe.parent, env=env, timeout=120, check=False)
            except subprocess.TimeoutExpired:
                failures.append(f"{what}: the player did not exit within 120 s (expected {expected})")
                continue
            if game.returncode != expected:
                failures.append(f"{what}: exited {game.returncode}, not {expected}\n{game.stdout[-1500:]}\n{game.stderr[-1500:]}")
                continue
            print(f"ok: {what} exits {expected} in {game.seconds:.1f} s")
    if failures:
        raise Failure("input-exit:\n" + "\n".join(failures))


def check_audio(args, players: Path, out: Path) -> None:
    """S35 AC3: a development player's --headless capture is the same bytes on every run, its sources play
    (Lua's log says so at frame 60), and a release player refuses --audio-capture with exit 2."""
    installed = {p.name for p in players.iterdir()} if players.is_dir() else set()
    if "linux-x64-glcore-development" not in installed or "linux-x64-glcore-release" not in installed:
        raise Failure(f"no glcore development and release players in {players}: run tools/build.sh players")
    project = fresh_copy(FIXTURES / "audio-capture", out / "audio-project")
    with Xvfb():
        built = build(args.editor, players, project, out / "audio-dev", "linux", "--backend", "glcore", "--development")
        exe = Path(lines(built, "executable")[0])
        digests, logs = [], []
        for take in ("one", "two"):
            root = out / f"audio-sessions-{take}"
            shutil.rmtree(root, ignore_errors=True)
            game = run([exe, "--headless", "--fixed-fps", "60", "--quit-after", "300", "--audio-capture", root], cwd=exe.parent, timeout=600, check=False)
            if game.returncode != 0:
                raise Failure(f"the capture run exited {game.returncode}\n{game.stdout[-3000:]}\n{game.stderr[-3000:]}")
            sessions = sorted(p for p in root.iterdir() if p.is_dir())
            if len(sessions) != 1:
                raise Failure(f"one session, not {sessions}")
            session = json.loads((sessions[0] / "session.json").read_text())
            if session["state"] != "complete" or not session["deterministic"]:
                raise Failure(f"session.json: {session}")
            digests.append({name: hashlib.sha1((sessions[0] / name).read_bytes()).hexdigest() for name in ("master.wav", "events.jsonl", "levels.jsonl")})
            logs.append(game.stdout + game.stderr)
        if digests[0] != digests[1]:
            raise Failure(f"two runs differ: {digests}")
        if "capture probe frame 60 playing true" not in logs[0]:
            raise Failure(f"the source does not play at frame 60 under --headless:\n{logs[0][-3000:]}")
        print(f"ok: two --headless captures are the same bytes: {digests[0]}")

        built = build(args.editor, players, project, out / "audio-release", "linux", "--backend", "glcore")
        exe = Path(lines(built, "executable")[0])
        refused = run([exe, "--headless", "--quit-after", "5", "--audio-capture", out / "audio-refused"], cwd=exe.parent, timeout=120, check=False)
        if refused.returncode != 2 or "--audio-capture needs a development player" not in refused.stderr:
            raise Failure(f"a release player exited {refused.returncode}: {refused.stderr[-1000:]}")
        print("ok: a release player refuses --audio-capture with exit 2")


def check_components(args, players: Path, out: Path) -> None:
    """Every component type through a release player: tools/fixtures/reflection-parity (one entity
    per type) cooked and run headless. The release link (sections, hidden visibility, LTO) must
    keep every component's table and hooks: no cooked component unknown or unreadable."""
    project = fresh_copy(FIXTURES / "reflection-parity", out / "components-project")
    texture = project / "textures" / "parity.png"   # (its project has no assetsDir: the project root)
    texture.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy(FIXTURES / "unified-lighting" / "golden" / "prebuilt-linux-glcore.png", texture)
    installed = {p.name for p in players.iterdir()} if players.is_dir() else set()
    backend = next((b for b in args.backends.split(",") if f"linux-x64-{b}-release" in installed), None)
    if not backend:
        raise Failure(f"no Linux release player runtime in {players}: run tools/build.sh players")
    with Xvfb():
        # (the fixture is the reflection tables' every value, not a playable game: the assets it
        # names are not all there, and the player logs those it cannot load)
        result = build(args.editor, players, project, out / "components", "linux", "--backend", backend, "--method", "prebuilt",
                       "--allow-missing-assets", "--start-scene", "AllComponents")
        exe = Path(lines(result, "executable")[0])
        # its assets are not all there (a texture, a pose animation, an empty mesh, a model file):
        # the failures are logged, and the scene still finishes loading and gets ready
        game = run([exe, "--headless", "--after-ready", "--quit-after", "10", "--fixed-fps", "60", "--ready-timeout", "120"],
                   cwd=exe.parent, timeout=600, check=False)
    log = game.stdout + game.stderr
    problems = [line for line in log.splitlines() if "Cooked content" in line or "unknown component" in line]
    if game.returncode != 0 or problems:
        raise Failure(f"components: the player exited {game.returncode}; {problems}\n{log[-3000:]}")
    print(f"ok: every component type of {project.name} loaded by the {backend} release player")


BUNDLES_OFF_PROBE = """local Menu = {}
function Menu:start()
    local list, err = Bundles.list()
    print("[bundles-off] list " .. #list .. " " .. tostring(err and err.code) .. ": " .. tostring(err and err.message))
    local file, why = Bundles.info(Bundles.directory .. "none.jbundle")
    print("[bundles-off] info " .. tostring(file) .. " " .. tostring(why and why.code))
end
return Menu
"""


def check_bundles_off(args, players: Path, out: Path) -> None:
    """content-bundles.md, Deviations (the S34 module bundles): a project with no bundle signing key and
    no Protect Content is built with the smallest installed Linux release player, which leaves the
    module out; the game runs, and its Bundles calls answer not_available instead of failing."""
    project = fresh_copy(FIXTURES / "bundles", out / "bundles-off-project")
    shutil.rmtree(project / "EditorSettings", ignore_errors=True)
    (project / "Menu.lua").write_text(BUNDLES_OFF_PROBE)
    installed = {p.name for p in players.iterdir()} if players.is_dir() else set()
    backend = next((b for b in args.backends.split(",") if f"linux-x64-{b}-release-lite2d" in installed or f"linux-x64-{b}-release-lite3d" in installed), None)
    if not backend:
        raise Failure(f"no Linux lite release player runtime in {players}: PLAYER_VARIANTS='full lite2d' tools/build.sh players")
    with Xvfb():
        result = build(args.editor, players, project, out / "bundles-off", "linux", "--backend", backend, "--method", "prebuilt")
        player = lines(result, "player")
        if "bundles" in " ".join(lines(result, "modules")) or not any("lite" in p for p in player):
            raise Failure(f"bundles-off: the build did not take a player without the bundles module:\n{result.stdout[-3000:]}")
        exe = Path(lines(result, "executable")[0])
        game = run([exe, "--headless", "--after-ready", "--quit-after", "30", "--fixed-fps", "60"], cwd=exe.parent, timeout=600, check=False)
    log = game.stdout + game.stderr
    for needle in ("[bundles-off] list 0 not_available: this player was built without the bundles module", "[bundles-off] info nil not_available"):
        if needle not in log:
            raise Failure(f"bundles-off: the game did not log {needle!r} (exit {game.returncode}):\n{log[-3000:]}")
    if game.returncode != 0:
        raise Failure(f"bundles-off: the player exited {game.returncode}:\n{log[-3000:]}")
    print(f"ok: bundles-off: {player[0] if player else '?'} has no bundles module; Bundles.list() answers not_available")


def check_bundles_lite(args, players: Path, out: Path) -> None:
    """content-bundles.md, Deviations (the S34 module bundles): tools/fixtures/bundles WITH a bundle signing key, whose
    menu downloads its minigame with Http.download and mounts it (the real flow: Http, Bundles and SaveGame are shader
    neutral, S34 D5), is built with the smallest installed Linux release player that has the module: the lite2d one
    with it (lite2d-bundles). The game runs, downloads the bundle from the test's server, mounts it and plays its scene."""
    installed = {p.name for p in players.iterdir()} if players.is_dir() else set()
    backend = next((b for b in args.backends.split(",") if f"linux-x64-{b}-release-lite2d-bundles" in installed), None)
    if not backend:
        raise Failure(f"no linux-x64-<backend>-release-lite2d-bundles runtime in {players}: PLAYER_VARIANTS=lite2d-bundles tools/build.sh players")
    served = out / "bundles-lite-served"
    shutil.rmtree(served, ignore_errors=True)
    served.mkdir(parents=True)
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), functools.partial(CorsHandler, directory=str(served)))
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        project = fresh_copy(FIXTURES / "bundles", out / "bundles-lite-project")
        (project / "data" / "bundle-url.txt").write_text(f"http://127.0.0.1:{server.server_address[1]}/minigame.jbundle\n")
        secret = out / "bundles-lite-key" / "game.jbkey"
        shutil.rmtree(secret.parent, ignore_errors=True)
        env = {**editor_env(players), "JASPER_BUNDLE_SIGNING_KEY": str(secret), "SOURCE_DATE_EPOCH": "1000"}
        run(["dbus-run-session", "--", args.editor, "bundle", "create-key", "--project", project, "--secret", secret], env=env)
        exported = out / "bundles-lite-export"
        shutil.rmtree(exported, ignore_errors=True)
        run(["dbus-run-session", "--", args.editor, "build", "--project", project, "--platform", "linux", "--backend", backend, "--bundle", "minigame",
             "--stamp", "2000", "--out", exported], env=env)
        files = sorted(exported.glob("minigame-linux*.jbundle"))
        if len(files) != 1:
            raise Failure(f"bundles-lite: one minigame bundle in {exported}: {sorted(p.name for p in exported.iterdir())}")
        shutil.copyfile(files[0], served / "minigame.jbundle")
        with Xvfb():
            result = run(["dbus-run-session", "--", args.editor, "build", "--project", project, "--platform", "linux", "--backend", backend,
                          "--method", "prebuilt", "--out", out / "bundles-lite"], env=env)
            player = lines(result, "player")
            if player != [f"linux-x64-{backend}-release-lite2d-bundles"] or "bundles" not in lines(result, "modules")[0].split():
                raise Failure(f"bundles-lite: the build did not take the lite2d player with the bundles module:\n{result.stdout[-3000:]}")
            exe = Path(lines(result, "executable")[0])
            game = run([exe, "--headless", "--after-ready", "--quit-after", "600", "--fixed-fps", "60"], cwd=exe.parent, timeout=600, check=False)
    finally:
        server.shutdown()
    log = game.stdout + game.stderr
    for needle in ("Bundles: 1 embedded, 0 files in", "[bundles] bundle base 1000 embedded active", "[bundles] mounted minigame scenes=Mini",
                   "[bundles] mini scene: mini-only"):
        if needle not in log:
            raise Failure(f"bundles-lite: the game did not log {needle!r} (exit {game.returncode}):\n{log[-3000:]}")
    if game.returncode != 0:
        raise Failure(f"bundles-lite: the player exited {game.returncode}:\n{log[-3000:]}")
    print(f"ok: bundles-lite: built with {player[0]}; it downloaded its minigame with Http.download, mounted it and played its scene")


def set_web_threads(project: Path, on: bool) -> None:
    text = (project / "project.yaml").read_text()
    text = re.sub(r"\n\s*webMultithreaded:.*", "", text)
    if "\nthreading:" in text:
        text = text.replace("\nthreading:", f"\nthreading:\n  webMultithreaded: {'true' if on else 'false'}", 1)
    else:
        text += f"\nthreading:\n  webMultithreaded: {'true' if on else 'false'}\n"
    (project / "project.yaml").write_text(text)


def gate(root: Path, baseline: str, shot: Path, *extra: str) -> None:
    shot.unlink(missing_ok=True)
    result = run([sys.executable, REPO / "tools/web/browser_gate.py", "--root", root, "--page", "index.html", "--until-ready",
                  "--baseline", REPO / "tools/web/gates" / f"{baseline}.json", "--screenshot", shot, "--transcript",
                  shot.with_suffix(".log"), *extra], timeout=600)
    shot.with_suffix(".gate.txt").write_text(result.stdout + result.stderr)
    # the page drew the game: a capture, and not one colour
    if not shot.is_file():
        raise Failure(f"{baseline}: the gate captured no screenshot\n{result.stdout[-3000:]}")
    if pngdiff.flat(pngdiff.load(shot), tolerance=8):
        raise Failure(f"{baseline}: the page shows one colour (nothing drawn): {shot}")


def check_web(args, players: Path, out: Path) -> None:
    project = fresh_copy(FIXTURES / "unified-lighting", out / "web-project")
    set_web_threads(project, True)
    target = out / "web"
    result = build(args.editor, players, project, target, "web")
    if lines(result, "method") != ["prebuilt"]:
        raise Failure(f"web: not built with the prebuilt player:\n{result.stdout}")
    for name in ("index.html", "content.jpak", "content-manifest.json", "jasperengine-player-st.wasm", "jasperengine-player-mt.wasm",
                 "coi-serviceworker.js", "player-loader.js"):
        if not (target / name).is_file():
            raise Failure(f"web: no {name} in the build")
    print(f"ok: web built in {result.seconds:.1f} s with EMSDK unset")
    gate(target, "prebuilt-unified-lighting", out / "web-isolated.png")
    print("ok: web with COOP/COEP: pthreads player")
    gate(target, "prebuilt-unified-lighting", out / "web-worker.png", "--no-isolation")
    print("ok: web without COOP/COEP: the service worker isolates the page, pthreads player")
    gate(target, "prebuilt-unified-lighting-noworker", out / "web-noworker.png", "--no-isolation")
    print("ok: web without COOP/COEP and without a service worker: single-thread player (S06 AC21)")

    set_web_threads(project, False)
    single = out / "web-st"
    build(args.editor, players, project, single, "web")
    leftovers = sorted(p.name for p in single.iterdir() if "-mt" in p.name or p.name == "coi-serviceworker.js")
    if leftovers:
        raise Failure(f"web without multithreading ships {leftovers}")
    gate(single, "prebuilt-unified-lighting-st", out / "web-st.png", "--no-isolation")
    print("ok: web.multithreaded false: no -mt files, single-thread player")


def check_variants(args, players: Path, out: Path) -> None:
    full_id = "linux-x64-glcore-release"
    if not (players / full_id).is_dir():
        raise Failure(f"no {full_id} in {players}: run tools/build.sh players")
    # a players directory with the full player alone
    full_only = out / "players-full-only"
    shutil.rmtree(full_only, ignore_errors=True)
    full_only.mkdir(parents=True)
    (full_only / full_id).symlink_to(players / full_id, target_is_directory=True)
    # the variant each fixture gets from every installed variant, then the others it also runs
    # with when they are the only variant installed next to the full player
    expected = {"unified-lighting": ["core"], "physics-placement": ["lite2d", "lite3d"], "upgrade-from-main": ["ui"]}
    sources = {"unified-lighting": FIXTURES / "unified-lighting", "physics-placement": FIXTURES / "physics-placement",
               "upgrade-from-main": REPO / "tools/test-projects/upgrade-from-main/project"}

    def copy(fixture: str, target: Path) -> Path:
        project = fresh_copy(sources[fixture], target)
        if fixture == "upgrade-from-main":
            # its directors' "duration" script property (self.duration, the scenes' values) and the
            # title's "load" transcript label are also the names of video members (UIElement.duration,
            # :load()), which a name scan keeps video for: the same game under other names
            renamed = 0
            for path in list(project.rglob("*.lua")) + list(project.rglob("*.scene")):
                text = path.read_text(encoding="utf-8")
                new = text.replace('name = "duration"', 'name = "runFrames"').replace("self.duration", "self.runFrames")
                new = new.replace("- name: duration\n", "- name: runFrames\n").replace('T.log("load"', 'T.log("loading"')
                if new != text:
                    path.write_text(new, encoding="utf-8")
                    renamed += 1
            leftover = [str(p) for p in project.rglob("*.lua") if re.search(r"\bduration\b|\"load\"", p.read_text(encoding="utf-8"))]
            if renamed == 0 or leftover:
                raise Failure(f"upgrade-from-main: renaming its duration property: {renamed} files, still in {leftover}")
        return project

    def frame(exe: Path, shot: Path) -> None:
        game = run([exe, "--headless", "--after-ready", "--quit-after", "30", "--fixed-fps", "60", "--screenshot", shot, "--fail-on-error"],
                   cwd=exe.parent, timeout=600, check=False)
        if game.returncode != 0 or not shot.is_file():
            raise Failure(f"{exe}: exited {game.returncode}\n{game.stdout[-3000:]}\n{game.stderr[-3000:]}")
        if pngdiff.flat(pngdiff.load(shot), tolerance=8):
            raise Failure(f"{exe}: the frame is one colour (nothing drawn): {shot}")

    def with_variant(variant_id: str) -> Path:  # a players directory with the full player and this variant
        directory = out / f"players-{variant_id}"
        shutil.rmtree(directory, ignore_errors=True)
        directory.mkdir(parents=True)
        for runtime in (full_id, variant_id):
            (directory / runtime).symlink_to(players / runtime, target_is_directory=True)
        return directory

    with Xvfb():
        for fixture, variants in expected.items():
            whole = build(args.editor, full_only, copy(fixture, out / f"full-{fixture}-project"), out / f"full-{fixture}",
                          "linux", "--backend", "glcore")
            first_id = f"{full_id}-{variants[0]}"
            if lines(whole, "player") != [full_id] or f"W-PLAYER-VARIANT: the smaller player {first_id} fits" not in whole.stdout:
                raise Failure(f"{fixture}: with the full player alone expected it and W-PLAYER-VARIANT naming {first_id}:\n{whole.stdout}")
            full_shot = out / f"full-{fixture}.png"
            frame(Path(lines(whole, "executable")[0]), full_shot)
            for index, variant in enumerate(variants):
                variant_id = f"{full_id}-{variant}"
                if not (players / variant_id).is_dir():
                    raise Failure(f"no {variant_id} in {players}: run tools/build.sh players (every release variant)")
                source_players = players if index == 0 else with_variant(variant_id)
                project = copy(fixture, out / f"variant-{fixture}-{variant}-project")
                stripped = build(args.editor, source_players, project, out / f"variant-{fixture}-{variant}", "linux", "--backend", "glcore")
                if lines(stripped, "player") != [variant_id] or "W-PLAYER-VARIANT" in stripped.stdout:
                    raise Failure(f"{fixture}: expected the player {variant_id}:\n{stripped.stdout}")
                left_out = lines(stripped, "left_out")[0].split()
                if not left_out or left_out == ["none"]:
                    raise Failure(f"{fixture}: {variant_id} left nothing out:\n{stripped.stdout}")
                print(f"ok: {fixture} -> {variant_id} (modules: {lines(stripped, 'modules')[0]}; left out: {' '.join(left_out)})")
                for reason in lines(stripped, "module"):
                    print(f"    module: {reason}")
                shot = out / f"variant-{fixture}-{variant}.png"
                frame(Path(lines(stripped, "executable")[0]), shot)
                run([sys.executable, REPO / "tools/mcp/pngdiff.py", shot, full_shot, "--tolerance", "0", "--max-fraction", "0",
                     "--diff", out / f"variant-{fixture}-{variant}-diff.png"])
                print(f"ok: {fixture}: {variant_id} and {full_id} draw the same frame")


class CorsHandler(http.server.SimpleHTTPRequestHandler):
    """A game's own server on another origin: the page fetches with CORS"""

    def end_headers(self):
        self.send_header("Access-Control-Allow-Origin", "*")
        super().end_headers()

    def log_message(self, *args):
        pass


# what the page holds: its memory (JavaScript and WebAssembly; cross-origin isolated pages only) and
# its site's storage (IndexedDB), as a JSON text (each part's error in its place when it has none)
MEMORY_EVAL = ("(async () => { const out = {};"
               " try { out.bytes = (await performance.measureUserAgentSpecificMemory()).bytes; } catch (e) { out.bytesError = String(e); }"
               " try { out.heap = performance.memory.usedJSHeapSize; } catch (e) { out.heapError = String(e); }"
               " try { out.storage = (await navigator.storage.estimate()).usage; } catch (e) { out.storageError = String(e); }"
               " return JSON.stringify(out); })()")


def page_memory(output: str) -> dict:
    found = re.search(r"^browser_gate: eval .* = (\".*\")$", output, re.MULTILINE)
    try:
        return json.loads(json.loads(found.group(1))) if found else {}
    except (ValueError, TypeError):
        return {}


def check_bundles_web(args, players: Path, out: Path) -> None:
    secret = out / "bundles-web-key" / "game.jbkey"
    shutil.rmtree(secret.parent, ignore_errors=True)
    served = out / "bundles-web-served"
    shutil.rmtree(served, ignore_errors=True)
    served.mkdir(parents=True)
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), functools.partial(CorsHandler, directory=str(served)))
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        env = {**editor_env(players), "JASPER_BUNDLE_SIGNING_KEY": str(secret), "SOURCE_DATE_EPOCH": "1000"}
        builds = {}
        for name, url in (("bundles-web", f"http://127.0.0.1:{server.server_address[1]}/minigame.jbundle"), ("bundles-web-none", "none")):
            project = fresh_copy(FIXTURES / "bundles", out / f"{name}-project")
            # the pthreads player: bundle reads on worker threads go through the main thread's file system
            set_web_threads(project, True)
            (project / "data" / "bundle-url.txt").write_text(url + "\n")
            # incompressible: the bundle's download is about this size
            (project / "data" / "blob.bin").write_bytes(hashlib.shake_256(b"bundles-web").digest(4 * 1024 * 1024))
            if not secret.is_file():
                run(["dbus-run-session", "--", args.editor, "bundle", "create-key", "--project", project, "--secret", secret], env=env)
            else:
                shutil.copy2(out / "bundles-web-project" / "EditorSettings" / "BundleSigning.yaml", project / "EditorSettings" / "BundleSigning.yaml")
            target = out / name
            result = run(["dbus-run-session", "--", args.editor, "build", "--project", project, "--platform", "web", "--out", target], env=env)
            if lines(result, "method") != ["prebuilt"]:
                raise Failure(f"{name}: not built with the prebuilt player:\n{result.stdout}")
            builds[name] = (project, target)
        project, target = builds["bundles-web"]
        exported = out / "bundles-web-export"
        shutil.rmtree(exported, ignore_errors=True)
        run(["dbus-run-session", "--", args.editor, "build", "--project", project, "--platform", "web", "--bundle", "minigame", "--stamp", "2000",
             "--out", exported], env=env)
        files = sorted(exported.glob("minigame-web*.jbundle"))
        if len(files) != 1:
            raise Failure(f"bundles-web: one minigame bundle in {exported}: {sorted(p.name for p in exported.iterdir())}")
        shutil.copyfile(files[0], served / "minigame.jbundle")
        size = files[0].stat().st_size
        print(f"ok: bundles-web: base built for the web, the minigame exported ({size} bytes)")

        memory = {}
        for name, baseline in (("bundles-web", ["--baseline", REPO / "tools/web/gates/prebuilt-bundles.json"]),
                               ("bundles-web-none", ["--expect", "Bundles: 1 embedded, 0 files in /datafs/bundles", "--seconds", "8"])):
            result = run([sys.executable, REPO / "tools/web/browser_gate.py", "--root", builds[name][1], "--page", "index.html", "--until-ready",
                          *baseline, "--eval", MEMORY_EVAL, "--chrome-flag=--enable-blink-features=ForceEagerMeasureMemory",
                          "--chrome-flag=--enable-precise-memory-info", "--transcript", out / f"{name}.log"], timeout=600, check=False)
            (out / f"{name}.gate.txt").write_text(result.stdout + result.stderr)
            if result.returncode != 0:
                raise Failure(f"{name}: the browser gate failed:\n{result.stdout[-5000:]}\n{result.stderr[-2000:]}")
            memory[name] = page_memory(result.stdout)
        print("ok: bundles-web: downloaded into data://bundles/ (IndexedDB), mounted, its scene played; found there at the next start")
        mounted, none = memory["bundles-web"], memory["bundles-web-none"]
        print(f"bundles-web page after the mount and a restart: {mounted}; a build that downloads nothing: {none}")
        for key in ("bytes", "heap", "storage"):
            if isinstance(mounted.get(key), int) and isinstance(none.get(key), int):
                print(f"bundles-web {key}: {mounted[key] - none[key]:+d} bytes with the {size}-byte bundle in data://bundles/")
    finally:
        server.shutdown()


def check_fallback(args, players: Path, out: Path) -> None:
    project = fresh_copy(FIXTURES / "prefab-runtime", out / "fallback-project")
    result = build(args.editor, players, project, out / "fallback", "linux", check=False)
    if lines(result, "method") != ["compile"] or not any(r.startswith("C++ scripts (") for r in lines(result, "compile_reason")):
        raise Failure(f"prefab-runtime: expected method compile, C++ scripts:\n{result.stdout}\n{result.stderr[-2000:]}")
    if shutil.which("c++") is None and shutil.which("cc") is None:
        if result.returncode != 1 or "needs a C++ toolchain" not in result.stderr:
            raise Failure(f"prefab-runtime without a compiler: expected exit 1 'needs a C++ toolchain', got {result.returncode}\n{result.stderr[-2000:]}")
    forced = build(args.editor, players, project, out / "fallback-prebuilt", "linux", "--method", "prebuilt", check=False)
    if forced.returncode != 1 or "cannot use a prebuilt player" not in forced.stderr or "C++ scripts" not in forced.stderr:
        raise Failure(f"--method prebuilt on prefab-runtime: expected the reasons\n{forced.stdout}\n{forced.stderr[-2000:]}")
    print("ok: C++ scripts compile (and say why); --method prebuilt refuses them")


def check_titleart_off(args, players: Path, out: Path) -> None:
    build_dir = args.titleart_off_build.resolve()
    library = build_dir / "libjasperengine.a"
    if not library.is_file():
        if shutil.which("cmake") is None:
            raise Failure("titleart-off configures the engine: run it in the linux image (tools/build.sh exec linux ...)")
        run(["cmake", "-S", REPO / "engine", "-B", build_dir, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release", "-DJASPERENGINE_TITLE_ART=OFF",
             "-DCMAKE_C_COMPILER_LAUNCHER=ccache", "-DCMAKE_CXX_COMPILER_LAUNCHER=ccache"], timeout=900)
        run(["cmake", "--build", build_dir, "--target", "jasperengine", "-j", os.environ.get("JOBS", "4")], timeout=7200)
    cache = (build_dir / "CMakeCache.txt").read_text()
    if "JASPERENGINE_TITLE_ART:BOOL=OFF" not in cache:
        raise Failure(f"{build_dir} is not configured with JASPERENGINE_TITLE_ART=OFF")
    htmlui = "JASPERENGINE_HTMLUI:BOOL=ON" in cache
    objects = [m for m in run(["ar", "t", library]).stdout.split() if "titleart" in m.lower()]
    if objects:
        raise Failure(f"the OFF library holds Title Art objects: {objects[:10]}")
    symbols = run(["nm", "-C", "--defined-only", library], timeout=600).stdout.splitlines()
    titleart = [line for line in symbols if "jasperengine::titleart::" in line]
    if titleart:
        raise Failure(f"the OFF library defines {len(titleart)} Title Art symbols, e.g. {titleart[:5]}")
    if (build_dir / "libs" / "clipper2").exists():
        raise Failure("the OFF build configures Clipper2 (only Title Art uses it)")
    if (build_dir / "libs" / "thorvg").exists() != htmlui:
        raise Failure(f"ThorVG is built {'without' if htmlui else 'with'} the HTML UI {'on' if htmlui else 'off'}: only the HTML UI needs it here")
    harfbuzz = next(build_dir.glob("libs/harfbuzz/**/libharfbuzz*.a"), None)
    if harfbuzz is None:
        raise Failure(f"no HarfBuzz library under {build_dir / 'libs/harfbuzz'}")
    # HB_NO_DRAW compiles hb-draw.cc out (hb_font_draw_glyph stays, a no-op without it)
    def draw_functions(archive: Path) -> list[str]:
        return [line for line in run(["nm", "--defined-only", archive]).stdout.splitlines() if " T hb_draw_" in line]
    drawing = draw_functions(harfbuzz)
    if drawing:
        raise Failure(f"HarfBuzz lost HB_NO_DRAW in the OFF build: {drawing[:5]}")
    # the measure is not empty: the ON engine's HarfBuzz (the linux build's) has them
    on = next((REPO / "build/linux/engine/libs/harfbuzz").glob("**/libharfbuzz*.a"), None)
    if on is not None and not draw_functions(on):
        raise Failure(f"{on} (Title Art on) has no hb_draw_ functions: the HB_NO_DRAW check measures nothing")
    print(f"ok: titleart off ({library}): no Title Art objects or symbols, no Clipper2, ThorVG {'for the HTML UI' if htmlui else 'not built'}, "
          "HarfBuzz without hb_draw")


MODEL_PLATES = 40
OBJ_PLATES = 24
MODEL_CAPACITY_SCRIPT = """local UnifiedLighting = { properties = {} }
local LOADING_THREAD = @LOADING_THREAD@

function UnifiedLighting:init()
    RegisterEngineEvent(self, "onUpdate")
    local scene = self.scene
    scene:setGlobalIllumination(0.5, Vector3(1, 1, 1))
    self.camera = Camera(scene)
    self.camera.type = CameraType.CAMERA_PERSPECTIVE
    self.camera.position = Vector3(0, 9, 5)
    self.camera.target = Vector3(0, 0, 0)
    scene:setCamera(self.camera)
    self.sun = Light(scene)
    self.sun.type = LightType.DIRECTIONAL
    self.sun:setDirection(0, -1, 0)
    self.sun.shadows = false

    -- here, in the scene's load: the player is ready once they and their shaders are
    if LOADING_THREAD then Engine.startAsyncThread() end
    self.nodes = Model(scene)
    self.nodes.position = Vector3(0, 0, -2.5)
    self.nodes:loadModel("nodes.gltf")
    self.obj = Model(scene)
    self.obj.position = Vector3(0, 0, 2.5)
    self.obj:loadModel("plates.obj")
    if LOADING_THREAD then Engine.endAsyncThread() end
    self.frames = 0
end

function UnifiedLighting:onUpdate(dt)
    self.frames = self.frames + 1
    if self.frames == 2 then
        local nodes = 0
        for i = 0, @PLATES@ - 1 do
            if self.scene:findEntity("Plate " .. i) ~= NULL_ENTITY then nodes = nodes + 1 end
        end
        print(string.format("[MC] nodes=%d submeshes=%d", nodes, self.nodes:getNumSubmeshes()))
        print(string.format("[MC] obj=%d", self.obj:getNumSubmeshes()))
    end
end

return UnifiedLighting
"""
# a Model's getNumSubmeshes counts its parts' (one child per glTF mesh node): every node an entity and
# every primitive drawn is the model whole, where the old bake had no nodes and kept 16
MODEL_CAPACITY_WHOLE = (f"[MC] nodes={MODEL_PLATES} submeshes={MODEL_PLATES}", f"[MC] obj={OBJ_PLATES}")


def write_plates_gltf(path: Path, count: int) -> None:
    """`count` plates in a row, a node ("Plate <n>"), mesh, material and buffer views of their own each."""
    binary = bytearray()
    views, accessors, primitives, materials = [], [], [], []

    def add(data: bytes, target: int, kind: str, component: int, elements: int, **bounds) -> int:
        views.append({"buffer": 0, "byteOffset": len(binary), "byteLength": len(data), "target": target})
        accessors.append({"bufferView": len(views) - 1, "componentType": component, "count": elements, "type": kind, **bounds})
        binary.extend(data)
        return len(views) - 1

    for p in range(count):
        x0 = -4.0 + 8.0 * p / count
        x1 = x0 + 8.0 * 0.8 / count
        position = add(struct.pack("<12f", x0, 0, -1, x1, 0, -1, x1, 0, 1, x0, 0, 1), 34962, "VEC3", 5126, 4,
                       min=[x0, 0, -1], max=[x1, 0, 1])
        normal = add(struct.pack("<12f", *([0, 1, 0] * 4)), 34962, "VEC3", 5126, 4)
        index = add(struct.pack("<6H", 0, 2, 1, 0, 3, 2), 34963, "SCALAR", 5123, 6)
        primitives.append({"attributes": {"POSITION": position, "NORMAL": normal}, "indices": index, "material": p})
        materials.append({"pbrMetallicRoughness": {"baseColorFactor": [0.2 + 0.8 * p / count, 0.3, 1.0 - 0.8 * p / count, 1],
                                                   "metallicFactor": 0, "roughnessFactor": 1}})
    meshes = [{"primitives": [primitive]} for primitive in primitives]
    nodes = [{"mesh": p, "name": f"Plate {p}"} for p in range(count)]
    bin_name = path.with_suffix(".bin")
    bin_name.write_bytes(bytes(binary))
    path.write_text(json.dumps({
        "asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": list(range(len(nodes)))}], "nodes": nodes, "meshes": meshes,
        "materials": materials, "accessors": accessors, "bufferViews": views,
        "buffers": [{"uri": bin_name.name, "byteLength": len(binary)}]}))


def write_plates_obj(path: Path, count: int) -> None:
    mtl = path.with_suffix(".mtl")
    obj = [f"mtllib {mtl.name}", "vn 0 1 0"]
    materials = []
    for p in range(count):
        x0 = -4.0 + 8.0 * p / count
        x1 = x0 + 8.0 * 0.8 / count
        materials += [f"newmtl plate{p}", f"Kd {0.2 + 0.8 * p / count} 0.8 {1.0 - 0.8 * p / count}", "Ns 0", "d 1"]
        v = p * 4
        obj += [f"v {x0} 0 -1", f"v {x1} 0 -1", f"v {x1} 0 1", f"v {x0} 0 1", f"usemtl plate{p}",
                f"f {v + 1}//1 {v + 3}//1 {v + 2}//1", f"f {v + 1}//1 {v + 4}//1 {v + 3}//1"]
    mtl.write_text("\n".join(materials) + "\n")
    path.write_text("\n".join(obj) + "\n")


def model_capacity_project(target: Path, loading_thread: bool) -> Path:
    project = fresh_copy(FIXTURES / "unified-lighting", target)
    (project / "scripts" / "UnifiedLighting.lua").write_text(
        MODEL_CAPACITY_SCRIPT.replace("@LOADING_THREAD@", "true" if loading_thread else "false").replace("@PLATES@", str(MODEL_PLATES)))
    write_plates_gltf(project / "assets" / "nodes.gltf", MODEL_PLATES)
    write_plates_obj(project / "assets" / "plates.obj", OBJ_PLATES)
    return project


def check_model_capacity(args, players: Path, out: Path) -> None:
    installed = {p.name for p in players.iterdir()} if players.is_dir() else set()
    backends = [b for b in args.backends.split(",") if f"linux-x64-{b}-release" in installed]
    if not backends:
        raise Failure(f"no Linux player runtime in {players} for {args.backends}: run tools/build.sh players")
    # every case runs: one player's failure says nothing of the others'
    failures: list[str] = []

    def linux_case(name: str, backend: str, loading_thread: bool) -> Path:
        project = model_capacity_project(out / f"{name}-project", loading_thread)
        result = build(args.editor, players, project, out / name, "linux", "--backend", backend)
        if lines(result, "method") != ["prebuilt"]:
            raise Failure(f"{name}: not built with the prebuilt player:\n{result.stdout}")
        exe = Path(lines(result, "executable")[0])
        shot = out / f"{name}.png"
        game = run([exe, "--headless", "--after-ready", "--quit-after", "30", "--fixed-fps", "60", "--screenshot", shot],
                   cwd=exe.parent, timeout=600, check=False)
        log = game.stdout + game.stderr
        if game.returncode != 0 or not shot.is_file():
            raise Failure(f"{name}: the player exited {game.returncode}\n{log[-3000:]}")
        if pngdiff.flat(pngdiff.load(shot), tolerance=8):
            raise Failure(f"{name}: the frame is one colour (nothing drawn): {shot}")
        for line in MODEL_CAPACITY_WHOLE:
            if line in log:
                print(f"ok: {name}: {line}")
            else:
                found = [text for text in log.splitlines() if "[MC]" in text or "ERROR" in text.upper()]
                failures.append(f"{name}: the player did not log {line!r}: {found[:10]}")
        return shot

    with Xvfb():
        for backend in backends:
            shots = {}
            for loading_thread in (False, True):
                name = f"model-capacity-{backend}-{'thread' if loading_thread else 'main'}"
                try:
                    shots[loading_thread] = linux_case(name, backend, loading_thread)
                except Failure as failure:
                    failures.append(str(failure))
            if len(shots) == 2:
                try:
                    run([sys.executable, REPO / "tools/mcp/pngdiff.py", shots[True], shots[False], "--tolerance", "24", "--max-fraction", "0.01",
                         "--diff", out / f"model-capacity-{backend}-diff.png"])
                    print(f"ok: linux {backend}: the loading thread's frame is the main thread's")
                except Failure as failure:
                    failures.append(f"linux {backend}: the loading thread's frame is not the main thread's: {failure}")

    project = model_capacity_project(out / "model-capacity-web-project", True)
    for threads, target, baseline, extra in ((True, "model-capacity-web", "prebuilt-model-capacity", ()),
                                             (False, "model-capacity-web-st", "prebuilt-model-capacity-st", ("--no-isolation",))):
        try:
            set_web_threads(project, threads)
            result = build(args.editor, players, project, out / target, "web")
            if lines(result, "method") != ["prebuilt"]:
                raise Failure(f"{target}: not built with the prebuilt player")
            gate(out / target, baseline, out / f"{target}.png", *extra)
            print(f"ok: {target}: {MODEL_CAPACITY_WHOLE}")
        except Failure as failure:
            failures.append(f"{target}: {failure}")

    if failures:
        raise Failure("model-capacity:\n" + "\n".join(failures))


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--editor", type=Path, default=REPO / "build/linux/editor-install/bin/jasperengine-editor")
    parser.add_argument("--players", type=Path, default=REPO / "build/players")
    parser.add_argument("--out", type=Path, default=REPO / "build/player-cli")
    parser.add_argument("--backends", default="glcore,gles3,vulkan")
    parser.add_argument("--only", default="linux,input-exit,audio,components,variants,web,bundles-web,bundles-off,bundles-lite,model-capacity,fallback")
    parser.add_argument("--skip", default="", help="checks of --only left out (audio without a development player)")
    parser.add_argument("--write-goldens", action="store_true")
    parser.add_argument("--titleart-off-build", type=Path, default=REPO / "build/linux/engine-titleart-off",
                        help="the engine configured with JASPERENGINE_TITLE_ART=OFF (titleart-off; built when absent)")
    args = parser.parse_args()
    if not args.editor.is_file() and args.only != "titleart-off":
        print(f"no editor at {args.editor}: run tools/build.sh linux", file=sys.stderr)
        return 1
    args.out.mkdir(parents=True, exist_ok=True)
    checks = {"linux": check_linux, "input-exit": check_input_exit, "audio": check_audio, "components": check_components, "variants": check_variants, "web": check_web,
              "bundles-web": check_bundles_web, "bundles-off": check_bundles_off, "bundles-lite": check_bundles_lite, "model-capacity": check_model_capacity, "fallback": check_fallback, "titleart-off": check_titleart_off}
    try:
        skipped = [name for name in args.skip.split(",") if name]
        for name in (*args.only.split(","), *skipped):
            if name not in checks:
                raise Failure(f"--only, --skip: unknown check {name}")
        for name in args.only.split(","):
            if name not in skipped:
                checks[name](args, args.players.resolve(), args.out.resolve())
    except (Failure, subprocess.TimeoutExpired) as error:
        print(f"FAIL: {error}", file=sys.stderr)
        return 1
    print("PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
