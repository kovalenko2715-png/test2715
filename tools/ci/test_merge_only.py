"""Tests of tools/ci/merge_only.py and its light plan (python3 -I tools/ci/test_merge_only.py; stdlib and git only).

The detector on scratch repositories (a clean merge of main, an edited merge, conflicts in a regenerated file
and in a source, commits after the merge, no green head, an API failure), its GitHub lookup through a stand-in
`gh`, REGENERATED against AGENTS.md's table, the planner's light plan and the report's line.
"""

from __future__ import annotations

import io
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import merge_only as mo  # noqa: E402
import plan_lanes as pl  # noqa: E402
import test_plan_lanes as tpl  # noqa: E402

GIT_ENV = {"GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@example.com", "GIT_COMMITTER_NAME": "t",
           "GIT_COMMITTER_EMAIL": "t@example.com", "GIT_CONFIG_NOSYSTEM": "1", "GIT_CONFIG_GLOBAL": os.devnull}


def sh(root: Path, *args: str, check: bool = True) -> str:
    r = subprocess.run(args, cwd=str(root), capture_output=True, text=True, env={**os.environ, **GIT_ENV})
    if check and r.returncode != 0:
        raise AssertionError(f"{' '.join(args)}: {r.stdout}{r.stderr}")
    return r.stdout


AGENTS = """# Rules

## Generated files

| File | Generator |
| --- | --- |
| `engine/Gen.gen.inc`, `editor/nodes/` | `tools/gen.py` |

## Build
"""


class Repo:
    """A scratch repository: main with a source, regenerated files and AGENTS.md's table, and a pull request
    branch feat."""

    def __init__(self, tmp: Path):
        self.root = tmp / "repo"
        self.root.mkdir()
        self.git("init", "-q", "-b", "main")
        self.write("engine/Foo.cpp", "a\nb\nc\n")
        self.write("docs/mcp/TOOLS.md", "tools 1\n")
        self.write("tools/mcp/budget.json", "{}\n")
        self.write("AGENTS.md", AGENTS)
        self.commit("base")
        self.git("checkout", "-q", "-b", "feat")

    def git(self, *args: str, check: bool = True) -> str:
        return sh(self.root, "git", *args, check=check)

    def write(self, rel: str, text: str) -> None:
        p = self.root / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text)

    def commit(self, message: str, *files: tuple[str, str], allow_empty: bool = False) -> str:
        for rel, text in files:
            self.write(rel, text)
        self.git("add", "-A")
        self.git("commit", "-q", "-m", message, *(["--allow-empty"] if allow_empty else []))
        return self.head()

    def head(self, ref: str = "HEAD") -> str:
        return self.git("rev-parse", ref).strip()

    def on_main(self, *files: tuple[str, str]) -> str:
        self.git("checkout", "-q", "main")
        sha = self.commit("main moves on", *files)
        self.git("checkout", "-q", "feat")
        return sha

    def merge_main(self, resolve: dict[str, str] | None = None) -> str:
        """Merge main into feat; resolve: what to write over paths (conflicted or not) before committing."""
        r = subprocess.run(["git", "merge", "-q", "--no-ff", "--no-commit", "main"], cwd=str(self.root),
                           capture_output=True, text=True, env={**os.environ, **GIT_ENV})
        for rel, text in (resolve or {}).items():
            self.write(rel, text)
        if r.returncode != 0 and not resolve:
            raise AssertionError(f"merge conflicted: {r.stdout}{r.stderr}")
        self.git("add", "-A")
        self.git("commit", "-q", "--no-edit")
        return self.head()


def green(*shas: str, run: int = 101):
    return lambda sha: run if sha in shas else None


