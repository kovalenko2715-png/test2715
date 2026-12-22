#!/usr/bin/env python3
"""Tests of tools/ci/nightly-mcp-players.sh (python3 -I tools/ci/test_nightly_mcp_players.py), against the stand-in
gh of test_nightly_smoke_players.py: a run's Linux player archive, and its engine library archive, is fetched once
its artifact is there, waited for while its job runs, given up when that job ended without it or the wait ran out; a
published release's only at the hashes of its SHA256SUMS; an engine library is unpacked where the editor's
JASPER_ENGINE_LIBS_DIR finds it, only with its files at the hashes it lists (S102 AC8); status.json says what came and
why not, whatever happened. And the nightly's wiring: the shards fetch the release decide names without waiting for
the release job, their editor is stamped with that release's version, and its compile tests get the archives and the
image's pinned Linux toolchain.
"""

from __future__ import annotations

import hashlib
import io
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
sys.path.insert(0, str(HERE))
from test_nightly_smoke_players import FAKE_GH, job  # noqa: E402

VERSION = "nightly-20261129"
GLCORE = "linux-x64-glcore-release"
# state/jobs/<run>: the run's "<name>\t<status>\t<conclusion>" lines (gh api .../jobs --jq ...)
JOBS_GH = FAKE_GH.replace('case "$1 $2" in\n', 'case "$1 $2" in\n'
                          '"api repos/o/r/actions/runs/"*/jobs)\n'
                          '    run="${2#repos/o/r/actions/runs/}"; cat "$S/jobs/${run%/jobs}" 2>/dev/null; true ;;\n', 1)


def archive(player_id: str) -> str:
    return f"jasperengine-player-{player_id}-{VERSION}.zip"


def enginelib(runtime_id: str) -> str:
    return f"jasperengine-enginelib-{runtime_id}-{VERSION}.zip"


def enginelib_bytes(runtime_id: str, damaged: bool = False) -> bytes:
    """An engine library archive as tools/ci/enginelib_fetch.py reads it: lib/ and an enginelib-info.json listing
    each file's sha256 (damaged: a file that is not the one it lists)."""
    lib = f"engine of {runtime_id}".encode()
    info = {"schemaVersion": 1, "id": runtime_id, "engineVersion": VERSION,
            "files": {"lib/libjasperengine.a": {"sha256": hashlib.sha256(lib).hexdigest(), "size": len(lib)}}}
    data = io.BytesIO()
    with zipfile.ZipFile(data, "w") as zipped:
        zipped.writestr("enginelib-info.json", json.dumps(info))
        zipped.writestr("lib/libjasperengine.a", lib + (b"!" if damaged else b""))
    return data.getvalue()


