"""Build Profiles (docs/specs/build-profiles.md): edit_build_profile and its undo steps, the active
profile in Play, edit_bundle (docs/specs/content-bundles.md R44) beside it, build_project profile and the CLI's --profile, what a build of a profile writes
(identity, defines, Scene List, content exclusions) and that a build without a profile writes the keys
it wrote before, and the Build Settings pane through EditorModal. Content bundles (AC13): what
get_build_info computes of each bundle, build_project bundle's checks, run_build bundles, and Build
Settings > Bundles.

The builds use the stand-in Linux runtime test_build_method.py installs (/bin/true as the player: the
content is real, nothing runs). test_profile_runs_in_a_real_player runs the run's prebuilt glcore
runtime and needs JASPER_SLOW_BUILD=1, like test_audio_events_prebuilt.py.
"""

import asyncio
import json
import os
import subprocess
import sys
from pathlib import Path

import build_cache
import harness
import ui_input
from harness import Editor, skip

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_build_method import RUNTIME, runtime_archive  # noqa: E402

CI = True
PREBUILT_PLAYERS = ["glcore-release"]
EDITOR = {"create": True, "name": "Box"}
FIXTURE = Path(__file__).resolve().parent / "fixtures" / "build_profiles" / "expected-no-profile.json"
PROFILES = Path("EditorSettings") / "BuildProfiles"


async def setup(ed: Editor) -> dict:
    """three saved scenes (Menu, Level1 with the child scene Hud, Bonus), the stand-in runtime installed, and no
    profile left by an earlier test of the file (they share one project)"""
    await ed.call("tool_groups", enable=["shipping", "editor_ux"])
    for entry in (await ed.call("edit_build_profile", action="list"))["profiles"]:
        await ed.call("edit_build_profile", action="delete", name=entry["name"])
    await ed.call("edit_build_profile", action="activate", name=None)
    if (ed.project / "scenes" / "Menu.scene").exists():
        return {s["name"]: s for s in (await ed.call("list_scenes"))["scenes"]}
    await ed.call("create_scene", name="Menu", path="scenes/Menu.scene", close_previous=True, unsaved="discard", in_build=True)
    await ed.call("create_scene", name="Hud", path="scenes/Hud.scene", type="UI", in_build=True)
    await ed.call("create_scene", name="Level1", path="scenes/Level1.scene", in_build=True)
    await ed.call("set_child_scene", scene="Level1", child="Hud", start_active=True)
    await ed.call("create_scene", name="Bonus", path="scenes/Bonus.scene", in_build=True)
    await ed.call("save_project")
    scenes = {s["name"]: s for s in (await ed.call("list_scenes"))["scenes"]}
    for name in ("Menu", "Level1", "Bonus", "Hud"):
        ed.check(name in scenes, f"scene {name}: {scenes.keys()}")
    info = await ed.call("get_build_info")
    if not any(p["id"] == RUNTIME and p["installed"] for p in info["players"]):
        archive = runtime_archive(ed.scratch.root / f"jasperengine-player-{RUNTIME}.zip", info["editor_version"])
        r = await ed.call("install_player_runtime", archive=str(archive), timeout_seconds=120)
        ed.check_eq(r["status"], "succeeded", f"{r}")
    return scenes


async def build(ed: Editor, out: Path, **args) -> dict:
    r = await ed.call("build_project", output_dir=str(out), timeout_seconds=600, **args)
    ed.check_eq(r["status"], "succeeded", f"{r}")
    return r["result"]


def key_paths(value, prefix: str = "") -> list[str]:
    """every key of a JSON document as a path (list items as []), values masked"""
    paths = []
    if isinstance(value, dict):
        for key, item in value.items():
            path = f"{prefix}.{key}" if prefix else key
            # file maps are keyed by paths, which differ per build
            paths.append(path)
            if key != "files":
                paths.extend(key_paths(item, path))
    elif isinstance(value, list):
        for item in value:
            paths.extend(key_paths(item, prefix + "[]"))
    return sorted(set(paths))


async def profile(ed: Editor, name: str, **args) -> dict:
    return await ed.call("edit_build_profile", name=name, **args)


async def test_edit_build_profile(ed: Editor):
    default = {t.name for t in await ed.tools(groups=None)}
    ed.check("edit_build_profile" not in default, "hidden until shipping is enabled")
    scenes = await setup(ed)
    ed.check("edit_build_profile" in {t.name for t in await ed.tools(groups=None)}, "listed once enabled")
    folder = ed.project / PROFILES

    async def undo_once():
        await ed.call("undo", scope="project")

    # create: one file, one undo step
    r = await profile(ed, "Demo", action="create", platform="linux", values={"product_name": "Box Demo", "defines": ["DEMO"]})
    ed.check_eq(r["files_written"], [f"{PROFILES.as_posix()}/Demo.buildprofile"])
    ed.check((folder / "Demo.buildprofile").is_file(), "written")
    await undo_once()
    ed.check(not (folder / "Demo.buildprofile").exists(), "undo removes the new file")
    await ed.call("redo", scope="project")
    ed.check((folder / "Demo.buildprofile").is_file(), "redo writes it again")

    # set: one file, one step; a refused value names its fix and writes nothing
    before = (folder / "Demo.buildprofile").read_text()
    r = await profile(ed, "Demo", action="set", values={"version_suffix": "-demo", "scenes": ["scenes/Menu.scene"]},
                      overrides={"player.window_width": 640})
    ed.check_eq(len(r["files_written"]), 1)
    ed.check_in("-demo", (folder / "Demo.buildprofile").read_text())
    await undo_once()
    ed.check_eq((folder / "Demo.buildprofile").read_text(), before, "undo restores the file")
    await ed.check_error("edit_build_profile", action="set", name="Demo", overrides={"android.package_format": "apk"},
                         contains="android.package_format is an Android key; this profile builds for Linux: use linux.* or player.* keys")
    await ed.check_error("edit_build_profile", action="set", name="Demo", overrides={"physics.max_bodies": 1000},
                         contains="overrides take player, graphics, quality, linux keys")
    ed.check_eq((folder / "Demo.buildprofile").read_text(), before, "a refused edit writes nothing")

    # duplicate, rename, delete: one step each
    r = await profile(ed, "Demo", action="duplicate", new_name="Demo Copy")
    ed.check((folder / "Demo Copy.buildprofile").is_file(), f"duplicated: {r}")
    await undo_once()
    ed.check(not (folder / "Demo Copy.buildprofile").exists(), "undo removes the copy")
    await profile(ed, "Demo", action="rename", new_name="Trial")
    ed.check((folder / "Trial.buildprofile").is_file() and not (folder / "Demo.buildprofile").exists(), "renamed")
    await undo_once()
    ed.check((folder / "Demo.buildprofile").is_file() and not (folder / "Trial.buildprofile").exists(), "undo renames it back")
    await profile(ed, "Demo", action="delete")
    ed.check(not (folder / "Demo.buildprofile").exists(), "deleted")
    await undo_once()
    ed.check_eq((folder / "Demo.buildprofile").read_text(), before, "undo puts the deleted file back")

    # activate: per user, not an undo step
    history = await ed.call("get_undo_history", scope="project")
    r = await profile(ed, "Demo", action="activate")
    ed.check_eq(r["active_profile"], "Demo")
    ed.check_eq((await ed.call("get_build_info"))["active_profile"], "Demo")
    ed.check_eq([p["name"] for p in (await ed.call("get_build_info"))["profiles"] if p["active"]], ["Demo"])
    ed.check_eq(len((await ed.call("get_undo_history", scope="project"))["entries"]), len(history["entries"]), "activate is no undo step")
    # renaming the active profile keeps it active, and undo and redo move the active name with the file
    await profile(ed, "Demo", action="rename", new_name="Trial")
    ed.check_eq((await ed.call("get_build_info"))["active_profile"], "Trial", "the active profile follows its rename")
    await undo_once()
    ed.check((folder / "Demo.buildprofile").is_file(), "undo renames it back")
    ed.check_eq((await ed.call("get_build_info"))["active_profile"], "Demo", "undo of the rename makes Demo active again")
    await ed.call("redo", scope="project")
    ed.check_eq((await ed.call("get_build_info"))["active_profile"], "Trial", "redo makes Trial active again")
    await undo_once()
    await ed.call("edit_build_profile", action="activate", name=None)
    ed.check_eq((await ed.call("get_build_info"))["active_profile"], None)

    # get: the stored values and where each value the build writes comes from
    r = await profile(ed, "Demo", action="get")
    ed.check_eq(r["values"]["product_name"], "Box Demo")
    ed.check_eq(r["resolved"]["product_name"], {"value": "Box Demo", "source": "profile"})
    ed.check_eq(r["resolved"]["identifier"]["source"], "player.identifier", "a Linux build's identifier is the shared one")
    await profile(ed, "Demo", action="set", values={"product_name": ""})
    r = await profile(ed, "Demo", action="get")
    ed.check_eq(r["resolved"]["product_name"], {"value": "Box", "source": "Project Name"})
    await profile(ed, "Demo", action="set", values={"product_name": "Box Demo"})
    ed.check(scenes, "scenes made")


