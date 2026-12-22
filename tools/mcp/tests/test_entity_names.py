# (c) JasperDev and contributors
# SPDX-License-Identifier: MIT
"""S95 REQ-4, AC-5 (docs/specs/S95-lua-runtime-gaps.md; JasperArcade ledger S15): as Unity, a new
or copied GameObject's name is numbered ("Blue 2") only when a sibling under the same parent (or
the scene root) has it: create_entity, duplicate_entities and paste_entities. Two parents each
keep a "Blue", which `scene:findEntity(name, parent)` and `findChild` tell apart in Play.
"""

from __future__ import annotations

from harness import Editor

CI = True
EDITOR = {"create": True, "name": "Entity Names"}


async def test_names_unique_among_siblings(ed: Editor):
    sid = (await ed.call("create_scene", name="Names", type="3d"))["scene"]["id"]

    async def create(name: str, parent: int | None = None) -> dict:
        args = {"scene": sid, "name": name, "type": "empty"}
        if parent is not None:
            args["parent"] = parent
        made = await ed.call("create_entity", **args)
        return made["entity"]

    a = (await create("A"))["id"]
    b = (await create("B"))["id"]
    blue_a = await create("Blue", a)
    blue_b = await create("Blue", b)
    ed.check_eq((blue_a["name"], blue_b["name"]), ("Blue", "Blue"), "a Blue under another parent is not a sibling")
    ed.check_eq((await create("Blue", a))["name"], "Blue 2", "A already has a Blue")
    ed.check_eq((await create("Blue"))["name"], "Blue", "no root is named Blue")

    copies = (await ed.call("duplicate_entities", scene=sid, entities=[blue_b["id"]]))["created"]
    ed.check_eq(copies[0]["name"], "Blue 2", "the copy beside B's Blue")
    ed.check_eq(copies[0]["path"], "B/Blue 2")

    await ed.call("copy_entities", scene=sid, entities=[blue_a["id"]])
    pasted = (await ed.call("paste_entities", scene=sid, parent=b))["created"]
    ed.check_eq(pasted[0]["name"], "Blue 3", "pasted below B, which has Blue and Blue 2")
    pasted_root = (await ed.call("paste_entities", scene=sid))["created"]
    ed.check_eq(pasted_root[0]["name"], "Blue 2", "pasted at the root, beside the root Blue")

    # rename keeps the name as typed (Unity): B then has two children named Blue
    await ed.call("rename_entity", scene=sid, entity=copies[0]["id"], name="Blue")
    ed.check_eq((await ed.call("find_entities", scene=sid, name="Blue"))["count"], 4, "rename does not number")

    # the same names from Lua in Play: findEntity under a parent, findChild
    await ed.call("play", action="start", scene=sid, auto_pause=True, fixed_fps=30)
    try:
        found = await ed.call("eval_lua", code=(
            "local s = Engine.getScene(); local a, b = GameObject.find('/A'), GameObject.find('/B')\n"
            "local blueA, blueB = s:findEntity('Blue', a.entity), s:findEntity('Blue', b.entity)\n"
            "return GameObject(s, blueA).parent.entity == a.entity, GameObject(s, blueB).parent.entity == b.entity,\n"
            "    b:findChild('Blue 3').parent.entity == b.entity, a:findChild('Blue 2').parent.entity == a.entity"))
        ed.check_eq(found["values"], [True, True, True, True], "lookups under a parent")
    finally:
        await ed.call("play", action="stop")


async def test_same_named_siblings_resolve_with_a_note(ed: Editor):
    """#60: two roots named "Ctl" (a rebuilt scene; rename keeps a name as typed) have the paths
    "Ctl" and "Ctl#1". "Ctl" still picks the first, and the result says which and names the other."""
    sid = (await ed.call("create_scene", name="Rebuilt", type="3d"))["scene"]["id"]
    old = (await ed.call("create_entity", scene=sid, name="Ctl", type="empty"))["entity"]["id"]
    new = (await ed.call("create_entity", scene=sid, name="Ctl", type="empty"))["entity"]["id"]
    await ed.call("rename_entity", scene=sid, entity=new, name="Ctl")

    r = await ed.call_raw("set_properties", {"scene": sid, "entity": "Ctl", "values": {"transform": {"position": [1, 2, 3]}}})
    ed.check(not r.is_error, f"set_properties: {r.text[:300]}")
    ed.check_eq([e["id"] for e in r.value["entities"]], [old], "a path without #N is the first sibling")
    for where, text in (("next", r.value.get("next", "")), ("text", r.text)):
        ed.check_in(f"{new} (Ctl#1)", text, f"the {where} names the other Ctl")
        ed.check_in(str(old), text, f"the {where} names the one picked")
    explicit = await ed.call("set_properties", scene=sid, entity="Ctl#1", values={"transform": {"position": [4, 5, 6]}})
    ed.check_eq([e["id"] for e in explicit["entities"]], [new])
    ed.check("Ctl#1" not in explicit.get("next", ""), f"an explicit #N path picks without a note: {explicit}")
    by_id = await ed.call("get_entity", scene=sid, entity=old)
    ed.check("next" not in by_id or "Ctl#1" not in by_id["next"], f"an id picks without a note: {by_id.get('next')}")


