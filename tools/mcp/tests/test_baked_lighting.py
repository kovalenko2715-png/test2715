"""S105 baked dynamic lighting (docs/specs/S105-baked-dynamic-lighting.md), AC21's M1 part:
apply_light_preset lists the presets (the effects' only
until the patterns land), creates a preset's light on the surface under the Scene view's centre (R71)
and applies one to a light, each one undo step, and an unknown id lists the ids; get_lighting_info's
sample_effect gives min < max for a candle and min == max without an effect, without Play, and a 30 Hz
strobe gets the effect_flash_rate finding with its fix; GameObject > Light > Presets runs the same
command. The bake tools join this file with M2; baked indirect light, light probes and Baked Reflection Probes
(docs/specs/baked-probes-and-indirect.md) join the room's tests.
"""

from __future__ import annotations

import asyncio
import json
import os
import shutil
import subprocess

import harness
import ui_input
from harness import Editor
from htmlui_pixels import decode_png, image_difference

CI = True
EDITOR = {"create": True}

STATE: dict = {}


async def step_ids(ed: Editor) -> list:
    return [e["id"] for e in (await ed.call("get_undo_history", limit=500))["entries"]]


async def check_one_step(ed: Editor, before: list, what: str) -> None:
    added = [i for i in await step_ids(ed) if i not in before]
    ed.check_eq(len(added), 1, f"{what}: one undo step")


async def light_info(ed: Editor, entity: int, **args) -> dict:
    info = await ed.call("get_lighting_info", lights=[entity], **args)
    ed.check_eq(len(info["lights"]), 1, f"one light read: {info}")
    return info["lights"][0]


async def test_baked_ao_in_command_search(ed: Editor):
    for query in ("baked AO", "baked ambient occlusion", "AO texture"):
        results = (await ed.call("search_editor", query=query, limit=5))["results"]
        keys = [row["key"] for row in results]
        ed.check("command:lighting.bakedAO" in keys, f"Search opens the AO section for {query}: {keys}")


async def test_baked_ao_is_findable_from_lighting(ed: Editor):
    groups = (await ed.call("tool_groups", enable=["lighting"]))["groups"]
    meshes = [group for group in groups if group["name"] == "meshes"]
    ed.check_eq(len(meshes), 1, "one place to discover the mesh tools")
    ed.check("ambient occlusion" in meshes[0]["description"].lower(), meshes[0]["description"])
    lighting = next(t for t in await ed.tools(groups=None) if t.name == "bake_lighting")
    ed.check("jasper://docs/lighting" in lighting.description, lighting.description)
    for tool in ("edit_mesh_colors", "bake_mesh_colors"):
        ed.check(tool in meshes[0]["tools"], f"meshes lists {tool}")
    for description in (meshes[0]["description"], lighting.description):
        vertex, _, maps = description.lower().partition("ao maps")
        ed.check("edit_mesh_colors" in vertex and "bake_ao" in vertex, f"vertex AO route missing from {description}")
        ed.check("bake_mesh_colors" in maps, f"AO map route missing from {description}")
    guide = await ed.call_raw("read_file", {"path": "jasper://docs/lighting"})
    for word in ("bake_ao", "occlusion_channels", "sample_mesh_colors", "bake_mesh_colors", "ambient_occlusion"):
        ed.check(word in guide.text, f"the lighting guide explains {word}")


