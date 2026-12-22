"""S42 AC11 (docs/specs/S42-pixel-art-mode.md R24): `jasperengine-editor check --pixel-art` on copies of
tools/fixtures/pixel-art-bad (exit 1, one line per finding in the
`path[#GameObject]: error|warning: [rule] message (fix: ...) [PIXELART-<RULE>]` format, ending with the
call that fixes) and tools/fixtures/pixel-art (exit 0); --format json validates against
tools/mcp/schemas/pixel_art_check.json; in a Pixel Art Mode project the default set and --hook include
the pixel-art category. --hook reports only what the changed files hold: a Write of a lossy pixel-art
PNG reports its finding on stderr and exits 2; a Write of an image that is not pixel art (a normal
map's import) reports nothing, an unrelated clean image in a project full of old FAILs exits 0, and a
changed scene reports that scene's findings only.

`check --models` (#585, owner decision 2026-12-08) on a copy of tools/fixtures/textures with a glTF and an
OBJ pillar without its top cap and an OBJ card: the Model Audit's issues as findings (the holes are
warnings: exit 0; with --fail-on warn, 1), the first run cooks what the cache lacks and says so, a second
run reads every cook from the cache with the same findings, --files checks only the given model, and
bare `check` has no model category.

Game test files (#972): `check` loads a Tests/*.test.lua with the Test API run_tests binds, declaring its cases
without running them (project-wide, --files and --hook); its syntax errors and load-time misuse stay errors, and a
case's scene computed in the file (#979) is checked as the session would open it.
"""

from __future__ import annotations

import base64
import hashlib
import json
import math
import re
import struct
import shutil
import subprocess
import tempfile
from pathlib import Path

import harness
from harness import REPO, Editor

CI = True
TIMEOUT = 900
EDITOR = {"create": True, "name": "CLI Check"}

LINE = re.compile(r"^(?P<path>[^:]+): (?P<severity>error|warning): \[(?P<rule>[a-z_]+)\] (?P<message>.+?)"
                  r"(?: \(fix: (?P<fix>.+)\))? \[PIXELART-(?P<code>[A-Z_]+)\]$")


def copy_fixture(name: str, root: Path) -> Path:
    target = root / name
    shutil.copytree(REPO / "tools" / "fixtures" / name, target)
    return target


def check(project: Path, *args: str, stdin: str | None = None) -> subprocess.CompletedProcess:
    return subprocess.run(harness.editor_command() + ["check", "--project", str(project), *args], cwd=str(project),
                          input=stdin, capture_output=True, text=True, timeout=600)