async def test_build_without_profile_is_unchanged(ed: Editor):
    """AC2: no profile adds no key to game.json or content-manifest.json (keys compared, values masked)"""
    await setup(ed)
    out = ed.scratch.root / "no-profile"
    result = await build(ed, out, mode="player", platform="linux")
    ed.check("profile" not in result, f"no profile in the result: {result}")
    actual = {"game.json": key_paths(json.loads((out / "game.json").read_text())),
              "content-manifest.json": key_paths(json.loads((out / "content-manifest.json").read_text()))}
    if os.environ.get("JASPER_TEST_UPDATE_FIXTURES", "") not in ("", "0"):
        FIXTURE.parent.mkdir(parents=True, exist_ok=True)
        FIXTURE.write_text(json.dumps(actual, indent=2) + "\n")
    expected = json.loads(FIXTURE.read_text())
    for file in expected:
        ed.check_eq(actual[file], expected[file], f"{file}: the keys a build of no profile writes")


async def test_profile_identity_reaches_the_build(ed: Editor):
    """AC3: Product Name, the profile and its defines land in game.json"""
    await setup(ed)
    await ed.call("edit_build_profile", action="create", name="Demo", platform="linux",
                  values={"product_name": "Box Demo", "defines": ["DEMO"]})
    out = ed.scratch.root / "demo"
    result = await build(ed, out, profile="Demo")
    ed.check_eq(result["profile"], "Demo")
    ed.check_eq(result["platform"], "linux")
    game = json.loads((out / "game.json").read_text())
    ed.check_eq(game["window"]["title"], "Box Demo")
    ed.check_eq(game["buildProfile"], "Demo")
    ed.check_eq(game["defines"], ["DEMO"])
    ed.check_eq(json.loads((out / "content-manifest.json").read_text())["buildProfile"], "Demo")
    ed.check_eq(json.loads((out / "build-report.json").read_text())["buildProfile"], "Demo")
    # the open project kept its own settings
    settings = (await ed.call("get_project_settings", keys=["linux.application_name", "player.window_title"]))["settings"]
    ed.check_eq(settings, {"linux.application_name": "", "player.window_title": ""})
    await ed.call("edit_build_profile", action="delete", name="Demo")


async def test_profile_scene_list(ed: Editor):
    """AC5: a profile listing one of three scenes ships it and the child scene it involves, and starts on it"""
    scenes = await setup(ed)
    await ed.call("edit_build_profile", action="create", name="Levels", platform="linux", values={"scenes": ["scenes/Level1.scene"]})
    out = ed.scratch.root / "levels"
    await build(ed, out, profile="Levels")
    game = json.loads((out / "game.json").read_text())
    shipped = sorted(s["name"] for s in game["scenes"])
    ed.check_eq(shipped, ["Hud", "Level1"], "the listed scene and its involved child scene only")
    ed.check_eq(game["startScene"], scenes["Level1"]["id"], "starts on it")
    ed.check(not (out / "scenes" / f"{scenes['Bonus']['id']}.jscn").exists(), "a left-out scene is not cooked")
    # an empty list is refused, naming the fix
    await ed.check_error("edit_build_profile", action="set", name="Levels", values={"scenes": []}, contains="the Scene List is empty")
    await ed.call("edit_build_profile", action="delete", name="Levels")


async def test_excluded_asset_referenced_by_a_scene_fails(ed: Editor):
    """AC6: a texture labelled full-only used by a shipped scene fails the build naming both; unused, it is left out"""
    from test_build_method import png_bytes
    await setup(ed)
    art = ed.project / "art" / "full" / "boss.png"
    art.parent.mkdir(parents=True, exist_ok=True)
    art.write_bytes(png_bytes(8, 8))
    await ed.call("sync_files")
    await ed.call("edit_asset_labels", action="add", assets=["art/full/boss.png"], labels=["full-only"])
    await ed.call("edit_build_profile", action="create", name="Lite", platform="linux", values={"exclude_labels": ["full-only"]})
    out = ed.scratch.root / "lite"
    # unused: absent from the build
    await build(ed, out, profile="Lite")
    ed.check(not any(p.name == "boss.png" for p in out.rglob("*")), "the excluded texture is not shipped")
    # used by a shipped scene: the build fails naming the scene and the asset
    await ed.call("open_scene", scene="Level1")
    await ed.call("create_entity", scene="Level1", name="Boss", type="sprite",
                  values={"sprite": {"width": 8, "height": 8}, "mesh": {"submeshes[0].material.baseColorTexture": "art/full/boss.png"}})
    await ed.call("save_project")
    r = await ed.call("build_project", profile="Lite", output_dir=str(ed.scratch.root / "lite2"), timeout_seconds=600, expect_error=True)
    ed.check_in("Scene Level1 uses art/full/boss.png, which Build Profile 'Lite' excludes (label full-only)", str(r))
    await ed.call("delete_entities", scene="Level1", entities=["Boss"])
    await ed.call("save_project")
    await ed.call("edit_build_profile", action="delete", name="Lite")


async def test_build_project_profile_conflicts(ed: Editor):
    """AC9: build_project and the CLI take the profile's platform; an argument that differs is refused"""
    await setup(ed)
    await ed.call("edit_build_profile", action="create", name="Demo", platform="linux")
    await ed.check_error("build_project", profile="Demo", platform="web", output_dir=str(ed.scratch.root / "x"),
                         contains="differs from Build Profile 'Demo', which builds for linux")
    await ed.check_error("build_project", profile="Nope", contains="no Build Profile 'Nope'")
    cli = await asyncio.to_thread(subprocess.run, harness.editor_command() + ["build", "--project", str(ed.project), "--profile", "Demo",
                                                                            "--method", "prebuilt", "--out", str(ed.scratch.root / "cli-demo")],
                                  capture_output=True, text=True, timeout=900)
    ed.check_in("profile: Demo", cli.stdout, f"stdout {cli.stdout[-2000:]} stderr {cli.stderr[-2000:]}")
    refused = await asyncio.to_thread(subprocess.run, harness.editor_command() + ["build", "--project", str(ed.project), "--profile", "Demo",
                                                                                "--platform", "web", "--out", str(ed.scratch.root / "cli-web")],
                                      capture_output=True, text=True, timeout=900)
    ed.check_eq(refused.returncode, 2, refused.stderr[-2000:])
    ed.check_in("differs from Build Profile 'Demo'", refused.stderr)
    await ed.call("edit_build_profile", action="delete", name="Demo")


