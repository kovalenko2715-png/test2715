# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT

"""S84 AC14, AC15 (R23-R27, R36): the Title Art library's content and its quality gate.

test_content: 195 looks with §6.6's per-family counts, 33 color schemes, 79 templates (S84's 73 and the
six of family sfx, VFX R17), at least two 3D looks per family, ids ending in -3d exactly for 3D looks.

test_gate: every available item on its sample texts (looks: HERO, 大当り, 1234; schemes on the
preview look; templates in en and ja) renders at 0.25 x the canvas, is not flat, and passes every
default check_title check (its check_allow excepted), `deterministic` (two renders, identical bytes)
among them, and the style lint (its lint_allow excepted). Allowlists carry reasons and at most 10 %
of a kind carries any.
Unavailable items are counted by reason, never skipped silently. The items in GATE_PARTS consecutive
parts, test_gate_<k>_of_<n> (TESTS_INDEPENDENT): the whole gate in one test took 52 to 103 min in CI,
longer than any MCP shard should, and one test is a piece no shard plan splits."""

import asyncio
import fnmatch
import os
from bisect import bisect_left

from harness import CallResult, Editor, TestFailure
from job_result import job_reply

CI = True
EDITOR = {"create": True, "name": "Title Library Gate"}
TIMEOUT = 3600
TESTS_INDEPENDENT = ("each part of the gate renders its own items in a project of its own", ["test_gate_*"])
GATE_PARTS = 8

FAMILY_LOOKS = {"casino": 44, "metal": 31, "neon": 10, "elements": 10, "gems": 10, "wa": 10, "scifi": 10, "fantasy": 10,
                "horror": 10, "cartoon": 10, "retro": 10, "anime": 10, "sports": 10, "minimal": 10}
FAMILY_TEMPLATES = {"casino": 33, "metal": 4}
FAMILY_3D = {"minimal": 1}      # §6.8's catalogue gives Minimal one 3D look (spec Deviation 22)

S: dict = {}


async def setup(ed: Editor) -> dict:
    if S.get("ed") is ed:
        return S
    S.clear()
    S["ed"] = ed
    await ed.call("tool_groups", enable=["title_art"])
    await ed.call("set_project_settings", values={"title_art.auto_bake": False})
    return S


async def rows(ed: Editor, kind: str) -> list:
    out, offset = [], 0
    while True:
        page = await ed.call("list_title_library", kind=kind, limit=48, offset=offset)
        out += page["rows"]
        if "next_offset" not in page:
            return out
        offset = page["next_offset"]


async def test_content(ed: Editor):
    await setup(ed)
    looks = [r for r in await rows(ed, "looks") if "/" in r["id"] and not r["id"].startswith(("project/", "user/"))]
    schemes = [r for r in await rows(ed, "color_schemes") if not r["id"].startswith(("project/", "user/"))]
    templates = [r for r in await rows(ed, "templates") if not r["id"].startswith(("project/", "user/"))]
    ed.check_eq(len(looks), 195, "195 looks")
    ed.check_eq(len(schemes), 33, "33 color schemes")
    ed.check_eq(len(templates), 79, "79 templates")
    ed.check_eq(sum(1 for r in templates if r["family"] == "sfx"), 6, "sfx: the six comic sound-effect templates")
    for family, n in FAMILY_LOOKS.items():
        fam = [r for r in looks if r["family"] == family]
        ed.check_eq(len(fam), n, f"{family}: looks")
        ed.check(sum(1 for r in fam if r.get("dim") == "3d") >= FAMILY_3D.get(family, 2), f"{family}: 3D looks")
        ed.check(sum(1 for r in templates if r["family"] == family) >= FAMILY_TEMPLATES.get(family, 3), f"{family}: templates")
    for r in looks:
        ed.check_eq(r["id"].endswith("-3d"), r.get("dim") == "3d", f"{r['id']}: -3d <-> dimension 3d")


