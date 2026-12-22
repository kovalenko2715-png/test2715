#!/usr/bin/env python3
"""Tests of tools/ci/nightly-smoke-players.sh (python3 -I tools/ci/test_nightly_smoke_players.py), against a
stand-in gh on PATH that serves a run's artifacts and the published releases from a scratch directory: a
run's release editor and one backend's player archives are fetched, a published nightly's only when it is
of the commit and every file matches its SHA256SUMS, and nothing to smoke with exits 3 saying why. And the
nightly's job graph: the smoke jobs follow the release (which never waits for them), build nothing, and
are reported.
"""

from __future__ import annotations

import hashlib
import io
import os
import re
import shutil
import subprocess
import tarfile
import tempfile
import unittest
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
COMMIT = "0123456789abcdef0123456789abcdef01234567"
VERSION = "nightly-20261128"

# state/artifacts/<run>/<name>/: a run's artifacts; state/releases.txt: "<tag> <draft> <commit>" lines;
# state/releases/<tag>/: a release's assets
FAKE_GH = r"""#!/usr/bin/env bash
S="$FAKE_STATE"
echo "gh $*" >> "$S/calls.log"
case "$1 $2" in
"api repos/o/r/actions/runs/"*)
    run="${2#repos/o/r/actions/runs/}"; run="${run%/artifacts}"
    ls "$S/artifacts/$run" 2>/dev/null; true ;;
"api repos/o/r/commits/"*)
    awk -v t="${2##*/}" '$1 == t { print $3 }' "$S/releases.txt" ;;
"run download")
    run="$3"; shift 3; name="" dir=""
    while [[ $# -gt 0 ]]; do case "$1" in -n) name="$2"; shift 2 ;; -D) dir="$2"; shift 2 ;; *) shift ;; esac; done
    [[ -d "$S/artifacts/$run/$name" ]] || { echo "no valid artifacts found to download" >&2; exit 1; }
    mkdir -p "$dir" && cp -r "$S/artifacts/$run/$name/." "$dir/" ;;
"release list")
    while read -r tag draft commit; do echo "$tag $draft"; done < "$S/releases.txt"; true ;;
"release download")
    tag="$3"; shift 3; dir="" patterns=()
    while [[ $# -gt 0 ]]; do case "$1" in -D) dir="$2"; shift 2 ;; -p) patterns+=("$2"); shift 2 ;; *) shift ;; esac; done
    n=0
    for file in "$S/releases/$tag"/*; do
        for p in "${patterns[@]}"; do
            # shellcheck disable=SC2053
            if [[ "$(basename "$file")" == $p ]]; then cp "$file" "$dir/"; n=$((n + 1)); break; fi
        done
    done
    [[ $n -gt 0 ]] || { echo "no assets match the file pattern" >&2; exit 1; } ;;
*) echo "fake gh: unhandled $*" >&2; exit 3 ;;
esac
"""

PLAYERS = ("linux-x64-glcore-release", "linux-x64-glcore-release-min", "linux-x64-vulkan-release", "linux-x64-gles3-release")


def player_zip(player_id: str) -> str:
    return f"jasperengine-player-{player_id}-{VERSION}.zip"


def editor_zip_bytes() -> bytes:
    """The release's Linux editor zip as tools/ci/platform-common.sh ci_zip_dir writes it: the install's bin/."""
    data = io.BytesIO()
    with zipfile.ZipFile(data, "w") as archive:
        exe = zipfile.ZipInfo("jasperengine-editor")
        exe.external_attr = 0o100755 << 16
        archive.writestr(exe, "#!/bin/sh\n")
        notes = zipfile.ZipInfo("titleart/fonts/README")
        notes.external_attr = 0o100644 << 16
        archive.writestr(notes, "fonts")
    return data.getvalue()