async def test_active_profile_in_play(ed: Editor):
    """AC11: Play takes the active profile's name and defines; none active, the project's"""
    await setup(ed)
    await ed.call("edit_build_profile", action="create", name="Demo", platform="linux",
                  values={"product_name": "Box Demo", "defines": ["DEMO"], "scenes": ["scenes/Level1.scene"]})
    await ed.call("edit_build_profile", action="activate", name="Demo")
    await ed.call("play", action="start", scene="Level1")
    try:
        r = await ed.call("eval_lua", code="return {System.getAppName(), System.isDefined('DEMO'), System.getBuildProfile(), System.getBuildInfo().defines[1]}")
        ed.check_eq(r["values"][0], ["Box Demo", True, "Demo", "DEMO"])
        # a scene the profile leaves out still loads in Play, and says a build leaves it out
        await ed.console_since(None)
        await ed.call("eval_lua", code="SceneManager.loadScene('Bonus')")
        await ed.call("wait", frames=3)
        lines = await ed.console_since(limit=200)
        ed.check(any("Scene 'Bonus' is not in Build Profile 'Demo': a build leaves it out" in str(l) for l in lines), f"{lines}")
    finally:
        await ed.call("play", action="stop")
    await ed.call("edit_build_profile", action="activate", name=None)
    await ed.call("play", action="start", scene="Level1")
    try:
        r = await ed.call("eval_lua", code="return {System.getAppName(), System.isDefined('DEMO'), System.getBuildProfile()}")
        ed.check_eq(r["values"][0], ["Box", False, ""])
    finally:
        await ed.call("play", action="stop")
    await ed.call("edit_build_profile", action="delete", name="Demo")


async def wait_dialog(ed: Editor, title: str) -> dict:
    for _ in range(40):
        dialog = (await ed.call("editor_status")).get("dialog")
        if dialog and dialog.get("title") == title:
            return dialog
        await ui_input.frames(ed)
    ed.fail(f"expected {title}, got {dialog}")


async def test_build_settings_profile_pane(ed: Editor):
    """AC14: Add Build Profile, a Store Title over 30 (the counter's warning), Switch Profile, in Build Settings"""
    await setup(ed)
    await ed.call("run_command", id="file.buildSettings")
    await wait_dialog(ed, "Build Settings")
    try:
        await ed.call("respond_dialog", values={"new_profile_name": "Pane Demo", "new_profile_platform": "Android"})
        r = await ed.call("respond_dialog", choice="add_build_profile")
        ed.check((ed.project / PROFILES / "Pane Demo.buildprofile").is_file(), f"Add Build Profile wrote the file: {r}")
        ed.check_in("platform: android", (ed.project / PROFILES / "Pane Demo.buildprofile").read_text())
        await ed.call("respond_dialog", values={"build_profile": "Pane Demo"})
        await ed.call("respond_dialog", values={"profile_store": "google-play"})
        r = await ed.call("respond_dialog", values={"profile_store_title": "T" * 31})
        dialog = r.get("dialog") or (await ed.call("editor_status")).get("dialog")
        ed.check_in("W-STORE-TITLE-LENGTH", json.dumps(dialog), "the counter's warning")
        ed.check_in("storeTitle", (ed.project / PROFILES / "Pane Demo.buildprofile").read_text(), "each edit is saved")
        await ed.call("respond_dialog", choice="switch_profile")
        ed.check_eq((await ed.call("get_build_info"))["active_profile"], "Pane Demo")
    finally:
        await ed.call("respond_dialog", choice="cancel")
    await ed.call("edit_build_profile", action="activate", name=None)
    await ed.call("edit_build_profile", action="delete", name="Pane Demo")


async def test_edit_bundle(ed: Editor):
    """content-bundles R44, R48, R64: edit_bundle lists the implicit base first, creates and edits a bundle in one undo step
    each and refuses an edit that would stop it exporting, naming the fix; a scene's String Tables are a scene setting; the
    protection settings are settings keys"""
    await setup(ed)
    for entry in (await ed.call("edit_bundle", action="list"))["bundles"]:
        if not entry.get("implicit"):
            await ed.call("edit_bundle", action="delete", name=entry["name"])
    folder = ed.project / "EditorSettings" / "Bundles"

    listed = await ed.call("edit_bundle", action="list")
    base = listed["bundles"][0]
    ed.check_eq(base["name"], "base")
    ed.check("scenes/Bonus.scene" in [s["path"] for s in base["scenes"]], f"every scene starts in base: {base}")
    start = base["scenes"][0]["path"]

    # create: one file, one step; its scene leaves base
    r = await ed.call("edit_bundle", action="create", name="bonus",
                      values={"scenes": ["scenes/Bonus.scene"], "include_in_build": True, "data": [{"key": "title", "value": "BONUS"}]})
    ed.check_eq(r["files_written"], ["EditorSettings/Bundles/bonus.bundle"])
    ed.check_eq([s["path"] for s in r["values"]["scenes"]], ["scenes/Bonus.scene"])
    ed.check_eq(r["values"]["data"], [{"key": "title", "value": "BONUS"}])
    ed.check_eq(r["findings"], [])
    base = (await ed.call("edit_bundle", action="list"))["bundles"][0]
    ed.check("scenes/Bonus.scene" not in [s["path"] for s in base["scenes"]], f"base no longer holds it: {base}")
    await ed.call("undo", scope="project")
    ed.check(not (folder / "bonus.bundle").exists(), "undo removes the new file")
    await ed.call("redo", scope="project")
    ed.check((folder / "bonus.bundle").is_file(), "redo writes it again")

    # set: one step, undone to the bytes before
    before = (folder / "bonus.bundle").read_text()
    await ed.call("edit_bundle", action="set", name="bonus", values={"key": "own", "extra_paths": ["assets/bonus/**"]})
    ed.check_in("key: own", (folder / "bonus.bundle").read_text())
    await ed.call("undo", scope="project")
    ed.check_eq((folder / "bonus.bundle").read_text(), before, "undo restores the file")

    # refused edits name their fix and write nothing
    await ed.check_error("edit_bundle", action="set", name="bonus", values={"scenes": [start]}, contains="which belongs to base")
    await ed.check_error("edit_bundle", action="create", name="Bonus Two", contains='could be "bonus_two"')
    await ed.check_error("edit_bundle", action="create", name="base", contains="implicit bundle")
    await ed.check_error("edit_bundle", action="create", name="other", values={"scenes": ["scenes/Bonus.scene"]},
                         contains="also in bundle bonus")
    await ed.check_error("edit_bundle", action="set", name="bonus", values={"data": [{"key": "a", "value": "1"}, {"key": "a", "value": "2"}]},
                         contains="a is listed twice")
    ed.check_eq((folder / "bonus.bundle").read_text(), before, "a refused edit writes nothing")
    ed.check(not (folder / "other.bundle").exists(), "nor creates a file")

    # rename and delete: one step each
    await ed.call("edit_bundle", action="rename", name="bonus", new_name="bonus-level")
    ed.check((folder / "bonus-level.bundle").is_file() and not (folder / "bonus.bundle").exists(), "renamed")
    r = await ed.call("edit_bundle", action="get", name="bonus-level")
    ed.check_eq([s["path"] for s in r["values"]["scenes"]], ["scenes/Bonus.scene"])
    await ed.call("edit_bundle", action="delete", name="bonus-level")
    ed.check(not (folder / "bonus-level.bundle").exists(), "deleted")
    await ed.call("undo", scope="project")
    ed.check((folder / "bonus-level.bundle").is_file(), "undo puts it back")
    await ed.call("edit_bundle", action="delete", name="bonus-level")

    # R48: the scene's String Tables, set where its other settings are, undoable
    table = "assets/l10n/bonus.stringtable"
    await ed.call("edit_string_table", path=table, create={}, ops=[{"op": "set", "key": "bonus.title", "text": "Bonus"}])
    await ed.call("open_scene", scene="scenes/Bonus.scene")
    await ed.call("set_scene_settings", scene="Bonus", settings={"string_tables": [table]})
    got = await ed.call("get_scene_settings", scene="Bonus", names=["string_tables"])
    ed.check_eq(got["settings"]["string_tables"], [table])
    await ed.call("undo", scene="Bonus")
    got = await ed.call("get_scene_settings", scene="Bonus", names=["string_tables"])
    ed.check_eq(got["settings"]["string_tables"], [], "undo empties the list again")
    await ed.check_error("set_scene_settings", scene="Bonus", settings={"string_tables": ["scenes/Menu.scene"]},
                         contains="is not a String Table")

    # R64: settings keys the settings tools read and write
    keys = ["player.protect_content", "player.strip_lua_line_numbers", "player.bundles.apply_updates", "android.allowed_signing_certificates"]
    ed.check_eq((await ed.call("get_project_settings", keys=keys))["settings"],
                {"player.protect_content": False, "player.strip_lua_line_numbers": False, "player.bundles.apply_updates": "next_start",
                 "android.allowed_signing_certificates": []})
    await ed.check_error("set_project_settings", values={"android.allowed_signing_certificates": ["AB:CD"]}, contains="64 hex characters")
    await ed.call("set_project_settings", values={"player.protect_content": True, "player.bundles.apply_updates": "when_mounted"})
    ed.check_eq((await ed.call("get_project_settings", keys=["player.protect_content"]))["settings"], {"player.protect_content": True})
    await ed.call("set_project_settings", values={"player.protect_content": False, "player.bundles.apply_updates": "next_start"})