class Detector(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="merge-only-"))
        self.repo = Repo(self.tmp)
        self.addCleanup(shutil.rmtree, self.tmp, True)

    def detect(self, head: str, lookup) -> dict:
        return mo.detect(self.repo.root, head, "main", lookup)

    def pr_head(self, *files: tuple[str, str]) -> str:
        return self.repo.commit("the pull request", ("engine/Foo.cpp", "A\nb\nc\n"), *files)

    def test_a_clean_merge_of_main_is_light(self):
        g = self.pr_head()
        self.repo.on_main(("engine/Bar.cpp", "bar\n"), ("docs/mcp/TOOLS.md", "tools 2\n"))
        m = self.repo.merge_main()
        got = self.detect(m, green(g, run=4242))
        self.assertTrue(got["light"], got["why"])
        self.assertEqual((got["previous"], got["run"]), (g, 4242))
        self.assertIn(f"merge-only update of {g[:7]} (green Check in run 4242)", got["why"])

    def test_a_merge_with_a_hand_edited_source_is_full(self):
        g = self.pr_head()
        self.repo.on_main(("engine/Bar.cpp", "bar\n"))
        m = self.repo.merge_main(resolve={"engine/Bar.cpp": "bar, edited in the merge\n"})
        got = self.detect(m, green(g))
        self.assertFalse(got["light"])
        self.assertIn("differs from git's merge of its parents in engine/Bar.cpp", got["why"])

    def test_a_conflicted_regenerated_file_resolved_is_light(self):
        g = self.pr_head(("docs/mcp/TOOLS.md", "tools of the pull request\n"), ("tools/mcp/budget.json", '{"a": 1}\n'))
        self.repo.on_main(("docs/mcp/TOOLS.md", "tools of main\n"), ("tools/mcp/budget.json", '{"b": 2}\n'))
        m = self.repo.merge_main(resolve={"docs/mcp/TOOLS.md": "regenerated\n", "tools/mcp/budget.json": '{"a": 1, "b": 2}\n'})
        got = self.detect(m, green(g))
        self.assertTrue(got["light"], got["why"])

    def test_a_conflicted_output_of_agents_md_generated_files_resolved_is_light(self):
        g = self.pr_head(("engine/Gen.gen.inc", "pr\n"), ("editor/nodes/a.json", "pr\n"))
        self.repo.on_main(("engine/Gen.gen.inc", "main\n"), ("editor/nodes/a.json", "main\n"))
        m = self.repo.merge_main(resolve={"engine/Gen.gen.inc": "both\n", "editor/nodes/a.json": "both\n"})
        got = self.detect(m, green(g))
        self.assertTrue(got["light"], got["why"])

    def test_a_generated_files_row_counts_once_main_has_it(self):
        # the pull request's own row does not make its source regenerated
        g = self.pr_head(("engine/New.h", "pr\n"), ("AGENTS.md", AGENTS.replace("`editor/nodes/`", "`editor/nodes/`, `engine/New.h`")))
        self.repo.on_main(("engine/New.h", "main\n"))
        m = self.repo.merge_main(resolve={"engine/New.h": "both\n"})
        got = self.detect(m, green(g))
        self.assertFalse(got["light"])
        self.assertIn("resolved a conflict in engine/New.h", got["why"])

    def test_a_conflicted_source_resolved_is_full(self):
        g = self.pr_head()
        self.repo.on_main(("engine/Foo.cpp", "Z\nb\nc\n"))
        m = self.repo.merge_main(resolve={"engine/Foo.cpp": "AZ\nb\nc\n"})
        got = self.detect(m, green(g))
        self.assertFalse(got["light"])
        self.assertIn("resolved a conflict in engine/Foo.cpp", got["why"])

    def test_a_source_commit_after_the_merge_is_full(self):
        g = self.pr_head()
        self.repo.on_main(("engine/Bar.cpp", "bar\n"))
        self.repo.merge_main()
        head = self.repo.commit("fix", ("engine/Foo.cpp", "A\nB\nc\n"))
        got = self.detect(head, green(g))
        self.assertFalse(got["light"])
        self.assertIn("changes engine/Foo.cpp, which is not a regenerated file", got["why"])

    def test_a_regenerated_commit_after_the_merge_is_light(self):
        g = self.pr_head()
        self.repo.on_main(("engine/Bar.cpp", "bar\n"))
        self.repo.merge_main()
        head = self.repo.commit("regenerate", ("tools/mcp/budget.json", '{"c": 3}\n'), ("docs/mcp/TOOLS.md", "tools 3\n"))
        got = self.detect(head, green(g))
        self.assertTrue(got["light"], got["why"])

    def test_an_empty_commit_asks_for_the_full_run(self):
        g = self.pr_head()
        self.repo.on_main(("engine/Bar.cpp", "bar\n"))
        self.repo.merge_main()
        head = self.repo.commit("ci: full run", allow_empty=True)
        got = self.detect(head, green(g))
        self.assertFalse(got["light"])
        self.assertIn("an empty commit asks for the full run", got["why"])

    def test_no_merge_since_the_green_head_is_full(self):
        g = self.pr_head()
        head = self.repo.commit("regenerate", ("docs/mcp/TOOLS.md", "tools 3\n"))
        got = self.detect(head, green(g))
        self.assertFalse(got["light"])
        self.assertIn(f"no merge of main since {g[:7]}", got["why"])

    def test_a_merge_of_another_branch_is_full(self):
        g = self.pr_head()
        self.repo.git("checkout", "-q", "-b", "other", "main")
        other = self.repo.commit("other", ("engine/Other.cpp", "x\n"))
        self.repo.git("checkout", "-q", "feat")
        self.repo.git("merge", "-q", "--no-ff", "--no-edit", "other")
        got = self.detect(self.repo.head(), green(g))
        self.assertFalse(got["light"])
        self.assertIn(f"merges {other[:7]}, which is not on main", got["why"])

    def test_no_previous_green_head_is_full(self):
        self.pr_head()
        self.repo.on_main(("engine/Bar.cpp", "bar\n"))
        m = self.repo.merge_main()
        got = self.detect(m, green())
        self.assertFalse(got["light"])
        self.assertIn("passed Check in a pull_request run: the full plan", got["why"])

        def fails(sha):
            raise RuntimeError("gh api repos/x/actions/runs: HTTP 502")
        got = self.detect(m, fails)
        self.assertFalse(got["light"])
        self.assertIn("the GitHub API failed (gh api repos/x/actions/runs: HTTP 502)", got["why"])

    def test_an_unknown_head_is_full(self):
        got = self.detect("0" * 40, green())
        self.assertFalse(got["light"])
        self.assertIn("could not tell", got["why"])

    def test_the_nearest_green_head_counts(self):
        # a head that passed a light run is green too: each step since a full run is a clean merge
        g = self.pr_head()
        self.repo.on_main(("engine/Bar.cpp", "bar\n"))
        m1 = self.repo.merge_main()
        self.repo.on_main(("engine/Baz.cpp", "baz\n"))
        m2 = self.repo.merge_main()
        seen = []

        def lookup(sha):
            seen.append(sha)
            return 7 if sha in (g, m1) else None
        got = self.detect(m2, lookup)
        self.assertTrue(got["light"], got["why"])
        self.assertEqual((got["previous"], seen), (m1, [m1]))


