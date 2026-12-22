"""Cheaper frames (docs/superpowers/specs/2026-11-04-draw-perf-design.md), as agents and scripts see them:
get_material_variant reports the directional-only Lit variant ('Dlo') of a scene whose lights are all
directional, and the general one once a point light was in it (until the scene loads again); Lua reads the running game's SetPass
calls (pipelines applied, Unity's name) from Profiler.frameStats() and DebugOverlay.getStats()."""

from __future__ import annotations

from harness import Editor

CI = True
EDITOR = {"create": True, "name": "DrawPerf"}
TIMEOUT = 900


async def variant_when_ready(ed: Editor, eid, want_directional: bool) -> dict:
    """the box's variant once the one asked for is built (a new variant compiles while the old one draws)"""
    v = {}
    for _ in range(120):
        v = await ed.call("get_material_variant", entity=eid)
        if v.get("directional_only") == want_directional and (v["ready"] or v["failed"]):
            return v
        await ed.call("wait", frames=10, timeout_seconds=900)
    return v


async def test_directional_only_variant(ed: Editor):
    ed.require_tools("create_scene", "create_entity", "get_material_variant", "delete_entities", "wait")
    made = await ed.call("create_scene", name="Sun", type="3D", path="scenes/Sun.scene", close_previous=True, unsaved="discard")
    scene = made["scene"]["id"]
    box = (await ed.call("create_entity", scene=scene, type="box", name="Box"))["entity_id"]
    # a new 3D scene is lit by its sun alone
    v = await variant_when_ready(ed, box, True)
    ed.check(v.get("directional_only") is True, f"a sun-only scene draws the 'Dlo' Lit: {v}")
    ed.check(not v["failed"], f"it builds: {v}")

    lamp = (await ed.call("create_entity", scene=scene, type="point_light", name="Lamp", position=[0, 3, 0]))["entity_id"]
    v = await variant_when_ready(ed, box, False)
    ed.check(v.get("directional_only") is False, f"a point light: the general Lit: {v}")

    # the general variant stays until the scene loads again: lights coming and going reload nothing
    await ed.call("delete_entities", entities=[lamp])
    # Let the renderer draw without the point light before reading the variant.
    await ed.call("wait", frames=2)
    v = await ed.call("get_material_variant", entity=box)
    ed.check(v.get("directional_only") is False, f"the point light gone: still the general Lit: {v}")


async def test_setpass_calls_in_lua(ed: Editor):
    # a camera of its own, at the Scene view's start pose (no-camera spec)
    await ed.call("create_entity", type="camera", name="Main Camera", position=[10, 4, 10], select=False,
                  values={"camera": {"target": [0, 0, 0], "near": 0.3, "far": 4000}})
    ed.require_tools("eval_lua", "play", "wait")
    await ed.call("play", action="start")
    try:
        await ed.call("wait", frames=5)
        stats = (await ed.call("eval_lua", code="return Profiler.frameStats()"))["values"][0]
        ed.check("setPassCalls" in stats, f"Profiler.frameStats() has setPassCalls: {stats}")
        ed.check(0 < stats.get("setPassCalls", 0) <= stats["drawCalls"], f"SetPass calls within the draws: {stats}")
        overlay = (await ed.call("eval_lua", code="return DebugOverlay.getStats()"))["values"][0]
        ed.check("setPassCalls" in overlay, f"DebugOverlay.getStats() has setPassCalls: {overlay}")
    finally:
        await ed.call("play", action="stop")