async def test_profile_runs_in_a_real_player(ed: Editor):
    """AC3, AC5 at runtime: the headless player of a profile's build reads its profile and defines, and a
    load of a left-out scene says it is not in this build. And a script instantiates a prefab the build
    names by its GUID (content-bundles R12: prefabs/<guid>.jpfb, game.json entries without an id)"""
    if os.environ.get("JASPER_SLOW_BUILD", "") in ("", "0"):
        skip("set JASPER_SLOW_BUILD=1 to build and run a real player (the run builds its prebuilt runtime once)")
    await build_cache.player_runtime(ed, "glcore", "release")
    async with Editor(create=True, name="Box Real", env=build_cache.player_env("glcore", "release")) as real:
        await real.call("tool_groups", enable=["shipping"])
        await real.call("create_scene", name="Menu", path="scenes/Menu.scene", close_previous=True, unsaved="discard", in_build=True)
        await real.call("create_scene", name="Bonus", path="scenes/Bonus.scene", in_build=True)
        await real.call("select_scene", scene="Menu")
        await real.call("create_entity", name="Coin", type="box")
        await real.call("create_prefab", scene="Menu", entity="Coin", path="prefabs/Coin.prefab")
        await real.call("create_entity", name="Probe", type="empty")
        await real.call("create_script", kind="lua", name="Probe", entity="Probe", content=(
            "local Probe = {}\nfunction Probe:start()\n"
            "    print('profile=' .. System.getBuildProfile() .. ' demo=' .. tostring(System.isDefined('DEMO')))\n"
            "    local coin = PrefabAsset.load('prefabs/Coin')\n"
            "    local made = GameObject.instantiate(coin)\n"
            "    print('prefab guid=' .. coin.guid .. ' made=' .. (made and made.name or 'nil'))\n"
            "    SceneManager.loadScene('Bonus')\nend\nreturn Probe\n"))
        await real.call("save_project")
        await real.call("edit_build_profile", action="create", name="Demo", platform="linux",
                        values={"defines": ["DEMO"], "scenes": ["scenes/Menu.scene"]})
        out = real.scratch.root / "real-demo"
        r = await real.call("build_project", profile="Demo", output_dir=str(out), timeout_seconds=900)
        real.check_eq(r["status"], "succeeded", f"{r}")
        run = await real.call("run_build", path=str(out), headless=True, quit_after=30, log_lines=200)
        log = "\n".join(run.get("log", [])) if isinstance(run.get("log"), list) else json.dumps(run)
        real.check_in("profile=Demo demo=true", log)
        coin = [p for p in json.loads((out / "game.json").read_text())["prefabs"] if p.get("name") == "prefabs/Coin"]
        real.check_eq(len(coin), 1, "game.json lists the prefab")
        real.check("id" not in coin[0], f"no id: {coin[0]}")
        real.check_eq(coin[0]["file"], f"prefabs/{coin[0]['guid']}.jpfb", "named after its GUID")
        real.check((out / coin[0]["file"]).is_file() or (out / "content.jpak").is_file(), f"{coin[0]['file']} ships")
        real.check_in(f"prefab guid={coin[0]['guid']} made=Coin", log)
        real.check_in("Scene 'Bonus' is not in this build (Build Profile 'Demo')", log)


BUNDLES = Path("EditorSettings") / "Bundles"


async def bundle_setup(ed: Editor) -> dict:
    """setup(), no bundle left by an earlier test, and on a GameObject of Bonus a script that builds a path at run
    time (line 3: W-BUNDLE-PATH-UNRESOLVED)"""
    scenes = await setup(ed)
    for entry in (await ed.call("edit_bundle", action="list"))["bundles"]:
        if not entry.get("implicit"):
            await ed.call("edit_bundle", action="delete", name=entry["name"])
    if not list(ed.project.rglob("BonusIcons.lua")):
        await ed.call("open_scene", scene="scenes/Bonus.scene")
        await ed.call("select_scene", scene="Bonus")
        await ed.call("create_entity", name="Icons", type="empty")
        await ed.call("create_script", kind="lua", name="BonusIcons", scene="Bonus", entity="Icons", content=(
            "local BonusIcons = {}\nfunction BonusIcons:start()\n    self.icon = tostring(self.name) .. \".png\"\nend\nreturn BonusIcons\n"))
        await ed.call("save_project")
    return scenes


def bundle_named(ed: Editor, info: dict, name: str) -> dict:
    found = [b for b in info.get("bundles", []) if b["name"] == name]
    ed.check(len(found) == 1, f"get_build_info lists bundle {name}: {[b['name'] for b in info.get('bundles', [])]}")
    return found[0] if found else {}


async def test_bundles_in_build_info(ed: Editor):
    """AC13, R13, R14, R44: get_build_info lists base first and each bundle with its computed contents (files with their
    reason, source sizes, what another bundle also holds), its warnings with script and line, and the findings that stop
    its export; bundle pages one bundle's files; an edit and its undo show at once. A project without bundles gets no
    bundles key (R7)."""
    await bundle_setup(ed)
    ed.check("bundles" not in await ed.call("get_build_info"), "no bundle defined: get_build_info says nothing of bundles")

    r = await ed.call("edit_bundle", action="create", name="bonus", values={"scenes": ["scenes/Bonus.scene"]})
    ed.check_in("get_build_info", r.get("next", ""), "edit_bundle says where its contents are read")
    info = await ed.call("get_build_info")
    ed.check_eq(info["bundles"][0]["name"], "base")
    ed.check("scenes/Bonus.scene" not in info["bundles"][0]["scenes"], f"base no longer holds Bonus: {info['bundles'][0]}")
    bonus = bundle_named(ed, info, "bonus")
    ed.check_eq(bonus["scenes"], ["scenes/Bonus.scene"])
    ed.check_eq(bonus["include_in_build"], False)
    ed.check_eq(bonus["errors"], [])
    ed.check(bonus["file_count"] >= 2 and bonus["bytes_estimate"] > 0, f"the scene and its script: {bonus}")
    ed.check(len(bonus["top_files"]) <= 5, "bounded")
    unresolved = [w for w in bonus["warnings"] if w["code"] == "W-BUNDLE-PATH-UNRESOLVED"]
    ed.check(len(unresolved) == 1 and unresolved[0]["file"].endswith("BonusIcons.lua") and unresolved[0]["line"] == 3,
             f"the path built at run time, with its script and line: {bonus['warnings']}")
    ed.check_eq(bonus["warning_count"], len(bonus["warnings"]))
    ed.check_eq(info["bundle_signing"]["key"], False)

    # bundle: one bundle's whole file list, each file with why it is there; files_from pages it
    page = (await ed.call("get_build_info", bundle="bonus"))["bundle_files"]
    ed.check_eq(page["bundle"], "bonus")
    ed.check_eq(page["total"], bonus["file_count"])
    scene = [f for f in page["files"] if f["path"] == "scenes/Bonus.scene"]
    ed.check(len(scene) == 1 and scene[0]["reason"] == "a scene of the bundle" and scene[0]["bytes"] > 0, f"{page['files']}")
    rest = (await ed.call("get_build_info", bundle="bonus", files_from=1))["bundle_files"]
    ed.check_eq((rest["from"], len(rest["files"])), (1, page["total"] - 1))
    await ed.check_error("get_build_info", bundle="nope", contains="No bundle 'nope'")

    # an edit is computed again at once, and so is its undo
    await ed.call("edit_bundle", action="set", name="bonus", values={"include_in_build": True})
    ed.check_eq(bundle_named(ed, await ed.call("get_build_info"), "bonus")["include_in_build"], True)
    await ed.call("undo", scope="project")
    ed.check_eq(bundle_named(ed, await ed.call("get_build_info"), "bonus")["include_in_build"], False)

    # R14: what stops an export names its fix
    await ed.call("edit_bundle", action="create", name="empty")
    empty = bundle_named(ed, await ed.call("get_build_info"), "empty")
    ed.check(any(e["code"] == "E-BUNDLE-DEFINITION" and "it has no scenes" in e["message"] for e in empty["errors"]), f"{empty}")
    await ed.call("edit_bundle", action="delete", name="empty")
    await ed.call("edit_bundle", action="delete", name="bonus")


