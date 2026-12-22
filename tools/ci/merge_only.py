"""tools/ci/merge_only.py: whether a pull request's new head only merges main into a head whose Check
already passed, so its pull_request run can be light (tools/ci/plan_lanes.py --pr-head): the merge queue
runs the full plan before the change lands anyway.

The new head is a merge-only update when all of these hold:

1. The nearest commit on its first-parent chain (head excluded, at most MAX_WALK commits, none of main's)
   whose ci.yml `Check` job passed in a pull_request run (the GitHub API) is the previous head.
2. Every commit since it that main does not have is a merge whose second parent is on main, or a non-merge
   commit that changes at least one path and only regenerated paths (an empty commit asks for the full run);
   at least one is such a merge.
3. Each such merge's tree is the tree `git merge-tree --write-tree` makes of its two parents but on
   regenerated paths, and every path that merge conflicts on is regenerated: no hand-resolved or edited
   source.

Regenerated: the outputs AGENTS.md's "Generated files" table names, as main has it (a row a pull request adds
counts once it lands), and REGENERATED.

Anything else (no such head, an API or git error, a shallow clone that cannot be deepened) is the full plan,
and the reason says why.
"""

from __future__ import annotations

import fnmatch
import json
import re
import subprocess
from pathlib import Path
from typing import Callable

MAX_WALK = 20           # first-parent commits searched for the previous green head (one or two API calls each)
WORKFLOW = ".github/workflows/ci.yml"
CHECK_JOB = "Check"

AGENTS = "AGENTS.md"
# what a merge may take from its own regeneration rather than from git besides the "Generated files" outputs:
# MCP's byte budget (tools/mcp/tool_budget.py), the Xcode project the tools/xcode_sync_*.py scripts write (lint
# runs their --check), and the docs' Markdown, which no test selection reads. Not tools/mcp/eval/cases.py, nor
# any source, CMake, script or test file.
REGENERATED = ("docs/*.md", "tools/mcp/budget.json", "engine/workspaces/xcode/JasperEngine.xcodeproj/project.pbxproj")

# sha -> the id of a pull_request run of ci.yml whose Check passed on that sha, else None; raises on an API error
Lookup = Callable[[str], "int | None"]


def generated_outputs(agents: str) -> tuple[str, ...]:
    """The patterns of the outputs in the first column of AGENTS.md's "Generated files" table (a directory:
    everything under it)."""
    table = agents.split("\n## Generated files", 1)[1].split("\n## ", 1)[0] if "\n## Generated files" in agents else ""
    cells = [line.split(" | ")[0] for line in table.splitlines() if line.startswith("| `")]
    return tuple(p + "*" if p.endswith("/") else p
                 for cell in cells for p in re.findall(r"`([^`\s]+)`", cell))


def regenerated(path: str, patterns=REGENERATED) -> bool:
    return any(fnmatch.fnmatchcase(path, p) for p in patterns)


def git(root: Path, *args: str) -> subprocess.CompletedProcess:
    return subprocess.run(["git", *args], cwd=str(root), capture_output=True, text=True, errors="replace")


def _out(root: Path, *args: str) -> str:
    r = git(root, *args)
    if r.returncode != 0:
        raise RuntimeError(f"git {' '.join(args[:2])}: {r.stderr.strip()[-200:] or f'exit {r.returncode}'}")
    return r.stdout


def _paths(text: str) -> list[str]:
    return [p for p in text.split("\0") if p]


def github_lookup(repo: str) -> Lookup:
    """Lookup through `gh api` (GH_TOKEN: the workflow's token, which reads Actions)."""
    def api(path: str) -> dict:
        r = subprocess.run(["gh", "api", "-X", "GET", path], capture_output=True, text=True, errors="replace")
        if r.returncode != 0:
            raise RuntimeError(f"gh api {path.split('?')[0]}: {r.stderr.strip()[-200:] or f'exit {r.returncode}'}")
        return json.loads(r.stdout)

    def lookup(sha: str) -> int | None:
        runs = api(f"repos/{repo}/actions/runs?head_sha={sha}&event=pull_request&status=completed&per_page=30")
        for run in sorted(runs.get("workflow_runs") or [], key=lambda x: -int(x.get("id") or 0)):
            if run.get("path") != WORKFLOW:
                continue
            jobs = api(f"repos/{repo}/actions/runs/{run['id']}/jobs?per_page=100")
            if any(j.get("name") == CHECK_JOB and j.get("conclusion") == "success" for j in jobs.get("jobs") or []):
                return int(run["id"])
        return None
    return lookup