class NightlyMcpPlayersTest(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="nightly-mcp-players-test-"))
        self.repo = self.tmp / "repo"
        (self.repo / "tools/ci").mkdir(parents=True)
        for script in ("nightly-mcp-players.sh", "retry.sh", "enginelib_fetch.py"):
            shutil.copy2(HERE / script, self.repo / "tools/ci" / script)
        (self.tmp / "bin").mkdir()
        gh = self.tmp / "bin" / "gh"
        gh.write_text(JOBS_GH)
        gh.chmod(0o755)
        self.state = self.tmp / "state"
        for d in ("artifacts", "jobs"):
            (self.state / d).mkdir(parents=True)
        (self.state / "releases.txt").write_text("")
        self.out = self.tmp / "players"

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def run_script(self, *args: str, **env: str) -> subprocess.CompletedProcess:
        environ = dict(os.environ, PATH=f"{self.tmp / 'bin'}:{os.environ['PATH']}", FAKE_STATE=str(self.state),
                       GITHUB_REPOSITORY="o/r", RETRY_ATTEMPTS="1", MCP_PLAYERS_POLL="1", **env)
        environ.pop("GITHUB_ACTIONS", None)
        return subprocess.run(["bash", str(self.repo / "tools/ci/nightly-mcp-players.sh"), *args], capture_output=True,
                              text=True, env=environ, timeout=60)

    def status(self) -> dict:
        return json.loads((self.out / "status.json").read_text())

    def add_artifact(self, run: str, backend: str) -> None:
        folder = self.state / "artifacts" / run / f"player-archives-linux-{backend}"
        folder.mkdir(parents=True)
        for suffix in ("", "-core", "-lite2d"):
            (folder / archive(f"linux-x64-{backend}-release{suffix}")).write_text(backend + suffix)
        (folder / archive(f"linux-x64-{backend}-release").replace(".zip", "-symbols.zip")).write_text("symbols")
        libs = self.state / "artifacts" / run / f"enginelib-archives-linux-{backend}"
        libs.mkdir(parents=True)
        for suffix in ("", "-core"):
            (libs / enginelib(f"linux-x64-{backend}-release{suffix}")).write_bytes(enginelib_bytes(f"linux-x64-{backend}-release{suffix}"))
        (libs / enginelib(f"linux-x64-{backend}-release").replace(".zip", "-symbols.zip")).write_text("symbols")

    def set_job(self, run: str, backend: str, status: str, conclusion: str = "") -> None:
        (self.state / "jobs" / run).write_text(f"Nightly release / Players (Linux {backend})\t{status}\t{conclusion}\n")

    def test_a_runs_archive_is_fetched_alone(self):
        self.add_artifact("42", "glcore")
        p = self.run_script("run", "42", VERSION, str(self.out))
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual((self.out / "pending").read_text().split(), [GLCORE, f"enginelib-{GLCORE}"])
        self.assertEqual(self.status(), {"version": VERSION, "from": "run 42", "archives": {GLCORE: f"archives/{archive(GLCORE)}"},
                                         "engine_libs": {GLCORE: f"engine-libs/{GLCORE}"}, "why": ""})
        # the full runtime only: no module variant, no symbols
        self.assertEqual(sorted(p.name for p in (self.out / "archives").iterdir()), [archive(GLCORE)])
        self.assertEqual((self.out / "archives" / archive(GLCORE)).read_text(), "glcore")
        self.assertFalse((self.out / "download").exists())
        # its engine library unpacked as the editor's JASPER_ENGINE_LIBS_DIR holds one: <id>/enginelib-info.json, lib/
        self.assertEqual(sorted(p.name for p in (self.out / "engine-libs").iterdir()), [GLCORE])
        self.assertEqual((self.out / "engine-libs" / GLCORE / "lib/libjasperengine.a").read_text(), f"engine of {GLCORE}")
        self.assertEqual(json.loads((self.out / "engine-libs" / GLCORE / "enginelib-info.json").read_text())["id"], GLCORE)

    def test_the_full_runtime_uploaded_alone_is_taken_while_the_job_still_builds(self):
        # (nightly 46746928762: the whole artifact came at the job's end, 57 min into the shards)
        folder = self.state / "artifacts" / "42" / "player-full-release-linux-glcore"
        folder.mkdir(parents=True)
        (folder / archive(GLCORE)).write_text("glcore early")
        libs = self.state / "artifacts" / "42" / "enginelib-full-release-linux-glcore"
        libs.mkdir(parents=True)
        (libs / enginelib(GLCORE)).write_bytes(enginelib_bytes(GLCORE))
        self.set_job("42", "glcore", "in_progress")
        p = self.run_script("run", "42", VERSION, str(self.out), MCP_PLAYERS_WAIT_MINUTES="0")
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(self.status()["archives"], {GLCORE: f"archives/{archive(GLCORE)}"}, self.status()["why"])
        self.assertEqual(self.status()["engine_libs"], {GLCORE: f"engine-libs/{GLCORE}"}, self.status()["why"])
        self.assertEqual((self.out / "archives" / archive(GLCORE)).read_text(), "glcore early")
        calls = (self.state / "calls.log").read_text()
        self.assertNotIn("-n player-archives-linux-glcore", calls)
        self.assertNotIn("-n enginelib-archives-linux-glcore", calls)

    def test_an_engine_library_off_its_listed_hashes_is_not_unpacked(self):
        self.add_artifact("42", "glcore")
        libs = self.state / "artifacts" / "42" / "enginelib-archives-linux-glcore"
        (libs / enginelib(GLCORE)).write_bytes(enginelib_bytes(GLCORE, damaged=True))
        p = self.run_script("run", "42", VERSION, str(self.out))
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(self.status()["engine_libs"], {})
        self.assertIn(f"{enginelib(GLCORE)} did not unpack", self.status()["why"])
        self.assertEqual(self.status()["archives"], {GLCORE: f"archives/{archive(GLCORE)}"}, "the player still comes")
        self.assertEqual([p.name for p in (self.out / "engine-libs").iterdir()], [], "nothing half unpacked")

    def test_a_runs_archive_is_waited_for_while_its_job_runs(self):
        self.set_job("42", "glcore", "in_progress")
        # Make both uploads visible together on the first wait between polls.
        self.add_artifact("42", "glcore")
        (self.state / "artifacts/42").rename(self.state / "building")
        wait = self.tmp / "bin/sleep"
        wait.write_text('#!/bin/sh\nexec mv "$FAKE_STATE/building" "$FAKE_STATE/artifacts/42"\n')
        wait.chmod(0o755)
        p = self.run_script("run", "42", VERSION, str(self.out))
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(list(self.status()["archives"]), [GLCORE])
        self.assertEqual(list(self.status()["engine_libs"]), [GLCORE])

    def test_a_job_that_ended_without_it_or_the_wait_running_out_gives_none(self):
        self.set_job("42", "glcore", "completed", "failure")
        p = self.run_script("run", "42", VERSION, str(self.out))
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(self.status()["archives"], {})
        self.assertEqual(self.status()["engine_libs"], {})
        self.assertIn("Players (Linux glcore) job ended without player-archives-linux-glcore", self.status()["why"])
        self.assertIn(f"enginelib-{GLCORE}: the run's Players (Linux glcore) job ended without enginelib-archives-linux-glcore",
                      self.status()["why"])
        self.set_job("42", "glcore", "queued")
        p = self.run_script("run", "42", VERSION, str(self.out), MCP_PLAYERS_WAIT_MINUTES="0")
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(self.status()["archives"], {})
        self.assertIn(f"not in run 42 after 0 min: {GLCORE}", self.status()["why"])

    def test_several_ids_each_from_its_backends_artifact_downloaded_once(self):
        self.add_artifact("42", "glcore")
        self.set_job("42", "vulkan", "completed", "failure")
        p = self.run_script("run", "42", VERSION, str(self.out), GLCORE, "linux-x64-glcore-development", "linux-x64-vulkan-release")
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(list(self.status()["archives"]), [GLCORE])
        self.assertIn("linux-x64-vulkan-release", self.status()["why"])
        self.assertIn(f"linux-x64-glcore-development: no {archive('linux-x64-glcore-development')}", self.status()["why"])
        calls = (self.state / "calls.log").read_text()
        self.assertEqual(calls.count("run download 42 --repo o/r -n player-archives-linux-glcore"), 1, calls)
        self.assertEqual(calls.count("run download 42 --repo o/r -n enginelib-archives-linux-glcore"), 1, calls)
        self.assertEqual(list(self.status()["engine_libs"]), [GLCORE])

    def publish(self, tamper: bool = False, engine_libs: bool = True) -> None:
        assets = self.state / "releases" / VERSION
        assets.mkdir(parents=True)
        files = {archive(GLCORE): b"glcore", archive(GLCORE + "-core"): b"core", archive("linux-x64-vulkan-release"): b"vulkan"}
        if engine_libs:
            files.update({enginelib(GLCORE): enginelib_bytes(GLCORE), enginelib(GLCORE + "-core"): enginelib_bytes(GLCORE + "-core")})
        (assets / "SHA256SUMS").write_text("".join(f"{hashlib.sha256(d).hexdigest()}  {n}\n" for n, d in sorted(files.items())))
        for name, data in files.items():
            (assets / name).write_bytes(data + (b"!" if tamper else b""))

    def test_a_published_archive_is_fetched_against_its_sums(self):
        self.publish()
        p = self.run_script("published", VERSION, str(self.out))
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(self.status()["archives"], {GLCORE: f"archives/{archive(GLCORE)}"})
        self.assertEqual(self.status()["engine_libs"], {GLCORE: f"engine-libs/{GLCORE}"})
        self.assertEqual(self.status()["from"], "published")

    def test_a_published_release_without_engine_libraries_still_brings_its_players(self):
        self.publish(engine_libs=False)
        p = self.run_script("published", VERSION, str(self.out))
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(self.status()["archives"], {GLCORE: f"archives/{archive(GLCORE)}"})
        self.assertEqual(self.status()["engine_libs"], {})
        self.assertIn(f"enginelib-{GLCORE}: no {enginelib(GLCORE)}", self.status()["why"])

    def test_a_published_archive_off_its_sum_is_not_taken(self):
        self.publish(tamper=True)
        p = self.run_script("published", VERSION, str(self.out))
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(self.status()["archives"], {})
        self.assertEqual(self.status()["engine_libs"], {})
        self.assertIn("do not match its SHA256SUMS", self.status()["why"])
        self.assertIn("the engine library archives of", self.status()["why"])
        self.assertFalse(list((self.out / "archives").iterdir()))

    def test_a_missing_release_gives_none(self):
        p = self.run_script("published", VERSION, str(self.out))
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(self.status()["archives"], {})
        self.assertIn(f"the release {VERSION} did not download", self.status()["why"])

    def test_bad_arguments(self):
        for args in (("run", "x", VERSION, str(self.out)), ("run", "42", VERSION), ("published", VERSION, str(self.out), "web-wasm32"),
                     ("published", "bad version", str(self.out)), ("nothing", VERSION, str(self.out))):
            self.assertEqual(self.run_script(*args).returncode, 2, args)


