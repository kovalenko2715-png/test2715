"""Exporting a document with a <video> (phase 6, p6-video, docs/html-ui/phase-6-video.md §3.12.2, §5.6).

- The source export (linux and web) ships the .webm and the poster as assets; with the native
  resource pack they are in resources.pak (and not left loose; a packed video is read from memory).
  The actual player below verifies frame conversion and playback.
- A missing video, poster or <source> fails the export with project-relative file:line:column
  (HtmlUIDependencies' VIDEO references, the compat layer's checkDocument).
- JASPER_SLOW_BUILD=1 also builds the Desktop game and runs it: the test card plays on screen
  (its colour bars are found in the player's screenshot, and the frame it shows moves on). It is
  built with the prebuilt glcore player runtime the run builds once (compiling the engine for it
  is test_build.py's check).

Runs on a scratch copy of the fixture project.
"""

import json
import os
import shutil
from pathlib import Path

import build_cache
from harness import Editor, REPO, skip
from job_result import wait_job
from htmlui_pixels import count_near

# the Desktop player test builds with the run's prebuilt glcore runtime (tools/mcp/build_cache.py)
PREBUILT_PLAYERS = ["glcore-release"]
EDITOR = {"project": REPO / "tools" / "fixtures" / "html-ui", "env": build_cache.player_env("glcore", "release")}
CI = True

TIMEOUT = int(os.environ.get("JASPER_BUILD_TIMEOUT", "7200"))

S: dict = {}

CLIPS = REPO / "engine" / "tests" / "htmlui" / "fixtures" / "video"

HTML = """<!DOCTYPE html>
<html>
<head><style>
    body { margin: 0; background-color: #000000; }
    #v { position: absolute; left: 0; top: 0; width: 100%; height: 100%; object-fit: fill; }
</style></head>
<body><video id="v" src="video/testcard.webm" poster="video/poster.png" autoplay muted loop></video></body>
</html>
"""

BROKEN = """<!DOCTYPE html>
<html>
<body>
<video src="video/nothere.webm"></video>
<video src="video/testcard.webm" poster="video/noposter.png"></video>
<video><source src="video/nosource.webm" type="video/webm"></video>
</body>
</html>
"""

SHIPPED = ["ui/video.html", "ui/video/testcard.webm", "ui/video/poster.png"]


def cooked_sources(assets: Path) -> set:
    """The images S14 ships as cooks instead of their files (each family's je-cooked/index.json)"""
    found = set()
    for index in assets.glob("je-cooked/*/index.json"):
        found |= set(json.loads(index.read_text()).get("textures", {}))
    return found

# the test card's colour bars (75 % SMPTE-like: yellow, cyan, magenta), BT.709 limited range
BARS = [(191, 191, 0), (0, 191, 191), (191, 0, 191)]


async def export_source(ed: Editor, out: Path, platform: str = "linux", **args):
    raw = await ed.call_raw("build_project", {"mode": "source", "output_dir": str(out), "platform": platform,
                                              "overwrite": True, "timeout_seconds": 30, **args})
    r = raw.value
    if isinstance(r, dict) and r.get("status") in ("running", "pending"):
        r = await wait_job(ed, r)
    return raw, r


async def _setup_video(ed: Editor):
    if "scene" in S:
        return
    video = ed.project / "assets" / "ui" / "video"
    video.mkdir(parents=True, exist_ok=True)
    shutil.copy(CLIPS / "testcard.webm", video / "testcard.webm")
    shutil.copy(CLIPS / "poster.png", video / "poster.png")
    await ed.call("write_file", path="assets/ui/video.html", content=HTML)
    made = await ed.call("create_scene", name="HtmlUiVideoExport", type="UI")
    S["scene"] = made["scene"]["id"]
    ent = await ed.call("create_entity", scene=S["scene"], type="ui_document", name="Player")
    S["entity"] = ent["entity_id"]
    await ed.call("set_properties", scene=S["scene"], entity=S["entity"], values={"uidocument": {"filename": "assets/ui/video.html"}})
    saved = await ed.call("save_scene", scene=S["scene"], path="scenes/HtmlUiVideoExport")
    await ed.call("edit_build_scenes", action="add", scene=saved["scene"]["path"])
    await ed.call("edit_build_scenes", action="set_start", scene=saved["scene"]["path"])

async def test_source_export_ships_the_video(ed: Editor):
    await _setup_video(ed)
    for platform in ("linux", "web"):
        out = ed.scratch.root / f"export-video-{platform}"
        raw, r = await export_source(ed, out, platform)
        ed.check_eq(r["status"], "succeeded", f"{platform}: {raw.text[:2000]}")
        assets = out / "project" / "assets"
        cooked = cooked_sources(assets)
        for rel in SHIPPED:
            ed.check((assets / rel).is_file() or rel in cooked, f"{platform}: {rel} exported to {assets} (or cooked: {sorted(cooked)})")
        ed.check_eq((assets / "ui/video/testcard.webm").read_bytes(), (CLIPS / "testcard.webm").read_bytes(), "the clip, byte for byte")


