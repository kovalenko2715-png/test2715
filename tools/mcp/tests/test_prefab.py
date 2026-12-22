"""Prefab MCP transactions on authored two-object assets, independent of sample games."""

from harness import Editor

EDITOR = {"create": True, "name": "Prefab contracts"}
CI = True


async def fixture(ed, name):
    sid = (await ed.call("create_scene", name=name, type="3D", path=f"scenes/{name}"))["scene"]["id"]
    root = (await ed.call("create_entity", scene=sid, type="empty", name="Root", scale=[1, 1, 1]))["entity_id"]
    child = (await ed.call("create_entity", scene=sid, type="empty", name="Child", parent=root, position=[0, 1, 0]))["entity_id"]
    path = f"prefabs/{name}.prefab"
    await ed.call("create_prefab", scene=sid, entity=root, path=path)
    other = (await ed.call("instantiate_prefab", scene=sid, prefab=path, name="Other", position=[5, 0, 0]))["instance"]["id"]
    return sid, root, child, other, path


async def value(ed, sid, entity, name):
    out = await ed.call("get_entity", scene=sid, entity=entity, components=["transform"], properties=[name])
    return out["components"]["transform"][name]


async def edit(ed, sid, entity, name, data):
    await ed.call("set_properties", scene=sid, entity=entity, values={"transform": {name: data}})


async def info(ed, sid, entity):
    return await ed.call("get_prefab_info", scene=sid, entity=entity, usage=False)


async def test_property_override_apply_revert(ed: Editor):
    sid, root, child, other, path = await fixture(ed, "Properties")
    ed.check_eq(await value(ed, sid, other, "position"), [5, 0, 0], "instantiation applies the authored placement")
    await edit(ed, sid, "Other/Child", "scale", [2, 2, 2])
    await ed.call("prefab_overrides", scene=sid, entity="Other/Child", action="apply", component="transform", properties=["scale"])
    ed.check_eq(await value(ed, sid, child, "scale"), [2, 2, 2], "apply reaches another instance")
    ed.check_eq((await info(ed, sid, other))["overrides"], [])
    await ed.call("undo", scene=sid)
    ed.check_eq(await value(ed, sid, child, "scale"), [1, 1, 1])
    ed.check((await info(ed, sid, other))["overrides"], "undo restores the local override")
    await ed.call("redo", scene=sid)
    ed.check_eq(await value(ed, sid, child, "scale"), [2, 2, 2])
    await edit(ed, sid, "Other/Child", "scale", [3, 3, 3])
    await ed.call("prefab_overrides", scene=sid, entity="Other/Child", action="revert", component="transform", properties=["scale"])
    ed.check_eq(await value(ed, sid, "Other/Child", "scale"), [2, 2, 2], "revert uses the current asset value")
    await ed.call("undo", scene=sid)
    ed.check_eq(await value(ed, sid, "Other/Child", "scale"), [3, 3, 3], "revert is undoable")