async def test_pixel_art(ed: Editor):
    root = Path(tempfile.mkdtemp(prefix="je-s42-cli-"))
    try:
        bad = copy_fixture("pixel-art-bad", root)
        clean = copy_fixture("pixel-art", root)

        run = check(bad, "--pixel-art")
        ed.check_eq(run.returncode, 1, f"FAIL findings are errors: exit 1 ({run.stderr[-1500:]})")
        lines = [line for line in run.stdout.splitlines() if "[PIXELART-" in line]
        ed.check(len(lines) >= 12, f"one line per finding: {len(lines)}")
        for line in lines:
            match = LINE.match(line)
            ed.check(match is not None, f"the R24 format: {line}")
            if match:
                ed.check_eq(match["code"], match["rule"].upper(), f"the code names the rule: {line}")
        ed.check(any("[PIXELART-TEXEL_SIZE]" in line and line.startswith("scenes/Main.scene#/Scaled: error:") for line in lines),
                 f"the texel_size line: {[l for l in lines if 'TEXEL' in l]}")
        ed.check(any("[PIXELART-OFF_GRID]" in line and ": warning:" in line for line in lines), "WARN is a warning")
        ed.check("check_pixel_art '{\"fix\":[\"all\"],\"output\":true}'" in run.stdout, f"the text ends with the call that fixes: {run.stdout[-400:]}")

        ok = check(clean, "--pixel-art")
        ed.check_eq(ok.returncode, 0, f"the clean fixture exits 0: {ok.stdout[-800:]} {ok.stderr[-800:]}")
        ed.check("[PIXELART-" not in ok.stdout, "and prints no finding")

        js = check(bad, "--pixel-art", "--format", "json")
        out = json.loads(js.stdout)
        import jsonschema
        schema = json.loads((REPO / "tools" / "mcp" / "schemas" / "pixel_art_check.json").read_text())
        jsonschema.validate(out["pixel_art"], schema)
        ed.check(out["checked"].get("pixel_art", 0) > 0, f"the category counts what it checked: {out['checked']}")

        # Pixel Art Mode is on in the fixture: the default set has the category, and so has --hook
        default = check(clean)
        ed.check("pixel_art" in default.stderr, f"the default set includes pixel art in Pixel Art Mode: {default.stderr[-400:]}")
        def write_image(project: Path, name: str, importer: str) -> Path:
            png = project / "sprites" / name
            shutil.copy2(project / "sprites" / "hero.png", png)
            png.touch()
            guid = hashlib.md5(name.encode()).hexdigest()
            (project / "sprites" / f"{name}.meta").write_text(f"guid: {guid}\nimport:\n  textureImporter:\n    version: 1\n{importer}")
            return png

        def hook_write(project: Path, path: Path) -> subprocess.CompletedProcess:
            return check(project, "--hook", stdin=json.dumps({"tool_name": "Write", "tool_input": {"file_path": str(path)}}))

        # a first --hook run records what the earlier runs left (it reports files changed in the last minutes)
        for project in (clean, bad):
            (project / "notes.txt").write_text("hook state\n")
            hook_write(project, project / "notes.txt")

        # an image that is not pixel art (lossy, mipmapped, a normal map's import): not the pixel-art rules'
        normal = write_image(clean, "normal.png", "    type: normal\n    quality: high\n    mipmaps: true\n")
        hook = hook_write(clean, normal)
        ed.check("PIXELART-" not in hook.stderr, f"a changed image that is not pixel art reports nothing: {hook.stderr[-1500:]}")
        ed.check_eq(hook.returncode, 0, f"and exits 0: {hook.stderr[-1500:]}")
        # a pixel-art image with explicit mipmaps: its finding, exit 2
        lossy = write_image(clean, "lossy.png", "    type: sprite\n    pixelArt: true\n    mipmaps: true\n")
        hook = hook_write(clean, lossy)
        ed.check_eq(hook.returncode, 2, f"a FAIL finding exits 2 in --hook: {hook.stderr[-1500:]}")
        ed.check("PIXELART-MIPMAPS_COMPRESSION" in hook.stderr and "lossy.png" in hook.stderr, f"on stderr: {hook.stderr[-1500:]}")

        # the bad fixture's old FAILs are not the hook's business when a clean pixel-art image changes
        fresh = write_image(bad, "fresh.png", "    type: sprite\n    pixelArt: true\n")
        hook = hook_write(bad, fresh)
        ed.check("PIXELART-" not in hook.stderr, f"only the changed file's findings: {hook.stderr[-1500:]}")
        ed.check_eq(hook.returncode, 0, f"a clean change exits 0 among old FAILs: {hook.stderr[-1500:]}")
        # a changed scene: its own findings, no other scene's or texture's
        scene = bad / "scenes" / "Main.scene"
        scene.touch()
        hook = hook_write(bad, scene)
        lines = [line for line in hook.stderr.splitlines() if "[PIXELART-" in line]
        ed.check(lines, f"the changed scene's findings: {hook.stderr[-1500:]}")
        ed.check(all(line.startswith("scenes/Main.scene") for line in lines), f"and only those: {lines}")
    finally:
        shutil.rmtree(root, ignore_errors=True)


def pillar_gltf() -> str:
    """A 16-sided pillar (radius 0.5, 4 high) with its bottom cap and no top cap, as a .gltf."""
    rim = [(0.5 * math.cos(2 * math.pi * i / 16), 0.5 * math.sin(2 * math.pi * i / 16)) for i in range(16)]
    positions = [(x, y, z) for (x, z) in rim for y in (0.0, 4.0)] + [(0.0, 0.0, 0.0)]
    indices = []
    for i in range(16):
        a0, a4, b0, b4 = 2 * i, 2 * i + 1, 2 * ((i + 1) % 16), 2 * ((i + 1) % 16) + 1
        indices += [a0, a4, b4, a0, b4, b0, 32, a0, b0]
    data = b"".join(struct.pack("<3f", *p) for p in positions)
    index_bytes = b"".join(struct.pack("<H", i) for i in indices)
    buffer = data + index_bytes
    return json.dumps({
        "asset": {"version": "2.0"},
        "buffers": [{"byteLength": len(buffer), "uri": "data:application/octet-stream;base64," + base64.b64encode(buffer).decode()}],
        "bufferViews": [{"buffer": 0, "byteLength": len(data), "target": 34962},
                        {"buffer": 0, "byteOffset": len(data), "byteLength": len(index_bytes), "target": 34963}],
        "accessors": [{"bufferView": 0, "componentType": 5126, "count": len(positions), "type": "VEC3",
                       "min": [-0.5, 0.0, -0.5], "max": [0.5, 4.0, 0.5]},
                      {"bufferView": 1, "componentType": 5123, "count": len(indices), "type": "SCALAR"}],
        "meshes": [{"name": "Pillar", "primitives": [{"attributes": {"POSITION": 0}, "indices": 1}]}],
        "nodes": [{"mesh": 0}], "scenes": [{"nodes": [0]}], "scene": 0})


