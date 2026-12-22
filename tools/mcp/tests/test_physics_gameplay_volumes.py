"""docs/specs/physics-gameplay-volumes.md AC9: Launch Pads, Area and Surface Effectors and per-part
physics materials through the agent tools. The components go on through add_component and
set_properties with undo; query_physics mode trajectory solves and sweeps an arc in Edit mode (the
edit-time world stays empty after it) and in Play, and next names the least speed when the target is
out of reach; a crate on a pad lands near the target in Play and get_runtime_entity reads the pad's
launches and an effector's bodies; hits carry physics_material; edit_colliders takes
physics_materials on a mesh collider only; configure_game_view switches the debug colours."""

from harness import Editor

CI = True
EDITOR = {"create": True, "name": "Physics Gameplay Volumes"}
TIMEOUT = 900


async def material(ed: Editor, name: str, friction: float) -> str:
    path = f"assets/physics/{name}.physicsmaterial"
    await ed.call("edit_physics_material", path=path, create="3d", friction=friction)
    return path


async def pad_scene(ed: Editor, name: str) -> int:
    sid = (await ed.call("create_scene", name=name, type="3d", path=f"scenes/{name}"))["scene"]["id"]
    await ed.call("create_entity", scene=sid, name="Floor", type="box", position=[0, -0.5, 0], scale=[60, 1, 60])
    await ed.call("edit_colliders", scene=sid, entity="Floor", body_type="static", add=[{"shape": "box"}])
    await ed.call("create_entity", scene=sid, name="Pad", type="empty", position=[0, 0.25, 0])
    await ed.call("edit_colliders", scene=sid, entity="Pad", body_type="static",
                  add=[{"shape": "box", "size": [2, 0.5, 2], "is_trigger": True, "fit": False}])
    await ed.call("add_component", scene=sid, entity="Pad", component="LaunchPad",
                  values={"launchpad": {"targetOffset": [10, 0.25, 0], "flightTime": 1.2, "refireDelay": 5}})
    await ed.call("create_entity", scene=sid, name="Crate", type="cube", position=[0, 0.5, 0], scale=[0.5, 0.5, 0.5])
    await ed.call("edit_colliders", scene=sid, entity="Crate", body_type="dynamic", add=[{"shape": "box", "size": [1, 1, 1], "fit": False}])
    await ed.call("create_entity", scene=sid, name="Wall", type="box", position=[6, 2, 6], scale=[1, 4, 4])
    await ed.call("edit_colliders", scene=sid, entity="Wall", body_type="static", add=[{"shape": "box"}])
    await ed.call("create_entity", scene=sid, type="camera", name="Cam", position=[5, 4, 14])
    await ed.call("save_scene", scene=sid)
    return sid


async def test_components_through_the_component_tools(ed: Editor):
    sid = (await ed.call("create_scene", name="Volumes", type="3d", path="scenes/Volumes"))["scene"]["id"]
    holder = (await ed.call("create_entity", scene=sid, name="Fan", type="empty"))["entity_id"]
    types = await ed.call("list_component_types")
    listed = str(types)
    for name in ("LaunchPad", "AreaEffector", "SurfaceEffector", "LaunchPad2D", "AreaEffector2D", "SurfaceEffector2D"):
        ed.check(name in listed or name.lower() in listed, f"{name} is a component type")
    await ed.call("add_component", scene=sid, entity=holder, component=["AreaEffector", "SurfaceEffector"])
    got = (await ed.call("get_entity", scene=sid, entity=holder))["components"]
    area = got["areaeffector"]
    ed.check_eq((area["forceMagnitude"], area["forceTarget"], area["useColliderMask"]), (10, "rigidbody", False), f"{area}")
    ed.check_eq(got["surfaceeffector"]["forceScale"], 0.1, f"{got['surfaceeffector']}")
    await ed.call("set_properties", scene=sid, entity=holder,
                  values={"areaeffector": {"forceMagnitude": 25.0, "forceDirection": [0, 0, 1], "forceTarget": "collider"}})
    area = (await ed.call("get_entity", scene=sid, entity=holder, components=["areaeffector"]))["components"]["areaeffector"]
    ed.check_eq((area["forceMagnitude"], area["forceDirection"], area["forceTarget"]), (25, [0, 0, 1], "collider"), f"{area}")
    await ed.call("undo", scope="scene", scene=sid)
    area = (await ed.call("get_entity", scene=sid, entity=holder, components=["areaeffector"]))["components"]["areaeffector"]
    ed.check_eq(area["forceMagnitude"], 10, "one undo step")
    # a controller opts in
    walker = (await ed.call("create_entity", scene=sid, name="Walker", type="empty"))["entity_id"]
    await ed.call("add_component", scene=sid, entity=walker, component="CharacterController",
                  values={"charactercontroller": {"affectedByEffectors": True}})
    controller = (await ed.call("get_entity", scene=sid, entity=walker, components=["charactercontroller"]))["components"]["charactercontroller"]
    ed.check_eq(controller["affectedByEffectors"], True, f"{controller}")