async def test_instantiate_name_and_rotation(ed: Editor):
    """#576: an explicit name is numbered when a sibling has it (as create_entity's), so a re-run batch
    never makes a second "Gate" that paths cannot tell apart; rotation places it turned in the same
    undo step."""
    sid, root, child, other, path = await fixture(ed, "Placed")
    first = (await ed.call("instantiate_prefab", scene=sid, prefab=path, name="Gate", position=[0, 0, 2],
                           rotation={"euler": [0, 90, 0]}))["instance"]
    again = (await ed.call("instantiate_prefab", scene=sid, prefab=path, name="Gate"))["instance"]
    ed.check_eq((first["name"], again["name"]), ("Gate", "Gate 2"), "the second Gate is numbered")
    ed.check_eq(again["path"], "Gate 2")
    expected = [0, 0.70711, 0, 0.70711]

    def turned_90(q) -> bool:
        return any(all(abs(sign * a - b) < 1e-3 for a, b in zip(q, expected)) for sign in (1, -1))

    turned = await value(ed, sid, first["id"], "rotation")
    ed.check(turned_90(turned["quat"]), f"rotation applied: {turned}")
    ed.check_eq(await value(ed, sid, first["id"], "position"), [0, 0, 2], "with its position")
    await ed.call("undo", scene=sid)
    await ed.call("undo", scene=sid)
    found = await ed.call("find_entities", scene=sid, name="Gate*")
    ed.check_eq(found["count"], 0, "each instance is one undo step")
    await ed.call("redo", scene=sid)
    ed.check_eq((await ed.call("get_entity", scene=sid, entity="Gate"))["id"], first["id"], "redo: the same instance")
    turned = await value(ed, sid, "Gate", "rotation")
    ed.check(turned_90(turned["quat"]), f"redo keeps the rotation: {turned}")

    # #1067: scale in the same step, so a generator needs no set_transform per instance
    scaled = (await ed.call("instantiate_prefab", scene=sid, prefab=path, name="Wall", position=[4, 0, 0],
                            scale=[2, 3, 1]))["instance"]
    ed.check_eq(await value(ed, sid, scaled["id"], "scale"), [2, 3, 1], "scale applied")
    ed.check_eq(await value(ed, sid, scaled["id"], "position"), [4, 0, 0], "with its position")
    await ed.call("undo", scene=sid)
    ed.check_eq((await ed.call("find_entities", scene=sid, name="Wall*"))["count"], 0, "the scaled instance is one undo step")
    await ed.call("redo", scene=sid)
    ed.check_eq(await value(ed, sid, "Wall", "scale"), [2, 3, 1], "redo keeps the scale")
    await ed.check_error("instantiate_prefab", scene=sid, prefab=path, scale=[2, 3], contains="scale must be [x,y,z]")
    # it replaces the prefab root's own scale, as rotation replaces its rotation (not multiplied)
    big = (await ed.call("create_entity", scene=sid, type="empty", name="Big", scale=[2, 2, 2]))["entity_id"]
    await ed.call("create_prefab", scene=sid, entity=big, path="prefabs/Big.prefab")
    placed = (await ed.call("instantiate_prefab", scene=sid, prefab="prefabs/Big.prefab", scale=[1, 3, 1]))["instance"]
    ed.check_eq(await value(ed, sid, placed["id"], "scale"), [1, 3, 1], "the given scale, not times the root's [2,2,2]")


async def test_undo_overrides(ed: Editor):
    """S24 R31 / AC14: each value-changing edit of a prefab instance's GameObject records its
    override; undo gives back the value and the override list exactly, redo the edit's."""
    sid, root, child, other, path = await fixture(ed, "UndoOverrides")
    member = (await ed.call("get_entity", scene=sid, entity="Other/Child"))["id"]

    async def snapshot():
        # the GameObject's own values (the world transform follows a frame later)
        got = await ed.call("get_entity", scene=sid, entity=member)
        value = {k: got.get(k) for k in ("name", "active", "tag", "layer")}
        value["components"] = got.get("components")
        return value, (await info(ed, sid, other))["overrides"]

    edits = [
        ("set_properties", {"entity": member, "values": {"transform": {"position": [0, 4, 0]}}}),
        ("set_transform", {"entity": member, "scale": [3, 3, 3]}),
        ("rename_entity", {"entity": member, "name": "Child Renamed"}),
        ("set_entity_state", {"entity": member, "active": False}),
        ("add_component", {"entity": member, "component": "light"}),
        ("reset_component", {"entity": member, "component": "transform"}),
    ]
    for tool, args in edits:
        before_value, before_overrides = await snapshot()
        await ed.call(tool, scene=sid, **args)
        edit_value, edit_overrides = await snapshot()
        ed.check(edit_overrides != before_overrides, f"{tool}: no override recorded: {edit_overrides}")
        await ed.call("undo", scene=sid)
        value, listed = await snapshot()
        ed.check_eq(value, before_value, f"{tool}: undo value")
        ed.check_eq(listed, before_overrides, f"{tool}: undo overrides")
        await ed.call("redo", scene=sid)
        value, listed = await snapshot()
        ed.check_eq(listed, edit_overrides, f"{tool}: redo overrides")
        await ed.call("undo", scene=sid)


