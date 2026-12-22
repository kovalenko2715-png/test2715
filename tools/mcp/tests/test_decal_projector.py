"""Decal Projector through MCP (docs/specs/decal-projector.md AC5, issue #584): create_entity decal_projector
makes the projector and the Mesh it draws (alpha-blended Lit, no shadow) as one undo step; its fields round-trip
through set_properties, get_entity and the scene file, whose Mesh keeps no geometry; add_component refuses a
GameObject whose Mesh has geometry of its own and names create_entity."""

from __future__ import annotations

import yaml

from harness import Editor

CI = True
EDITOR = {"create": True, "name": "Decal Projector"}

SCENE = "scenes/Decals.scene"


async def test_decal_projector_round_trip(ed: Editor):
    ed.require_tools("create_scene", "create_entity", "set_properties", "get_entity", "save_scene", "undo", "add_component")
    sid = (await ed.call("create_scene", name="Decals", type="3d"))["scene"]["id"]
    wall = (await ed.call("create_entity", scene=sid, type="cube", name="Wall", position=[0, 0, -0.5]))["entity_id"]
    decal = (await ed.call("create_entity", scene=sid, type="decal_projector", name="Graffiti", position=[0, 0, 0]))["entity_id"]

    got = await ed.call("get_entity", scene=sid, entity=decal)
    components = got["components"]
    ed.check("decalprojector" in components, f"the projector: {list(components)}")
    ed.check("mesh" in components, f"the Mesh it draws: {list(components)}")
    projector = components["decalprojector"]
    ed.check_eq(projector["size"], [1, 1, 1], "default size")
    ed.check_eq(projector["maxAngle"], 80, "default max angle")

    await ed.call("set_properties", scene=sid, entity=decal,
                  values={"decalprojector": {"size": [0.5, 0.25, 0.4], "maxAngle": 45.0, "depthBias": 3.0}})
    projector = (await ed.call("get_entity", scene=sid, entity=decal, components=["decalprojector"]))["components"]["decalprojector"]
    ed.check_eq(projector["size"], [0.5, 0.25, 0.4])
    ed.check_eq(projector["maxAngle"], 45)
    ed.check_eq(projector["depthBias"], 3)

    await ed.call("save_scene", scene=sid, path=SCENE)
    saved = yaml.safe_load((ed.project / SCENE).read_text(encoding="utf-8"))
    graffiti = next(e for e in saved["entities"] if e.get("name") == "Graffiti")
    ed.check_eq(graffiti["components"]["decalprojector"]["maxAngle"], 45, "the scene file has the projector")
    mesh = graffiti["components"]["mesh"]
    ed.check("buffer" not in mesh and "indices" not in mesh, f"the projector's Mesh keeps no geometry: {sorted(mesh)}")
    ed.check_eq(mesh["castShadows"], False, "the decal casts no shadow")

    # one undo step per edit: the fields go back
    await ed.call("undo", scope="scene", scene=sid)
    projector = (await ed.call("get_entity", scene=sid, entity=decal, components=["decalprojector"]))["components"]["decalprojector"]
    ed.check_eq(projector["maxAngle"], 80, "undo")

    # a GameObject whose Mesh has geometry of its own takes no projector
    refused = await ed.call_raw("add_component", {"scene": sid, "entity": wall, "component": "decalprojector"})
    ed.check(refused.is_error, f"a cube took a Decal Projector: {refused.text[:200]}")
    ed.check_in("create_entity", refused.text, "the error names the fix")