async def test_trajectory_in_edit_mode(ed: Editor):
    await ed.call("tool_groups", enable=["physics"])
    sid = await pad_scene(ed, "PadEdit")
    got = await ed.call("query_physics", scene=sid, mode="trajectory", entity="Pad")
    ed.check(got["reachable"] is True and abs(got["flight_time"] - 1.2) < 0.02, f"the pad's own solve: {got}")
    ed.check(len(got["points"]) >= 2 and got["point_count"] >= 2, f"{got}")
    # the arc toward the Wall meets it, its material on the hit
    got = await ed.call("query_physics", scene=sid, mode="trajectory", origin=[0, 1, 6], to=[12, 1, 6], flight_time=1.0)
    ed.check(got["hit"] is not None and got["hit"]["name"].endswith("Wall"), f"the wall: {got}")
    ed.check("physics_material" in got["hit"], f"{got['hit']}")
    # out of reach: next names the least speed
    got = await ed.call("query_physics", scene=sid, mode="trajectory", origin=[0, 1, 0], to=[40, 1, 0], speed=5)
    ed.check(got["reachable"] is False and got["min_speed"] > 19, f"{got}")
    ed.check_in("min_speed", got.get("next", ""), "next names the minimum speed")
    await ed.check_error("query_physics", scene=sid, mode="trajectory", origin=[0, 1, 0], to=[4, 1, 0], contains="flight_time")
    await ed.check_error("query_physics", scene=sid, mode="trajectory", origin=[0, 1, 0], to=[4, 1, 0], flight_time="soon",
                         contains="flight_time")
    # the other modes still need their shape
    await ed.check_error("query_physics", scene=sid, mode="cast", origin=[0, 1, 0], direction=[1, 0, 0], contains="shape is required")
    # the edit-time world stays empty after it
    after = (await ed.call("eval_lua", scene=sid, allow_edit_mode=True,
                           code="return Physics.raycast(scene, Vector3(0, 5, 0), Vector3(0, -1, 0), 10).hit"))["values"]
    ed.check(after == [False], f"no collider at edit time after the query: {after}")