async def test_other_override_kinds(ed: Editor):
    sid, root, child, other, path = await fixture(ed, "Structure")
    await ed.call("add_component", scene=sid, entity="Other/Child", component="audiosource")
    await ed.call("prefab_overrides", scene=sid, entity="Other/Child", action="apply", kind="added_component")
    got = await ed.call("get_entity", scene=sid, entity=child, detail="summary")
    ed.check_in("audiosource", got["components"], "component application reaches the other instance")
    await ed.call("undo", scene=sid)
    got = await ed.call("get_entity", scene=sid, entity=child, detail="summary")
    ed.check("audiosource" not in got["components"], "undo restores the asset and other instance")
    await ed.call("prefab_overrides", scene=sid, entity="Other/Child", action="revert", kind="added_component")
    flag = (await ed.call("create_entity", scene=sid, type="empty", name="Flag", parent=other))["entity_id"]
    await ed.call("prefab_overrides", scene=sid, entity=flag, action="apply", kind="added_gameobject")
    ed.check_eq((await info(ed, sid, "Root/Flag"))["owner"]["prefab"], path)
    await ed.call("undo", scene=sid)
    await ed.call("prefab_overrides", scene=sid, entity=flag, action="revert", kind="added_gameobject")
    await ed.check_error("get_entity", scene=sid, entity="Other/Flag", contains="No GameObject")
    await ed.call("delete_entities", scene=sid, entity="Other/Child")
    removed = (await info(ed, sid, other))["overrides"]
    ed.check(any(item["kind"] == "removed_gameobject" and item["name"] == "Child" for item in removed))
    await ed.call("prefab_overrides", scene=sid, entity=other, action="revert", kind="removed_gameobject", name="Child")
    ed.check_eq(await value(ed, sid, "Other/Child", "position"), [0, 1, 0])
    extra = (await ed.call("create_entity", scene=sid, type="empty", name="Extra", parent=root))["entity_id"]
    await ed.call("add_to_prefab", scene=sid, entity=extra)
    ed.check_eq((await info(ed, sid, "Other/Extra"))["owner"]["prefab"], path)
    await ed.call("remove_from_prefab", scene=sid, entity=extra)
    await ed.check_error("get_entity", scene=sid, entity="Other/Extra", contains="No GameObject")
    ed.check(not (await info(ed, sid, extra)).get("owner"), "removing membership leaves the original object as ordinary scene content")
    await ed.call("undo", scene=sid)
    ed.check_eq((await info(ed, sid, "Other/Extra"))["owner"]["prefab"], path)


async def test_variants(ed: Editor):
    sid, root, child, other, path = await fixture(ed, "Variants")
    await edit(ed, sid, other, "scale", [3, 3, 3])
    variant = (await ed.call("create_prefab_variant", scene=sid, entity=other, path="prefabs/Variant.prefab"))["path"]
    await ed.call("create_prefab_variant", base=variant, path="prefabs/Variant2.prefab")
    nested = (await ed.call("instantiate_prefab", scene=sid, prefab="prefabs/Variant2.prefab", name="Nested"))["instance"]["id"]
    ed.check_eq((await info(ed, sid, nested))["prefab"]["variant_chain"], ["prefabs/Variant2.prefab", variant, path])
    ed.check_eq(await value(ed, sid, nested, "scale"), [3, 3, 3])
    await edit(ed, sid, "Nested/Child", "position", [0, 4, 0])
    await ed.call("prefab_overrides", scene=sid, entity="Nested/Child", action="apply", component="transform", properties=["position"], target=path)
    ed.check_eq(await value(ed, sid, child, "position"), [0, 4, 0], "targeting the base reaches a base instance")
    opened = await ed.call("prefab_mode", action="open", prefab=variant, auto_save=False)
    stage, root_in_stage = opened["scene_id"], opened["root"]["id"]
    await ed.call("prefab_overrides", scene=stage, entity=root_in_stage, action="revert", component="transform", properties=["scale"])
    await ed.call("prefab_mode", action="close", unsaved="save")
    ed.check_eq(await value(ed, sid, other, "scale"), [1, 1, 1])
    ed.check_eq(await value(ed, sid, nested, "scale"), [1, 1, 1], "variant-of-variant follows a saved variant stage")
    await ed.call("set_standalone_prefab", prefab="prefabs/Variant2.prefab", standalone=True)
    await ed.call("save_scene", scene=sid)
    async with Editor(project=ed.project) as reopened:
        loaded = (await reopened.call("open_scene", scene="scenes/Variants.scene"))["scene"]["id"]
        reopened.check_eq(await value(reopened, loaded, "Nested/Child", "position"), [0, 4, 0], "applied base data survives reopening")
        reopened.check_eq(await value(reopened, loaded, "Nested", "scale"), [1, 1, 1])
        assets = (await reopened.call("list_prefabs", filter="Variant2"))["prefabs"]
        reopened.check(assets[0]["standalone"], "standalone export eligibility persists in project settings")


