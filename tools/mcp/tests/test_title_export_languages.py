"""S87 AC10 (docs/specs/S87-title-localisation-interchange.md R24-R26, R64): a title's language sets in
a prebuilt Linux player. The shipped source sidecar lists the languages that ship; with
localization.languages [en, de], ja is dropped from the build (its set absent, the shipped table
without it, the project's sidecar unchanged) with W-TITLE-LANGUAGE-DROPPED, and the player run with
LANGUAGE=de shows the German bake. A second title's bake that only an HTML UI document shows ships as
its PNG with no cook (the producer edge is no use of it), while the bake the Title Art Renderer shows
is cooked, and the player draws both.

Set JASPER_SLOW_BUILD=1 to run it (the run builds its prebuilt runtime once).
"""

import asyncio
import json
import os
import subprocess
from pathlib import Path

import build_cache
import pngdiff
from harness import Editor, skip
from job_result import wait_job

REPO = Path(__file__).resolve().parents[3]
CI = True
PREBUILT_PLAYERS = ["glcore-release"]
EDITOR = {"create": True, "name": "Title Export Languages", "env": build_cache.player_env("glcore", "release")}
TIMEOUT = 1800

DOC = "assets/titles/lang.titleart"
MENU = "assets/titles/menu.titleart"
# the menu bake, small in a corner: it stays out of the centred German comparison's 1 %
MENU_HTML = """<html><body style="margin: 0;">
<img src="../titles/menu.titleart.png" style="position: absolute; right: 0; bottom: 0; width: 32px; height: 16px;"/>
</body></html>
"""
# the build ships the bakes cooked (je-cooked/, a lossy block format), so edges vary a little from the
# PNG (measured: at most 11/255 on 4 % of the pixels); the golden tests' tolerance covers that
TOLERANCE = 24
MAX_FRACTION = 0.01

SHOWS = """local Shows = { properties = {} }
function Shows:init()
    self.title = TitleArt(self.scene, self.entity)
    self.scene:setBackgroundColor(0, 0, 0, 1)
    RegisterEngineEvent(self, "onUpdate")
end
function Shows:onUpdate(dt)
    self.title:setNativeSize()
    if self.title:isLanguageReady() then Log.print("[lang] ready " .. self.title:getResolvedLanguage()) end
end
return Shows
"""