async def test_child_path_under_the_second_parent(ed: Editor):
    """#63: "Rock 1" under both "Meteor 01" and "Meteor 02": each path reaches its own rock."""
    sid = (await ed.call("create_scene", name="Meteors", type="3d"))["scene"]["id"]
    m1 = (await ed.call("create_entity", scene=sid, name="Meteor 01", type="empty"))["entity"]["id"]
    m2 = (await ed.call("create_entity", scene=sid, name="Meteor 02", type="empty"))["entity"]["id"]
    r1 = (await ed.call("create_entity", scene=sid, name="Rock 1", type="cube", parent=m1))["entity"]
    r2 = (await ed.call("create_entity", scene=sid, name="Rock 1", type="cube", parent=m2))["entity"]
    ed.check_eq((r1["path"], r2["path"]), ("Meteor 01/Rock 1", "Meteor 02/Rock 1"))
    for path, rock in (("Meteor 02/Rock 1", r2["id"]), ("Meteor 01/Rock 1", r1["id"])):
        done = await ed.call("set_properties", scene=sid, entity=path, values={"transform": {"position": [0, 1, 0]}})
        ed.check_eq([e["id"] for e in done["entities"]], [rock], path)
    got = await ed.call("get_entity", scene=sid, entity={"path": "Meteor 02/Rock 1"})
    ed.check_eq(got["id"], r2["id"], "the {path} form")


async def test_duplicate_returns_the_copies_only(ed: Editor):
    """#612: duplicate_entities' created lists the copied roots in order, not their children."""
    sid = (await ed.call("create_scene", name="Copies", type="3d"))["scene"]["id"]
    door = (await ed.call("create_entity", scene=sid, name="Door", type="empty"))["entity"]["id"]
    await ed.call("create_entity", scene=sid, name="Hinge", type="empty", parent=door)
    await ed.call("create_entity", scene=sid, name="Handle", type="cube", parent=door)
    lamp = (await ed.call("create_entity", scene=sid, name="Lamp", type="empty"))["entity"]["id"]
    created = (await ed.call("duplicate_entities", scene=sid, entities=[door, lamp]))["created"]
    ed.check_eq([c["path"] for c in created], ["Door 2", "Lamp 2"], "the copies, in order, without their children")
    tree = await ed.call("find_entities", scene=sid, name="Hinge")
    ed.check_eq(tree["count"], 2, "the copy has its children all the same")


async def test_create_with_a_fixed_id(ed: Editor):
    """#506: a generator rebuilding a scene gives each GameObject its old id back."""
    sid = (await ed.call("create_scene", name="Generated", type="3d"))["scene"]["id"]
    floor = await ed.call("create_entity", scene=sid, name="Floor", type="cube", id=50000)
    ed.check_eq((floor["entity_id"], floor["entity"]["id"]), (50000, 50000), "the id given")
    await ed.call("delete_entities", scene=sid, entity=50000)
    again = await ed.call("create_entity", scene=sid, name="Floor", type="cube", id=50000)
    ed.check_eq(again["entity_id"], 50000, "rebuilt with the same id")
    await ed.call("undo", scene=sid)
    await ed.call("redo", scene=sid)
    ed.check_eq((await ed.call("get_entity", scene=sid, entity=50000))["name"], "Floor", "redo keeps the id")
    taken = await ed.check_error("create_entity", scene=sid, name="Wall", type="cube", id=50000, contains="taken")
    ed.check_in("Floor", taken, "the error names who has it")
    await ed.check_error("create_entity", scene=sid, name="Low", type="empty", id=12, contains="1001")
    auto = (await ed.call("create_entity", scene=sid, name="Next", type="empty"))["entity_id"]
    ed.check(auto != 50000, "a new id never takes a fixed one")


async def test_cone_and_quad_primitives(ed: Editor):
    """#77: create_entity cone and quad (Unity's 1 x 1 Quad, no longer an alias of the 10 x 10 plane)."""
    sid = (await ed.call("create_scene", name="Shapes", type="3d"))["scene"]["id"]
    for kind, name in (("cone", "Cone"), ("quad", "Quad")):
        made = (await ed.call("create_entity", scene=sid, type=kind))["entity"]
        ed.check_eq(made["name"], name, f"{kind}: its Unity name")
        got = await ed.call("get_entity", scene=sid, entity=made["id"])
        ed.check_in("mesh", got["components"], f"{kind}: a mesh")
