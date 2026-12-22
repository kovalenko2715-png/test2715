"""A screenshot never shows a stand-in for a texture still loading.

A mesh whose texture is still loading draws without it (the texture before, or a stand-in). The editor's
screenshot (and the player's waited capture, and Engine::areScenesLoaded, the ready line) wait
until no texture is loading; past the call's timeout_seconds the screenshot fails and names the
loads (it used to shoot whatever was there after 6 s). A contact sheet waits likewise for the sprite
it measures (it framed a 1 px point). JASPER_TEXTURE_LOAD_DELAY_MS holds every async texture decode
of this editor that long.
"""

from __future__ import annotations

import pngdiff
from harness import Editor

CI = True
DELAY_MS = 10000
EDITOR = {"create": True, "name": "Screenshot Waits", "env": {"JASPER_TEXTURE_LOAD_DELAY_MS": str(DELAY_MS)}}

DISPLAY = {"show_grid_3d": False, "hide_light_icons": True, "hide_selection_outline": True,
           "hide_camera_view": True, "hide_sound_icons": True}
S: dict = {}


def write_image(ed: Editor, name: str, rgb: tuple) -> str:
    path = f"assets/textures/{name}.png"
    (ed.project / "assets" / "textures").mkdir(parents=True, exist_ok=True)
    (ed.project / path).write_bytes(pngdiff.encode(32, 32, bytes([*rgb, 255]) * 32 * 32))
    return path


