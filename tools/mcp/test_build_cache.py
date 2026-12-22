"""Self-test of tools/mcp/build_cache.py's shared cache (no engine build: a fake build script).

    python3 -I tools/mcp/test_build_cache.py        # in the Linux image (tools/build.sh exec linux ...)

Checks: two runs needing one key at once make one build and both get it; a later run reuses it
without a build; the build is published whole (the readers never see a partial entry); a failed
build fails the run's later requests without a rebuild and is retried in the next run; another key
is another entry; the size limit evicts the least recently used entry that no run holds, never one
a live run holds; a dead build's staging directory is cleaned up; the run's players directory
links to the entry; the local cache (no shared one) still builds and reuses as before. A release's
runtimes (JASPER_MCP_RELEASE_PLAYERS): one it brought, of this editor's version, is installed by the
editor and used without a build, also when the run had to wait for it; one it does not fetch builds at
once without a wait; one of another editor version, or one that did not come, builds. The runner's
prewarm says when no runtime is being built or still to come (`quiet`, run_tests.py's
AFTER_PLAYER_BUILDS files start then): not while one builds, also when the release's archive did not
come and it builds after all; while one only waits for the release's archive; always when it ends.
"""

from __future__ import annotations

import json
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import textwrap
import zipfile
from pathlib import Path
from unittest import mock

HERE = Path(__file__).resolve().parent
checks = 0


def ok(cond, msg):
    global checks
    checks += 1
    if not cond:
        raise SystemExit(f"BUILD CACHE SELFTEST FAIL: {msg}")
    print(f"ok  {msg}", flush=True)


FAKE_BUILD = textwrap.dedent("""\
    #!/usr/bin/env bash
    # fake build_linux_player.sh: --jobs N --engine-version V backend flavour tree out -- args
    set -euo pipefail
    while [[ "$1" == --* ]]; do shift 2; done
    backend=$1 flavour=$2 tree=$3 out=$4
    echo "build $backend-$flavour $$" >> "$FAKE_BUILD_COUNT"
    [[ -n "${FAKE_BUILD_FAIL:-}" ]] && { echo "failing on purpose"; exit 3; }
    mkdir -p "$tree" "$out/linux-x64-$backend-$flavour"
    if [[ -n "${FAKE_BUILD_GATE:-}" ]]; then
        echo ready > "$FAKE_BUILD_GATE.started"
        read -r release < "$FAKE_BUILD_GATE.release"
    fi
    head -c "${FAKE_BUILD_BYTES:-1048576}" /dev/urandom > "$out/linux-x64-$backend-$flavour/jasperengine-player"
    echo '{"id": "linux-x64-'$backend-$flavour'"}' > "$out/linux-x64-$backend-$flavour/player-info.json"
""")

# `players list --json` and `players install <archive> --players-dir <dir>` (unpacked into <dir>/<its id>)
FAKE_EDITOR = textwrap.dedent("""\
    #!/bin/sh
    case "$1 $2" in
    "players list") echo '{"editor_version": "selftest"}' ;;
    "players install") exec python3 -I -c 'import json, sys, zipfile
    z = zipfile.ZipFile(sys.argv[1]); i = json.loads(z.read("player-info.json"))
    z.extractall(sys.argv[2] + "/" + i["id"]); print("installed " + i["id"])' "$3" "$5" ;;
    *) exit 3 ;;
    esac
""")

DRIVER = textwrap.dedent("""\
    import sys
    sys.path.insert(0, sys.argv[1])
    import build_cache
    from pathlib import Path
    build_cache.REPO = Path(sys.argv[2])
    build_cache.BUILD_SCRIPT = Path(sys.argv[3])
    if sys.argv[6] in ("wait", "immediate"):
        from unittest.mock import Mock
        build_cache.time = Mock(wraps=build_cache.time)
    if sys.argv[6] == "wait":
        build_cache.time.sleep = lambda _: sys.stdin.read(1)  # status.json has been published
    if sys.argv[6] == "immediate":
        def unexpected_wait(_):
            raise AssertionError("waited for a runtime the release does not fetch")
        build_cache.time.sleep = unexpected_wait
    try:
        print("RUNTIME", build_cache.ensure_player(sys.argv[4], sys.argv[5]), flush=True)
    except build_cache.BuildCacheError as e:
        print("ERROR", str(e).splitlines()[0], flush=True)
    if sys.argv[6] == "hold":
        sys.stdin.read(1)   # a run that keeps using the runtime until released
""")