class GithubLookup(unittest.TestCase):
    """github_lookup through a stand-in `gh` on PATH that answers from canned JSON."""

    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="merge-only-gh-"))
        self.addCleanup(shutil.rmtree, self.tmp, True)
        (self.tmp / "gh").write_text(
            "#!/usr/bin/env python3\nimport json, sys\n"
            f"answers = json.load(open({str(self.tmp / 'answers.json')!r}))\n"
            "path = sys.argv[-1]\nkey = next((k for k in answers if path.startswith(k)), None)\n"
            "if key is None:\n    sys.stderr.write('HTTP 404: ' + path)\n    sys.exit(1)\n"
            "print(json.dumps(answers[key]))\n")
        (self.tmp / "gh").chmod(0o755)
        path = os.environ.get("PATH", "")
        os.environ["PATH"] = f"{self.tmp}{os.pathsep}{path}"
        self.addCleanup(os.environ.__setitem__, "PATH", path)

    def answer(self, answers: dict) -> None:
        (self.tmp / "answers.json").write_text(json.dumps(answers))

    def test_a_pull_request_run_whose_check_passed(self):
        runs = "repos/o/r/actions/runs?head_sha=abc&event=pull_request"
        self.answer({runs: {"workflow_runs": [{"id": 3, "path": ".github/workflows/ci.yml"},
                                              {"id": 9, "path": ".github/workflows/other.yml"},
                                              {"id": 5, "path": ".github/workflows/ci.yml"}]},
                     "repos/o/r/actions/runs/5/jobs": {"jobs": [{"name": "Check", "conclusion": "failure"}]},
                     "repos/o/r/actions/runs/3/jobs": {"jobs": [{"name": "lint", "conclusion": "success"},
                                                                {"name": "Check", "conclusion": "success"}]}})
        self.assertEqual(mo.github_lookup("o/r")("abc"), 3)

    def test_no_green_check(self):
        self.answer({"repos/o/r/actions/runs?head_sha=abc": {"workflow_runs": [{"id": 5, "path": ".github/workflows/ci.yml"}]},
                     "repos/o/r/actions/runs/5/jobs": {"jobs": [{"name": "Check", "conclusion": "cancelled"}]}})
        self.assertIsNone(mo.github_lookup("o/r")("abc"))

    def test_an_api_error_raises(self):
        self.answer({})
        with self.assertRaisesRegex(RuntimeError, "HTTP 404"):
            mo.github_lookup("o/r")("abc")