async def test_prefab_mode(ed: Editor):
    sid, root, child, other, path = await fixture(ed, "Stage")
    await edit(ed, sid, child, "position", [0, 7, 0])
    opened = await ed.call("prefab_mode", action="open", prefab=path, auto_save=False)
    stage = opened["scene_id"]
    await edit(ed, stage, "Root/Child", "position", [0, 2, 0])
    ed.check_eq(await value(ed, sid, "Other/Child", "position"), [0, 1, 0], "unsaved edits do not reach instances")
    await ed.call("prefab_mode", action="save")
    ed.check_eq(await value(ed, sid, "Other/Child", "position"), [0, 2, 0])
    ed.check_eq(await value(ed, sid, child, "position"), [0, 7, 0], "saving preserves an instance override")
    await ed.call("prefab_mode", action="status", auto_save=True)
    await edit(ed, stage, "Root/Child", "position", [0, 5, 0])
    for _ in range(240):
        if not (await ed.call("prefab_mode", action="status"))["stages"][-1]["modified"]:
            break
        await ed.call("wait", frames=2)
    ed.check_eq(await value(ed, sid, "Other/Child", "position"), [0, 5, 0], "auto save updated the instance")
    await ed.call("prefab_mode", action="status", auto_save=False)
    await edit(ed, stage, "Root/Child", "position", [0, 9, 0])
    await ed.check_error("prefab_mode", action="close", unsaved="cancel", contains="unsaved")
    await ed.call("prefab_mode", action="close", unsaved="discard")
    ed.check_eq(await value(ed, sid, "Other/Child", "position"), [0, 5, 0], "discard leaves the saved asset intact")
    ed.check_eq(await value(ed, sid, child, "position"), [0, 7, 0])


async def test_unpack_and_replace(ed: Editor):
    sid, root, child, other, path = await fixture(ed, "Replacement")
    await edit(ed, sid, other, "scale", [3, 3, 3])
    variant = (await ed.call("create_prefab_variant", scene=sid, entity=other, path="prefabs/ReplacementVariant.prefab"))["path"]
    await edit(ed, sid, child, "scale", [4, 4, 4])
    await ed.call("replace_prefab", scene=sid, entity=root, prefab=variant)
    ed.check_eq((await info(ed, sid, root))["prefab"]["path"], variant)
    ed.check_eq(await value(ed, sid, child, "scale"), [4, 4, 4], "replacement preserves a matched override")
    await ed.call("undo", scene=sid)
    ed.check_eq((await info(ed, sid, root))["prefab"]["path"], path)
    await ed.call("unpack_prefab", scene=sid, entity=other)
    ed.check_eq((await info(ed, sid, other))["prefab"]["path"], path, "one-level unpack follows the base")
    await ed.call("unpack_prefab", scene=sid, entity=other, completely=True)
    ed.check(not (await info(ed, sid, other))["in_prefab_instance"])
    ed.check_eq(await value(ed, sid, "Other/Child", "position"), [0, 1, 0], "unpack retains content")
    destination = (await ed.call("create_entity", scene=sid, type="empty", name="Destination"))["entity_id"]
    await ed.check_error("move_entity", scene=sid, entity=child, parent=destination, contains="Open the Prefab")
    ed.check_eq((await ed.call("get_entity", scene=sid, entity=child, detail="summary"))["parent"]["id"], root)
    await ed.call("move_entity", scene=sid, entity=root, parent=destination)
    ed.check_eq((await ed.call("get_entity", scene=sid, entity=root, detail="summary"))["parent"]["id"], destination)