# The prewarm driver can wait for a runtime's ready event before reporting quiet. A release
# publishes status.json before telling the driver to resume or closing stdin.
PREWARM = textwrap.dedent("""\
    import os, sys, threading
    sys.path.insert(0, sys.argv[1])
    import build_cache
    from pathlib import Path
    build_cache.REPO = Path(sys.argv[2])
    build_cache.BUILD_SCRIPT = Path(sys.argv[3])
    names = sys.argv[4].split(",")
    ready = {name: threading.Event() for name in names}
    quiet = threading.Event()
    published = threading.Event()
    from unittest.mock import Mock
    build_cache.time = Mock(wraps=build_cache.time, sleep=lambda _: published.wait())

    def warm_or_exit():
        try:
            build_cache.prewarm(names, ready, quiet)
        except BaseException as e:   # (the test reads the driver's end, not a hang)
            print(f"PREWARM FAILED {type(e).__name__}: {e}", flush=True)
            os._exit(1)

    warm = threading.Thread(target=warm_or_exit, daemon=True)
    warm.start()

    def say(what):
        print(f"{what} quiet={int(quiet.is_set())} ready={''.join(str(int(ready[n].is_set())) for n in names)}", flush=True)

    for line in sys.stdin:
        name = line.strip()
        if name == "published":
            published.set()
            continue
        if name:
            ready[name].wait()
        say("STATE")
    published.set()
    warm.join()
    say("END")
""")