async def test_build_project_bundle(ed: Editor):
    """R14, R43, R44: build_project bundle refuses, naming the fix, an unknown bundle, a source export, a run on a device, a
    bundle that cannot export, and a project without a signing key; with the key a person made (`bundle create-key`, which
    remembers the secret key file per user) it exports the bundle: its file, sizes and catalog."""
    await bundle_setup(ed)
    await ed.call("edit_bundle", action="create", name="bonus", values={"scenes": ["scenes/Bonus.scene"]})
    await ed.call("edit_bundle", action="create", name="empty")
    out = ed.scratch.root / "bundles-out"
    await ed.check_error("build_project", bundle="nope", output_dir=str(out), contains="No bundle 'nope': the project has base, bonus, empty")
    await ed.check_error("build_project", bundle="bonus", mode="source", output_dir=str(out), contains="drop mode source")
    await ed.check_error("build_project", bundle="bonus", run_device="auto", contains="A bundle is not a game")
    await ed.check_error("build_project", bundle="empty", output_dir=str(out), contains="Cannot export: bundle empty: it has no scenes")
    await ed.check_error("build_project", bundle="bonus", output_dir=str(out),
                         contains="No signing key: bundles cannot be exported. Only a person can make one")
    await ed.check_error("build_project", bundle="all", output_dir=str(out), contains="Cannot export: bundle empty")
    ed.check(not out.exists(), "a refused export writes nothing")
    await ed.call("edit_bundle", action="delete", name="empty")

    signing = ed.project / "EditorSettings" / "BundleSigning.yaml"
    secret = ed.scratch.root / "build-project-keys" / "game.jbkey"
    variables = {k: v for k, v in os.environ.items() if k != "JASPER_BUNDLE_SIGNING_KEY"}
    made = await asyncio.to_thread(subprocess.run, harness.editor_command() + ["bundle", "create-key", "--project", str(ed.project),
                                                                             "--secret", str(secret)],
                                   capture_output=True, text=True, timeout=300, env=variables)
    ed.check_eq(made.returncode, 0, f"stdout {made.stdout[-2000:]} stderr {made.stderr[-2000:]}")
    try:
        signing_info = (await ed.call("get_build_info"))["bundle_signing"]
        ed.check_eq(signing_info["key"], True, "the key shows at once")
        # R27, R64: the listed keys by id, the one that signs and whether this computer holds its secret
        ed.check_eq([(k["signs"], isinstance(k["secret_available"], bool), len(k["id"])) for k in signing_info["keys"]], [(True, True, 16)],
                    f"{signing_info}")
        ed.check_eq([(k["current"], len(k["id"])) for k in signing_info["content_keys"]], [(True, 32)], f"{signing_info}")
        exported = await build(ed, out, bundle="bonus", platform="linux")
        ed.check_eq([b["name"] for b in exported["bundles"]], ["bonus"])
        written = exported["bundles"][0]
        ed.check(Path(written["file"]).is_file() and Path(written["file"]).name == "bonus-linux-glcore.jbundle", f"{written}")
        ed.check_eq(written["download_bytes"], Path(written["file"]).stat().st_size)
        ed.check(written["unpacked_bytes"] > 0, f"{written}")
        ed.check(Path(written["catalog"]).is_file() and Path(written["catalog"]).name == "bundles-linux-glcore.jcatalog", f"{written}")
    finally:
        signing.unlink(missing_ok=True)
        await ed.call("edit_bundle", action="delete", name="bonus")


async def test_run_build_places_bundles(ed: Editor):
    """R44: run_build bundles copies .jbundle files into the run's data://bundles/ (a prebuilt player's: its working
    directory, the build's folder) and names that folder, in place of what an earlier run left; a game build names its
    protection level (R44, R58)"""
    await bundle_setup(ed)
    out = ed.scratch.root / "bundles-player"
    built = await build(ed, out)
    ed.check_eq(built.get("protection"), "none", "Protect Content is off")
    first = ed.scratch.root / "bonus-linux.jbundle"
    first.write_bytes(b"not a real bundle: the run only needs the file in place")
    r = await ed.call("run_build", path=str(out), bundles=[str(first)], seconds=2)
    ed.check_eq(r.get("bundles"), [(out / "bundles" / "bonus-linux.jbundle").as_posix()])
    ed.check_eq(r.get("bundles_folder"), (out / "bundles").as_posix(), "the result names the folder the player reads")
    ed.check_eq((out / "bundles" / "bonus-linux.jbundle").read_bytes(), first.read_bytes())
    r = await ed.call("run_build", path=str(out), bundles=[], seconds=2)
    ed.check_eq(r.get("bundles"), [])
    ed.check_eq(sorted(p.name for p in (out / "bundles").iterdir()), [], "the earlier run's file is gone")
    (ed.scratch.root / "notes.txt").write_text("x")
    await ed.check_error("run_build", path=str(out), bundles=[str(ed.scratch.root / "notes.txt")], contains="is not a .jbundle file")
    await ed.check_error("run_build", device="auto", bundles=[str(first)], contains="drop device")


async def test_build_settings_bundles_pane(ed: Editor):
    """R38, R39: Build Settings > Bundles through EditorModal: Add Bundle writes its file, a scene picked from Scenes In
    Build and Include In Build are saved (one undo step each), Build Bundle is greyed out without a signing key and says
    so, Create Key refuses a secret key file inside the project, and makes the key with one outside it"""
    await bundle_setup(ed)
    await ed.call("run_command", id="file.buildSettings")
    await wait_dialog(ed, "Build Settings")
    file = ed.project / BUNDLES / "pane-bonus.bundle"
    try:
        # selecting a bundle opens the Bundles tab, where Add Bundle is
        await ed.call("respond_dialog", values={"bundle": "base"})
        await ed.call("respond_dialog", values={"new_bundle_name": "pane-bonus"})
        await ed.call("respond_dialog", choice="add_bundle")
        ed.check(file.is_file(), "Add Bundle wrote the file")
        await ed.call("respond_dialog", values={"bundle": "pane-bonus"})
        await ed.call("respond_dialog", values={"bundle_add_scene": "scenes/Bonus.scene"})
        ed.check_in("scenes/Bonus.scene", file.read_text(), "the scene is saved")
        await ed.call("respond_dialog", values={"bundle_include_in_build": True})
        ed.check_in("includeInBuild: true", file.read_text())
        ed.check_in("No signing key: bundles cannot be exported", (await ed.call("editor_status"))["dialog"]["message"])
        await ed.check_error("respond_dialog", choice="ok", contains="Build Bundle is greyed out")
        await ed.call("respond_dialog", choice="create_key")
        d = await wait_dialog(ed, "Create Bundle Signing Key")
        ed.check_in("never accept another bundle", json.dumps(d), "the warning of R27")
        await ed.check_error("respond_dialog", values={"secret_key_file": str(ed.project / "bundle.jbundlekey")}, choice="ok",
                             contains="outside the project")
        # a file outside the project: the key is made, listed, and Build Bundle is no longer greyed out for it
        await ed.call("respond_dialog", values={"secret_key_file": str(ed.scratch.root / "pane-keys" / "game.jbkey")}, choice="ok")
        ed.check((ed.project / "EditorSettings" / "BundleSigning.yaml").is_file(), "Create Key listed the public key")
        ed.check((ed.scratch.root / "pane-keys" / "game.jbkey").is_file(), "and wrote the secret where it was asked to")
        d = await wait_dialog(ed, "Build Settings")
        ed.check("No signing key" not in d.get("message", ""), f"with a key the pane no longer says there is none: {d}")
    finally:
        await ed.call("respond_dialog", choice="cancel")
        (ed.project / "EditorSettings" / "BundleSigning.yaml").unlink(missing_ok=True)
    await ed.call("undo", scope="project")
    ed.check("includeInBuild" not in file.read_text(), "undo takes Include In Build back")
    await ed.call("edit_bundle", action="delete", name="pane-bonus")