class ShardExitTest(unittest.TestCase):
    """mcp_shard.sh with MCP_RELEASE_PLAYERS exits with its gate's verdict whether the fetcher has ended or still runs
    (nightly 46746928762: 8 shards that passed their gate failed, the trap's kill of the ended fetcher exiting 1); its
    tests' editors get the release's engine libraries and the image's pinned Linux toolchain (S102 AC8)."""

    def setUp(self):
        self.repo = Path(tempfile.mkdtemp(prefix="mcp-shard-exit-test-"))
        (self.repo / "tools/ci").mkdir(parents=True)
        shutil.copy2(HERE / "mcp_shard.sh", self.repo / "tools/ci/mcp_shard.sh")
        stubs = {"tools/build.sh": '#!/bin/bash\nenv | grep -E "^JASPER_(ENGINE_LIBS_DIR|LINUX_TOOLCHAIN_DIR)=." | sort > "$0.env"\nexit 0\n',
                 "tools/toolchains/linux-clang.json": json.dumps({"name": "linux-x64-clang-23.1.6-r1"}),
                 "tools/ci/mcp_gate.py": "import sys\nsys.exit(0)\n",
                 "tools/ci/nightly-mcp-players.sh": "#!/bin/bash\nexit 0\n",
                 "build/linux/editor-install/bin/jasperengine-editor": "#!/bin/bash\n",
                 "plan/mcp-plan/plan-1.json": "{}\n"}
        for name, text in stubs.items():
            (self.repo / name).parent.mkdir(parents=True, exist_ok=True)
            (self.repo / name).write_text(text)
            (self.repo / name).chmod(0o755)

    def tearDown(self):
        shutil.rmtree(self.repo, ignore_errors=True)

    def shard(self, release: bool = True, waiting: bool = False, **env: str) -> subprocess.CompletedProcess:
        environ = dict(os.environ)
        for name in ("MCP_RELEASE_PLAYERS", "JASPER_ENGINE_LIBS_DIR", "JASPER_LINUX_TOOLCHAIN_DIR"):
            environ.pop(name, None)
        if release:
            environ["MCP_RELEASE_PLAYERS"] = f"run 42 {VERSION}"
        environ.update(env)
        cmd = ["bash", str(self.repo / "tools/ci/mcp_shard.sh"), "1", "plan"]
        if waiting:
            # The fetcher's read also gets EOF when the shard exits, so a missing kill cannot leave it behind.
            cmd = ["bash", "-c", 'exec 3<>"$1"; shift; exec "$@"', "_", str(self.repo / "shard-open"), *cmd]
        return subprocess.run(cmd, capture_output=True, text=True, env=environ, timeout=60)

    def editor_env(self) -> list[str]:
        return (self.repo / "tools/build.sh.env").read_text().split()

    def test_the_tests_get_the_releases_engine_libraries_and_the_images_toolchain(self):
        toolchain = "JASPER_LINUX_TOOLCHAIN_DIR=/opt/jasper-toolchains/linux-x64-clang-23.1.6-r1"
        p = self.shard()
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertEqual(self.editor_env(), ["JASPER_ENGINE_LIBS_DIR=/src/build/mcp-release-players/engine-libs", toolchain])
        # R17's override (ci.yml): the last nightly's archives, the same toolchain
        p = self.shard(release=False, JASPER_ENGINE_LIBS_DIR="/src/build/engine-libs")
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertEqual(self.editor_env(), ["JASPER_ENGINE_LIBS_DIR=/src/build/engine-libs", toolchain])
        # no archives: the editors choose (a PR's shard)
        p = self.shard(release=False, JASPER_ENGINE_LIBS_DIR="")
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertEqual(self.editor_env(), [])

    def test_a_passed_shard_passes_and_stops_a_fetcher_still_waiting(self):
        os.mkfifo(self.repo / "shard-open")
        os.mkfifo(self.repo / "fetch-ready")
        (self.repo / "tools/ci/nightly-mcp-players.sh").write_text(
            "#!/bin/bash\ntrap 'echo fetch-stopped; exit 0' TERM\nexec 3<shard-open\necho ready > fetch-ready\nread -r -u 3\n")
        (self.repo / "tools/ci/mcp_gate.py").write_text(
            "from pathlib import Path\nassert Path('fetch-ready').read_text().strip() == 'ready'\n")
        p = self.shard(waiting=True)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn("fetch-stopped", p.stdout)