async def test_presets_list_create_apply(ed: Editor):
    STATE["main"] = (await ed.call("get_scene_tree"))["scene_id"]
    listing = await ed.call("apply_light_preset")
    ids = [p["id"] for p in listing["presets"]]
    ed.check_eq(ids, ["candle", "fire", "flicker", "random", "strobe", "pulse", "pulsar", "generator", "lightning",
                      "fluorescent_starter", "fluorescent_clicker", "fluorescent_random", "cloudy", "overcast", "wave",
                      "interference", "rotor", "shock", "disco", "discoball", "rotary_warning_light", "water_shimmer",
                      "fire_shimmer"], "the effects' and the patterns' presets, in menu order")
    candle = next(p for p in listing["presets"] if p["id"] == "candle")
    ed.check_eq(candle["name"], "Candle Light")
    ed.check_eq(candle["fields"], ["effect", "color"], "the fields the candle sets")
    error = await ed.check_error("apply_light_preset", preset="torch", contains="candle")
    ed.check("overcast" in error, f"the error lists every id: {error}")

    # created: on the plane under the Scene view's centre, 0.25 m off it, one undo step
    plane = (await ed.call("create_entity", type="plane", name="Floor"))["entity_id"]
    await ed.call("set_scene_camera", position=[0, 6, 6], target=[0, 0, 0])
    await ed.screenshot("scene")
    before = await step_ids(ed)
    made = await ed.call("apply_light_preset", preset="candle")
    await check_one_step(ed, before, "a created light")
    ed.check(made["created"] and made["on_surface"], f"placed on the surface: {made}")
    x, y, z = made["position"]
    ed.check(abs(x) < 0.01 and abs(y - 0.25) < 0.01 and abs(z) < 0.01, f"0.25 m above the floor's centre: {made['position']}")
    ed.check_eq(made["entity"]["name"], "Candle Light")
    ed.check_eq(made["fields"]["type"], "point")
    ed.check_eq(made["fields"]["effect"], "candle")
    ed.check("next" not in made, "a Realtime light needs no bake")
    light = made["entity"]["id"]
    await ed.call("undo")
    await ed.check_error("get_entity", entity=light)

    # at a given position, under a parent: the position is the world's
    await ed.call("set_properties", entity=plane, values={"transform": {"position": [0, 1, 0]}})
    held = await ed.call("apply_light_preset", preset="strobe", position=[2, 3, 4], parent=plane)
    ed.check(not held["on_surface"], "a given position is used as it is")
    ed.check_eq(held["position"], [2, 3, 4])
    got = await ed.call("get_entity", entity=held["entity"]["id"], components=["transform"])
    local = got["components"]["transform"]["position"]
    ed.check(abs(local[1] - 2) < 0.01, f"in the parent's space: {local}")

    # applied: the preset's fields only, one undo step
    lamp = (await ed.call("create_entity", type="point_light", name="Lamp", position=[3, 2, 0]))["entity_id"]
    before = await step_ids(ed)
    applied = await ed.call("apply_light_preset", preset="fire", entity=lamp)
    await check_one_step(ed, before, "an applied preset")
    ed.check(applied["changed"] and not applied["created"], f"applied: {applied}")
    ed.check_eq(applied["fields"]["effect"], "fire")
    ed.check_eq(applied["fields"]["effectMinimum"], 0)
    info = await light_info(ed, lamp)
    ed.check_eq(info["effect"], "fire")
    again = await ed.call("apply_light_preset", preset="fire", entity=lamp)
    ed.check(not again["changed"], "applied twice: nothing changed")
    await ed.call("undo")
    ed.check_eq((await light_info(ed, lamp))["effect"], "none", "one undo restores the light")

    # a Mixed light's result names the bake
    await ed.call("set_properties", entity=lamp, values={"light": {"bakeMode": "mixed"}})
    mixed = await ed.call("apply_light_preset", preset="pulse", entity=lamp)
    ed.check("bake_lighting" in mixed.get("next", ""), f"a Mixed light's next names bake_lighting: {mixed}")


async def test_menu_creates_through_the_same_command(ed: Editor):
    before = await step_ids(ed)
    await ed.call("run_command", id="gameobject.create.lightPresets.candleLight")
    await check_one_step(ed, before, "GameObject > Light > Presets > Candle Light")
    selected = (await ed.call("get_selection"))["entities"][0]
    entity = selected["id"] if isinstance(selected, dict) else selected
    info = await light_info(ed, entity)
    ed.check_eq(info["effect"], "candle")
    ed.check(info["entity"]["name"].startswith("Candle Light"), f"named after the preset: {info['entity']}")