async def test_bundles_export_and_ship(ed: Editor):
    """content-bundles AC2, AC3, R7, R8 to R14, R65, R11: with bundles defined and no key a build is unchanged; `build
    --bundle` writes a signed bundle of the bundle's content alone, the same bytes for the same stamp, and a catalog; each
    R14 failure names its cause; a player build of a project with a key ships base and its Include In Build bundle, with
    their manifests, and not the download-only one's files"""
    import hashlib
    import re
    from test_build_method import png_bytes
    scenes = await setup(ed)
    for entry in (await ed.call("edit_bundle", action="list"))["bundles"]:
        if not entry.get("implicit"):
            await ed.call("edit_bundle", action="delete", name=entry["name"])
    signing = ed.project / "EditorSettings" / "BundleSigning.yaml"
    if signing.exists():
        signing.unlink()
    jpak = Path(__file__).resolve().parents[2] / "jpak.py"
    secret = ed.scratch.root / "keys" / "game.jbkey"
    env = dict(os.environ, JASPER_BUNDLE_SIGNING_KEY=str(secret))

    async def cli(*args: str, code: int = 0, variables: dict | None = None) -> subprocess.CompletedProcess:
        run = await asyncio.to_thread(subprocess.run, harness.editor_command() + list(args), capture_output=True, text=True,
                                      timeout=900, env=variables or env)
        ed.check_eq(run.returncode, code, f"{args}: stdout {run.stdout[-3000:]} stderr {run.stderr[-3000:]}")
        return run

    async def export(name: str, out: Path, code: int = 0, variables: dict | None = None) -> subprocess.CompletedProcess:
        return await cli("build", "--project", str(ed.project), "--platform", "linux", "--bundle", name, "--stamp", "1000",
                         "--out", str(out), code=code, variables=variables)

    def files_of(root: Path) -> dict:
        return {p.relative_to(root).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
                for p in sorted(root.rglob("*")) if p.is_file() and p.name != "build-report.json"}

    # a texture each bundle uses alone, and one both use
    art = ed.project / "art" / "bundles"
    art.mkdir(parents=True, exist_ok=True)
    for name, rgb in (("bonus", (200, 40, 40)), ("level", (40, 200, 40)), ("shared", (40, 40, 200))):
        (art / f"{name}.png").write_bytes(png_bytes(8, 8, rgb))
    await ed.call("sync_files")
    for scene, textures in (("Bonus", ("bonus", "shared")), ("Level1", ("level", "shared"))):
        await ed.call("open_scene", scene=scene)
        for texture in textures:
            await ed.call("create_entity", scene=scene, name=f"Bundle_{texture}", type="sprite",
                          values={"sprite": {"width": 8, "height": 8}, "mesh": {"submeshes[0].material.baseColorTexture": f"art/bundles/{texture}.png"}})
    await ed.call("save_project")
    try:
        # R7: bundle files and no key leave a build as it was
        before = ed.scratch.root / "bundles-none"
        await build(ed, before, mode="player", platform="linux")
        await ed.call("edit_bundle", action="create", name="bonus", values={"scenes": ["scenes/Bonus.scene"], "include_in_build": True})
        await ed.call("edit_bundle", action="create", name="level", values={"scenes": ["scenes/Level1.scene"]})
        unkeyed = ed.scratch.root / "bundles-unkeyed"
        result = await build(ed, unkeyed, mode="player", platform="linux")
        ed.check_eq(files_of(unkeyed), files_of(before), "no key: the same files, byte for byte")
        ed.check(not (unkeyed / "bundles").exists(), f"no bundle manifests without a key: {result}")

        # R14: no signing key
        out = ed.scratch.root / "bundle-out"
        run = await export("level", out, code=1)
        ed.check_in("the project has no bundle signing key", run.stderr)
        run = await cli("bundle", "create-key", "--project", str(ed.project))
        key_id = re.search(r"^key: (\w+)$", run.stdout, re.M).group(1)
        ed.check(signing.is_file() and secret.is_file(), "the public key in the project, the secret outside it")
        ed.check("seed" not in signing.read_text(), "no secret in the project")
        run = await export("level", out, code=1, variables=dict(os.environ, JASPER_BUNDLE_SIGNING_KEY=str(secret) + ".gone"))
        ed.check_in("does not exist", run.stderr)

        # AC3: the bundle holds its scenes and their files, and nothing of the others'
        run = await export("level", out)
        bundle = out / "level-linux-glcore.jbundle"
        ed.check(bundle.is_file(), run.stdout)
        ed.check((out / "bundles-linux-glcore.jcatalog").is_file(), "the catalog")
        listing = await asyncio.to_thread(subprocess.run, [sys.executable, "-I", str(jpak), "list", str(bundle)], capture_output=True, text=True)
        ed.check_eq(listing.returncode, 0, listing.stderr)
        entries = {line.split()[-1] for line in listing.stdout.splitlines() if len(line.split()) == 5}
        extracted = ed.scratch.root / "bundle-extracted"
        run = await cli("bundle", "info", str(bundle), "--project", str(ed.project), "--extract", str(extracted))
        ed.check_in(f"signature: valid (key {key_id})", run.stdout)
        manifest = json.loads((extracted / "bundle.json").read_text())
        ed.check_eq(set(manifest["files"]), entries - {"bundle.json"}, "the manifest lists every entry of the pack")
        ed.check_eq(sorted(s["name"] for s in manifest["scenes"]), ["Hud", "Level1"])
        ed.check("startScene" not in manifest and "scenes" not in manifest["settings"], "only base carries the start scene")
        ed.check_eq(manifest["buildStamp"], 1000)
        for scene in ("Menu", "Bonus"):
            ed.check(f"scenes/{scenes[scene]['id']}.jscn" not in entries, f"{scene} is not in the bundle: {sorted(entries)}")
        for scene in ("Level1", "Hud"):
            ed.check(f"scenes/{scenes[scene]['id']}.jscn" in entries, f"{scene} is in it")
        ed.check(not any(e == "game.json" or e.startswith("licenses/") for e in entries), f"no player files: {sorted(entries)}")
        named = set(entries)
        for index in extracted.glob("assets/je-cooked/*/index.json"):
            named |= set(json.loads(index.read_text()).get("textures", {}))
        ed.check(any("level.png" in n for n in named) and any("shared.png" in n for n in named), f"its textures: {sorted(named)}")
        ed.check(not any("bonus.png" in n for n in named), f"not another bundle's: {sorted(named)}")
        # R10: the same stamp, the same bytes
        again = ed.scratch.root / "bundle-again"
        await export("level", again)
        ed.check_eq((again / bundle.name).read_bytes(), bundle.read_bytes(), "the same stamp gives the same bytes")

        # R14: a scene in two bundles, a scene not in Scenes In Build, a missing asset, an excluded file
        folder = ed.project / "EditorSettings" / "Bundles"
        (folder / "dup.bundle").write_text((folder / "bonus.bundle").read_text().replace("includeInBuild: true\n", ""))
        run = await export("dup", out, code=1)
        ed.check_in("a scene belongs to one bundle", run.stderr)
        (folder / "dup.bundle").unlink()
        # (a bundle is made of a scene in the build; the scene then leaves the build)
        await ed.call("create_scene", name="Extra", path="scenes/Extra.scene", in_build=True)
        await ed.call("save_project")
        await ed.call("edit_bundle", action="create", name="extra", values={"scenes": ["scenes/Extra.scene"]})
        await ed.call("edit_build_scenes", action="remove", scene="scenes/Extra.scene")
        await ed.call("save_project")
        run = await export("extra", out, code=1)
        ed.check_in("not in Scenes In Build", run.stderr)
        await ed.call("edit_bundle", action="delete", name="extra")
        await ed.call("set_project_settings", values={"player.exclude_from_build": ["art/bundles/level.png"]})
        await ed.call("save_project")
        run = await export("level", out, code=1)
        ed.check_in("Exclude From Build (art/bundles/level.png) leaves it out", run.stderr)
        await ed.call("set_project_settings", values={"player.exclude_from_build": []})
        (art / "gone.png").write_bytes(png_bytes(8, 8))
        await ed.call("sync_files")
        await ed.call("open_scene", scene="Level1")
        await ed.call("create_entity", scene="Level1", name="Bundle_gone", type="sprite",
                      values={"sprite": {"width": 8, "height": 8}, "mesh": {"submeshes[0].material.baseColorTexture": "art/bundles/gone.png"}})
        await ed.call("save_project")
        for leftover in (art / "gone.png", art / "gone.png.meta"):
            leftover.unlink(missing_ok=True)
        run = await export("level", out, code=1)
        ed.check_in("which bundle 'level' needs", run.stderr)
        await ed.call("delete_entities", scene="Level1", entities=["Bundle_gone"])
        await ed.call("save_project")

        # R11: a player build ships base and the Include In Build bundle, stored once, with their manifests
        shipped = ed.scratch.root / "bundles-keyed"
        result = await build(ed, shipped, mode="player", platform="linux")
        index = json.loads((shipped / "bundles" / "index.json").read_text())
        ed.check_eq(index["bundles"], ["base", "bonus"], f"{result}")
        ed.check_eq([k["id"] for k in index["publicKeys"]], [key_id])
        ed.check(not (shipped / "bundles" / "level.json").exists(), "no manifest of a download-only bundle")
        game = json.loads((shipped / "game.json").read_text())
        ed.check_eq(sorted(s["name"] for s in game["scenes"]), ["Bonus", "Menu"])
        names = set(files_of(shipped))
        for index_file in shipped.glob("assets/je-cooked/*/index.json"):
            names |= set(json.loads(index_file.read_text()).get("textures", {}))
        ed.check(any("bonus.png" in n for n in names) and any("shared.png" in n for n in names), f"{sorted(names)}")
        ed.check(not any("level.png" in n for n in names), f"the download-only bundle's own files stay out: {sorted(names)}")
        for name in ("base", "bonus"):
            embedded = json.loads((shipped / "bundles" / f"{name}.json").read_text())
            ed.check_eq(embedded["buildStamp"], index["stamp"])
            ed.check_eq(embedded["shaderLanguage"], "glsl410", f"{name}: the prebuilt build's backend")
            for path, file in embedded["files"].items():
                ed.check((shipped / path).is_file() and file["method"] == "store", f"{name}: {path}")
        ed.check_in("bundles/index.json", json.loads((shipped / "content-manifest.json").read_text())["files"])

        # R11 on the Compile route (a desktop or Android Compile build stages the same content): a source
        # export's content folder ships base and the Include In Build bundle, stored once, with their manifests
        source = ed.scratch.root / "bundles-source"
        job = await ed.call("build_project", mode="source", output_dir=str(source), platform="linux", backends=["opengl"],
                            overwrite=True, timeout_seconds=900)
        ed.check_eq(job["status"], "succeeded", f"{job.get('message')}")
        project_root = source / "project"
        content = project_root / "content"
        index = json.loads((content / "bundles" / "index.json").read_text())
        ed.check_eq(index["bundles"], ["base", "bonus"])
        ed.check_eq([k["id"] for k in index["publicKeys"]], [key_id])
        ed.check(not (content / "bundles" / "level.json").exists(), "no manifest of a download-only bundle")
        ed.check_eq(sorted(s["name"] for s in json.loads((content / "game.json").read_text())["scenes"]), ["Bonus", "Menu"])
        ed.check(not (content / "scenes" / f"{scenes['Level1']['id']}.jscn").exists(), "the download-only scene is not cooked")
        names = {p.relative_to(project_root).as_posix() for p in (project_root / "assets").rglob("*") if p.is_file()}
        for index_file in (project_root / "assets").glob("je-cooked/*/index.json"):
            names |= set(json.loads(index_file.read_text()).get("textures", {}))
        ed.check(any("bonus.png" in n for n in names) and not any("level.png" in n for n in names), f"{sorted(names)}")
        for name in ("base", "bonus"):
            embedded = json.loads((content / "bundles" / f"{name}.json").read_text())
            # its shaders are in the binary, compiled for whichever backend: no language to check
            ed.check_eq(embedded["shaderLanguage"], "", f"{name}: a source export names no shader language")
            for path in embedded["files"]:
                ed.check((content / path).is_file() or (project_root / path).is_file(), f"{name}: {path} ships")
    finally:
        for entry in (await ed.call("edit_bundle", action="list"))["bundles"]:
            if not entry.get("implicit"):
                await ed.call("edit_bundle", action="delete", name=entry["name"])
        for leftover in (signing, ed.project / "EditorSettings" / "Bundles" / "dup.bundle", ed.project / "EditorSettings" / "Bundles" / "extra.bundle"):
            leftover.unlink(missing_ok=True)
        await ed.call("set_project_settings", values={"player.exclude_from_build": []})
        for scene, textures in (("Bonus", ("bonus", "shared")), ("Level1", ("level", "shared", "gone"))):
            await ed.call("open_scene", scene=scene)
            for texture in textures:
                await ed.call_raw("delete_entities", {"scene": scene, "entities": [f"Bundle_{texture}"]})
        await ed.call("save_project")