async def test_languages_ship_and_the_player_shows_german(ed: Editor):
    if os.environ.get("JASPER_SLOW_BUILD", "") in ("", "0"):
        skip("set JASPER_SLOW_BUILD=1 to build and run a real prebuilt player (the run builds its runtime once)")
    await ed.call("tool_groups", enable=["title_art"])
    # the game's canvas is the window: the title draws at its native pixels
    await ed.call("set_project_settings", values={"title_art.auto_bake": False, "graphics.canvas_width": 640, "graphics.canvas_height": 360})
    await ed.call("edit_title", path=DOC, create={"text": "BIG WIN", "canvas": [640, 360]}, bake="never", ops=[
        {"op": "add_language", "code": "de", "source": "en"},
        {"op": "add_language", "code": "ja"},
        {"op": "set_translation", "layer": "Title", "language": "de", "text": "GROSSER GEWINN"},
        {"op": "set_translation", "layer": "Title", "language": "ja", "text": "大当たり"},
    ])
    await ed.call("export_title", path=DOC)
    source = ed.project / (DOC + ".bake.json")
    table = json.loads(source.read_text())["languages"]
    ed.check_eq(sorted(table["sets"]), ["de", "ja"], f"the bake's table: {table}")

    made = await ed.call("create_scene", name="Hud", type="UI", path="scenes/Hud")
    sid = made["scene"]["id"]
    await ed.call("create_ui", scene=sid, root={"type": "image", "name": "Logo", "layout": {"anchor": "center", "size": [640, 360]}})
    await ed.call("add_component", scene=sid, entity="Logo", component="titleart")
    await ed.call("set_properties", scene=sid, entity="Logo", values={"titleart": {"title": DOC}})
    await ed.call("create_script", kind="lua", name="Shows", content=SHOWS, entity="Logo", scene=sid)
    # a title only the HTML UI shows: its bake ships as the PNG the document reads, uncooked
    await ed.call("edit_title", path=MENU, create={"text": "MENU", "canvas": [128, 64]}, bake="never")
    await ed.call("export_title", path=MENU)
    await ed.call("write_file", path="assets/ui/menu.html", content=MENU_HTML)
    await ed.call("sync_files", paths=["assets/ui/menu.html", MENU + ".png"], full=False)
    menu = await ed.call("create_entity", scene=sid, type="ui_document", name="Menu")
    await ed.call("set_properties", scene=sid, entity=menu["entity_id"], values={"uidocument": {"filename": "assets/ui/menu.html"}})
    saved = await ed.call("save_scene", scene=sid)
    await ed.call("tool_groups", enable=["assets_pipeline"])
    shown = (await ed.call("get_texture_import_settings", path=DOC + ".png"))["inferred"]
    ed.check(not shown["source_only"] and "(shows " + DOC + ")" in shown["reason"], f"the renderer's title is a use of its bake: {shown}")
    ui_only = (await ed.call("get_texture_import_settings", path=MENU + ".png"))["inferred"]
    ed.check(ui_only["source_only"] and ui_only["type"] == "ui", f"the HTML UI's title bake is read as its PNG: {ui_only}")
    await ed.call("edit_build_scenes", action="add", scene=saved["scene"]["path"])
    await ed.call("edit_build_scenes", action="set_start", scene=saved["scene"]["path"])
    await ed.call("set_project_settings", values={"localization.languages": ["en", "de"]})

    runtime = await build_cache.player_runtime(ed, "glcore", "release")
    out = ed.scratch.root / "export-title-languages"
    await ed.console_since(limit=500)
    job = await ed.call("build_project", mode="desktop", output_dir=str(out), method="prebuilt")
    job = await wait_job(ed, job)
    ed.check_eq(job["status"], "succeeded", f"{job}")
    ed.check_eq(job["result"]["player_id"], runtime.name, f"{job}")

    warnings = json.dumps(job["result"].get("warnings", [])) + " ".join(e["message"] for e in await ed.console_since(limit=500))
    ed.check("W-TITLE-LANGUAGE-DROPPED" in warnings and "ja" in warnings, f"the dropped language is a warning: {warnings[-1500:]}")

    shipped = next(out.rglob("lang.titleart.bake.json"))
    table = json.loads(shipped.read_text())["languages"]
    ed.check_eq(sorted(table["sets"]), ["de"], f"the shipped table lists only what ships: {table}")
    ed.check_eq(table["source"], "en", f"{table}")
    files = {p.name for p in shipped.parent.iterdir()}
    # the set's image ships cooked (je-cooked/), its sidecar beside the document; the player run below draws it
    ed.check("lang.titleart.de.bake.json" in files, f"the German set ships: {sorted(files)}")
    ed.check(not any(".ja." in f for f in files), f"the Japanese set is left out: {sorted(files)}")
    # the shown bake is cooked; the HTML UI's ships as its PNG and nothing cooks it
    cooked = "".join(p.read_text() for p in out.rglob("je-cooked/*/index.json"))
    ed.check("titles/lang.titleart.png" in cooked, "the renderer's bake is cooked")
    ed.check("titles/menu.titleart.png" not in cooked, f"no cook of the bake only the HTML UI reads: {cooked[:1500]}")
    ed.check("menu.titleart.png" in files, f"the HTML UI's bake ships as its PNG: {sorted(files)}")
    manifest = next(out.rglob("content-manifest.json")).read_text()
    ed.check("lang.titleart.ja" not in manifest, "the build's manifest names no Japanese file")
    project_table = json.loads(source.read_text())["languages"]
    ed.check_eq(sorted(project_table["sets"]), ["de", "ja"], "the project's sidecar is unchanged")

    # the player, its language from the environment
    env = dict(os.environ)
    env["LANGUAGE"] = "de"
    env["LANG"] = "de_DE.UTF-8"
    env.pop("LC_ALL", None)
    env.pop("LC_MESSAGES", None)
    shot = ed.scratch.root / "player_de.png"
    run = await asyncio.to_thread(
        subprocess.run, [str(REPO / "tools" / "with-xvfb.sh"), job["result"]["executable"], "--headless", "--fixed-fps", "30", "--after-ready",
                         "--quit-after", "60", "--resolution", "640x360", "--screenshot", str(shot), "--fail-on-error"],
        cwd=out, capture_output=True, text=True, timeout=600, env=env)
    log = run.stdout + run.stderr
    (ed.scratch.root / "player_de.log").write_text(log)
    ed.check_eq(run.returncode, 0, f"the player ran and logged no error: {log[-2000:]}")
    ed.check("[lang] ready de" in log, f"the player resolved German: {log[-2000:]}")

    capture = pngdiff.decode(shot.read_bytes())
    german = pngdiff.decode((ed.project / "assets/titles/lang.titleart.de.png").read_bytes())
    fraction, offset, worst = pngdiff.centre_match(capture, german, TOLERANCE)
    print(f"the German capture against the German bake: {fraction:.5f} over {TOLERANCE}/255 at {offset} (worst {worst})")
    ed.check(fraction <= MAX_FRACTION, f"the German bake drew: {fraction:.4f} over at {offset} (worst {worst}), capture {capture[:2]} bake {german[:2]}")
    # red control: the English bake does not match the capture
    english = pngdiff.decode((ed.project / "assets/titles/lang.titleart.png").read_bytes())
    wrong, _, _ = pngdiff.centre_match(capture, english, TOLERANCE)
    ed.check(wrong > MAX_FRACTION, f"the comparison tells the languages apart: the English bake differs by {wrong:.4f}")
    # the HTML UI draws the menu bake from its PNG in the bottom-right corner (on black)
    width, height, rgba = capture
    corner = [max(rgba[4 * (y * width + x):4 * (y * width + x) + 3]) for y in range(height - 16, height) for x in range(width - 32, width)]
    ed.check(max(corner) > 64, f"the HTML UI shows the menu bake: brightest corner channel {max(corner)}")
