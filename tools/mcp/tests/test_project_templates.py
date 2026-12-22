"""S42 AC10 (docs/specs/S42-pixel-art-mode.md R21): the built-in 2D Pixel Art template. create_project
{template: "2d-pixel-art"} makes a project that check_pixel_art finds clean (0 FAIL, 0 WARN); in Play at
Pixel Scale 1x the Game view shows the 320x180 base image pixel for pixel as a CPU reference composes
it (S41 AC4's method): the scene's background with the 16x16 player blitted at its position.

A new project (mcp --create or any built-in template) starts its scenes with the 2D sweeps Continuous Chains
and Continuous Pairs on; an old project keeps them off (docs/specs/physics2d-new-scene-defaults.md).
"""

from __future__ import annotations

import shutil
from pathlib import Path

import pngdiff
from harness import REPO, Editor

CI = True
TIMEOUT = 900
EDITOR = {"create": True, "name": "Templates", "xvfb": "harness"}


def rgba_at(rgba: bytes, width: int, x: int, y: int) -> tuple:
    i = (y * width + x) * 4
    return tuple(rgba[i:i + 4])


async def test_pixel_art_template_is_clean_and_pixel_exact(ed: Editor):
    target = ed.scratch.root / "PixelGame"
    await ed.call("create_project", path=str(target), name="Pixel Game", template="2d-pixel-art", unsaved="discard")
    await open_at(ed, target)
    templates = await ed.call("list_project_templates")
    entry = [t for t in templates["templates"] if t["id"] == "2d-pixel-art"]
    ed.check(entry and entry[0]["category"] == "Core", f"listed in Core: {entry}")

    result = await ed.call("check_pixel_art")
    ed.check_eq(result["verdict"], "clean", f"the template is clean: {[f['key'] for f in result['findings']]}")
    ed.check_eq(result["counts"]["warn"], 0, "0 WARN")
    ed.check(result["project"]["mode"] is True and result["project"]["base_resolution"] == [320, 180], f"{result['project']}")

    await ed.call("configure_game_view", resolution="1280x720", pixel_scale=1)
    await ed.call("play", action="start", fixed_fps=60, timeout_seconds=300)
    try:
        shot = await ed.screenshot(view="game", max_width=0)
    finally:
        await ed.call("play", action="stop")
        await ed.call("configure_game_view", pixel_scale=0)
    width, height, rgba = pngdiff.decode(shot)
    # the base image at 1:1 in the middle of the view, bars around
    x0, y0 = (width - 320) // 2, (height - 180) // 2
    background = rgba_at(rgba, width, x0 + 2, y0 + 2)
    player_w, player_h, player_rgba = pngdiff.decode((target / "assets" / "sprites" / "player.png").read_bytes())
    # the reference: background, and the player's texels at (152, 82) from the bottom-left (y up)
    px, py = 152, 180 - 82 - player_h
    diffs = 0
    for y in range(180):
        for x in range(320):
            expected = background
            if px <= x < px + player_w and py <= y < py + player_h:
                texel = rgba_at(player_rgba, player_w, x - px, y - py)
                # the import's Alpha Clip at 0.5: opaque from 128 up, transparent below
                if texel[3] >= 128:
                    expected = texel
            got = rgba_at(rgba, width, x0 + x, y0 + y)
            if got[:3] != expected[:3]:
                diffs += 1
    ed.check_eq(diffs, 0, "the 1x frame equals the CPU reference, pixel for pixel")


SWEEPS = ["physics_2d_continuous_chains", "physics_2d_continuous_pairs"]
NEW_SCENES = ["physics2d.new_scene_continuous_chains", "physics2d.new_scene_continuous_pairs"]


async def open_at(ed: Editor, target: Path) -> None:
    # create_project and open_project both wait for the switch to finish.
    status = await ed.call("editor_status")
    ed.check_eq(Path(status["project"]["path"]).resolve(), target.resolve(), f"the editor did not open {target}")


async def sweeps(ed: Editor, scene=None) -> list:
    args = {"names": SWEEPS}
    if scene is not None:
        args["scene"] = scene
    got = (await ed.call("get_scene_settings", **args))["settings"]
    return [bool(got.get(name, False)) for name in SWEEPS]


async def check_project(ed: Editor, what: str, on: bool) -> None:
    project = (await ed.call("get_project_settings", keys=NEW_SCENES))["settings"]
    ed.check_eq([project[k] for k in NEW_SCENES], [on, on], f"{what}: Project Settings > Physics 2D > New Scenes")
    ed.check_eq(await sweeps(ed), [on, on], f"{what}: the scene it opens with")
    made = (await ed.call("create_scene", name="Made Later", type="2d"))["scene"]["id"]
    ed.check_eq(await sweeps(ed, made), [on, on], f"{what}: a scene made in it")


async def runtime_scene_sweeps(ed: Editor) -> list:
    # a scene a game script makes in Play (Lua Scene())
    await ed.call("play", action="start", fixed_fps=60, auto_pause=True)
    try:
        await ed.call("wait", frames=5)
        got = (await ed.call("eval_lua", code="local s = Scene(); return s.physics2DContinuousChains, s.physics2DContinuousPairs"))["values"]
    finally:
        await ed.call("play", action="stop")
    return [bool(v) for v in got]


# Owner decision 2026-12-05 (docs/specs/physics2d-new-scene-defaults.md): a new project, made by
# `mcp --create` or from any built-in template, has Continuous Chains and Continuous Pairs on in the
# scene it starts with and in every scene made in it; an old project (a committed fixture, no
# physics2DNewScenes) keeps them off in its scenes and in the scenes made in it. Red: main before it
async def test_new_projects_start_their_scenes_with_both_sweeps(ed: Editor):
    await check_project(ed, "mcp --create", True)
    ed.check_eq(await runtime_scene_sweeps(ed), [True, True], "mcp --create: a scene a script makes in Play")
    templates = [t["id"] for t in (await ed.call("list_project_templates"))["templates"] if t.get("category") == "Core"]
    ed.check(len(templates) >= 5, f"the built-in templates: {templates}")
    for template in templates:
        target = ed.scratch.root / f"FromTemplate-{template}"
        await ed.call("create_project", path=str(target), name=f"From {template}", template=template, unsaved="discard")
        await open_at(ed, target)
        await check_project(ed, f"template {template}", True)

    old = ed.scratch.root / "OldProject"
    shutil.copytree(REPO / "tools" / "fixtures" / "html-ui", old)
    ed.check("physics2DNewScenes" not in (old / "project.yaml").read_text(), "the fixture is from before the setting")
    await ed.call("open_project", path=str(old), unsaved="discard")
    await open_at(ed, old)
    await check_project(ed, "an old project", False)
    ed.check_eq(await runtime_scene_sweeps(ed), [False, False], "an old project: a scene a script makes in Play")