def green_head(root: Path, head: str, main: str, lookup: Lookup, limit: int = MAX_WALK) -> tuple[str, int] | None:
    """The nearest commit before head on its first-parent chain, and not on main, whose Check passed in a
    pull_request run, with that run's id."""
    chain = _out(root, "rev-list", "--first-parent", f"--max-count={limit + 1}", head, f"^{main}").split()
    for sha in chain[1:]:
        run = lookup(sha)
        if run is not None:
            return sha, run
    return None


def merge_check(root: Path, sha: str, first: str, second: str, patterns) -> str:
    """Why the merge sha is not git's own merge of its parents but on regenerated paths ("": it is)."""
    r = git(root, "merge-tree", "--write-tree", "--name-only", "--no-messages", "-z", first, second)
    if r.returncode not in (0, 1):
        raise RuntimeError(f"git merge-tree of {sha[:7]}: {r.stderr.strip()[-200:] or f'exit {r.returncode}'}")
    tree, *conflicted = r.stdout.split("\0")
    hand = [p for p in conflicted if p and not regenerated(p, patterns)]
    if hand:
        return f"{sha[:7]} resolved a conflict in {hand[0]}, which is not a regenerated file"
    edited = [p for p in _paths(_out(root, "diff-tree", "-r", "--no-renames", "--name-only", "-z", tree, sha))
              if not regenerated(p, patterns)]
    if edited:
        return f"{sha[:7]} differs from git's merge of its parents in {edited[0]}, which is not a regenerated file"
    return ""


def classify(root: Path, previous: str, head: str, main: str) -> str:
    """Why the commits from previous to head are not merges of main plus regenerated files ("": they are)."""
    agents = git(root, "show", f"{main}:{AGENTS}")
    patterns = REGENERATED + generated_outputs(agents.stdout if agents.returncode == 0 else "")
    merges = 0
    for line in _out(root, "rev-list", "--parents", head, f"^{previous}", f"^{main}").splitlines():
        sha, *parents = line.split()
        if len(parents) == 2:
            if git(root, "merge-base", "--is-ancestor", parents[1], main).returncode != 0:
                return f"{sha[:7]} merges {parents[1][:7]}, which is not on main"
            why = merge_check(root, sha, *parents, patterns)
            if why:
                return why
            merges += 1
        elif len(parents) == 1:
            paths = _paths(_out(root, "diff-tree", "-r", "--no-renames", "--name-only", "-z", parents[0], sha))
            if not paths:
                return f"{sha[:7]} changes nothing (an empty commit asks for the full run)"
            other = [p for p in paths if not regenerated(p, patterns)]
            if other:
                return f"{sha[:7]} changes {other[0]}, which is not a regenerated file"
        else:
            return f"{sha[:7]} has {len(parents)} parents"
    return "" if merges else f"no merge of main since {previous[:7]}"


def detect(root: Path, head: str, main: str, lookup: Lookup) -> dict:
    """{"light": bool, "why": str, "previous": sha or None, "run": id or None}: a light run only when every
    condition holds; any error is the full plan."""
    out = {"light": False, "why": "", "previous": None, "run": None}
    try:
        if _out(root, "rev-parse", "--is-shallow-repository").strip() == "true":
            _out(root, "fetch", "-q", "--unshallow", "origin")
        head, main = _out(root, "rev-parse", f"{head}^{{commit}}").strip(), _out(root, "rev-parse", f"{main}^{{commit}}").strip()
        try:
            found = green_head(root, head, main, lookup)
        except (RuntimeError, OSError, ValueError, KeyError, TypeError) as e:
            out["why"] = f"the GitHub API failed ({e}): the full plan"
            return out
        if found is None:
            out["why"] = (f"no earlier head of this pull request (within {MAX_WALK} commits) passed Check in a "
                          "pull_request run: the full plan")
            return out
        out["previous"], out["run"] = found
        why = classify(root, found[0], head, main)
    except (RuntimeError, OSError, ValueError) as e:
        out["why"] = f"could not tell ({e}): the full plan"
        return out
    if why:
        out["why"] = f"not a merge-only update of {found[0][:7]}: {why}: the full plan"
        return out
    out["light"] = True
    out["why"] = (f"merge-only update of {found[0][:7]} (green Check in run {found[1]}), no hand-resolved code: "
                  "the merge queue runs the full plan")
    return out