class NightlySmokePlayersTest(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="nightly-smoke-players-test-"))
        # a checkout of its own: the script works in the repository its own path names
        self.repo = self.tmp / "repo"
        (self.repo / "tools/ci").mkdir(parents=True)
        for script in ("nightly-smoke-players.sh", "release.sh", "retry.sh"):
            shutil.copy2(HERE / script, self.repo / "tools/ci" / script)
        (self.tmp / "bin").mkdir()
        gh = self.tmp / "bin" / "gh"
        gh.write_text(FAKE_GH)
        gh.chmod(0o755)
        self.state = self.tmp / "state"
        (self.state / "artifacts").mkdir(parents=True)
        (self.state / "releases.txt").write_text("")
        self.summary = self.tmp / "summary.md"
        self.output = self.tmp / "output.txt"

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def run_script(self, *args: str) -> subprocess.CompletedProcess:
        environ = dict(os.environ, PATH=f"{self.tmp / 'bin'}:{os.environ['PATH']}", FAKE_STATE=str(self.state),
                       GITHUB_REPOSITORY="o/r", GITHUB_STEP_SUMMARY=str(self.summary), GITHUB_OUTPUT=str(self.output),
                       RETRY_ATTEMPTS="1")
        environ.pop("GITHUB_ACTIONS", None)
        return subprocess.run(["bash", str(self.repo / "tools/ci/nightly-smoke-players.sh"), *args], capture_output=True,
                              text=True, env=environ, timeout=60)

    def publish(self, tag: str, commit: str, tamper: str = "") -> None:
        with (self.state / "releases.txt").open("a") as f:
            f.write(f"{tag} false {commit}\n")
        assets = self.state / "releases" / tag
        assets.mkdir(parents=True)
        files = {f"JasperEngine-{tag}-linux-x86_64.zip": editor_zip_bytes(),
                 f"JasperEngine-{tag}-linux-x86_64.AppImage": b"appimage",
                 **{player_zip(p).replace(VERSION, tag): p.encode() for p in PLAYERS},
                 f"jasperengine-player-windows-x64-vulkan-release-{tag}.zip": b"windows"}
        sums = "".join(f"{hashlib.sha256(data).hexdigest()}  {name}\n" for name, data in sorted(files.items()))
        for name, data in files.items():
            (assets / name).write_bytes(data + (b"!" if name == tamper else b""))
        (assets / "SHA256SUMS").write_text(sums)

    def add_run(self, run: str, *names: str) -> None:
        for name in names:
            folder = self.state / "artifacts" / run / name
            folder.mkdir(parents=True)
            if name == "editor-linux-install":
                with tarfile.open(folder / "editor-linux-install.tar", "w") as tar:
                    info = tarfile.TarInfo("editor-install/bin/jasperengine-editor")
                    info.mode = 0o755
                    info.size = 10
                    tar.addfile(info, io.BytesIO(b"#!/bin/sh\n\n"))
            else:
                backend = name.rsplit("-", 1)[1]
                for p in PLAYERS:
                    if f"-{backend}-" in p:
                        (folder / player_zip(p)).write_text(p)

    def fetched(self) -> list[str]:
        return sorted(p.name for p in (self.repo / "build/smoke-players/archives").iterdir())

    def test_published_of_this_commit_is_fetched_against_its_sums(self):
        self.publish("nightly-20261127", "f" * 40)
        self.publish(VERSION, COMMIT)
        p = self.run_script("published", "opengl", COMMIT)
        self.assertEqual(p.returncode, 0, p.stderr)
        # the newest, and only the backend's Linux players
        self.assertEqual(self.fetched(), sorted([player_zip("linux-x64-glcore-release"), player_zip("linux-x64-glcore-release-min")]))
        editor = self.repo / "build/linux/editor-install/bin/jasperengine-editor"
        self.assertTrue(os.access(editor, os.X_OK), "the editor lost its exec bit")
        self.assertFalse(os.access(self.repo / "build/linux/editor-install/bin/titleart/fonts/README", os.X_OK))
        self.assertEqual((self.repo / "build/smoke-players/version").read_text().strip(), VERSION)
        self.assertIn(f"version={VERSION}", self.output.read_text())
        self.assertIn("3 files of nightly-20261128 match its SHA256SUMS", p.stdout)

    def test_a_published_file_off_its_sum_fails(self):
        self.publish(VERSION, COMMIT, tamper=player_zip("linux-x64-vulkan-release"))
        p = self.run_script("published", "vulkan", COMMIT)
        self.assertNotIn(p.returncode, (0, 3), p.stderr)
        self.assertIn("FAILED", p.stdout + p.stderr)
        self.assertFalse((self.repo / "build/smoke-players/version").exists())

    def test_nothing_published_or_of_another_commit_skips(self):
        p = self.run_script("published", "gles3", COMMIT)
        self.assertEqual(p.returncode, 3, p.stderr)
        self.assertIn("no nightly release is published yet", p.stderr)
        self.assertIn("Nightly smoke skipped: no nightly release", self.summary.read_text())
        self.publish(VERSION, "e" * 40)
        p = self.run_script("published", "gles3", COMMIT)
        self.assertEqual(p.returncode, 3, p.stderr)
        self.assertIn(f"{VERSION}, is of {'e' * 40}, not {COMMIT}", p.stderr)
        self.assertNotIn("release download", (self.state / "calls.log").read_text())

    def test_this_runs_release_is_fetched(self):
        self.add_run("42", "editor-linux-install", "player-archives-linux-vulkan", "player-archives-linux-glcore")
        p = self.run_script("run", "42", VERSION, "vulkan")
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(self.fetched(), [player_zip("linux-x64-vulkan-release")])
        self.assertTrue(os.access(self.repo / "build/linux/editor-install/bin/jasperengine-editor", os.X_OK))
        self.assertEqual((self.repo / "build/smoke-players/version").read_text().strip(), VERSION)

    def test_a_run_whose_release_built_no_editor_skips(self):
        self.add_run("43", "player-archives-linux-glcore")
        p = self.run_script("run", "43", VERSION, "opengl")
        self.assertEqual(p.returncode, 3, p.stderr)
        self.assertIn("run 43 has no editor-linux-install artifact", p.stderr)

    def test_bad_arguments(self):
        for args in (("run", "42", VERSION, "metal"), ("published", "opengl", "abc"), ("run", "x", VERSION, "opengl"),
                     ("install",), ("nothing",)):
            self.assertEqual(self.run_script(*args).returncode, 2, args)