async def test_create_prefab_overwrite(ed: Editor):
    """S98 REQ-21 / AC19: create_prefab overwrite replaces a prefab's content with a GameObject's and
    keeps its GUID; every instance updates with its overrides kept (an instance's GameObjects keep
    their identity whatever their names), the source is an instance afterwards, and one undo puts
    the old content back. Without overwrite the refusal names it."""
    sid, root, child, other, path = await fixture(ed, "Overwrite")
    guid = (await ed.call("get_prefab_info", prefab=path, usage=False))["guid"]
    await edit(ed, sid, "Other/Child", "scale", [2, 2, 2])
    ed.check((await info(ed, sid, other))["overrides"], "Other's Child scale is an override")

    # the new content: Root's instance edited (its Child moved and renamed, a GameObject added)
    await edit(ed, sid, child, "position", [0, 3, 0])
    await ed.call("rename_entity", scene=sid, entity=child, name="Pillar")
    await ed.call("create_entity", scene=sid, type="empty", name="Extra", parent=root, position=[1, 0, 0])

    refused = await ed.call("create_prefab", scene=sid, entity=root, path=path, expect_error=True)
    ed.check("overwrite" in refused, f"the refusal names overwrite: {refused}")

    made = await ed.call("create_prefab", scene=sid, entity=root, path=path, overwrite=True)
    ed.check_eq(made["prefabs"][0]["guid"], guid, "the GUID stays")
    ed.check(made["prefabs"][0].get("overwritten"), f"reported as an overwrite: {made}")
    ed.check_eq((await ed.call("get_prefab_info", prefab=path, usage=False))["guid"], guid, "the asset's GUID stays")
    ed.check_eq(await value(ed, sid, "Other/Pillar", "position"), [0, 3, 0], "an instance shows the new content")
    ed.check_eq(await value(ed, sid, "Other/Pillar", "scale"), [2, 2, 2], "and keeps its override on the renamed GameObject")
    ed.check_eq(await value(ed, sid, "Other/Extra", "position"), [1, 0, 0], "the new GameObject reaches the instance")
    ed.check_eq(await value(ed, sid, "Other", "position"), [5, 0, 0], "the instance root keeps its placement")
    now = await info(ed, sid, root)
    ed.check(now["is_instance_root"] and now["owner"]["prefab"] == path, f"the source is an instance of the prefab: {now}")
    ed.check_eq(now["overrides"], [], "its edits are the prefab's now")
    text = (ed.project / path).read_text()
    ed.check("Extra" in text and "Pillar" in text and guid in text, "the file holds the new content and the GUID")

    await ed.call("undo", scene=sid)
    ed.check_eq(await value(ed, sid, "Other/Child", "position"), [0, 1, 0], "undo: the old content")
    ed.check_eq(await value(ed, sid, "Other/Child", "scale"), [2, 2, 2], "undo: the override stays")
    gone = await ed.call_raw("get_entity", {"scene": sid, "entity": "Other/Extra"})
    ed.check(gone.is_error, "undo: the new GameObject left the instance")
    text = (ed.project / path).read_text()
    ed.check("Extra" not in text and "Pillar" not in text and guid in text, "undo writes the old content back, same GUID")
    back = await info(ed, sid, root)
    ed.check(back["is_instance_root"] and back["overrides"], f"undo: the source is the edited instance again: {back}")
    ed.check_eq(await value(ed, sid, "Root/Pillar", "position"), [0, 3, 0], "with its edits as overrides")

    await ed.call("redo", scene=sid)
    ed.check_eq(await value(ed, sid, "Other/Extra", "position"), [1, 0, 0], "redo overwrites again")
    ed.check_eq((await ed.call("get_prefab_info", prefab=path, usage=False))["guid"], guid, "redo keeps the GUID")

    # a prefab cannot hold an instance of itself
    holder = (await ed.call("create_entity", scene=sid, type="empty", name="Holder"))["entity_id"]
    await ed.call("instantiate_prefab", scene=sid, prefab=path, parent=holder, name="Inner")
    msg = await ed.call("create_prefab", scene=sid, entity=holder, path=path, overwrite=True, expect_error=True)
    ed.check("contain itself" in msg, f"self-containment refused: {msg}")
    # a file that is not a prefab is never overwritten
    await ed.call("write_file", path="data/notes.json", content="{}")
    msg = await ed.call("create_prefab", scene=sid, entity=holder, path="data/notes.json", overwrite=True, expect_error=True)
    ed.check("not a prefab" in msg, f"a non-prefab file is refused: {msg}")
    ed.check_eq((ed.project / "data" / "notes.json").read_text(), "{}", "and stays as it was")


MOVER_SCRIPT = """local PrefabMover = {
    properties = {
        { name = "speed", type = "float", default = 1.0 },
        { name = "jump", type = "float", default = 2.0 },
    }
}
return PrefabMover
"""