class Regenerated(unittest.TestCase):
    """REGENERATED and the outputs of this repository's AGENTS.md."""

    def setUp(self):
        self.patterns = mo.REGENERATED + mo.generated_outputs((HERE.parent.parent / "AGENTS.md").read_text())

    def test_the_generated_files_table(self):
        outputs = mo.generated_outputs((HERE.parent.parent / "AGENTS.md").read_text())
        self.assertGreater(len(outputs), 20)
        for path in ("docs/mcp/TOOLS.md", "engine/core/htmlui/effects/BuiltinEffectManifests.gen.cpp",
                     "engine/core/serialization/RuntimeFields.gen.inc", "editor/resources/templates/x/project.yaml",
                     "editor/procmat/nodes/blend.json", "docs/mcp/guide/img/effects/a.png",
                     "engine/shaderlib/effects/LICENSE.shaders-com.txt", "editor/tests/procmat/ExpanderReference.txt"):
            self.assertTrue(mo.regenerated(path, outputs), path)
        self.assertEqual(mo.generated_outputs("# no table\n"), ())

    def test_sources_and_the_eval_cases_are_not(self):
        for path in ("tools/mcp/eval/cases.py", "engine/core/Foo.cpp", "CMakeLists.txt", "tools/ci/plan_lanes.py",
                     "editor/tests/procmat/SpirvTest.cpp", "docs/mcp/guide/img/x.png", "tools/mcp/tests/test_a.py",
                     "README.md", "AGENTS.md", "engine/workspaces/xcode/ios/Info.plist", "tools/mcp/tool_budget.py"):
            self.assertFalse(mo.regenerated(path, self.patterns), path)
        for path in ("docs/testing.md", "docs/mcp/guide/scenes.md", "tools/mcp/budget.json",
                     "engine/workspaces/xcode/JasperEngine.xcodeproj/project.pbxproj"):
            self.assertTrue(mo.regenerated(path), path)