async def test_models(ed: Editor):
    root = Path(tempfile.mkdtemp(prefix="je-models-cli-"))
    try:
        project = copy_fixture("textures", root)
        models = project / "assets" / "models"
        (models / "pillar.gltf").write_text(pillar_gltf())
        (models / "kit_pillar.obj").write_text(
            "o Pillar\nv 0 0 0\nv 1 0 0\nv 1 4 0\nv 0 4 0\nv 0 0 1\nv 1 0 1\nv 1 4 1\nv 0 4 1\n"
            "f 1 4 3 2\nf 5 6 7 8\nf 1 2 6 5\nf 2 3 7 6\nf 1 5 8 4\n")
        (models / "kit_card.obj").write_text(
            "o Card\nv -1 0 0\nv 1 0 0\nv 1 2 0\nv -1 2 0\nv 0 0 -1\nv 0 0 1\nv 0 2 1\nv 0 2 -1\nf 1 2 3 4\nf 5 6 7 8\n")

        def findings(run: subprocess.CompletedProcess) -> list[str]:
            return sorted(line for line in run.stdout.splitlines() if line.startswith("assets/models/"))

        first = check(project, "--models")
        ed.check_eq(first.returncode, 0, f"warnings do not fail: {first.stdout[-1500:]} {first.stderr[-1500:]}")
        lines = findings(first)
        holes = [line for line in lines if "[mesh-open-edges]" in line and ": warning: " in line]
        ed.check(any(line.startswith("assets/models/kit_pillar.obj: warning: ") and "4 open edges in 1 loop, at its top (y 4)" in line
                     for line in holes), f"the OBJ's hole: {lines}")
        ed.check(any(line.startswith("assets/models/pillar.gltf: warning: ") and "16 open edges in 1 loop, at its top (y 4)" in line
                     for line in holes), f"the cooked glTF's hole, the same rule: {lines}")
        ed.check(any(line.startswith("assets/models/kit_card.obj: info: ") and "[mesh-open-edges]" in line for line in lines),
                 f"a card is information: {lines}")
        ed.check("models: cooked assets/models/pillar.gltf" in first.stderr, f"a cook says so: {first.stderr[-1500:]}")
        ed.check(re.search(r"models: \d+ checked; cooks: 0 read from the cache, [1-9]\d* cooked now", first.stderr), first.stderr[-1500:])

        second = check(project, "--models")
        ed.check_eq(findings(second), lines, "the cached cooks give the same findings")
        ed.check(re.search(r"cooks: [1-9]\d* read from the cache, 0 cooked now", second.stderr), f"nothing cooked again: {second.stderr[-1500:]}")
        ed.check("models: cooked" not in second.stderr, second.stderr[-1500:])

        strict = check(project, "--models", "--fail-on", "warn")
        ed.check_eq(strict.returncode, 1, f"--fail-on warn: the holes fail: {strict.stdout[-1500:]}")
        ed.check(any(line.startswith("assets/models/kit_pillar.obj: error: ") for line in findings(strict)), findings(strict))

        given = check(project, "--models", "--files", "assets/models/kit_pillar.obj")
        ed.check(findings(given) and all(line.startswith("assets/models/kit_pillar.obj:") for line in findings(given)),
                 f"--files: the given model only: {findings(given)}")

        bare = check(project)
        ed.check("[mesh-open-edges]" not in bare.stdout and "models:" not in bare.stderr, f"bare check has no models: {bare.stderr[-800:]}")
    finally:
        shutil.rmtree(root, ignore_errors=True)


GAME_TEST = """Test.config{tags = {"smoke"}, timeoutFrames = 600}
local util = require("helpers.util")

Test.setup(function() util.ready = true end)
Test.case("declared, not run by check", function(t)
    error("a case body ran in check")
end)
Test.case("computed " .. util.name, {tags = {"data"}}, function(t) end)
"""