async def test_script_property_overrides(ed: Editor):
    """S106 R47 / AC12: set_script_properties on an instance overrides that one property, named by
    its script's class; get_prefab_info reports it with its values; a later prefab edit of another
    property reaches the instance; prefab_overrides takes either name of it."""
    sid = (await ed.call("create_scene", name="ScriptOverrides", type="3D", path="scenes/ScriptOverrides"))["scene"]["id"]
    source = (await ed.call("create_entity", scene=sid, type="empty", name="Mover"))["entity_id"]
    await ed.call("create_script", scene=sid, kind="lua", name="PrefabMover", content=MOVER_SCRIPT, entity=source)
    path = "prefabs/PrefabMover.prefab"
    await ed.call("create_prefab", scene=sid, entity=source, path=path)
    other = (await ed.call("instantiate_prefab", scene=sid, prefab=path, name="Other"))["instance"]["id"]

    async def script_values(entity):
        listed = (await ed.call("list_scripts", scene=sid, entity=entity))["scripts"][0]
        return {p["name"]: p.get("value") for p in listed["properties"]}

    await ed.call("set_script_properties", scene=sid, entity=other, values={"speed": 9})
    got = await ed.call("get_prefab_info", scene=sid, entity=other, usage=False, values=True)
    props = [o for o in got["overrides"] if o["kind"] == "property"]
    ed.check_eq([o["properties"] for o in props], [["scripts[PrefabMover].speed"]], "one property, named by its script's class")
    ed.check(not props[0].get("whole_component"), f"not the whole Script component: {props}")
    ed.check_eq(props[0]["values"]["scripts[PrefabMover].speed"]["value"], 9)
    ed.check_eq(props[0]["values"]["scripts[PrefabMover].speed"]["source"], 1)

    # a prefab edit of the other property (applied from the source instance) reaches it
    await ed.call("set_script_properties", scene=sid, entity=source, values={"jump": 7, "speed": 3})
    await ed.call("prefab_overrides", scene=sid, entity=source, action="apply", component="script")
    ed.check_eq(await script_values(other), {"speed": 9, "jump": 7}, "jump follows the prefab, speed stays overridden")

    # the index name the Inspector and set_properties use selects it too
    await ed.call("prefab_overrides", scene=sid, entity=other, action="revert", component="script", properties=["scripts[0].speed"])
    ed.check_eq(await script_values(other), {"speed": 3, "jump": 7}, "revert gives the prefab's value back")
    ed.check_eq((await info(ed, sid, other))["overrides"], [], "and drops the override")
    await ed.call("undo", scene=sid)
    ed.check_eq((await script_values(other))["speed"], 9, "undo gives the override back")


WALKER_SCRIPT = """local PrefabWalker = {
    properties = {
        {name = "life", type = "int", default = 3},
        {name = "path", type = "list", of = "vec2"},
        {name = "type", type = "string", default = "grunt"},
        {name = "loot", type = "list", of = "int"},
    },
}

return PrefabWalker
"""


async def test_several_script_properties_in_one_set_properties(ed: Editor):
    """Several script properties in one set_properties call (lists, and names like a script entry's
    own keys) all reach their properties and leave the script whole, on a prefab instance and on a
    plain GameObject; a name the script does not declare is refused"""
    sid = (await ed.call("create_scene", name="ScriptBatch", type="3D", path="scenes/ScriptBatch"))["scene"]["id"]
    source = (await ed.call("create_entity", scene=sid, type="empty", name="Walker"))["entity_id"]
    created = await ed.call("create_script", scene=sid, kind="lua", name="PrefabWalker", content=WALKER_SCRIPT, entity=source)
    plain = (await ed.call("create_entity", scene=sid, type="empty", name="Plain"))["entity_id"]
    await ed.call("attach_script", scene=sid, entity=plain, path=created["path"])
    await ed.call("create_prefab", scene=sid, entity=source, path="prefabs/PrefabWalker.prefab")
    other = (await ed.call("instantiate_prefab", scene=sid, prefab="prefabs/PrefabWalker.prefab", name="Other"))["instance"]["id"]
    values = {"scripts[0].life": 7, "scripts[0].path": [[1, 2], [3, 4]], "scripts[0].type": "archer", "scripts[0].loot": [5, 6]}
    for entity in (other, plain):
        await ed.call("set_properties", scene=sid, entity=entity, values={"script": values})
        listed = (await ed.call("list_scripts", scene=sid, entity=entity))["scripts"]
        ed.check_eq(len(listed), 1, f"the script stays: {listed}")
        got = {p["name"]: p.get("value") for p in listed[0]["properties"]}
        ed.check_eq((got["life"], got["type"], got["loot"]), (7, "archer", [5, 6]), f"every property set: {got}")
        ed.check_eq([list(p) for p in got["path"]], [[1, 2], [3, 4]], f"the list named path: {got}")
        ed.check("PrefabWalker.lua" in str(listed[0].get("path")), f"the script's own path untouched: {listed[0]}")
    await ed.check_error("set_properties", scene=sid, entity=plain, values={"script": {"scripts[0].className": "Other"}}, contains="no such script property")