async def bundle_key_and_export(ed: Editor, name: str) -> Path:
    """a signing key made as a person makes it (`bundle create-key`), and `name` exported for linux into the Play data
    folder's bundles/ (data://bundles/ in Play)"""
    secret = ed.scratch.root / "play-keys" / "game.jbkey"
    variables = {k: v for k, v in os.environ.items() if k != "JASPER_BUNDLE_SIGNING_KEY"}
    made = await asyncio.to_thread(subprocess.run, harness.editor_command() + ["bundle", "create-key", "--project", str(ed.project),
                                                                             "--secret", str(secret)],
                                   capture_output=True, text=True, timeout=300, env=variables)
    ed.check_eq(made.returncode, 0, f"stdout {made.stdout[-2000:]} stderr {made.stderr[-2000:]}")
    exported = await build(ed, ed.scratch.root / "play-bundles", bundle=name, platform="linux")
    file = Path(exported["bundles"][0]["file"])
    folder = ed.project / ".jasperengine" / "user" / "rundata" / "bundles"
    folder.mkdir(parents=True, exist_ok=True)
    (folder / file.name).write_bytes(file.read_bytes())
    return folder / file.name


async def bundle_play_cleanup(ed: Editor, placed: list[Path]) -> None:
    for file in placed:
        file.unlink(missing_ok=True)
    (ed.project / "EditorSettings" / "BundleSigning.yaml").unlink(missing_ok=True)
    (ed.project / ".jasperengine" / "user" / "bundles.yaml").unlink(missing_ok=True)
    (ed.project / ".jasperengine" / "bundle-play-trace.json").unlink(missing_ok=True)
    for entry in (await ed.call("edit_bundle", action="list"))["bundles"]:
        if not entry.get("implicit"):
            await ed.call("edit_bundle", action="delete", name=entry["name"])


async def lua_later(ed: Editor, code: str, result: str) -> object:
    """runs `code` in the game's next frame (the game's own work, as a scene script's) and returns the global `result`
    once the code set it"""
    await ed.call("eval_lua", code=f"_G.{result} = nil Timer.nextFrame(function() {code} end)")
    r = await ed.call_raw("wait", {"until": f"_G.{result} ~= nil", "timeout_seconds": 60})
    ed.check(not r.is_error, f"the game ran it: {r.text}")
    return (await ed.call("eval_lua", code=f"return _G.{result}"))["values"][0]