def part_of(items: list, part: int, parts: int) -> list:
    """The part-th of `parts` consecutive runs of the items (a family's items stay together, so a part
    builds few Title Art programs another part builds too)."""
    only = [g for g in os.environ.get("JASPER_TITLE_LIBRARY_ONLY", "").split(",") if g]
    if only:
        items = [item for item in items if any(fnmatch.fnmatchcase(item[1], g) for g in only)]
    # Template samples cost about twice as much as the single-look samples.
    # Adjacent parts share the same boundary, including across a template.
    offsets = [0]
    for kind, *_ in items:
        offsets.append(offsets[-1] + (2 if kind == "templates" else 1))
    start = bisect_left(offsets, part * offsets[-1] // parts)
    end = bisect_left(offsets, (part + 1) * offsets[-1] // parts)
    return items[start:end]


async def title_job(ed: Editor, path: str, operation: str, job_id: str, timeout: float) -> CallResult:
    # A stalled render can keep answering get_job while each editor frame takes seconds.
    # Bound the whole wait, including the frame barrier, and keep the original job's images.
    try:
        return await asyncio.wait_for(job_reply(ed, job_id), timeout)
    except asyncio.TimeoutError:
        ed.fail(f"{path}: {operation} job {job_id} still running after {timeout:g}s")
    except TestFailure as exc:
        raise TestFailure(f"{path}: {operation}: {exc}") from exc


async def checked(ed: Editor, path: str, **args) -> dict:
    """check_title's report, following its job when the call hands one back: a check that meets
    Title Art programs still being built runs again as they are built (S80 Deviation 61), past the
    call's wait on a loaded host."""
    report = await ed.call("check_title", path=path, **args)
    if report.get("status") == "running":
        report = (await title_job(ed, path, "check_title", report["job_id"], 1800)).structured
        ed.check_eq(report["status"], "succeeded", f"{path}: check_title: {report.get('message')}")
        return report["result"]
    return report


async def render_once(ed: Editor, path: str) -> None:
    args = {"path": path, "max_width": 480, "backgrounds": ["transparent"], "options": {"keep": False}}
    r = await ed.call_raw("render_title", args)
    if not r.is_error and (r.structured or {}).get("status") == "running":
        r = await title_job(ed, path, "render_title", r.structured["job_id"], 600)
    ed.check(not r.is_error and r.images, f"{path}: renders: {r.text[:300]}")
    metrics = r.structured.get("result", r.structured)
    ed.check(metrics.get("flat") is False, f"{path}: the render is not flat")


async def gate(ed: Editor, part: int, parts: int):
    await setup(ed)
    counts = {"looks": [0, 0], "color_schemes": [0, 0], "templates": [0, 0]}   # checked, unavailable
    reasons: dict = {}
    dropped: dict = {}
    failures: list = []
    work = []
    for kind in [k for k in os.environ.get("JASPER_TITLE_LIBRARY_KINDS", "looks,color_schemes,templates").split(",") if k]:
        for r in await rows(ed, kind):
            if r["id"].startswith(("project/", "user/")):
                continue
            if not r["available"]:
                counts[kind][1] += 1
                reasons[r.get("reason", "?")] = reasons.get(r.get("reason", "?"), 0) + 1
                continue
            samples = [("text", None)] if kind == "templates" else [("HERO", None), ("大当り", None), ("1234", None)]
            if kind == "templates":
                samples = [(None, "en"), (None, "ja")]
            for text, language in samples:
                work.append((kind, r["id"], text, language))
    items = part_of(work, part, parts)
    # Fetch each item's metadata once, before the render jobs.
    keys = list(dict.fromkeys((kind, ref) for kind, ref, _, _ in items))
    details = {}
    if keys:
        batch = await ed.batch([("list_title_library", {"kind": kind, "id": ref}) for kind, ref in keys])
        ed.check_eq(batch["failed"], 0, f"library details: {batch['results'][-1]['text']}")
        details = {key: result["structured"] for key, result in zip(keys, batch["results"])}
    n = 0
    for kind, ref, text, language in items:
        detail = details[kind, ref]
        if text == "大当り" and kind == "looks" and not detail.get("font"):
            continue     # an effects-only look has no font of its own to judge kanji in
        n += 1
        path = f"assets/gate/{part}-{n}.titleart"
        create = {"template": ref, "language": language} if kind == "templates" else {"look": ref, "text": text}
        if kind == "color_schemes":
            await ed.call("edit_title", path=path, create={"look": "casino/outline-gold", "text": text}, bake="never",
                          ops=[{"op": "apply_color_scheme", "color_scheme": ref}])
        else:
            await ed.call("edit_title", path=path, create=create, bake="never")
        # the owner's rule: every item passes every check; no item carries an exception
        ed.check(not detail.get("check_allow") and not detail.get("lint_allow"), f"{ref}: no exception lists: {detail.get('check_allow')} {detail.get('lint_allow')}")
        # render first, then check: the checks' renders then meet the node cache the render filled
        # (two generators once shared an entry: test_fallback_parity_after_a_render)
        await render_once(ed, path)
        # legibility is judged on the background the item is made for (no `background`: any)
        backgrounds = {"dark": ["black", "checker"], "light": ["white", "checker"]}.get(detail.get("background"), ["black", "white", "checker"])
        report = await checked(ed, path, backgrounds=backgrounds, render_scale=0.25)
        # identical bytes from two renders is check_title's `deterministic`, which runs by default
        determinism = [c["status"] for c in report["checks"] if c["id"] == "deterministic"]
        if determinism != ["PASS"]:
            failures.append(f"{ref} ({text or language}): deterministic {determinism or 'did not run'}")
        for check in report["checks"]:
            cid = check["id"]
            if cid.endswith(".bands_dropped"):
                dropped[kind] = dropped.get(kind, 0) + 1
            if check["status"] not in ("FAIL",):
                continue
            failures.append(f"{ref} ({text or language}): {cid} {check['status']}: {check.get('message', '')} measured {check.get('measured')}")
        counts[kind][0] += 1
    ed.check(n > 0 or os.environ.get("JASPER_TITLE_LIBRARY_ONLY"), f"part {part + 1} of {parts} checked no item")
    print(f"[gate] part {part + 1} of {parts}: checked/unavailable per kind: {counts}; unavailable by reason: {reasons}; "
          f"tier band drops reported: {dropped}")
    # every failure at once, so one run is the whole gate's answer
    for line in failures:
        print(f"[gate] FAIL {line}")
    ed.check(not failures, f"{len(failures)} check failures over {sum(c[0] for c in counts.values())} renders (listed above)")


def _make_gate_test(part: int, parts: int) -> None:
    async def gate_part(ed: Editor):
        await gate(ed, part, parts)

    gate_part.__name__ = gate_part.__qualname__ = f"test_gate_{part + 1}_of_{parts}"
    gate_part.__doc__ = f"the gate over part {part + 1} of {parts} of the library's items"
    globals()[gate_part.__name__] = gate_part


for _part in range(GATE_PARTS):
    _make_gate_test(_part, GATE_PARTS)


RED = __import__("pathlib").Path(__file__).resolve().parent / "fixtures" / "title-library-red"


async def failing(ed: Editor, path: str) -> dict:
    report = await checked(ed, path, backgrounds=["black", "white", "checker"], render_scale=0.25)
    return {c["id"]: c for c in report["checks"] if c["status"] in ("FAIL", "WARN")}


async def test_red_controls(ed: Editor):
    """AC15's red controls (§6.14.4): every bad fixture fails exactly its check against its twin,
    and the twin (or the bad one with the check's fix applied) passes it."""
    import json
    await setup(ed)
    index = json.loads((RED / "index.json").read_text())
    for name, entry in index.items():
        check = entry["check"]
        bad_path = f"assets/red/{entry['bad']}"
        (ed.project / "assets" / "red").mkdir(parents=True, exist_ok=True)
        (ed.project / bad_path).write_text((RED / entry["bad"]).read_text())
        bad = await failing(ed, bad_path)
        ed.check(check in bad, f"{name}: the bad fixture fails {check}: {sorted(bad)}")
        if entry.get("good"):
            good_path = f"assets/red/{entry['good']}"
            (ed.project / good_path).write_text((RED / entry["good"]).read_text())
        else:
            fix = (bad.get(check) or {}).get("fix") or {}
            ed.check(fix.get("ops"), f"{name}: {check} offers a fix")
            good_path = f"assets/red/{name}-fixed.titleart"
            (ed.project / good_path).write_text((RED / entry["bad"]).read_text())
            await ed.call("edit_title", path=good_path, ops=fix.get("ops", []))
        good = await failing(ed, good_path)
        ed.check(check not in good, f"{name}: the twin passes {check}: {good.get(check)}")
        # a fixture may name what its fault also is (a rim of the face's colour is the lint's contrast case too)
        extra = set(bad) - set(good) - {check} - set(entry.get("also", []))
        ed.check(not {e for e in extra if e.split(".")[0] in ("style_lint", "color_scheme_match", "metal_range") or e == check.split(".")[0]},
                 f"{name}: the bad fixture fails only {check} beyond its twin: {sorted(extra)}")