async def test_sample_effect_and_flash_rate(ed: Editor):
    candle = (await ed.call("create_entity", type="point_light", name="Wick"))["entity_id"]
    plain = (await ed.call("create_entity", type="point_light", name="Plain"))["entity_id"]
    await ed.call("set_properties", entity=candle, values={"light": {"effect": "candle"}})
    info = await ed.call("get_lighting_info", lights=[candle, plain], sample_effect={"seconds": 5})
    ed.check(not info["playing"], "sampled in edit mode")
    by_id = {item["entity"]["id"]: item for item in info["lights"]}
    lit = by_id[candle]["sample"]
    ed.check(lit["min"] < lit["max"], f"a candle moves: {lit}")
    ed.check(0.25 - 1e-3 <= lit["min"] and lit["max"] <= 1.0 + 1e-3, f"between its minimum and 1: {lit}")
    ed.check(lit["changes_per_second"] > 0, f"and changes: {lit}")
    ed.check_in("effectMinimum", by_id[candle]["effect_fields"], "the fields the effect reads")
    still = by_id[plain]["sample"]
    ed.check(still["min"] == still["max"] == 1, f"no effect: a steady 1: {still}")

    listed = await ed.call("get_lighting_info")
    names = [item["entity"]["name"] for item in listed["lights"]]
    ed.check("Wick" in names and "Plain" not in names, f"by default the lights with an effect, a pattern or Mixed: {names}")
    ed.check(not [f for f in listed["findings"] if (f["entity"] or {}).get("id") == candle], "a candle is no strobe")

    await ed.call("set_properties", entity=candle, values={"light": {"effect": "strobe"}})
    flashing = await ed.call("get_lighting_info", lights=[candle])
    findings = [f for f in flashing["findings"] if f["code"] == "effect_flash_rate" and (f["entity"] or {}).get("id") == candle]
    ed.check_eq(len(findings), 1, f"a 30 Hz strobe flashes 15 times a second: {flashing['findings']}")
    finding = findings[0]
    ed.check_eq(finding["severity"], "info")
    ed.check_eq(finding["entity"]["id"], candle)
    ed.check(finding["details"]["flashes_per_second"] > 3, f"{finding}")
    ed.check_eq(finding["fix"]["tool"], "set_properties", f"the fix names the call: {finding['fix']}")
    ed.check("effectRate" in json.dumps(finding["fix"]["arguments"]), f"and the field: {finding['fix']}")
    await ed.call("set_properties", entity=candle, values={"light": {"effectMinimum": 0.5}})
    calm = await ed.call("get_lighting_info", lights=[candle])
    ed.check(not [f for f in calm["findings"] if (f["entity"] or {}).get("id") == candle],
             f"never below half brightness: no finding: {calm['findings']}")


# ------------------------------------------------------------------ the bake (M2): a 4-wall room at 8 texels a metre

ROOM: dict = {}


async def room(ed: Editor) -> dict:
    """a floor, four walls and a Mixed point light in a scene of their own; nothing contributes yet"""
    if ROOM:
        return ROOM
    scene = (await ed.call("create_scene", name="Room", type="3D"))["scene"]["id"]
    await ed.call("select_scene", scene=scene)
    meshes = [(await ed.call("create_entity", scene=scene, type="plane", name="Floor"))["entity_id"]]
    for name, position, scale in (("North", [0, 1.5, -5], [10, 3, 0.2]), ("South", [0, 1.5, 5], [10, 3, 0.2]),
                                  ("East", [5, 1.5, 0], [0.2, 3, 10]), ("West", [-5, 1.5, 0], [0.2, 3, 10])):
        made = await ed.call("create_entity", scene=scene, type="cube", name=f"{name} Wall", position=position, scale=scale)
        meshes.append(made["entity_id"])
    lamp = (await ed.call("create_entity", scene=scene, type="point_light", name="Lamp", position=[0, 2, 0]))["entity_id"]
    await ed.call("set_properties", scene=scene, entity=lamp, values={"light": {"bakeMode": "mixed", "range": 8, "bakeBounce": True}})
    await ed.call("set_scene_camera", scene=scene, position=[0, 9, 12], target=[0, 0, 0])
    ROOM.update(scene=scene, meshes=meshes, lamp=lamp)
    return ROOM


async def lamp_info(ed: Editor, r: dict) -> tuple[dict, list]:
    info = await ed.call("get_lighting_info", scene=r["scene"], lights=[r["lamp"]])
    return info["lights"][0], [f for f in info["findings"] if (f["entity"] or {}).get("id") == r["lamp"]]


async def scene_findings(ed: Editor, r: dict) -> list:
    shot = await ed.call("screenshot", scene=r["scene"], view="scene", max_width=320)
    return [f["kind"] for f in shot["findings"]]