async def test_bundle_simulate_not_installed_in_play(ed: Editor):
    """AC13, R40: in Play with Simulate Not Installed (per user, edit_bundle simulate_not_installed) the bundle is not
    listed, its scene fails to load with the player's error and a file only it holds does not open, naming the bundle;
    after the game mounts a signed .jbundle of it from data://bundles/ (verified for real) it is listed, its scene loads
    and the file opens. Stop resets it: the next Play has it not installed again. Without the toggle every bundle is
    listed as the project's content."""
    await bundle_setup(ed)
    await ed.call("edit_bundle", action="create", name="bonus", values={"scenes": ["scenes/Bonus.scene"], "data": [{"key": "title", "value": "Bonus Round"}]})
    placed: list[Path] = []
    try:
        placed.append(await bundle_key_and_export(ed, "bonus"))
        only_bonus = next(ed.project.rglob("BonusIcons.lua")).relative_to(ed.project).as_posix()
        names = "local n = {} for _, b in ipairs(Bundles.list()) do n[#n + 1] = b.name .. ':' .. b.source end return n"

        # the toggle is the user's, not the project's: no bundle file changes, no undo step
        before = (ed.project / BUNDLES / "bonus.bundle").read_text()
        r = await ed.call("edit_bundle", action="set", name="bonus", simulate_not_installed=True)
        ed.check_eq(r["simulate_not_installed"], True)
        ed.check_in("data://bundles/", r.get("next", ""), "says how the game gets it back")
        ed.check_eq((ed.project / BUNDLES / "bonus.bundle").read_text(), before)
        ed.check_in("bonus", (ed.project / ".jasperengine" / "user" / "bundles.yaml").read_text())
        ed.check_eq((await ed.call("edit_bundle", action="get", name="bonus"))["simulate_not_installed"], True)
        await ed.check_error("edit_bundle", action="set", name="base", simulate_not_installed=True, contains="base is always installed")
        ed.check_eq(bundle_named(ed, await ed.call("get_build_info"), "bonus")["simulate_not_installed"], True)

        await ed.call("play", action="start", scene="Menu")
        try:
            ed.check_eq((await ed.call("eval_lua", code=names))["values"][0], ["base:embedded"])
            ed.check_eq((await ed.call("eval_lua", code="return Bundles.get('bonus') == nil"))["values"][0], True)
            await ed.console_since(None)
            ed.check_eq(await lua_later(ed, "_G.loaded = SceneManager.loadScene('Bonus')", "loaded"), False)
            opened = await lua_later(ed, f"local d = Data() _G.code = d:open('{only_bonus}')", "code")
            ed.check(opened != 0, f"a file only bonus holds does not open: {opened}")
            lines = [str(line.get("message")) for line in await ed.console_since(limit=200)]
            ed.check(any("SceneManager: scene 'Bonus' not found" in line for line in lines), f"the player's error: {lines}")
            ed.check(any(f"{only_bonus} is in bundle 'bonus', which is not installed" in line for line in lines), f"{lines}")

            # a file of another name than the folder's is refused naming the fix; the real one mounts
            bad = await lua_later(ed, "Bundles.mount('data://elsewhere/x.jbundle', function(r, e) _G.mountError = e.code end)", "mountError")
            ed.check_eq(bad, "not_in_bundle_directory")
            mounted = await lua_later(ed, f"Bundles.mount('data://bundles/{placed[0].name}', function(r, e) "
                                          "_G.mounted = r and table.concat(r.activated, ',') or ('error ' .. e.code .. ': ' .. e.message) end)",
                                      "mounted")
            ed.check_eq(mounted, "bonus")
            ed.check_eq((await ed.call("eval_lua", code=names))["values"][0], ["base:embedded", "bonus:file"])
            ed.check_eq((await ed.call("eval_lua", code="return Bundles.get('bonus').data.title"))["values"][0], "Bonus Round")
            ed.check_eq(await lua_later(ed, f"local d = Data() _G.code = d:open('{only_bonus}')", "code"), 0)
            ed.check_eq(await lua_later(ed, "_G.loaded = SceneManager.loadScene('Bonus')", "loaded"), True)
            r = await ed.call_raw("wait", {"until": "SceneManager.currentSceneName == 'Bonus'", "timeout_seconds": 60})
            ed.check(not r.is_error, f"the scene loads from the project: {r.text}")
        finally:
            await ed.call("play", action="stop")

        # Stop resets the simulated mount; the file stays in the project's Play data
        await ed.call("play", action="start", scene="Menu")
        try:
            ed.check_eq((await ed.call("eval_lua", code=names))["values"][0], ["base:embedded"])
        finally:
            await ed.call("play", action="stop")
        ed.check(placed[0].is_file(), "data:// is kept between Play sessions")

        await ed.call("edit_bundle", action="set", name="bonus", simulate_not_installed=False)
        await ed.call("play", action="start", scene="Menu")
        try:
            ed.check_eq((await ed.call("eval_lua", code=names))["values"][0], ["base:embedded", "bonus:embedded"])
        finally:
            await ed.call("play", action="stop")
    finally:
        await bundle_play_cleanup(ed, placed)


async def test_bundle_play_trace(ed: Editor):
    """AC13, R41: a file a bundle's scene opens through a path the analysis cannot see (computed in full) is listed after
    Stop in the Console and in get_build_info's play_trace_missing of that bundle, kept in .jasperengine/; Build Settings >
    Bundles > Warnings > Add To Extra Paths adds it (one undo step) and the entry goes"""
    await bundle_setup(ed)
    await ed.call("edit_bundle", action="create", name="bonus", values={"scenes": ["scenes/Bonus.scene"]})
    secret = ed.project / "bonusdata" / "secret.txt"
    secret.parent.mkdir(parents=True, exist_ok=True)
    secret.write_text("only the bonus scene reads this")
    await ed.call("sync_files")
    try:
        ed.check("play_trace_missing" not in bundle_named(ed, await ed.call("get_build_info"), "bonus"), "nothing traced yet")
        await ed.call("play", action="start", scene="Menu")
        try:
            ed.check_eq(await lua_later(ed, "_G.loaded = SceneManager.loadScene('Bonus')", "loaded"), True)
            r = await ed.call_raw("wait", {"until": "SceneManager.currentSceneName == 'Bonus'", "timeout_seconds": 60})
            ed.check(not r.is_error, f"{r.text}")
            # the path exists only at run time: no literal or pattern of any script names it
            ed.check_eq(await lua_later(ed, "local d = Data() _G.code = d:open(string.reverse('txt.terces/atadsunob'))", "code"), 0)
            await ed.console_since(None)
        finally:
            await ed.call("play", action="stop")
        lines = [str(line.get("message")) for line in await ed.console_since(limit=200)]
        warned = [line for line in lines if line.startswith("Play trace: bundle 'bonus' opened")]
        ed.check(len(warned) == 1 and "bonusdata/secret.txt" in warned[0], f"one warning for the bundle: {lines}")
        bonus = bundle_named(ed, await ed.call("get_build_info"), "bonus")
        traced = bonus.get("play_trace_missing", [])
        ed.check_in({"path": "bonusdata/secret.txt", "scene": "Bonus", "extra_path": "bonusdata/secret.txt"}, traced)
        ed.check_eq(bonus.get("play_trace_missing_count"), len(traced), f"{traced}")
        index = [entry["path"] for entry in traced].index("bonusdata/secret.txt")
        ed.check_in("bonusdata/secret.txt", (ed.project / ".jasperengine" / "bundle-play-trace.json").read_text(), "kept for later sessions")
        base = bundle_named(ed, await ed.call("get_build_info"), "base")
        ed.check("play_trace_missing" not in base, f"the menu opened nothing base lacks: {base}")

        await ed.call("run_command", id="file.buildSettings")
        await wait_dialog(ed, "Build Settings")
        try:
            await ed.call("respond_dialog", values={"bundle": "bonus"})
            await ed.call("respond_dialog", choice=f"bundle_add_to_extra_paths_{index}")
        finally:
            await ed.call("respond_dialog", choice="cancel")
        ed.check_in("bonusdata/secret.txt", (ed.project / BUNDLES / "bonus.bundle").read_text(), "Add To Extra Paths saved the path")
        after = [entry["path"] for entry in bundle_named(ed, await ed.call("get_build_info"), "bonus").get("play_trace_missing", [])]
        ed.check("bonusdata/secret.txt" not in after, f"the bundle holds it now: {after}")
        await ed.call("undo", scope="project")
        again = [entry["path"] for entry in bundle_named(ed, await ed.call("get_build_info"), "bonus").get("play_trace_missing", [])]
        ed.check_in("bonusdata/secret.txt", again, "undo brings the entry back")
    finally:
        secret.unlink(missing_ok=True)
        await bundle_play_cleanup(ed, [])