async def test_resource_pack_ships_the_video(ed: Editor):
    await _setup_video(ed)
    await ed.call("set_project_settings", values={"player.pack_native_resources": True})
    try:
        out = ed.scratch.root / "export-video-pack"
        raw, r = await export_source(ed, out)
        ed.check_eq(r["status"], "succeeded", f"{raw.text[:2000]}")
        pack = out / "project" / "assets" / "resources.pak"
        data = pack.read_bytes()
        cooked = cooked_sources(out / "project" / "assets")
        for rel in SHIPPED:
            # an image may be packed as its S14 cooks (the pack holds je-cooked/<family>/...)
            packed_cooked = rel.endswith(".png") and b"je-cooked/" in data
            ed.check(rel.encode() in data or rel in cooked or packed_cooked, f"{rel} not in the resource pack (nor cooked: {sorted(cooked)})")
        for rel in SHIPPED:
            ed.check(not (out / "project" / "assets" / rel).exists(), f"{rel} also left loose next to the pack")
    finally:
        await ed.call("set_project_settings", values={"player.pack_native_resources": False})


async def test_missing_media_fail_the_export(ed: Editor):
    await _setup_video(ed)
    await ed.call("write_file", path="assets/ui/broken-video.html", content=BROKEN)
    await ed.call("set_properties", scene=S["scene"], entity=S["entity"], values={"uidocument": {"filename": "assets/ui/broken-video.html"}})
    await ed.call("save_scene", scene=S["scene"])
    try:
        raw, r = await export_source(ed, ed.scratch.root / "export-video-broken")
        ed.check_eq(r["status"], "failed", f"the export should fail: {raw.text[:2000]}")
        message = str(r.get("message", "")) + str(r.get("result", "")) + raw.text
        for needle in ("assets/ui/broken-video.html:4:", "video/nothere.webm", "assets/ui/broken-video.html:5:", "video/noposter.png",
                       "assets/ui/broken-video.html:6:", "video/nosource.webm", "HTMLUI-GEN-0001"):
            ed.check(needle in message, f"'{needle}' not in the failure: {message[:3000]}")
    finally:
        await ed.call("set_properties", scene=S["scene"], entity=S["entity"], values={"uidocument": {"filename": "assets/ui/video.html"}})
        await ed.call("save_scene", scene=S["scene"])


async def test_desktop_build_plays_the_video(ed: Editor):
    if os.environ.get("JASPER_SLOW_BUILD", "") in ("", "0"):
        skip("set JASPER_SLOW_BUILD=1 to build and run a real Desktop player (the run builds its prebuilt runtime once)")
    await _setup_video(ed)
    # what runs is the game: the prebuilt player (the compile path is test_build.py's)
    runtime = await build_cache.player_runtime(ed, "glcore", "release")
    out = ed.scratch.root / "export-video-desktop"
    r = await ed.call("build_project", mode="desktop", output_dir=str(out), method="prebuilt", timeout_seconds=30)
    job = await wait_job(ed, r)
    ed.check_eq(job["status"], "succeeded", f"{job}")
    ed.check_eq((job["result"]["method_used"], job["result"]["player_id"]), ("prebuilt", runtime.name), f"{job}")
    # the player's own frames, 4 and 5 s of its clock (1/60 s frames) after the one that logs
    # "Engine ready:": the video's media clock runs on the UI clock, so the two are a second of
    # playback apart however slowly a loaded machine draws (not window grabs 4 and 5 s after the
    # launch, which saw however far the player had got by then)
    shots = []
    for after in (4, 5):
        raw = await ed.call_raw("run_build", {"after_ready": True, "fixed_fps": 60, "quit_after": after * 60})
        ed.check(not raw.is_error, raw.text)
        ed.check(not raw.value["crashed"], f"the player crashed: {raw.value}")
        ed.check_eq(raw.value.get("exit_code"), 0, f"the player got ready and quit after its frames: {raw.value}")
        ed.check(raw.images, f"the player's own screenshot: {raw.text[:2000]}")
        png = raw.images[0][0]
        (ed.scratch.root / f"html-ui-video-player-{after}.png").write_bytes(png)
        shots.append(png)
        for colour in BARS:
            ed.check(count_near(png, colour, tol=24) > 500, f"the player shows the test card's bar {colour} ({after} s after ready)")
    ed.check(shots[0] != shots[1], "the video plays in the player (two frames a second of playback apart differ)")