def job(workflow: str, name: str) -> str:
    """A job's text in a workflow: from its key to the next job's."""
    start = workflow.index(f"\n  {name}:\n")
    following = re.search(r"\n  [a-z][a-z0-9-]*:\n", workflow[start + 1:])
    return workflow[start:start + 1 + following.start()] if following else workflow[start:]


class NightlyGraphTest(unittest.TestCase):
    """The smoke jobs use the players CI built for a release: after the release, never before publishing."""

    nightly = (ROOT / ".github/workflows/nightly.yml").read_text()

    def test_smoke_follows_the_release_and_builds_nothing(self):
        smoke = job(self.nightly, "smoke")
        self.assertIn("needs: [runners, decide, release]", smoke)
        # (it runs when the release was skipped too: then the newest published nightly's)
        self.assertIn("if: ${{ !cancelled() && !inputs.dry_run && needs.runners.result == 'success' }}", smoke)
        self.assertIn("['nightly-smoke'] || 'ubuntu-latest'", smoke)
        self.assertIn("target: runtime", smoke)
        self.assertIn("actions: read", smoke)
        for build in ("tools/build.sh linux", "tools/build.sh players", "ccache"):
            self.assertNotIn(build, smoke)
        self.assertIn("tools/ci/nightly-smoke-players.sh published $BACKEND $GITHUB_SHA", smoke)
        self.assertIn("tools/ci/nightly-smoke-players.sh run $GITHUB_RUN_ID $VERSION $BACKEND", smoke)
        self.assertNotIn("smoke", job(self.nightly, "slow"))

    def test_no_release_job_waits_for_smoke_and_report_reads_it(self):
        for name in ("decide", "release", "prune"):
            self.assertNotIn("smoke", re.search(r"\n    needs: (.*)\n", job(self.nightly, name) + "\n    needs: \n").group(1), name)
        report = job(self.nightly, "report")
        self.assertRegex(report, r"\n    needs: \[[^\]]*\bsmoke\]")
        self.assertIn('."windows-engine", .smoke, .parity)', report)

    def test_the_artifacts_it_fetches_are_the_release_builds(self):
        release = (ROOT / ".github/workflows/build-release.yml").read_text()
        self.assertIn("name: player-archives-linux-${{ matrix.backend }}", job(release, "players-linux"))
        self.assertIn("backend: [glcore, gles3, vulkan]", job(release, "players-linux"))
        self.assertIn("name: editor-linux-install", job(release, "editor-linux"))
        self.assertIn("JasperEngine-${{ inputs.version }}-linux-x86_64.zip", job(release, "editor-linux"))


if __name__ == "__main__":
    unittest.main()