class Planner(unittest.TestCase):
    """plan_lanes.py on a scratch repository (test_plan_lanes.Runs' setup): GitHub's merge commit of main and the
    pull request's merge of main."""

    setUp = tpl.Runs.setUp
    tearDown = tpl.Runs.tearDown
    commit = tpl.Runs.commit
    run_main = tpl.Runs.run_main

    def pull_request(self) -> tuple[str, str, str]:
        """(GitHub's merge commit, main, the pull request's head): feat changes a source and passed Check, then
        merges main."""
        root = self.root
        sh(root, "git", "checkout", "-q", "-b", "feat")
        self.green = self.commit("engine/core/Foo.cpp", "int foo = 1;\n")
        sh(root, "git", "checkout", "-q", "main")
        main = self.commit("docs/mcp/TOOLS.md", "tools\n")
        sh(root, "git", "checkout", "-q", "feat")
        sh(root, "git", "merge", "-q", "--no-ff", "--no-edit", "main")
        pr_head = sh(root, "git", "rev-parse", "HEAD").strip()
        sh(root, "git", "checkout", "-q", "--detach", main)
        sh(root, "git", "merge", "-q", "--no-ff", "--no-edit", pr_head)
        return sh(root, "git", "rev-parse", "HEAD").strip(), main, pr_head

    def plan(self, *extra: str) -> tuple[dict, str, str]:
        head, main, pr_head = self.pull_request()
        real = pl.merge_only.github_lookup
        pl.merge_only.github_lookup = lambda repo: green(self.green, run=777)
        try:
            gh = self.tmp / "gh.txt"
            code, doc, out = self.run_main("--event", "pull_request", "--base", main, "--head", head, "--pr-head", pr_head,
                                           "--repo", "o/r", "--out-dir", str(self.tmp / "out"), "--github-output", str(gh),
                                           *extra)
        finally:
            pl.merge_only.github_lookup = real
        self.assertEqual(code, 0, out)
        return doc, out, gh.read_text()

    def test_a_merge_only_update_runs_lint_alone(self):
        doc, out, gh = self.plan()
        self.assertTrue(doc["merge_only"]["light"], doc["merge_only"])
        self.assertEqual(doc["merge_only"]["previous"], self.green)
        self.assertEqual(doc["files"], ["engine/core/Foo.cpp"])
        self.assertEqual([n for n, e in doc["lanes"].items() if e["run"]], ["changes", "lint"])
        why = doc["lanes"]["linux"]["why"]
        self.assertIn(f"merge-only update of {self.green[:7]} (green Check in run 777)", why)
        # (no unit or HTML UI part is planned, so none runs with 0 tests)
        self.assertEqual((doc["unit_jobs"], doc["htmlui_jobs"], doc["asan_jobs"], doc["mcp"]["shards"], doc["blocking"]),
                         ([], [], [], [], []))
        self.assertIn("run_linux=false", gh.splitlines())
        self.assertIn("unit_jobs=[]", gh.splitlines())
        self.assertIn(f"note: merge-only: {why}", out)

        # ci.yml's Check job needs, as the light run leaves them
        jobs = ("changes", "lint", "linux", "unit", "htmlui", "mcp", "web", "android", "windows", "windows-compile",
                "macos", "ios", "linux-clang", "website")
        needs = self.tmp / "needs.json"
        needs.write_text(json.dumps({j: {"result": "success" if j in ("changes", "lint") else "skipped", "outputs": {}}
                                     for j in jobs}))
        gate = pl.load_module(HERE / "check_gate.py", "test_merge_only_check_gate")
        text = io.StringIO()
        code = gate.gate(needs, self.tmp / "out" / "lanes.json", None, list(tpl.ADVISORY), out=text)
        self.assertEqual(code, 0, text.getvalue())
        self.assertIn("ok (not planned: merge-only update of", text.getvalue())

        lanes = pl.report.load_lanes(self.tmp / "out" / "lanes.json")
        text = pl.report.render({}, lanes, "", "a" * 40, [])
        self.assertIn("**Light run** (only `changes`, `lint` and `Check`): merge\\-only update of", text)
        self.assertIn("- linux: skipped (merge\\-only update of", text)

    def test_the_variable_off_runs_the_full_plan(self):
        doc, out, gh = self.plan("--merge-only", "off")
        self.assertFalse(doc["merge_only"]["light"])
        self.assertTrue(doc["lanes"]["linux"]["run"], doc["lanes"]["linux"])
        self.assertIn("note: merge-only: PR_MERGE_ONLY is off: the full plan", out)


if __name__ == "__main__":
    unittest.main()