async def test_game_test_files(ed: Editor):
    """#972: check loads a game test file (Tests/*.test.lua under tests.yaml) with the Test API run_tests binds, its top
    level only: the project-wide run, --files and --hook all pass a valid one; a syntax error and a Test call that is
    not a declaration are errors at their line; other scripts are checked as before (Test is not theirs)."""
    root = Path(tempfile.mkdtemp(prefix="je-check-tests-"))
    try:
        good = root / "good"
        (good / "scripts").mkdir(parents=True)
        (good / "Tests" / "helpers").mkdir(parents=True)
        (good / "project.yaml").write_text("name: check-tests\n")
        (good / "scripts" / "Player.lua").write_text("local Player = {}\nfunction Player:init() end\nreturn Player\n")
        (good / "Tests" / "tests.yaml").write_text("version: 1\ntargets: [editor]\n")
        (good / "Tests" / "helpers" / "util.lua").write_text('return {name = "util"}\n')
        (good / "Tests" / "menu.test.lua").write_text(GAME_TEST)
        # #979: a scene given through a variable is the case's: check opens it as the session would
        (good / "scenes").mkdir()
        (good / "scenes" / "Main.scene").write_text("name: Main\n")
        (good / "Tests" / "scene.test.lua").write_text('local SCENE = "scenes/" .. "Main.scene"\nTest.config{scene = SCENE}\n'
                                                       'Test.case("in Main", function(t) end)\n')
        bad = root / "bad"
        shutil.copytree(good, bad)

        whole = check(good, "--lua")
        ed.check_eq(whole.returncode, 0, f"a valid test file passes: {whole.stdout[-1500:]} {whole.stderr[-1500:]}")
        ed.check("Tests/menu.test.lua" not in whole.stdout, f"and reports nothing on it: {whole.stdout[-1500:]}")
        given = check(good, "--files", "Tests/menu.test.lua")
        ed.check_eq(given.returncode, 0, f"--files on the test file: {given.stdout[-1500:]} {given.stderr[-1500:]}")
        hook = check(good, "--hook", stdin=json.dumps({"tool_name": "Write", "tool_input": {"file_path": str(good / "Tests" / "menu.test.lua")}}))
        ed.check_eq(hook.returncode, 0, f"--hook on the test file: {hook.stdout[-1500:]} {hook.stderr[-1500:]}")

        (bad / "Tests" / "syntax.test.lua").write_text('Test.config{tags = {"smoke"}}\n\nTest.case("broken", function(t)\n    local x = = 1\nend)\n')
        (bad / "Tests" / "misuse.test.lua").write_text('Test.config{tags = {"smoke"}}\nTest.check(true, "outside a case")\n')
        (bad / "Tests" / "scene.test.lua").write_text('local SCENE = "scenes/" .. "Nowhere.scene"\nTest.config{scene = SCENE}\n'
                                                      'Test.case("in a missing scene", function(t) end)\n')
        (bad / "scripts" / "NotATest.lua").write_text('local M = {}\nTest.config{tags = {"smoke"}}\nreturn M\n')
        run = check(bad, "--lua")
        ed.check_eq(run.returncode, 1, f"the broken files fail: {run.stdout[-1500:]} {run.stderr[-1500:]}")
        lines = run.stdout.splitlines()
        ed.check(any(line.startswith("Tests/syntax.test.lua:4: error:") for line in lines), f"the syntax error at its line: {lines}")
        ed.check(any(line.startswith("Tests/misuse.test.lua:2: error:") and "inside a case" in line for line in lines),
                 f"a Test check at the top level, at its line: {lines}")
        ed.check(any(line.startswith("scripts/NotATest.lua:2: error: runtime error at load:") for line in lines),
                 f"a script outside the test root has no Test: {lines}")
        ed.check(not any(line.startswith("Tests/menu.test.lua") for line in lines), f"the valid test file still passes: {lines}")
        ed.check(any(line.startswith("Tests/scene.test.lua:3: error:") and 'no scene "scenes/Nowhere.scene"' in line for line in lines),
                 f"a missing scene given through a variable, at its case: {lines}")
        given = check(bad, "--files", "Tests/misuse.test.lua")
        ed.check_eq(given.returncode, 1, f"--files on the misuse: {given.stdout[-1500:]}")
        ed.check(any(line.startswith("Tests/misuse.test.lua:2: error:") for line in given.stdout.splitlines()), given.stdout[-1500:])
    finally:
        shutil.rmtree(root, ignore_errors=True)