async def test_pad_and_effector_in_play(ed: Editor):
    sid = await pad_scene(ed, "PadPlay")
    zone = (await ed.call("create_entity", scene=sid, name="Wind", type="empty", position=[-10, 1, 0]))["entity_id"]
    await ed.call("edit_colliders", scene=sid, entity=zone, body_type="static",
                  add=[{"shape": "box", "size": [4, 2, 4], "is_trigger": True, "fit": False}])
    await ed.call("add_component", scene=sid, entity=zone, component="AreaEffector",
                  values={"areaeffector": {"useGlobalDirection": True, "forceDirection": [0, 0, 1], "forceMagnitude": 5.0}})
    await ed.call("create_entity", scene=sid, name="Leaf", type="cube", position=[-10, 0.5, 0], scale=[0.5, 0.5, 0.5])
    await ed.call("edit_colliders", scene=sid, entity="Leaf", body_type="dynamic", add=[{"shape": "box", "size": [1, 1, 1], "fit": False}])
    await ed.call("save_scene", scene=sid)
    await ed.call("play", action="start", scene=sid, fixed_fps=60, auto_pause=True, render=False)
    try:
        await ed.call("wait", until="object('Pad', 'GameObject'):getLaunchPad().launches > 0", frames=30)
        launch = (await ed.call("get_runtime_entity", entity="Pad", include_script_state=False)).get("launch_pad", {})
        ed.check(launch.get("launches", 0) >= 1 and launch.get("reachable") is True, f"the pad launched: {launch}")
        ed.check(str(launch.get("last_launched", "")).endswith("Crate"), f"{launch}")
        # the 1.2 s flight at 60 steps a second: read it as it comes down, before it slides on
        await ed.call("wait", frames=71)
        crate = await ed.call("get_runtime_entity", entity="Crate", include_script_state=False)
        centre = crate["rigidbody"]["center_of_mass_world"]
        print(f"[test] crate after the flight: {centre}")
        ed.check(abs(centre[0] - 10) < 0.6, f"the crate came down near the target: {centre}")
        wind = await ed.call("get_runtime_entity", entity="Wind", include_script_state=False)
        ed.check(any(str(b["path"]).endswith("Leaf") for b in wind.get("effector", {}).get("bodies", [])), f"{wind.get('effector')}")
        leaf = await ed.call("get_runtime_entity", entity="Leaf", include_script_state=False)
        ed.check(any(str(e["path"]).endswith("Wind") for e in leaf.get("physics", {}).get("effectors", [])), f"{leaf.get('physics')}")
        # Play: the trajectory query sweeps the live world, and draws
        await ed.call("play", action="set", render=True)
        got = await ed.call("query_physics", mode="trajectory", entity="Pad", draw=True)
        ed.check(got["reachable"] is True and got.get("drawn_lines", 0) > 0, f"{got}")
    finally:
        await ed.call("play", action="stop", fixed_fps=0, auto_pause=False, render=True)


async def test_physics_materials_on_hits_and_mesh_slots(ed: Editor):
    await ed.call("tool_groups", enable=["physics"])
    ice = await material(ed, "Ice", 0.02)
    rubber = await material(ed, "Rubber", 1.0)
    sid = (await ed.call("create_scene", name="Surfaces", type="3d", path="scenes/Surfaces"))["scene"]["id"]
    await ed.call("create_entity", scene=sid, name="Rink", type="box", position=[0, -0.5, 0], scale=[10, 1, 10])
    await ed.call("edit_colliders", scene=sid, entity="Rink", body_type="static", add=[{"shape": "box", "material": ice}])
    await ed.call("create_entity", scene=sid, name="Ramp", type="cube", position=[20, 0, 0])
    got = await ed.call("edit_colliders", scene=sid, entity="Ramp", body_type="static",
                        add=[{"shape": "mesh", "physics_materials": [rubber]}])
    ed.check(any(c.get("physics_materials") == [rubber] for c in got.get("colliders", [])), f"listed back: {got}")
    refused = await ed.call_raw("edit_colliders", {"scene": sid, "entity": "Rink", "update": [{"index": 0, "physics_materials": [rubber]}]})
    ed.check(refused.is_error, "physics_materials is for a mesh collider")
    ed.check_in("mesh collider", refused.text)
    await ed.call("save_scene", scene=sid)
    await ed.call("play", action="start", scene=sid, fixed_fps=60, auto_pause=True)
    try:
        await ed.call("wait", frames=3)
        got = await ed.call("query_physics", shape="ray", origin=[0, 5, 0], direction=[0, -1, 0], max_distance=10)
        ed.check_eq(got["hits"][0]["physics_material"], ice, f"{got}")
        got = await ed.call("query_physics", shape="ray", origin=[20, 5, 0], direction=[0, -1, 0], max_distance=10)
        hit = got["hits"][0]
        ed.check_eq((hit["physics_material"], hit.get("submesh")), (rubber, 0), f"the slot's material: {hit}")
        view = await ed.call("configure_game_view", physics_debug=True, physics_debug_color="physics_material")
        ed.check_eq(view.get("physics_debug_color"), "physics_material", f"{view}")
        await ed.check_error("configure_game_view", physics_debug_color="rainbow", contains="body_type or physics_material")
        await ed.call("configure_game_view", physics_debug=False, physics_debug_color="body_type")
    finally:
        await ed.call("play", action="stop", fixed_fps=0, auto_pause=False)