async def test_bake_refused_without_contributors_then_baked(ed: Editor):
    r = await room(ed)
    error = await ed.check_error("bake_lighting", scene=r["scene"], contains="contributeBakedLighting")
    ed.check("set_properties" in error, f"the refusal names the call that fixes it: {error}")
    await ed.call("set_properties", scene=r["scene"], entities=r["meshes"], values={"mesh": {"contributeBakedLighting": True}})
    before = await step_ids(ed)
    baked = await ed.call("bake_lighting", scene=r["scene"], settings={"texels_per_meter": 8}, timeout_seconds=300)
    await check_one_step(ed, before, "the settings")
    ed.check_eq(baked["status"], "succeeded")
    ed.check_eq(baked["ran"], "full", f"a first bake is full: {baked}")
    ed.check_eq(baked["lights"]["baked"], 1, f"the lamp is baked: {baked}")
    ed.check(baked["texels"] > 0 and baked["pages"] >= 1 and baked["disk_bytes"] > 0, f"a report: {baked}")
    for key in ("memory", "channels", "phase_seconds", "rays", "findings", "file"):
        ed.check_in(key, baked, "the report")
    ed.check("baked_shadow_mask" in baked.get("next", "") and "get_lighting_info" in baked["next"], f"next: {baked.get('next')}")
    info = await ed.call("get_lighting_info", scene=r["scene"])
    ed.check(info["scene"]["baked"], f"the scene block: {info['scene']}")
    ed.check_eq(info["scene"]["settings"]["texels_per_meter"], 8)
    lamp, findings = await lamp_info(ed, r)
    ed.check_eq(lamp["bake_state"], "baked")
    ed.check(lamp["texels"] > 0 and lamp["receivers"] > 0 and lamp["channel"] is not None, f"what the bake gave it: {lamp}")
    ed.check(not findings, f"no finding on a baked lamp: {findings}")


async def test_stale_after_move_not_after_colour(ed: Editor):
    r = await room(ed)
    lamp, _ = await lamp_info(ed, r)
    ed.check_eq(lamp["bake_state"], "baked", "baked by the previous test")
    ed.check("baked_lighting_stale" not in await scene_findings(ed, r), "a baked lamp in view: no frame finding")

    coloured = await ed.call("set_properties", scene=r["scene"], entity=r["lamp"], values={"light": {"color": [1, 0.5, 0.2]}})
    ed.check("next" not in coloured, f"a colour needs no bake: {coloured}")
    lamp, findings = await lamp_info(ed, r)
    ed.check_eq(lamp["bake_state"], "baked", "still baked after a colour change")

    moved = await ed.call("set_properties", scene=r["scene"], entity=r["lamp"], values={"transform": {"position": [1, 2, 0]}})
    ed.check("bake_lighting" in moved.get("next", "") and "light_moved" in moved["next"], f"set_properties' next: {moved}")
    lamp, findings = await lamp_info(ed, r)
    ed.check_eq(lamp["bake_state"], "stale")
    ed.check_in("light_moved", lamp["stale_reasons"])
    stale = [f for f in findings if f["code"] == "bake_stale"]
    ed.check(stale and "light_moved" in stale[0]["details"]["reasons"], f"bake_stale with light_moved: {findings}")
    ed.check_eq(stale[0]["fix"]["tool"], "bake_lighting")
    ed.check("baked_lighting_stale" in await scene_findings(ed, r), "a stale lamp in view: the frame finding")

    dirty = await ed.call("bake_lighting", scene=r["scene"], mode="dirty", timeout_seconds=300)
    ed.check_eq(dirty["ran"], "dirty", f"only the lamp moved: a dirty bake: {dirty}")
    lamp, _ = await lamp_info(ed, r)
    ed.check_eq(lamp["bake_state"], "baked")
    ed.check("baked_lighting_stale" not in await scene_findings(ed, r), "baked again: no frame finding")

    # R69's draw modes, with the bake loaded: each draws something else than Shaded
    await ed.call("set_scene_camera", scene=r["scene"], display={"draw_mode": "shaded"})
    shaded = await ed.screenshot("scene", max_width=320)
    for mode in ("baked_shadow_mask", "lightmap_texel_density", "baked_bounce"):
        await ed.call("set_scene_camera", scene=r["scene"], display={"draw_mode": mode})
        shot = await ed.screenshot("scene", max_width=320)
        ed.check(image_difference(shaded, shot) > 1.0, f"{mode} differs from Shaded")
    await ed.call("set_scene_camera", scene=r["scene"], display={"draw_mode": "shaded"})
    # the Lighting window (R66) is one focus_window names
    shown = await ed.call_raw("focus_window", {"window": "lighting"})
    ed.check(not shown.is_error, f"focus_window lighting: {shown.text[:300]}")