def main() -> int:
    root = Path(tempfile.mkdtemp(prefix="jasper-build-cache-test-"))
    children = []
    try:
        repo = root / "repo"
        for d in ("engine", "tools/players", "tools/performance", "tools/ci", "tools/mcp", "tools/toolchains", "docker"):
            (repo / d).mkdir(parents=True)
        (repo / "engine" / "a.cpp").write_text("int a;\n")
        for f in ("tools/ci/check-notices.py", "NOTICE.md", "LICENSE", "docker/linux.Dockerfile", "tools/toolchains/linux-clang.json"):
            (repo / f).write_text("x\n")
        shutil.copy(HERE / "build_cache.py", repo / "tools/mcp/build_cache.py")
        script = root / "fake_build.sh"
        script.write_text(FAKE_BUILD)
        script.chmod(0o755)
        editor = root / "fake_editor.sh"
        editor.write_text(FAKE_EDITOR)
        editor.chmod(0o755)
        driver = root / "driver.py"
        driver.write_text(DRIVER)
        prewarm_driver = root / "prewarm.py"
        prewarm_driver.write_text(PREWARM)
        count = root / "builds.txt"
        shared = root / "shared"
        env = dict(os.environ, JASPER_EDITOR=str(editor), JASPER_MCP_BUILD_JOBS="1", FAKE_BUILD_COUNT=str(count),
                   JASPER_MCP_SHARED_BUILD_CACHE=str(shared), JASPER_MCP_BUILD_CACHE=str(root / "wt1-cache"),
                   JASPER_MCP_SESSION="run1")
        env.pop("CCACHE_DIR", None)
        env.pop("JASPER_MCP_RELEASE_PLAYERS", None)
        env.pop("JASPER_MCP_BUILD_CACHE_MAX_GB", None)

        def start(backend="glcore", flavour="release", hold="", **extra):
            proc = subprocess.Popen([sys.executable, "-I", str(driver), str(HERE), str(repo), str(script), backend,
                                     flavour, hold], env={**env, **extra}, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                    stderr=subprocess.STDOUT, text=True, start_new_session=True)
            children.append(proc)
            return proc

        def start_prewarm(names: str, **extra):
            proc = subprocess.Popen([sys.executable, "-I", str(prewarm_driver), str(HERE), str(repo), str(script), names],
                                    env={**env, **extra}, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                    stderr=subprocess.STDOUT, text=True, start_new_session=True)
            children.append(proc)
            return proc

        def until(proc, event):
            lines = []
            for line in proc.stdout:
                lines.append(line)
                if event in line:
                    return "".join(lines)
            raise AssertionError(f"worker exited before {event}: {''.join(lines)}")

        def builds() -> int:
            return len(count.read_text().splitlines()) if count.exists() else 0

        def runtime_of(out: str) -> str:
            lines = [l for l in out.splitlines() if l.startswith(("RUNTIME", "ERROR"))]
            line = lines[-1] if lines else out[-500:]
            if line.startswith("RUNTIME "):
                runtime = Path(line[8:])
                if not all((runtime / name).is_file() for name in ("jasperengine-player", "player-info.json")):
                    return f"ERROR incomplete runtime: {runtime}"
            return line

        # two runs (two worktrees) at once: one build, both get it
        gate = root / "build-gate"
        for event in ("started", "release"):
            os.mkfifo(str(gate) + "." + event)
        a = start(FAKE_BUILD_GATE=str(gate))
        with open(str(gate) + ".started") as started:
            started.read()
        b = start(JASPER_MCP_BUILD_CACHE=str(root / "wt2-cache"), JASPER_MCP_SESSION="run2")
        until(b, "waiting for the build another run")
        # The first build is held and the second is waiting for it: only staging is visible.
        group = shared / "v1" / "linux-x64-glcore-release"
        ok(not [p for p in group.iterdir() if p.is_dir() and not p.name.startswith(".")],
           "no entry is visible while its build runs (published whole)")
        with open(str(gate) + ".release", "w") as release:
            release.write("release\n")
        out_a, out_b = a.communicate()[0], b.communicate()[0]
        ok(runtime_of(out_a).startswith("RUNTIME") and runtime_of(out_b).startswith("RUNTIME"),
           f"both runs get the runtime: {runtime_of(out_a)} | {runtime_of(out_b)}")
        ok(builds() == 1, f"two runs needing one key at once build it once (builds: {builds()})")
        entries = [p for p in group.iterdir() if p.is_dir() and not p.name.startswith(".")]
        ok(len(entries) == 1 and (entries[0] / "key.json").is_file() and
           (entries[0] / "players/linux-x64-glcore-release/player-info.json").is_file(), "one complete entry")
        link = root / "wt2-cache" / "linux-x64-glcore-release" / "players"
        ok(link.is_symlink() and Path(os.readlink(link)) == entries[0] / "players",
           "the run's players directory links to the entry")
        ok(not list(group.glob(".new-*")), "no staging directory left")

        # a later run: reused, no build
        c = start(JASPER_MCP_BUILD_CACHE=str(root / "wt3-cache"), JASPER_MCP_SESSION="run3")
        out_c = c.communicate()[0]
        ok(runtime_of(out_c).startswith("RUNTIME") and builds() == 1 and "reused from the shared cache" in out_c,
           "a later run reuses the entry without a build")

        # a failed build: the run's later requests fail at once, the next run tries again
        d = start(flavour="development", FAKE_BUILD_FAIL="1")
        out_d = d.communicate()[0]
        n = builds()
        e = start(flavour="development", FAKE_BUILD_FAIL="1")
        out_e = e.communicate()[0]
        ok(runtime_of(out_d).startswith("ERROR") and "failed earlier in this run" in runtime_of(out_e) and builds() == n,
           "a failed build fails the run's later requests without a rebuild")
        f = start(flavour="development", JASPER_MCP_SESSION="run9")
        out_f = f.communicate()[0]
        ok(runtime_of(out_f).startswith("RUNTIME") and builds() == n + 1, "the next run builds it again (and it works)")

        # another key: another entry; the size limit evicts the least recently used entry nobody
        # holds, never the one a live run holds
        holder = start(hold="hold", JASPER_MCP_SESSION="run4")   # holds glcore-release
        until(holder, "RUNTIME")
        held = [p for p in group.iterdir() if p.is_dir() and not p.name.startswith(".")][0]
        os.utime(held, (1, 1))   # ... and makes it the least recently used
        g = start(CFLAGS="-DOTHER", FAKE_BUILD_BYTES=str(3 << 20), JASPER_MCP_BUILD_CACHE_MAX_GB=str(4.5 / 1024),
                  JASPER_MCP_SESSION="run5")
        out_g = g.communicate()[0]
        names = sorted(p.parent.name + "/" + p.name[:8] for p in shared.glob("v1/*/*") if p.is_dir()
                       and not p.name.startswith("."))
        ok(len([p for p in group.iterdir() if p.is_dir() and not p.name.startswith(".")]) == 2 and held.is_dir(),
           f"another key is another entry, and the held (least recently used) entry stays ({names})")
        ok("evicted linux-x64-glcore-development" in out_g,
           f"the size limit evicted the least recently used entry nobody holds: {out_g[-600:]}")
        holder.communicate("release")

        # a build that died: its staging directory goes at the next eviction
        stale = group / ".new-0123456789abcdef-host-1"
        (stale / "players").mkdir(parents=True)
        sys.path.insert(0, str(HERE))
        os.environ.update(JASPER_MCP_SHARED_BUILD_CACHE=str(shared))
        import build_cache  # noqa: E402
        build_cache.evict(shared / "v1")
        ok(not stale.exists(), "a dead build's staging directory is removed")

        # the local cache (no shared one): builds once, reuses after
        local_env = {"JASPER_MCP_SHARED_BUILD_CACHE": "", "JASPER_MCP_BUILD_CACHE": str(root / "local"),
                     "JASPER_MCP_SESSION": "run6"}
        n = builds()
        h = start(**local_env)
        out_h = h.communicate()[0]
        i = start(**local_env)
        out_i = i.communicate()[0]
        local_players = root / "local" / "linux-x64-glcore-release" / "players"
        ok(runtime_of(out_h).startswith("RUNTIME") and runtime_of(out_i).startswith("RUNTIME") and builds() == n + 1
           and local_players.is_dir() and not local_players.is_symlink(), "the local cache builds once and reuses")

        # the engine library a compiled game links (S102 AC8, R17): the compile-path files always compile it;
        # the others link the run's archives strictly, or with a fallback when they are another version's
        env_of = build_cache.engine_library_env
        libs = {"JASPER_ENGINE_LIBS_DIR": "/archives"}
        ok(env_of(True, libs) == env_of(True, {}) == {"JASPER_ENGINE_LIBRARY": "local"},
           "a compile-path file compiles the engine, archives or not")
        ok(env_of(False, libs) == {"JASPER_ENGINE_LIBRARY": "prebuilt"},
           "another compile test links the run's archives, and fails rather than compile")
        ok(env_of(False, {**libs, "JASPER_ENGINE_LIBS_ANY_VERSION": "1"}) == {"JASPER_ENGINE_LIBRARY": "auto"},
           "with the last nightly's archives (R17) a fingerprint mismatch falls back to compiling")
        ok(env_of(False, {}) == {} and env_of(False, {"JASPER_ENGINE_LIBS_DIR": ""}) == {},
           "without archives the editor chooses")
        # the release's engine library (tools/ci/nightly-mcp-players.sh's engine_libs): a compile test's editor
        # waits for it, and links it; one that did not come leaves the editor to compile the engine (auto)
        lib_id = "linux-x64-glcore-release"

        def libs_status(directory: Path, brought: bool) -> None:
            if brought:
                (directory / "engine-libs" / lib_id).mkdir(parents=True)
                (directory / "engine-libs" / lib_id / "enginelib-info.json").write_text("{}")
            (directory / "status.json").write_text(json.dumps({
                "version": "nightly-1", "from": "run 1", "archives": {}, "why": "" if brought else "not in run 1",
                "engine_libs": {lib_id: f"engine-libs/{lib_id}"} if brought else {}}))

        strict, chosen = {"JASPER_ENGINE_LIBRARY": "prebuilt"}, {"JASPER_ENGINE_LIBRARY": "local"}
        for name, brought in (("libs-brought", True), ("libs-none", False)):
            (root / name).mkdir()
            libs_status(root / name, brought)
            os.environ["JASPER_MCP_RELEASE_PLAYERS"] = str(root / name)
            got = build_cache.release_engine_library_env(strict)
            ok(got == (strict if brought else {"JASPER_ENGINE_LIBRARY": "auto"}) and strict["JASPER_ENGINE_LIBRARY"] == "prebuilt",
               f"the release's engine library {'brought: linked' if brought else 'missing: the editor compiles'} ({got})")
        coming = root / "libs-coming"
        coming.mkdir()
        (coming / "pending").write_text(f"{lib_id}\nenginelib-{lib_id}\n")
        os.environ["JASPER_MCP_RELEASE_PLAYERS"] = str(coming)
        with mock.patch.object(build_cache.time, "sleep", side_effect=AssertionError("waited for an unused archive")):
            ok(build_cache.release_engine_library_env(chosen) == {"JASPER_ENGINE_LIBRARY": "local"}, "a compile-path file's editor does not wait for it")
        with mock.patch.object(build_cache.time, "sleep", side_effect=lambda _: libs_status(coming, True)):
            got = build_cache.release_engine_library_env(strict)
        ok(got == strict and (coming / "status.json").is_file(),
           f"an editor waits while the release's engine library is on its way ({got})")
        os.environ.pop("JASPER_MCP_RELEASE_PLAYERS")
        # a release's runtimes (tools/ci/nightly-mcp-players.sh's pending and status.json)
        def release(name: str, archives: dict[str, str], pending: list[str] | None = None, why: str = "") -> Path:
            directory = root / name
            (directory / "archives").mkdir(parents=True)
            listed = {}
            for rid, version in archives.items():
                with zipfile.ZipFile(directory / "archives" / f"{rid}.zip", "w") as z:
                    z.writestr("player-info.json", json.dumps({"id": rid, "engineVersion": version}))
                    z.writestr("jasperengine-player", "released")
                listed[rid] = f"archives/{rid}.zip"
            if pending is not None:
                (directory / "pending").write_text("\n".join(pending) + "\n")
            else:
                (directory / "status.json").write_text(json.dumps({"version": "nightly-1", "from": "published",
                                                                  "archives": listed, "why": why}))
            return directory

        rel_env = {**local_env, "JASPER_MCP_BUILD_CACHE": str(root / "rel-cache"), "JASPER_MCP_SESSION": "run7"}
        n = builds()
        brought = release("release1", {"linux-x64-glcore-release": "selftest"}, why="")
        j = start(JASPER_MCP_RELEASE_PLAYERS=str(brought), **rel_env)
        out_j = j.communicate()[0]
        rel_players = root / "rel-cache" / "linux-x64-glcore-release" / "players"
        ok(runtime_of(out_j).startswith("RUNTIME") and builds() == n and "the release's runtime" in out_j
           and (rel_players / "linux-x64-glcore-release" / "jasperengine-player").read_text() == "released"
           and rel_players.is_symlink() and Path(os.readlink(rel_players)) == brought / "installed" / "linux-x64-glcore-release",
           f"the release's runtime is installed by the editor and used, no build: {out_j[-400:]}")
        k = start(flavour="development", JASPER_MCP_RELEASE_PLAYERS=str(brought), **rel_env)
        out_k = k.communicate()[0]
        ok(runtime_of(out_k).startswith("RUNTIME") and builds() == n + 1 and "not from the release" in out_k,
           f"a runtime the release did not bring is built: {out_k[-400:]}")
        other = release("release2", {"linux-x64-glcore-release": "nightly-0"})
        m = start(JASPER_MCP_RELEASE_PLAYERS=str(other), **{**rel_env, "JASPER_MCP_BUILD_CACHE": str(root / "rel-cache2")})
        out_m = m.communicate()[0]
        ok(runtime_of(out_m).startswith("RUNTIME") and builds() == n + 2 and "for editor nightly-0, this is selftest" in out_m,
           f"a release's runtime of another editor version is not used: {out_m[-400:]}")
        # on its way: a runtime it fetches is waited for, one it does not builds at once
        coming = release("release3", {"linux-x64-glcore-release": "selftest"}, pending=["linux-x64-glcore-release"])
        cache3 = {**rel_env, "JASPER_MCP_BUILD_CACHE": str(root / "rel-cache3")}
        q = start(flavour="development", hold="immediate", JASPER_MCP_RELEASE_PLAYERS=str(coming), **cache3)
        out_q = q.communicate()[0]
        ok(runtime_of(out_q).startswith("RUNTIME") and builds() == n + 3 and "waiting" not in out_q,
           f"a runtime the release does not fetch builds without waiting for it: {out_q[-400:]}")
        w = start(hold="wait", JASPER_MCP_RELEASE_PLAYERS=str(coming), **cache3)
        waited = until(w, "waiting for the release's archive")
        (coming / "status.json").write_text(json.dumps({"version": "nightly-1", "from": "run 1", "why": "",
                                                         "archives": {"linux-x64-glcore-release": "archives/linux-x64-glcore-release.zip"}}))
        out_w = waited + w.communicate("1")[0]
        ok(runtime_of(out_w).startswith("RUNTIME") and builds() == n + 3 and "the release's runtime" in out_w,
           f"a runtime on its way is waited for and used: {out_w[-400:]}")

        # the runner's prewarm: `quiet` (the AFTER_PLAYER_BUILDS files start) only while nothing builds or may
        def state(proc, ready="") -> str:
            proc.stdin.write(ready + "\n")
            proc.stdin.flush()
            return until(proc, "STATE").splitlines()[-1]

        def built_and_end(proc) -> str:
            with open(str(gate) + ".release", "w") as go:
                go.write("release\n")
            return proc.communicate()[0]

        def started(proc) -> str:
            output = until(proc, ": building (")
            with open(str(gate) + ".started") as s:
                s.read()
            return output

        n = builds()
        pw = start_prewarm("glcore-release", FAKE_BUILD_GATE=str(gate), **{**local_env, "JASPER_MCP_BUILD_CACHE": str(root / "pw1")})
        started(pw)
        during = state(pw)
        out_pw = built_and_end(pw)
        ok(during == "STATE quiet=0 ready=0" and "END quiet=1 ready=1" in out_pw and builds() == n + 1,
           f"prewarm is not quiet while it builds a runtime, and is when it is built: {during} | {out_pw[-300:]}")
        # with a release: a runtime it fetches builds nothing while its archive is on its way
        mixed = release("release4", {"linux-x64-glcore-release": "selftest"}, pending=["linux-x64-glcore-release"])
        pw = start_prewarm("glcore-release,glcore-development", FAKE_BUILD_GATE=str(gate), JASPER_MCP_RELEASE_PLAYERS=str(mixed),
                           **{**rel_env, "JASPER_MCP_BUILD_CACHE": str(root / "pw2")})
        if "waiting for the release's archive" not in started(pw):
            until(pw, "waiting for the release's archive")
        during = state(pw)
        with open(str(gate) + ".release", "w") as go:
            go.write("release\n")
        waiting = state(pw, "glcore-development")
        (mixed / "status.json").write_text(json.dumps({"version": "nightly-1", "from": "run 1", "why": "",
                                                        "archives": {"linux-x64-glcore-release": "archives/linux-x64-glcore-release.zip"}}))
        out_pw = pw.communicate()[0]
        ok(during == "STATE quiet=0 ready=00" and waiting == "STATE quiet=1 ready=01" and "END quiet=1 ready=11" in out_pw
           and builds() == n + 2, f"prewarm is quiet while a runtime only waits for the release's archive: "
           f"{during} | {waiting} | {out_pw[-300:]}")
        # ... and not again when that archive did not come and the runtime builds after all
        lost = release("release5", {"linux-x64-glcore-release": "selftest"}, pending=["linux-x64-glcore-release"])
        pw = start_prewarm("glcore-release", FAKE_BUILD_GATE=str(gate), JASPER_MCP_RELEASE_PLAYERS=str(lost),
                           **{**rel_env, "JASPER_MCP_BUILD_CACHE": str(root / "pw3")})
        until(pw, "waiting for the release's archive")
        waiting = state(pw)
        (lost / "status.json").write_text(json.dumps({"version": "nightly-1", "from": "run 1", "archives": {},
                                                       "why": "the players job failed"}))
        pw.stdin.write("published\n")
        pw.stdin.flush()
        started(pw)
        during = state(pw)
        out_pw = built_and_end(pw)
        ok(waiting == "STATE quiet=1 ready=0" and during == "STATE quiet=0 ready=0" and "END quiet=1 ready=1" in out_pw
           and builds() == n + 3, f"prewarm is not quiet once a release's runtime that did not come builds here: "
           f"{waiting} | {during} | {out_pw[-300:]}")
        # a failed build ends it quiet too: nothing waits for a build that is over
        pw = start_prewarm("glcore-development", FAKE_BUILD_FAIL="1", **{**local_env, "JASPER_MCP_BUILD_CACHE": str(root / "pw4")})
        out_pw = pw.communicate()[0]
        ok("END quiet=1 ready=1" in out_pw and "the build failed" in out_pw, f"prewarm ends quiet after a failed build: {out_pw[-300:]}")
        print(f"build cache selftest: {checks} checks passed")
        return 0
    finally:
        for proc in children:
            if proc.poll() is None:
                os.killpg(proc.pid, signal.SIGTERM)
            proc.wait()
        shutil.rmtree(root, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