def share_near(img, rgb: tuple, tol: int = 60) -> float:
    """The share of the image's centre quarter in the hue of `rgb` (its strongest channel well
    above the others, whatever the lighting)"""
    width, height, _ = img
    w, h, rgba = pngdiff.crop(img, width * 3 // 8, height * 3 // 8, width // 4, height // 4)
    strong = max(range(3), key=lambda c: rgb[c])
    hits = sum(1 for i in range(0, len(rgba), 4)
               if all(rgba[i + strong] >= rgba[i + c] + tol for c in range(3) if c != strong))
    return hits / max(1, w * h)


async def shoot(ed: Editor, view: str, timeout_seconds: float = 120):
    r = await ed.call_raw("screenshot", {"view": view, "scene": S["scene"], "max_width": 256, "timeout_seconds": timeout_seconds},
                          timeout=300)
    ed.check(not r.is_error and r.images, f"the {view} screenshot: {r.text[:600]}")
    return pngdiff.decode(r.images[0][0]), r.images[0][0]


IMAGES = {"warm-red": (230, 30, 30), "slow-green": (30, 200, 30), "slow-blue": (30, 30, 230), "slow-red": (230, 30, 30)}


async def set_texture(ed: Editor, name: str) -> None:
    """The box's base colour texture, from Lua as a game sets it: an image cooked in the setup and
    never loaded before, so its load (in the background) is held DELAY_MS"""
    await ed.call("eval_lua", code=f"object('Box', 'Mesh'):setTexture('assets/textures/{name}.png') return true",
                  allow_edit_mode=True)


async def test_setup(ed: Editor):
    """A box both views look at, drawn once with a texture (its shaders made): from then on a new
    texture is the only thing a screenshot can wait for"""
    S["scene"] = (await ed.call("create_scene", name="SlowTextures", type="3D", path="scenes/SlowTextures"))["scene"]["id"]
    S["box"] = (await ed.call("create_entity", scene=S["scene"], type="box", name="Box"))["entity_id"]
    camera = (await ed.call("create_entity", scene=S["scene"], type="camera", name="Camera"))["entity_id"]
    await ed.call("set_main_camera", scene=S["scene"], entity=camera)
    await ed.call("set_transform", scene=S["scene"], entity=camera, position=[0.4, 0.5, 1.6])
    await ed.call("set_properties", scene=S["scene"], entity=camera, values={"camera": {"useTarget": True, "target": [0, 0, 0]}})
    await ed.call("select_entities", scene=S["scene"], entities=[])
    await ed.call("set_scene_camera", scene=S["scene"], position=[0.4, 0.5, 1.6], target=[0, 0, 0], display=DISPLAY)
    # every image written and cooked now: no file event, hot reload or cook swap-in later reads
    # one of them besides the load under test
    paths = [write_image(ed, name, rgb) for name, rgb in IMAGES.items()]
    await ed.call("sync_files")
    cooked = await ed.call("reimport_textures", paths=paths, platforms=["desktop"], wait=True, timeout_s=600)
    ed.check(not cooked["timed_out"], f"the images cooked: {cooked}")
    await set_texture(ed, "warm-red")
    for view in ("scene", "game"):
        img, _ = await shoot(ed, view)
        share = share_near(img, (230, 30, 30))
        ed.check(share > 0.5, f"the {view} view shows the box's first texture ({share:.0%} red)")


async def test_scene_screenshot_waits_for_a_slow_texture(ed: Editor):
    await set_texture(ed, "slow-green")
    img, png = await shoot(ed, "scene")
    (ed.scratch.root / "slow-green.png").write_bytes(png)
    share = share_near(img, (30, 200, 30))
    # held 10 s, longer than the 6 s a screenshot used to wait before it shot what was there (the
    # texture before, or a stand-in)
    ed.check(share > 0.5, f"the Scene view shows the new green texture ({share:.0%} of the centre green)")


async def test_game_view_screenshot_waits_for_a_slow_texture(ed: Editor):
    await set_texture(ed, "slow-blue")
    img, png = await shoot(ed, "game")
    (ed.scratch.root / "slow-blue.png").write_bytes(png)
    share = share_near(img, (30, 30, 230))
    ed.check(share > 0.5, f"the Game view shows the new blue texture ({share:.0%} of the centre blue)")


async def test_timeout_names_the_pending_texture(ed: Editor):
    await set_texture(ed, "slow-red")
    text = await ed.call("screenshot", view="scene", scene=S["scene"], max_width=256, timeout_seconds=1, expect_error=True)
    ed.check("still loading" in text and "texture load" in text and "slow-red.png" in text,
             f"the error names the texture load: {text}")
    # it then loads, and a screenshot shows it
    img, _ = await shoot(ed, "scene")
    share = share_near(img, (230, 30, 30))
    ed.check(share > 0.5, f"the Scene view shows the red texture after all ({share:.0%} of the centre red)")


async def test_contact_sheet_waits_for_a_sprites_texture(ed: Editor):
    """A contact sheet measures and draws its target once the sprite's quad and texture are there: made while
    its texture loads, the sheet is the one a capture after the load gives, frame and pixels (it measured a
    1 px point and framed 2 x 2)"""
    # its texture's held decode must be the only one, inside the capture's 30 s: these tests run before
    # test_tools_read_an_unbuilt_sprites_material, whose dozen held decodes queue for minutes on a runner
    # with one Heavy slot; this wait (no texture load left) only covers a small leftover
    await shoot(ed, "scene", timeout_seconds=60)
    scene = (await ed.call("create_scene", name="SheetWait", type="2D"))["scene"]["id"]
    await ed.call("select_scene", scene=scene)
    entity = await unbuilt_sprite(ed, scene, "SheetSprite", fx=False)
    args = {"target": {"entity": entity, "scene": scene}, "frames": 1, "margin": 0}
    first = await ed.call_raw("capture_contact_sheet", args, timeout=300)
    ed.check(not first.is_error, f"capture_contact_sheet: {first.text[:600]}")
    after = await ed.call_raw("capture_contact_sheet", args, timeout=300)
    ed.check(not after.is_error and first.images and after.images, f"both captures give a sheet: {after.text[:600]}")
    loaded = after.value or {}
    ed.check(loaded.get("cell") != [2, 2], f"the loaded sprite is more than a point: {loaded.get('cell')}")
    ed.check_eq((first.value or {}).get("cell"), loaded.get("cell"), "the first capture uses the loaded sprite frame")
    # the picture too, not only its size: never the texture's stand-in
    ed.check(first.images[0][0] == after.images[0][0], "the first and fully loaded sheets agree byte for byte")


async def test_contact_sheet_load_wait_is_bounded(ed: Editor):
    """Past its load limit (1 ms here: any wait) the capture fails and names the texture it waited for, and how to go on"""
    env = {"JASPER_TEXTURE_LOAD_DELAY_MS": str(DELAY_MS), "JASPER_TEST_CAPTURE_LOAD_LIMIT_MS": "1"}
    async with Editor(create=True, name="Contact Sheet Load Limit", env=env) as limited:
        scene = (await limited.call("create_scene", name="SheetLimit", type="2D"))["scene"]["id"]
        await limited.call("select_scene", scene=scene)
        entity = await unbuilt_sprite(limited, scene, "SheetLimit", fx=False)
        text = await limited.call("capture_contact_sheet", target={"entity": entity, "scene": scene}, frames=1, expect_error=True, timeout=300)
        limited.check("did not finish loading within" in text and "unbuilt-sheetlimit.png" in text and "get_asset_info" in text,
                      f"the error names the texture and the fix: {text}")


# A new Sprite waiting on its own texture has no quad yet. The tools that read
# its material must answer as for a built one.
UNBUILT_SPRITE_FX = {"submeshes[0].material.shader": "library:sprite", "submeshes[0].material.shaderFeatures": ["DISSOLVE"]}


async def unbuilt_sprite(ed: Editor, scene, name: str, fx: bool = True) -> int:
    texture = write_image(ed, "unbuilt-" + name.lower(), (200, 120, 40))
    mesh = {"submeshes[0].material.baseColorTexture": texture, **(UNBUILT_SPRITE_FX if fx else {})}
    made = await ed.call("create_entity", scene=scene, type="sprite", name=name, values={"mesh": mesh})
    return made["entity_id"]


async def test_tools_read_an_unbuilt_sprites_material(ed: Editor):
    scene = (await ed.call("create_scene", name="Unbuilt", type="2D"))["scene"]["id"]
    await ed.call("select_scene", scene=scene)
    failures = []

    async def row(name: str, call, check, fx: bool = True):
        entity = await unbuilt_sprite(ed, scene, name, fx)
        # Check at entry, in the same batch. Slicing can build a quad from the
        # sheet dimensions before the texture finishes loading.
        result = await ed.batch([
            ("eval_lua", {"scene": scene, "allow_edit_mode": True, "code": f"return object({entity}, 'Mesh').vertexCount"}),
            call(entity),
        ])
        vertices = result["results"][0]
        ed.check(vertices["ok"], f"{name}: {vertices['text']}")
        ed.check_eq(vertices["structured"]["values"], [0], f"{name}: the sprite was unbuilt at call time")
        problem = await check(entity, result["results"][1])
        if problem:
            failures.append(f"{name}: {problem}")

    async def shader_params(entity) -> dict:
        got = await ed.call("get_entity", scene=scene, entity=entity, components=["mesh"])
        return (got["components"]["mesh"].get("submeshes[0].material") or {}).get("shaderParams") or {}

    def refused(raw) -> str:
        return f"refused: {raw['text'][:300]}" if not raw["ok"] else ""

    # set_shader_uniform: into the material's parameters (submesh 0), as for a built sprite
    async def uniform_check(entity, raw):
        return refused(raw) or ("" if "dissolveProgress" in await shader_params(entity) else "not in submeshes[0]'s material")
    await row("UniformAuto", lambda e: ("set_shader_uniform", {"scene": scene, "entity": e, "name": "dissolveProgress", "value": 0.5}),
              uniform_check)
    await row("UniformSubmesh", lambda e: ("set_shader_uniform", {"scene": scene, "entity": e, "submesh": 0,
                                                                  "name": "dissolveProgress", "value": 0.5}), uniform_check)

    async def accepted(entity, raw):
        return refused(raw)
    await row("Material", lambda e: ("create_material", {"scene": scene, "entity": e, "path": "materials/unbuilt.material",
                                                         "link": False}), accepted)
    await row("Link", lambda e: ("link_material", {"scene": scene, "entity": e, "material": "materials/unbuilt.material"}),
              accepted)
    await row("Fork", lambda e: ("fork_shader", {"scene": scene, "entity": e, "target": "material", "source": "library:sprite",
                                                 "name": "unbuilt_fork"}), accepted)
    await row("Frames", lambda e: ("set_sprite_frames", {"scene": scene, "entity": e, "slice": {"columns": 2, "rows": 2}}),
              accepted)
    await row("Variant", lambda e: ("get_material_variant", {"scene": scene, "entity": e}), accepted, fx=False)

    # the material's own shader's parameters (its manifest: compiled members come once it draws)
    async def chain_check(entity, raw):
        found = (raw.get("structured") or {}) if raw["ok"] else {}
        parameters = [p.get("member") for p in found.get("parameters", [])]
        return refused(raw) or ("" if found.get("submesh") == 0 and "dissolveProgress" in parameters
                                else f"submesh {found.get('submesh')}, parameters {parameters[:8]}")
    await row("Uniforms", lambda e: ("get_shader_uniforms", {"scene": scene, "entity": e}), chain_check)

    await row("Procedural", lambda e: ("preview_procedural_material", {"scene": scene, "entity": e, "sheet": []}), accepted)

    async def lattice_check(entity, raw):
        text = refused(raw) or ""
        return text or ("" if "has no mesh" not in raw["text"] else f"not bound: {raw['text'][:300]}")
    await row("Lattice", lambda e: ("edit_lattice", {"scene": scene, "create": {"targets": [e], "name": "UnbuiltCage"}}),
              lattice_check)

    await row("PixelFx", lambda e: ("eval_lua", {"code": "PixelFX.set(object('PixelFx'), 'flash', 0.5) return true",
                                                 "allow_edit_mode": True}), accepted)

    ed.check(not failures, "the tools answer for an unbuilt sprite as for a built one:\n  " + "\n  ".join(failures))