async def test_play_demotes_a_moved_baked_light(ed: Editor):
    """R35, R75: in Play a baked light moved off its baked place draws as a Realtime one: the runtime says so"""
    r = await room(ed)
    lamp, _ = await lamp_info(ed, r)
    ed.check_eq(lamp["bake_state"], "baked", "baked by the previous tests")
    await ed.call("play", action="start", scene=r["scene"])
    try:
        await ed.call("set_properties", scene=r["scene"], entity=r["lamp"], values={"transform": {"position": [-2, 2, 0]}})
        await ed.call("wait", frames=2)
        info = await ed.call("get_lighting_info", scene=r["scene"], lights=[r["lamp"]])
        ed.check(info["playing"], "read in Play")
        ed.check_eq(info["lights"][0].get("demoted"), True, f"the runtime demotes it: {info['lights'][0]}")
        demoted = [f for f in info["findings"] if f["code"] == "light_demoted" and (f["entity"] or {}).get("id") == r["lamp"]]
        ed.check(demoted, f"a light_demoted finding: {info['findings']}")
    finally:
        await ed.call("play", action="stop")


async def test_indirect_probes_and_baked_reflection_probe(ed: Editor):
    """docs/specs/baked-probes-and-indirect.md AC17, AC18: the open room bakes the sky's indirect light, light
    probes and a Baked Reflection Probe in one bake; get_lighting_info samples them; a moved probe is stale
    and mode reflection_probes recaptures it alone; a mesh far from every probe is a coverage gap"""
    r = await room(ed)
    probe = (await ed.call("create_entity", scene=r["scene"], type="reflection_probe", name="Room Probe", position=[0, 1.5, 0]))["entity_id"]
    await ed.call("set_properties", scene=r["scene"], entity=probe, values={"reflectionprobe": {"mode": "baked"}})
    info = await ed.call("get_lighting_info", scene=r["scene"])
    stale = [f for f in info["findings"] if f["code"] == "reflection_probe_stale"]
    ed.check(stale and "not_baked" in stale[0]["details"]["reasons"], f"an unbaked Baked probe: {info['findings']}")
    ed.check("bake_lighting" in info.get("next", ""), f"next names the bake: {info.get('next')}")

    baked = await ed.call("bake_lighting", scene=r["scene"], mode="full",
                          settings={"indirect": True, "light_probes": "auto", "probe_spacing": 2, "sky_samples": 64}, timeout_seconds=600)
    ed.check_eq(baked["status"], "succeeded")
    ed.check(baked["indirect"]["baked"] and baked["indirect"]["layers"] >= 1, f"the indirect layers: {baked['indirect']}")
    ed.check(baked["probes"]["kept"] > 0, f"probes kept: {baked['probes']}")
    ed.check_eq(baked["reflection_probes"]["captured"], 1, f"the probe captured: {baked['reflection_probes']}")
    ed.check_eq(len(baked["reflection_probes"]["files"]), 1)

    info = await ed.call("get_lighting_info", scene=r["scene"], sample_probe={"position": [0, 1, 0]},
                         sample_lightmap={"entity": r["meshes"][0], "position": [0, 0, 0]})
    block = info["scene"]
    ed.check(block["indirect"]["baked"] and block["probes"]["count"] > 0, f"the scene block: {block}")
    ed.check(block["bake_seconds"] >= 0 and "memory_budget" in block, f"time and budget: {block}")
    ed.check([p["baked"] for p in block["reflection_probes"]] == [True], f"the probe is baked: {block['reflection_probes']}")
    probe_sample = info["probe_sample"]
    ed.check(probe_sample["in_reach"] and 0.0 < probe_sample["sky_visibility"] <= 1.0, f"the probes' blend: {probe_sample}")
    lightmap = info["lightmap_sample"]
    ed.check(lightmap["indirect"] is not None and max(lightmap["indirect"]) > 0.0, f"the floor's indirect texel: {lightmap}")
    ed.check(0.0 < lightmap["sky_visibility"] < 1.0, f"the walls hide part of the sky: {lightmap}")
    ed.check(not [f for f in info["findings"] if f["code"] in ("indirect_stale", "reflection_probe_stale")], f"fresh: {info['findings']}")
    lua = await ed.call("eval_lua", scene=r["scene"], allow_edit_mode=True,
                        code="local v = LightProbes.sample(scene, Vector3(0, 1, 0)) return LightProbes.count(scene), v.x + v.y + v.z")
    ed.check(lua["values"][0] == block["probes"]["count"] and lua["values"][1] > 0.0, f"Lua samples the same probes: {lua['values']}")

    await ed.call("set_properties", scene=r["scene"], entity=probe, values={"transform": {"position": [2, 1.5, 0]}})
    info = await ed.call("get_lighting_info", scene=r["scene"])
    stale = [f for f in info["findings"] if f["code"] == "reflection_probe_stale"]
    ed.check(stale and "probe_moved" in stale[0]["details"]["reasons"], f"a moved probe is stale: {info['findings']}")
    again = await ed.call("bake_lighting", scene=r["scene"], mode="reflection_probes", timeout_seconds=300)
    ed.check_eq(again["ran"], "reflection_probes", f"the probe alone: {again}")
    ed.check_eq(again["reflection_probes"]["captured"], 1)
    info = await ed.call("get_lighting_info", scene=r["scene"])
    ed.check(info["scene"]["indirect"]["baked"], "the indirect light stays")
    ed.check(not [f for f in info["findings"] if f["code"] == "reflection_probe_stale"], f"fresh again: {info['findings']}")

    far = (await ed.call("create_entity", scene=r["scene"], type="cube", name="Far Crate", position=[60, 0.5, 0]))["entity_id"]
    info = await ed.call("get_lighting_info", scene=r["scene"])
    gap = [f for f in info["findings"] if f["code"] == "probe_coverage_gap"]
    ed.check(gap and far in [m["entity"] for m in gap[0]["details"]["meshes"]], f"the far crate has no probe: {info['findings']}")
    ed.check_eq(gap[0]["fix"]["tool"], "create_entity")
    await ed.call("delete_entities", scene=r["scene"], entities=[far])

    # R50's draw mode, with probes baked: it draws something else than Shaded
    await ed.call("set_scene_camera", scene=r["scene"], display={"draw_mode": "shaded"})
    shaded = await ed.screenshot("scene", max_width=320)
    await ed.call("set_scene_camera", scene=r["scene"], display={"draw_mode": "light_probes"})
    shot = await ed.screenshot("scene", max_width=320)
    # (thin circles: every pixel compared)
    ed.check(image_difference(shaded, shot, step=1) > 0.2, "light_probes differs from Shaded")
    await ed.call("set_scene_camera", scene=r["scene"], display={"draw_mode": "shaded"})


