"""S43 AC19 (R44): what S43 must leave unchanged, against files and renders the build before S43
made (fa493bae4, tools/mcp/tests/fixtures/palette-regressions): three 2D scenes using
library:sprite's COLOR_REPLACE and the library:gameboy and library:posterize post passes, with
their textures. Each opens, draws its Game view at 640 x 360 as the golden, and re-saves byte for
byte but for the format version line (main's to stamp: its later versions migrate on save) and
the line S92's scene 9 -> 10 migration adds."""

from __future__ import annotations

import difflib
import os
import re
import shutil

import pngdiff
import stored_rotations
from harness import REPO, Editor

CI = True
EDITOR = {"create": True, "name": "Palette Regressions"}

FIXTURE = REPO / "tools" / "mcp" / "tests" / "fixtures" / "palette-regressions"
SCENES = ("ColorReplace", "GameBoy", "Posterize")


async def test_old_scenes_render_and_resave_unchanged(ed: Editor):
    await ed.call("get_project_summary")
    shutil.copytree(FIXTURE / "assets", ed.project / "assets", dirs_exist_ok=True)
    await ed.call("set_project_settings", values={"editor.assets_dir": "assets", "graphics.canvas_width": 320,
                                                  "graphics.canvas_height": 180})
    # Give the fixture an unambiguous original timestamp even on coarse filesystems.
    for name in SCENES:
        os.utime(ed.project / f"assets/scenes/{name}.scene", (946684800, 946684800))
    await ed.call("sync_files", full=True)
    await ed.call("configure_game_view", resolution="640x360")
    for name in SCENES:
        path = f"assets/scenes/{name}.scene"
        original = (ed.project / path).read_bytes()
        opened = await ed.call("open_scene", scene=path, close_previous=True, unsaved="discard")
        sid = opened["scene"]["id"]
        shot = await ed.screenshot("game", ed.scratch.root / f"{name}.png", max_width=0)
        golden = (FIXTURE / "goldens" / f"{name}.png").read_bytes()
        ok, fraction, diff = pngdiff.compare(pngdiff.decode(shot), pngdiff.decode(golden), channel_tolerance=2, max_fraction=0.0)
        if not ok and diff:
            (ed.scratch.root / f"{name}.diff.png").write_bytes(diff)
        ed.check(ok, f"{name} draws as before S43 ({fraction:.4%} of the pixels differ)")
        # saved to its own path: written even with nothing changed (its time moves)
        before = (ed.project / path).stat().st_mtime_ns
        await ed.call("save_scene", scene=sid, path=path)
        ed.check((ed.project / path).stat().st_mtime_ns != before, f"{name}.scene was written again")
        resaved = (ed.project / path).read_bytes()
        # the format version is main's to stamp (7 when the fixtures were made, later versions
        # migrate on save): the rest is what S43 must leave alone
        version = re.compile(rb"^formatVersion: (\d+)\n")
        before, after = version.match(original), version.match(resaved)
        ed.check(before is not None and after is not None and int(after.group(1)) >= int(before.group(1)),
                 f"{name}.scene keeps its format version line")
        original, resaved = original[before.end():], resaved[after.end():]
        # the scene 9 -> 10 migration (S92, PR #10) gives a scene without an HTML UI Render Mode
        # Screen Space - Camera, where it drew its UI before: its one line is the migration's
        migrated = b"  htmlUiRenderMode: camera\n"
        if int(before.group(1)) < 10 and b"htmlUiRenderMode:" not in original:
            ed.check_eq(resaved.count(migrated), 1, f"{name}.scene keeps drawing its UI in the camera pass (S92's migration)")
            resaved = resaved.replace(migrated, b"", 1)
        # scene format 12 (no-camera spec): a 2D scene without a camera got the default camera it drew
        # through as a "Main Camera" GameObject, the last one, and its main camera: the file without them
        marker = b"\n    name: Main Camera\n"
        if int(before.group(1)) < 12 and b"sceneType: scene_2d" in original and marker not in original and marker in resaved:
            start = resaved.rfind(b"\n  - type: Entity\n", 0, resaved.rfind(marker)) + 1
            end = start + 1
            while True:
                nl = resaved.find(b"\n", end)
                if nl < 0 or nl + 1 >= len(resaved) or not resaved[nl + 1:nl + 4] == b"   ":
                    end = len(resaved) if nl < 0 else nl + 1
                    break
                end = nl + 1
            resaved = resaved[:start] + resaved[end:]
            old_main = re.search(rb"\nmainCamera: [^\n]*", original)
            resaved = re.sub(rb"\nmainCamera: [^\n]*", old_main.group(0) if old_main else b"", resaved, count=1)
        # scene format 13 (#579): its rotations by name {x, y, z, w}, no longer [w, x, y, z]
        if int(before.group(1)) < 13:
            original = stored_rotations.named(original.decode()).encode()
        if resaved != original:
            diff = "".join(difflib.unified_diff(original.decode().splitlines(True), resaved.decode().splitlines(True),
                                                f"{name}.scene (before S43)", f"{name}.scene (re-saved)", n=1))
            ed.fail(f"{name}.scene re-saves byte for byte:\n{diff[:3000]}")