class NightlyWiringTest(unittest.TestCase):
    """The shards take the players of the release decide names, without waiting for the release job."""

    nightly = (ROOT / ".github/workflows/nightly.yml").read_text()

    def test_decide_names_the_release_of_this_commit(self):
        decide = job(self.nightly, "decide")
        self.assertIn('echo "players=run $GITHUB_RUN_ID $version"; echo "players_version=$version"', decide)
        self.assertIn('echo "players=published $newest"; echo "players_version=$newest"', decide)
        # (the published one only when main is still its commit)
        self.assertLess(decide.index('if [[ "$commit" == "$GITHUB_SHA" ]]'), decide.index("players=published"))

    def test_the_shards_editor_is_stamped_with_it(self):
        editor = job(self.nightly, "mcp-editor")
        self.assertIn("needs: [runners, decide]", editor)
        self.assertIn("JASPERENGINE_VERSION: ${{ needs.decide.outputs.players_version }}", editor)
        # it runs when decide was skipped (a dispatch off main): unstamped, the shards build their runtimes
        self.assertIn("!cancelled()", editor)

    def test_the_shards_fetch_it_and_do_not_wait_for_the_release(self):
        mcp = job(self.nightly, "mcp")
        self.assertIn("needs: [plan, mcp-editor, decide]", mcp)
        self.assertNotIn("release", mcp.split("needs:")[1].split("\n")[0])
        self.assertIn("MCP_RELEASE_PLAYERS: ${{ needs.decide.outputs.players }}", mcp)
        self.assertIn("actions: read", mcp)
        self.assertIn("GH_TOKEN: ${{ github.token }}", mcp)
        shard = (ROOT / "tools/ci/mcp_shard.sh").read_text()
        self.assertIn('tools/ci/nightly-mcp-players.sh "${players_from[@]}" "$JASPER_MCP_RELEASE_PLAYERS" &', shard)

    def test_what_it_waits_for_is_what_the_release_builds(self):
        release = (ROOT / ".github/workflows/build-release.yml").read_text()
        players = job(release, "players-linux")
        self.assertIn("name: player-archives-linux-${{ matrix.backend }}", players)
        self.assertIn("name: Players (Linux ${{ matrix.backend }})", players)
        # the player archives; the engine library archives of the same folder (S102 R1) go in an artifact of their own
        upload = players.split("name: player-archives-linux-${{ matrix.backend }}")[1]
        self.assertIn("build/players/archives/*.zip", upload)
        # the full release runtime is built and uploaded alone before the job's other runtimes
        early = "name: player-full-release-linux-${{ matrix.backend }}\n"
        self.assertIn(early + "          path: build/players/archives/jasperengine-player-linux-x64-${{ matrix.backend }}-release-"
                      "${{ inputs.version }}.zip\n", players)
        first = players.index("name: Build the full release runtime")
        self.assertIn("PLAYER_FLAVOURS=release PLAYER_VARIANTS=full ", players[first:players.index(early)])
        self.assertLess(players.index(early), players.index("name: Build the other runtimes"))
        # The release takes player-archives-* and enginelib-archives-* into its hashes and assets.
        # The early artifacts must use distinct names so the release takes each archive once.
        lib = "name: enginelib-full-release-linux-${{ matrix.backend }}\n"
        self.assertIn(lib + "          path: build/enginelibs/archives/jasperengine-enginelib-linux-x64-${{ matrix.backend }}-release-"
                      "${{ inputs.version }}.zip\n", players)
        self.assertLess(players.index(lib), players.index("name: Build the other runtimes"))
        # (the caller's job name prefixes the reusable workflow's: "Nightly release / Players (Linux glcore)")
        self.assertIn("\n  release:\n    name: Nightly release\n", self.nightly)


if __name__ == "__main__":
    unittest.main()