def disc_bounds(spheres: bytes, empty: bytes, left: bool) -> tuple[float, float, float]:
    """(centre x, centre y, radius) of the sphere in one half of the view: the pixels that change when it is hidden"""
    w, h, ch, rows = decode_png(spheres)
    w2, h2, ch2, rows2 = decode_png(empty)
    assert (w, h) == (w2, h2), f"sizes differ: {w}x{h} vs {w2}x{h2}"
    xs, ys = [], []
    for y in range(h):
        for x in range(0, w // 2) if left else range(w // 2, w):
            if sum(abs(rows[y][x * ch + k] - rows2[y][x * ch2 + k]) for k in range(3)) > 24:
                xs.append(x)
                ys.append(y)
    assert len(xs) > 50, f"no sphere found in the {'left' if left else 'right'} half ({len(xs)} pixels changed)"
    x0, x1, y0, y1 = min(xs), max(xs), min(ys), max(ys)
    return (x0 + x1) / 2, (y0 + y1) / 2, min(x1 - x0, y1 - y0) / 2


def mean_in_disc(png: bytes, cx: float, cy: float, radius: float) -> list[float]:
    w, h, ch, rows = decode_png(png)
    total, count = [0, 0, 0], 0
    for y in range(max(0, int(cy - radius)), min(h, int(cy + radius) + 1)):
        for x in range(max(0, int(cx - radius)), min(w, int(cx + radius) + 1)):
            if (x - cx) ** 2 + (y - cy) ** 2 <= radius * radius:
                for k in range(3):
                    total[k] += rows[y][x * ch + k]
                count += 1
    assert count, f"an empty disc at {cx},{cy} r {radius}"
    return [t / count for t in total]


async def test_baked_probe_matches_gpu_capture(ed: Editor):
    """docs/specs/baked-probes-and-indirect.md R24 to R28: a closed room of emissive walls, each its own colour,
    seen in a mirror sphere and a rough one. The bake's CPU capture, cooked to a GGX chain (Convolution Type
    Specular) the runtime binds as it is, draws the spheres as the GPU's own capture of the same room does
    (mode Static, no texture: captured and prefiltered at load), the mirror's centre included, which a swapped
    cube face would not"""
    scene = (await ed.call("create_scene", name="Mirror Room", type="3D"))["scene"]["id"]
    await ed.call("select_scene", scene=scene)
    # only the walls' emission lights the room: no sun, no sky, no ambient
    await ed.call("delete_entities", scene=scene, entities=["Directional Light", "Skybox"])
    await ed.call("set_scene_settings", scene=scene, settings={"global_illumination_intensity": 0})
    # inside 6 m: each wall 0.2 m thick, its inner face at 3 m from the centre
    walls = []
    for name, position, scale, emission in (
            ("+X", [3.1, 0, 0], [0.2, 6.4, 6.4], [1, 0, 0]), ("-X", [-3.1, 0, 0], [0.2, 6.4, 6.4], [0, 1, 0]),
            ("+Y", [0, 3.1, 0], [6.4, 0.2, 6.4], [1, 1, 1]), ("-Y", [0, -3.1, 0], [6.4, 0.2, 6.4], [1, 0, 1]),
            ("+Z", [0, 0, 3.1], [6.4, 6.4, 0.2], [0, 0, 1]), ("-Z", [0, 0, -3.1], [6.4, 6.4, 0.2], [1, 1, 0])):
        wall = (await ed.call("create_entity", scene=scene, type="cube", name=f"Wall {name}", position=position,
                              scale=scale, select=False))["entity_id"]
        await ed.call("set_properties", scene=scene, entity=wall, values={"mesh": {
            "contributeBakedLighting": True, "renderInReflectionProbes": True,
            "submeshes[0].material.baseColorFactor": [0, 0, 0, 1], "submeshes[0].material.metallicFactor": 0,
            "submeshes[0].material.roughnessFactor": 1, "submeshes[0].material.emissiveFactor": emission}})
        walls.append(wall)
    probe = (await ed.call("create_entity", scene=scene, type="reflection_probe", name="Room Probe", position=[0, 0, 0],
                           select=False))["entity_id"]
    await ed.call("set_properties", scene=scene, entity=probe, values={"reflectionprobe": {
        "mode": "baked", "boxSize": [6, 6, 6], "includeSky": False}})
    # the spheres stay out of both captures: the bake sees only contributors, the GPU capture every mesh in probes
    spheres = []
    for name, x, roughness in (("Mirror", -0.75, 0.0), ("Rough", 0.75, 0.5)):
        sphere = (await ed.call("create_entity", scene=scene, type="sphere", name=name, position=[x, 0, -1],
                                select=False))["entity_id"]
        await ed.call("set_properties", scene=scene, entity=sphere, values={"mesh": {
            "receiveIBL": True, "renderInReflectionProbes": False,
            "submeshes[0].material.baseColorFactor": [1, 1, 1, 1], "submeshes[0].material.metallicFactor": 1,
            "submeshes[0].material.roughnessFactor": roughness}})
        spheres.append(sphere)
    # looking down -Z from inside: the wall behind the camera is +Z (blue)
    await ed.call("set_scene_camera", scene=scene, position=[0, 0, 2.4], target=[0, 0, -1],
                  display={"draw_mode": "shaded", "show_grid_3d": False, "hide_light_icons": True, "hide_selection_outline": True})

    baked = await ed.call("bake_lighting", scene=scene, mode="full", quality="final", timeout_seconds=600)
    ed.check_eq(baked["status"], "succeeded")
    ed.check_eq(baked["reflection_probes"]["captured"], 1, f"the probe captured: {baked['reflection_probes']}")
    files = baked["reflection_probes"]["files"]
    ed.check(len(files) == 1 and (ed.project / files[0]["file"]).is_file(), f"the probe's cube is written: {files}")
    got = await ed.call("get_entity", scene=scene, entity=probe, components=["reflectionprobe"])
    ed.check(got["components"]["reflectionprobe"].get("bakedTexture"), f"bakedTexture set: {got['components']}")

    out = ed.scratch.root / "baked-probe"
    with_baked = await ed.screenshot("scene", out / "baked.png", scene=scene, max_width=480)
    await ed.call("set_properties", scene=scene, entities=spheres, values={"mesh": {"enabled": False}})
    empty = await ed.screenshot("scene", out / "empty.png", scene=scene, max_width=480)
    await ed.call("set_properties", scene=scene, entities=spheres, values={"mesh": {"enabled": True}})

    await ed.call("set_properties", scene=scene, entity=probe, values={"reflectionprobe": {"mode": "static"}})
    # Static captures one cubemap face per render before filtering the six faces.
    await ui_input.frames(ed, 10)
    with_static = await ed.screenshot("scene", out / "static.png", scene=scene, max_width=480)

    # 20 of 255 a channel: the bake's faces are 8-bit sRGB PNGs, cooked to BC1 (5:6:5 endpoints), and the GPU
    # capture filters its own faces (bilinear seams, its prefilter's sample pattern); a swapped face or a wrong
    # roughness level moves a mean by a whole wall's colour, far more
    # The rough sphere's 40: its level of the chain comes from two prefilters, the cook's CPU GGX for the bake
    # and the GPU capture's probefilter pass for Static, which differ by about 30 of 255 at roughness 0.5
    # (measured on the CI image's software rasteriser) with the same faces
    for name, left, tolerance in (("mirror", True, 20), ("rough", False, 40)):
        cx, cy, radius = disc_bounds(with_baked, empty, left)
        inner = radius * 0.7  # off the silhouette's antialiased edge
        a = mean_in_disc(with_baked, cx, cy, inner)
        b = mean_in_disc(with_static, cx, cy, inner)
        ed.check(all(abs(x - y) <= tolerance for x, y in zip(a, b)),
                 f"the {name} sphere: Baked {[round(v) for v in a]} vs Static {[round(v) for v in b]}, +-{tolerance}")
        if left:
            # the mirror's centre shows one wall, the same one as the GPU's capture shows there: a swapped
            # face shows another wall's colour (each wall its own)
            small = max(2.0, radius * 0.1)
            centre_baked = mean_in_disc(with_baked, cx, cy, small)
            centre_static = mean_in_disc(with_static, cx, cy, small)
            ed.check(max(centre_baked) > 150, f"the mirror's centre shows a wall's colour: {[round(v) for v in centre_baked]}")
            ed.check(all(abs(x - y) <= 40 for x, y in zip(centre_baked, centre_static)),
                     f"the mirror's centre, Baked {[round(v) for v in centre_baked]} vs Static {[round(v) for v in centre_static]}")


async def test_cli_bake_wait_job(ed: Editor):
    """R78: the same report from the shell, in a one-shot headless editor on a copy of the project: its start
    scene, where the presets' Mixed Lamp shines on the Floor"""
    main = STATE["main"]
    await ed.call("set_properties", scene=main, entity="Floor", values={"mesh": {"contributeBakedLighting": True}})
    await ed.call("save_scene", scene=main, path="scenes/Main.scene")
    await ed.call("edit_build_scenes", action="set_start", scene=main)
    await ed.call("save_project")
    copy = ed.scratch.root / "cli-copy"
    shutil.copytree(ed.project, copy, ignore=shutil.ignore_patterns("*.lock", "lock", "build"))
    env = {k: v for k, v in os.environ.items() if k not in ("JASPER_MCP_URL", "JASPER_MCP_TOKEN", "DISPLAY")}
    env["HOME"] = str(ed.scratch.home)

    def cli() -> subprocess.CompletedProcess:
        return subprocess.run(harness.editor_command() + ["call", "--project", str(copy), "--json", "--wait-job", "bake_lighting",
                                                          json.dumps({"scene": "scenes/Main.scene", "mode": "full", "quality": "preview"})],
                              env=env, cwd=str(ed.scratch.root), capture_output=True, text=True, timeout=600)

    with ed.busy():
        p = await asyncio.to_thread(cli)
    ed.check_eq(p.returncode, 0, f"{p.stdout[-800:]} {p.stderr[-800:]}")
    text = p.stdout
    ed.check('"ran": "full"' in text.replace('":"', '": "') and '"texels"' in text, f"the report: {text[-800:]}")
