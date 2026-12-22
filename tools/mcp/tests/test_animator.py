"""The Animator over MCP and Lua (docs/specs/S21-animation.md R29-R31, AC14): an Animator Controller
built with edit_animator_controller (idle, a locomotion blend tree on Speed, jump on a trigger, an
any-state hit), all or nothing, one project undo step, its canonical JSON file; the Animator
component assigned with the generic tools; the edit-mode preview through control_animator
(evaluated, then the scene restored) and sample_animation_pose; an Avatar Mask and an Animation
Montage (A -> B sections, an event); get_animator's settings, rig (humanoid), clips (retargeted
onto the T-pose hero from the animated hero's file) and diagnostics; play mode: parameters and
triggers drive the transitions, a montage plays its sections and calls a Lua script method,
Lua's onStateEnter / onMontageEnded fire; one call through the CLI. Mesh Space Rotation
(docs/specs/mesh-space-rotation.md AC22, AC24): sample_animation_pose's space and solo_layer on the
B- rig with a mask from the spine (the solo spine is 110 degrees from the blended one with the
option off and equal with it on), get_animation {entity}'s Animator coverage with its boundary bones.
Runs on a scratch copy of tools/fixtures/pose-animation (Hero: Mixamo names, Robot: Blender names),
with tools/fixtures/b-rig's b_rig_proxy.gltf (B- names) copied in."""

from __future__ import annotations

import json
import math
import os
import re
import shutil
import subprocess
import tempfile
from pathlib import Path

import harness
from harness import Editor, REPO, free_port

CI = True
TIMEOUT = 1500
PORT = free_port()
TOKEN = "s21-animator-token"
EDITOR = {"project": REPO / "tools" / "fixtures" / "pose-animation", "extra_args": ["--http-port", str(PORT)],
          "settings": {"mcp": {"http_token": TOKEN}}}

CONTROLLER = "assets/anim/hero.controller"
MASK = "assets/anim/upper.mask"
MONTAGE = "assets/anim/wave.montage"
WALK = "assets/models/hero_animated.gltf#Walk"
IDLE = "assets/models/hero_animated.gltf#Idle"
WAVE = "assets/models/hero_animated.gltf#Wave"
TOOLS = ("get_animator", "edit_animator_controller", "control_animator", "edit_avatar_mask", "edit_montage", "sample_animation_pose")
S: dict = {}


def file_json(ed: Editor, rel: str) -> dict:
    return json.loads((ed.project / rel).read_text())


def approx(a, b, eps=1e-4) -> bool:
    if isinstance(a, dict):
        return isinstance(b, dict) and a.keys() == b.keys() and all(approx(a[k], b[k], eps) for k in a)
    if isinstance(a, (list, tuple)):
        return len(a) == len(b) and all(approx(x, y, eps) for x, y in zip(a, b))
    return abs(a - b) <= eps


async def refused(ed: Editor, tool: str, args: dict, contains: str) -> str:
    r = await ed.call_raw(tool, args)
    ed.check(r.is_error, f"{tool} {json.dumps(args)[:300]} should fail, got: {r.text[:500]}")
    ed.check(contains.lower() in r.text.lower(), f"{tool} error should mention {contains!r}: {r.text[:600]}")
    return r.text


def states_of(controller: dict, layer: int = 0) -> dict:
    return {s["name"]: s for s in controller["layers"][layer]["state_machine"]["states"]}


async def live(ed: Editor) -> dict:
    got = await ed.call("get_animator", entity="Hero")
    ed.check("live" in got, f"get_animator has the live state: {json.dumps(got)[:800]}")
    return got["live"]


async def local_rotation(ed: Editor, entity) -> list:
    got = await ed.call("get_entity", entity=entity, components=["transform"])
    return harness.find_key(got, "rotation")


# ---------------------------------------------------------------------------- the tools

async def test_tools_listed(ed: Editor):
    ed.require_tools(*TOOLS)
    for name in TOOLS:
        tool = ed.tool(name)
        ed.check(tool.input_schema.get("type") == "object", f"{name} has an object schema")
    words = ed.tool("edit_animator_controller").description + json.dumps(ed.tool("edit_animator_controller").input_schema)
    for op in ("_parameter", "_state", "_transition", "set_blend_tree", "_sub_state_machine", "set_default_state", "jasper://docs/animator"):
        ed.check(op in words, f"edit_animator_controller names {op}")


async def test_build_controller(ed: Editor):
    ops = [
        {"op": "add_parameter", "name": "Speed", "type": "float"},
        {"op": "add_parameter", "name": "Jump", "type": "trigger"},
        {"op": "add_parameter", "name": "Hit", "type": "trigger"},
        {"op": "add_state", "name": "Idle", "clip": IDLE, "default": True, "position": [300, 100]},
        {"op": "add_state", "name": "Locomotion", "position": [300, 220], "blend_tree": {
            "type": "simple_1d", "parameter": "Speed",
            "children": [{"clip": IDLE, "threshold": 0}, {"clip": WALK, "threshold": 1}]}},
        {"op": "add_state", "name": "Jump", "clip": WAVE, "loop": "once", "position": [520, 220]},
        {"op": "add_state", "name": "Hit", "clip": WAVE, "loop": "once", "tag": "damage", "position": [520, 100]},
        {"op": "add_transition", "from": "Idle", "to": "Locomotion",
         "conditions": [{"parameter": "Speed", "mode": "greater", "threshold": 0.1}], "has_exit_time": False, "duration": 0.2},
        {"op": "add_transition", "from": "Locomotion", "to": "Idle",
         "conditions": [{"parameter": "Speed", "mode": "less", "threshold": 0.1}], "has_exit_time": False, "duration": 0.2},
        {"op": "add_transition", "from": "Locomotion", "to": "Jump", "conditions": [{"parameter": "Jump", "mode": "if"}],
         "has_exit_time": False, "duration": 0.1},
        {"op": "add_transition", "from": "Jump", "to": "Locomotion", "has_exit_time": True, "exit_time": 0.9, "duration": 0.1},
        {"op": "add_transition", "from": "Any State", "to": "Hit", "conditions": [{"parameter": "Hit", "mode": "if"}],
         "duration": 0.05},
        {"op": "add_transition", "from": "Hit", "to": "Idle", "has_exit_time": True, "exit_time": 1.0, "duration": 0.1},
    ]
    r = await ed.call_raw("edit_animator_controller", {"path": CONTROLLER, "create": True, "ops": ops})
    ed.check(not r.is_error, r.text[:1500])
    out = r.structured
    ed.check_eq(out["diagnostics"], [], "a clean controller")
    states = states_of(out["controller"])
    ed.check_eq(sorted(states), ["Hit", "Idle", "Jump", "Locomotion"], "the four states")
    ed.check_eq(out["controller"]["layers"][0]["state_machine"]["default_state"], "Idle", "Idle is the default")
    ed.check(states["Locomotion"]["motion"].get("blend_tree", {}).get("type") == "simple_1d", f"a 1D tree: {states['Locomotion']}")
    ed.check_eq(states["Hit"].get("tag"), "damage", "the tag")
    # the file: canonical JSON with its format, version and GUID
    text = (ed.project / CONTROLLER).read_text()
    data = json.loads(text)
    ed.check_eq((data["format"], data["version"]), ("jasperengine.controller", 2), "format and version")
    ed.check(re.fullmatch(r"[0-9a-f]{32}", data.get("guid", "")), f"a GUID: {data.get('guid')}")
    S["guid"] = data["guid"]
    S["text"] = text
    # the parameters are typed as written
    ed.check_eq([(p["name"], p["type"]) for p in data["parameters"]], [("Speed", "float"), ("Jump", "trigger"), ("Hit", "trigger")],
                "parameters")


async def test_all_or_nothing_and_undo(ed: Editor):
    # a failing op writes nothing, the earlier ops of the call included
    await refused(ed, "edit_animator_controller", {"path": CONTROLLER, "ops": [
        {"op": "add_state", "name": "Extra"}, {"op": "add_transition", "from": "Nowhere", "to": "Extra"}]}, "ops[1]")
    # an op's fields are checked (the listing keeps them free-form)
    await refused(ed, "edit_animator_controller", {"path": CONTROLLER, "ops": [{"op": "add_state", "name": "X", "speeed": 2}]}, "speeed")
    await refused(ed, "edit_animator_controller", {"path": CONTROLLER, "ops": [{"op": "add_state", "name": "X", "speed": "fast"}]}, "number")
    await refused(ed, "edit_animator_controller", {"path": CONTROLLER, "ops": [{"op": "add_stat", "name": "X"}]}, "add_state")
    ed.check_eq((ed.project / CONTROLLER).read_text(), S["text"], "nothing was written")
    await refused(ed, "edit_animator_controller", {"path": CONTROLLER, "ops": [{"op": "add_parameter", "name": "Speed", "type": "int"}]},
                  "Speed")
    await refused(ed, "edit_animator_controller", {"path": "assets/anim/hero.anim", "create": True}, ".controller")
    # one edit, one project undo step
    await ed.call("edit_animator_controller", path=CONTROLLER, ops=[{"op": "add_state", "name": "Extra"}])
    ed.check("Extra" in states_of((await ed.call("get_animator", controller=CONTROLLER))), "the state is added")
    await ed.call("undo", scope="project")
    ed.check_eq((ed.project / CONTROLLER).read_text(), S["text"], "undo restores the file exactly")
    await ed.call("redo", scope="project")
    ed.check("Extra" in states_of((await ed.call("get_animator", controller=CONTROLLER))), "redo adds it back")
    await ed.call("edit_animator_controller", path=CONTROLLER, ops=[{"op": "remove_state", "name": "Extra"}])
    # diagnostics name the unknown parameter of a condition
    out = await ed.call("edit_animator_controller", path=CONTROLLER, ops=[
        {"op": "add_transition", "from": "Idle", "to": "Jump", "conditions": [{"parameter": "Speed", "mode": "greater", "threshold": 5}]},
        {"op": "rename_parameter", "name": "Speed", "new_name": "Velocity"}])
    states = states_of(out["controller"])
    conditions = [c["parameter"] for t in states["Idle"]["transitions"] for c in t.get("conditions", [])]
    ed.check("Speed" not in conditions and "Velocity" in conditions, f"a rename follows into the conditions: {conditions}")
    tree = states["Locomotion"]["motion"]["blend_tree"]
    ed.check_eq(tree["parameter"], "Velocity", "and into the blend tree")
    await ed.call("undo", scope="project")
    ed.check_eq((ed.project / CONTROLLER).read_text(), S["text"], "undone")


async def test_assign_and_inspect(ed: Editor):
    await ed.call("add_component", entity="Hero", component="animator", values={"animator": {"controller": CONTROLLER}})
    got = await ed.call("get_animator", entity="Hero")
    ed.check_eq(got["controller"], CONTROLLER, "the controller is assigned")
    ed.check(got.get("rig", {}).get("humanoid") is True, f"the hero is a humanoid: {json.dumps(got.get('rig'))[:500]}")
    clips = got.get("rig", {}).get("clips", [])
    ed.check(clips and all(c.get("loaded") for c in clips), f"every clip loads: {json.dumps(clips)[:800]}")
    ed.check(not got.get("bind_error") and not got.get("controller_error"), f"no error: {json.dumps(got)[:800]}")
    # the component in the generic tools: settings round trip
    await ed.call("set_properties", entity="Hero", values={"animator": {"speed": 1.5}})
    comp = await ed.call("get_entity", entity="Hero", components=["animator"])
    ed.check(approx(harness.find_key(comp, "speed"), 1.5), f"speed set: {json.dumps(comp)[:600]}")
    await ed.call("set_properties", entity="Hero", values={"animator": {"speed": 1}})


async def test_edit_preview_restores(ed: Editor):
    arm = "Hero/mixamorig:Hips/mixamorig:Spine/mixamorig:Spine1/mixamorig:Spine2/mixamorig:LeftShoulder/mixamorig:LeftArm"
    rest = await local_rotation(ed, arm)
    r = await ed.call_raw("control_animator", {"entity": "Hero", "preview": "start", "parameters": {"Speed": 1}, "advance": 1.0})
    ed.check(not r.is_error, r.text[:1200])
    layers = r.structured["live"]["layers"]
    ed.check(layers and layers[0]["state"].endswith("Locomotion"), f"Speed 1 leads to Locomotion: {layers}")
    moved = await local_rotation(ed, arm)
    ed.check(not approx(moved, rest, 1e-3), f"the preview poses the arm: {rest} -> {moved}")
    pose = await ed.call("sample_animation_pose", entity="Hero", bones=["left_hand", "right_foot", "nope"])
    ed.check("left_hand" in pose["bones"] and "right_foot" in pose["bones"], f"slot names resolve: {json.dumps(pose)[:600]}")
    ed.check_eq(pose.get("unknown_bones"), ["nope"], "an unknown bone is listed")
    await ed.call("control_animator", entity="Hero", preview="stop")
    ed.check(approx(await local_rotation(ed, arm), rest, 1e-5), "stop restores the scene")
    # sample in edit mode: a state at a time, the scene untouched
    pose = await ed.call("sample_animation_pose", entity="Hero", state="Jump", time=0.25, bones=["left_hand"])
    ed.check(pose["state"].endswith("Jump"), f"the state asked for: {pose['state']}")
    ed.check(approx(await local_rotation(ed, arm), rest, 1e-5), "sampling leaves the scene as it was")
    # no entity: an error that names it (the handler once read the missing argument)
    await ed.check_error("control_animator", {}, contains="entity")
    await ed.check_error("sample_animation_pose", {}, contains="entity")


async def test_mask_and_montage(ed: Editor):
    out = await ed.call("edit_avatar_mask", path=MASK, create=True, body_parts={"left_leg": False, "right_leg": False, "root": False},
                        paths={"mixamorig:Hips/mixamorig:Spine": 0.5})
    data = file_json(ed, MASK)
    ed.check_eq((data["format"], data["version"]), ("jasperengine.mask", 2), "the mask's format")
    # version 2: the parts set (false is 0), the others weigh the default (1)
    ed.check(data["body_parts"]["left_leg"] == 0 and "head" not in data["body_parts"] and data["default"] == 1,
             f"body parts: {data['body_parts']}")
    await ed.call("edit_avatar_mask", path=MASK, paths={"mixamorig:Hips/mixamorig:Spine": None})
    ed.check_eq(file_json(ed, MASK).get("paths", []), [], "null removes a path")
    # an upper-body layer with the mask and the montage slot
    await ed.call("edit_animator_controller", path=CONTROLLER, ops=[
        {"op": "add_layer", "name": "Upper", "mask": MASK, "slot": "UpperBody", "weight": 1},
        {"op": "add_state", "layer": "Upper", "name": "Empty"}])
    out = await ed.call("edit_montage", path=MONTAGE, create=True, clip=WAVE, slot="UpperBody", rate=1,
                        blend_in={"time": 0.1, "ease": "sine_in_out"}, blend_out={"time": 0.1},
                        sections=[{"name": "A", "start": 0}, {"name": "B", "start": 0.3}],
                        events=[{"time": 0.1, "function": "onWaved", "args": ["hello", 3]}])
    data = file_json(ed, MONTAGE)
    ed.check_eq((data["format"], data["slot"]), ("jasperengine.montage", "UpperBody"), "the montage's format and slot")
    # A plays on into the following section (no "next" written), B, the last, ends it
    sections = {s["name"]: s for s in data["sections"]}
    ed.check(sections["A"].get("next") in (None, "B") and sections["B"].get("next") in (None, ""), f"A then B: {data['sections']}")
    await refused(ed, "edit_montage", {"path": MONTAGE, "sections": [{"name": "A", "start": 0}, {"name": "A", "start": 0.2}]}, "A")


# ---------------------------------------------------------------------------- play mode (Lua)

SCRIPT = """local Hero = {}

function Hero:init()
    self.animator = GameObject(self.scene, self.entity):getAnimator()
    self.animator.onStateEnter = function(layer, state)
        Log.print("enter " .. layer .. " " .. state)
    end
    self.animator.onMontageEnded = function(path, interrupted)
        Log.print("montage ended " .. path .. " " .. tostring(interrupted))
    end
    RegisterEngineEvent(self, "onUpdate")
end

function Hero:onUpdate()
    if self.animator:isLoaded() and not self.said then
        self.said = true
        Log.print("humanoid " .. tostring(self.animator:isHumanoid() and self.animator:hasBone("left_hand")))
    end
end

function Hero:onWaved(word, count)
    Log.print("waved " .. tostring(word) .. " " .. tostring(count))
end

return Hero
"""


async def test_play_mode(ed: Editor):
    await ed.call("create_script", kind="lua", name="HeroAnimator", content=SCRIPT, entity="Hero")
    await ed.console_since(None)
    await ed.call("play", action="start")
    try:
        await ed.call("wait", game_seconds=0.3)
        state = (await live(ed))["layers"][0]["state"]
        ed.check(state.endswith("Idle"), f"the default state plays first: {state}")
        r = await ed.call("control_animator", entity="Hero", parameters={"Speed": 1})
        await ed.call("wait", game_seconds=0.5)
        state = (await live(ed))["layers"][0]["state"]
        ed.check(state.endswith("Locomotion"), f"Speed > 0.1 moves to Locomotion: {state}")
        await ed.call("control_animator", entity="Hero", triggers=["Hit"])
        await ed.call("wait", game_seconds=0.2)
        layer = (await live(ed))["layers"][0]
        ed.check(layer["state"].endswith("Hit") or layer.get("next", "").endswith("Hit"), f"any state -> Hit on the trigger: {layer}")
        # the trigger is consumed: Hit runs once, then back to Idle -> Locomotion (Speed is still 1)
        await ed.call("wait", game_seconds=2.0)
        state = (await live(ed))["layers"][0]["state"]
        ed.check(not state.endswith("Hit"), f"the trigger fired once: {state}")
        # #556, owner decision 2026-12-08: trigger_max_age 0 is the next update only; Jump leaves
        # only Locomotion, so in Idle nothing takes it and it is dropped, not fired after
        await ed.call("control_animator", entity="Hero", parameters={"Speed": 0})
        await ed.call("wait", game_seconds=0.5)
        r = await ed.call("control_animator", entity="Hero", triggers=["Jump"], trigger_max_age=0)
        ed.check_eq(r["live"]["parameters"]["Jump"], True, "set until the next update")
        await ed.call("wait", frames=2)
        ed.check_eq((await live(ed))["parameters"]["Jump"], False, "dropped by the update that could not take it")
        await ed.call("control_animator", entity="Hero", parameters={"Speed": 1})
        await ed.call("wait", game_seconds=0.5)
        state = (await live(ed))["layers"][0]["state"]
        ed.check(state.endswith("Locomotion"), f"the dropped Jump fired nothing in Locomotion: {state}")
        # a montage on the upper body: A then B, its event reaches the script
        r = await ed.call("control_animator", entity="Hero", montage={"path": MONTAGE})
        ed.check(r["live"].get("montage", {}).get("path", "").endswith("wave.montage"), f"the montage plays: {json.dumps(r['live'])[:600]}")
        await ed.call("wait", game_seconds=0.45)
        montage = (await live(ed)).get("montage")
        ed.check(montage is None or montage.get("section") == "B", f"A -> B: {montage}")
        await ed.call("wait", game_seconds=2.0)
        ed.check("montage" not in (await live(ed)), "the montage ended")
        console = " ".join(str(e.get("message")) for e in await ed.console_since("last"))
        ed.check("enter Base Layer Base Layer.Locomotion" in console, f"onStateEnter (layer, state's full path): {console[-1200:]}")
        ed.check("waved hello 3" in console, f"the montage event called the script method: {console[-1200:]}")
        ed.check("montage ended" in console and "false" in console, f"onMontageEnded(not interrupted): {console[-1200:]}")
        ed.check("humanoid true" in console, f"isHumanoid and hasBone(slot): {console[-1200:]}")
    finally:
        await ed.call("play", action="stop")


async def test_next_play_starts_from_the_controller(ed: Editor):
    # #563: the parameters, layer weights and states of one Play do not carry into the next
    await ed.call("play", action="start")
    try:
        await ed.call("wait", game_seconds=0.2)
        await ed.call("control_animator", entity="Hero", parameters={"Speed": 1}, layer_weights={"Upper": 0.3})
        await ed.call("wait", game_seconds=0.5)
        got = await live(ed)
        ed.check(approx(got["parameters"]["Speed"], 1.0) and got["layers"][0]["state"].endswith("Locomotion"),
                 f"set in the first Play: {json.dumps(got)[:800]}")
        ed.check(approx(got["layers"][1]["weight"], 0.3), f"the Upper weight set: {got['layers']}")
    finally:
        await ed.call("play", action="stop")
    await ed.call("play", action="start")
    try:
        await ed.call("wait", game_seconds=0.2)
        got = await live(ed)
        ed.check(approx(got["parameters"]["Speed"], 0.0), f"Speed back at its default: {got['parameters']}")
        ed.check(approx(got["layers"][1]["weight"], 1.0), f"Upper back at the controller's weight: {got['layers']}")
        ed.check(got["layers"][0]["state"].endswith("Idle"), f"from the default state: {got['layers']}")
    finally:
        await ed.call("play", action="stop")


async def test_from_player_and_cli(ed: Editor):
    # Create Animator Controller from Animation Player: a state per clip
    await ed.call("add_component", entity="Robot", component="animationplayer",
                  values={"animationplayer": {"clips": [{"clip": WALK, "name": "Walk"}, {"clip": IDLE, "name": "Idle"}]}})
    out = await ed.call("edit_animator_controller", path="assets/anim/robot.controller", create=True, from_player="Robot")
    states = states_of(out["controller"])
    ed.check_eq(sorted(states), ["Idle", "Walk"], "a state per player clip")
    ed.check_eq(out["controller"]["layers"][0]["state_machine"]["default_state"], "Walk", "the first clip without a default")
    # one call through the CLI (S31): get_animator on the controller, attached by port and token,
    # with a HOME of its own (no other editor's instance file answers) in an empty directory
    root = Path(tempfile.mkdtemp(prefix="jasper-animator-cli-"))
    (root / "home").mkdir()
    (root / "cwd").mkdir()
    env = {k: v for k, v in os.environ.items() if k not in ("JASPER_MCP_URL", "JASPER_MCP_TOKEN", "DISPLAY", "XDG_CONFIG_HOME",
                                                          "WAYLAND_DISPLAY")}
    env["HOME"] = str(root / "home")
    args = harness.editor_command() + ["call", "--port", str(PORT), "--token", TOKEN, "--json", "get_animator", "--controller", CONTROLLER]
    p = subprocess.run(args, cwd=str(root / "cwd"), env=env, capture_output=True, text=True, timeout=300)
    ed.check(p.returncode == 0, f"the CLI call exits 0: {p.returncode} {p.stderr[-800:]} {p.stdout[-800:]}")
    envelope = json.loads(p.stdout.strip().splitlines()[-1])
    ed.check("Locomotion" in json.dumps(envelope), f"the CLI returns the controller: {json.dumps(envelope)[:800]}")
    ed.check(not any((root / "cwd").iterdir()), "the CLI writes nothing to its working directory")


# ---------------------------------------------------------------------------- Mesh Space Rotation

PROXY_MODEL = "assets/models/b_rig_proxy.gltf"
PROXY_SOURCE = REPO / "tools" / "fixtures" / "b-rig" / PROXY_MODEL
PROXY_CONTROLLER = "assets/anim/proxy.controller"
HIPS = "Rig/B-root/B-hips"
SPINE = HIPS + "/B-spine"


def quat_angle(a, b) -> float:
    """degrees between two [x, y, z, w] rotations (atan2 of conj(a) * b: exact near 0)"""
    ax, ay, az, aw = a
    bx, by, bz, bw = b
    dot = ax * bx + ay * by + az * bz + aw * bw
    vx = aw * bx - bw * ax - (ay * bz - az * by)
    vy = aw * by - bw * ay - (az * bx - ax * bz)
    vz = aw * bz - bw * az - (ax * by - ay * bx)
    return math.degrees(2 * math.atan2(math.sqrt(vx * vx + vy * vy + vz * vz), abs(dot)))


async def proxy_animator(ed: Editor) -> None:
    """AC4's setup on the copied-in B- rig: Run (hips turned 90 degrees) on the base layer, Attack (hips
    turned -20 degrees) on an Upper Body layer whose mask starts at the spine"""
    # the B- rig lives outside the fixture project, so opening the project cooks no extra model. It is
    # copied in once the project is open (a call waits for that): a model found while the project first
    # opens (no asset cache yet) is not a new import and keeps the old naming rules, which map no "B-"
    # bone, until a reimport (docs/specs/mesh-space-rotation.md, Deviations, R1, R2)
    await ed.call("editor_status")
    shutil.copyfile(PROXY_SOURCE, ed.project / PROXY_MODEL)
    await ed.call("sync_files")
    await ed.call("set_model", path=PROXY_MODEL, create={"name": "Proxy", "position": [3, 0, 0]})
    await ed.call("edit_avatar_mask", path="assets/anim/upper_spine.mask", create=True, default=0,
                  paths={SPINE: {"weight": 1, "children": True}})
    await ed.call("edit_animator_controller", path=PROXY_CONTROLLER, create=True, ops=[
        {"op": "add_state", "name": "Run", "clip": PROXY_MODEL + "#Run", "default": True},
        {"op": "add_layer", "name": "Upper Body", "mask": "assets/anim/upper_spine.mask"},
        {"op": "add_state", "layer": "Upper Body", "name": "Attack", "clip": PROXY_MODEL + "#Attack", "default": True}])
    await ed.call("add_component", entity="Proxy", component="animator", values={"animator": {"controller": PROXY_CONTROLLER}})


async def test_mesh_space_rotation_pose_and_coverage(ed: Editor):
    await proxy_animator(ed)

    async def spine_and_hips() -> tuple:
        # time 1 s on clips of 1 s that play once: the end of both, whatever the earlier samples left
        args = {"entity": "Proxy", "state": "Attack", "time": 1.0, "space": "model", "bones": [SPINE, HIPS]}
        blended = await ed.call("sample_animation_pose", **args)
        solo = await ed.call("sample_animation_pose", **args, solo_layer="Upper Body")
        ed.check(not blended.get("unknown_bones") and not solo.get("unknown_bones"), f"the B- paths: {blended} {solo}")
        return blended, solo

    blended, solo = await spine_and_hips()
    ed.check_eq((blended["space"], solo["space"], solo.get("solo_layer"), "solo_layer" in blended), ("model", "model", "Upper Body", False),
                "space and solo_layer are echoed")
    off = quat_angle(blended["bones"][SPINE]["rotation"], solo["bones"][SPINE]["rotation"])
    ed.check(abs(off - 110) < 0.5, f"option off: the spine follows the run's hips, 110 degrees from the layer's clip: {off}")
    hips = quat_angle(blended["bones"][HIPS]["rotation"], solo["bones"][HIPS]["rotation"])
    ed.check(abs(hips - 110) < 0.5, f"the solo pose has the layer clip's own hips (unmasked): {hips}")
    world = await ed.call("sample_animation_pose", entity="Proxy", state="Attack", time=1.0, bones=[SPINE])
    moved = [w - m for w, m in zip(world["bones"][SPINE]["position"], blended["bones"][SPINE]["position"])]
    ed.check(world["space"] == "world" and approx(moved, [3, 0, 0], 1e-4), f"world: the model space moved by the GameObject's position: {moved}")
    await refused(ed, "sample_animation_pose", {"entity": "Proxy", "solo_layer": "Legs"}, "Upper Body")

    # get_animation {entity}: where the pass applies, before any check runs (R38)
    got = await ed.call("get_animation", entity="Proxy")
    coverage = got.get("animator", {}).get("mask_coverage", [])
    ed.check_eq([(c["layer"], c["mesh_space_rotation"], c.get("boundary_bones")) for c in coverage], [("Upper Body", False, [SPINE])],
                f"the masked layer's boundary bones: {json.dumps(got.get('animator'))[:600]}")

    await ed.call("edit_animator_controller", path=PROXY_CONTROLLER, ops=[{"op": "set_layer", "layer": "Upper Body", "mesh_space_rotation": True}])
    blended, solo = await spine_and_hips()
    on = quat_angle(blended["bones"][SPINE]["rotation"], solo["bones"][SPINE]["rotation"])
    ed.check(on < 1e-4, f"option on: the blended spine is the layer clip's: {on} degrees")
    hips = quat_angle(blended["bones"][HIPS]["rotation"], solo["bones"][HIPS]["rotation"])
    ed.check(abs(hips - 110) < 0.5, f"the hips outside the mask stay the run's: {hips}")
    got = await ed.call("get_animation", entity="Proxy")
    ed.check_eq([c["mesh_space_rotation"] for c in got["animator"]["mask_coverage"]], [True], "the coverage says it is on")
    await ed.call("undo", scope="project")


# ---------------------------------------------------------------------------- variations

async def test_variations(ed: Editor):
    """docs/specs/skeleton-sharing-spring-bones-variations.md AC22 (R51, R52): set_state's variations, avoid_repeat,
    pick_on and variation_parameter, echoed by get_animator; the field errors; the live variation; control_animator's
    seed replaying the same picks."""
    ops = [{"op": "add_parameter", "name": "Pick", "type": "int"},
           {"op": "add_state", "name": "Fidget", "position": [700, 100]},
           {"op": "set_state", "name": "Fidget", "variations": [{"clip": IDLE}, {"clip": WALK, "weight": 3}, {"clip": WAVE, "weight": 0}],
            "avoid_repeat": False, "pick_on": "each_loop", "variation_parameter": "Pick"}]
    out = await ed.call("edit_animator_controller", path=CONTROLLER, ops=ops)
    fidget = states_of(out["controller"])["Fidget"]
    ed.check_eq([v.get("weight", 1) for v in fidget["variations"]], [1, 3, 0], f"the weights: {fidget}")
    ed.check_eq((fidget.get("avoid_repeat"), fidget.get("pick_on"), fidget.get("variation_parameter")), (False, "each_loop", "Pick"),
                "the fields are echoed")
    data = file_json(ed, CONTROLLER)
    written = states_of(data)["Fidget"]
    ed.check(written["variations"][0]["clip"]["path"].endswith("#Idle") and "weight" not in written["variations"][0],
             f"a weight of 1 is not written: {written['variations']}")
    got = await ed.call("get_animator", controller=CONTROLLER)
    ed.check_eq(len(states_of(got)["Fidget"]["variations"]), 3, "get_animator {controller} shows them")

    await refused(ed, "edit_animator_controller", {"path": CONTROLLER, "ops": [
        {"op": "set_state", "name": "Fidget", "variations": [{"clip": IDLE, "weight": 200}]}]}, "weight")
    await refused(ed, "edit_animator_controller", {"path": CONTROLLER, "ops": [
        {"op": "set_state", "name": "Fidget", "variation_parameter": "Speed"}]}, "Int")
    await refused(ed, "edit_animator_controller", {"path": CONTROLLER, "ops": [
        {"op": "set_state", "name": "Locomotion", "variations": [{"clip": IDLE}]}]}, "Blend Tree")
    await refused(ed, "edit_animator_controller", {"path": CONTROLLER, "ops": [
        {"op": "set_state", "name": "Fidget", "pick_on": "sometimes"}]}, "each_loop")

    async def picks(seed: int) -> list:
        r = await ed.call_raw("control_animator", {"entity": "Hero", "preview": "start", "seed": seed})
        ed.check(not r.is_error, r.text[:800])
        seen = []
        for _ in range(8):
            await ed.call("control_animator", entity="Hero", play={"state": "Idle"})
            r = await ed.call_raw("control_animator", {"entity": "Hero", "play": {"state": "Fidget"}})
            ed.check(not r.is_error, r.text[:800])
            layer = r.structured["live"]["layers"][0]
            variation = layer.get("variation")
            ed.check(variation and variation["count"] == 3 and variation["index"] in (0, 1), f"a live variation of weight above 0: {layer}")
            ed.check_eq(r.structured["live"]["parameters"].get("Pick"), variation["index"], "the Variation Parameter holds the pick")
            seen.append(variation["index"])
        await ed.call("control_animator", entity="Hero", preview="stop")
        return seen

    first = await picks(5)
    again = await picks(5)
    ed.check_eq(again, first, "the same seed replays the same picks")
    ed.check(1 in first, f"the heavier clip is picked: {first}")
    await ed.call("edit_animator_controller", path=CONTROLLER, ops=[{"op": "remove_state", "name": "Fidget"},
                                                                    {"op": "remove_parameter", "name": "Pick"}])


# ---------------------------------------------------------------------------- Wear on Skeleton

async def test_wear_on_skeleton(ed: Editor):
    """docs/specs/skeleton-sharing-spring-bones-variations.md AC6, AC7 (R1, R9, R13, R14): set_model's root_bone_source
    on the same rig (every joint by name), on another humanoid rig (by humanoid slot, its twist bone unmatched with a
    next, its A-pose bind reported), the refusals, get_model_info's wear, one undo step, and a duplicate of the
    character with its outfit wearing the copy."""
    await ed.call("set_model", path="assets/models/hero_tpose.gltf", create={"name": "Coat", "position": [-0.75, 0, 0]})
    r = await ed.call_raw("set_model", {"entity": "Coat", "root_bone_source": "Hero"})
    ed.check(not r.is_error, r.text[:800])
    wear = r.structured["wear"]
    ed.check_eq((wear["matched"], wear["total"], wear["unmatched"], wear["by_humanoid"]), (43, 43, [], 0),
                f"the same rig: every joint matches by name: {json.dumps(wear)[:600]}")
    ed.check("next" not in r.structured, f"nothing unmatched, no next: {r.structured.get('next')}")
    ed.check(wear["bind_pose"]["max_distance"] < 1e-3 and "warnings" not in wear, f"the same bind pose: {wear['bind_pose']}")
    info = await ed.call("get_model_info", entity="Coat", include_bones=False)
    ed.check_eq((info["root_bone_source"] or {}).get("name"), "Hero", "get_model_info names the source")
    ed.check_eq(info["wear"]["matched"], 43, "and its wear")

    r = await ed.call_raw("set_model", {"entity": "Robot", "root_bone_source": "Hero"})
    ed.check(not r.is_error, r.text[:800])
    wear = r.structured["wear"]
    ed.check(wear["by_humanoid"] >= 15 and 0 < len(wear["unmatched"]) < wear["total"],
             f"other names: matched by humanoid slot, the twist bones left over: {json.dumps(wear)[:800]}")
    ed.check(any("twist" in name for name in wear["unmatched"]), f"upper_arm_twist has no slot: {wear['unmatched']}")
    ed.check("rename" in r.structured.get("next", ""), f"a next for the unmatched joints: {r.structured.get('next')}")
    ed.check(wear["bind_pose"]["max_angle_deg"] > 5 and wear.get("warnings"), f"an A-pose on a T-pose: reported: {wear}")
    await ed.call("undo")
    ed.check((await ed.call("get_model_info", entity="Robot", include_bones=False))["root_bone_source"] is None, "one undo step")

    await refused(ed, "set_model", {"entity": "Coat", "root_bone_source": "Coat"}, "own skeleton")
    await refused(ed, "set_model", {"entity": "Coat", "root_bone_source": "Directional Light"}, "no Model")
    await refused(ed, "set_model", {"entity": "Hero", "root_bone_source": "Coat"}, "cycle")

    # the character duplicated with the outfit under it: the copy of the outfit wears the copy (R9)
    await ed.call("move_entity", entity="Coat", parent="Hero")
    created = (await ed.call("duplicate_entities", entities=["Hero"]))["created"]
    copy = created[0]
    coat = await ed.call("get_model_info", entity=copy["path"] + "/Coat", include_bones=False)
    ed.check_eq((coat["root_bone_source"] or {}).get("id"), copy["id"], f"the copied coat wears the copied hero: {coat['root_bone_source']}")
    await ed.call("delete_entities", entities=[copy["id"]])
    r = await ed.call_raw("set_model", {"entity": "Hero/Coat", "root_bone_source": None})
    ed.check(not r.is_error, r.text[:600])
    ed.check((await ed.call("get_model_info", entity="Hero/Coat", include_bones=False))["root_bone_source"] is None, "null clears")


# ---------------------------------------------------------------------------- Spring Bones

async def test_spring_bones(ed: Editor):
    """AC14, AC15 (R37, R38): add_component spring_bones with a preset and chain roots (values: {spring_bones: {preset,
    chain_roots}}), a missing root named with the
    nearest bones and nothing added, the offline simulation's deflection and settle time, the next for a chain that
    never settles, the scene unchanged."""
    hand = "mixamorig:LeftHand"
    await refused(ed, "add_component", {"entity": "Hero", "component": "spring_bones",
                                        "values": {"spring_bones": {"chain_roots": ["mixamorig:LeftHnd"]}}}, "mixamorig:LeftHand")
    got = await ed.call("get_entity", entity="Hero")
    ed.check("springbones" not in json.dumps(got).lower(), "a refused call adds nothing")
    await refused(ed, "add_component", {"entity": "Hero", "component": "outline", "values": {"spring_bones": {"preset": "tail"}}},
                  "spring_bones")

    r = await ed.call_raw("add_component", {"entity": "Hero", "component": "spring_bones",
                                            "values": {"spring_bones": {"preset": "tail", "chain_roots": [hand]}}})
    ed.check(not r.is_error, r.text[:800])
    chains = r.structured["spring_bones"][0]["chains"]
    ed.check_eq([(c["root"], c["bones"]) for c in chains], [(hand, 10)], f"one chain: the hand and its fingers: {chains}")
    ed.check("sample_animation_pose" in r.structured.get("next", ""), f"next says how to tune it: {r.structured.get('next')}")
    # no bone named like a chain: the next names the exact shape of the options (review F9)
    r = await ed.call_raw("add_component", {"entity": "Robot", "component": "spring_bones"})
    ed.check(not r.is_error, r.text[:600])
    ed.check_eq(r.structured["spring_bones"][0]["chains"], [], "the robot has no hair, tail or cloth bones")
    ed.check('values: {spring_bones: {chain_roots: ["Tail1"]' in r.structured.get("next", ""), f"the shape in next: {r.structured.get('next')}")
    await ed.call("remove_component", entity="Robot", component="spring_bones")
    props = await ed.call("get_entity", entity="Hero", components=["springbones"])
    ed.check(abs(harness.find_key(props, "stiffness") - 0.2) < 1e-6, f"the tail preset's stiffness: {json.dumps(props)[:600]}")

    arm = "Hero/mixamorig:Hips/mixamorig:Spine/mixamorig:Spine1/mixamorig:Spine2/mixamorig:LeftShoulder/mixamorig:LeftArm/mixamorig:LeftForeArm/" + hand
    rest = await local_rotation(ed, arm + "/mixamorig:LeftHandIndex1")
    r = await ed.call_raw("sample_animation_pose", {"entity": "Hero", "simulate_seconds": 3, "impulse": [0, 0, 2]})
    ed.check(not r.is_error, r.text[:800])
    chain = r.structured["spring_bones"]["chains"][0]
    ed.check(chain["max_deflection_deg"] > 1 and chain["settled"] and 0 <= chain["settle_seconds"] < 3,
             f"the impulse swings it and it settles: {chain}")
    ed.check("next" not in r.structured, "every chain settled: no next")
    ed.check(approx(await local_rotation(ed, arm + "/mixamorig:LeftHandIndex1"), rest, 1e-6), "the simulation leaves the scene as it was")

    await ed.call("set_properties", entity="Hero", values={"springbones": {"chains[0].damping": 0, "chains[0].stiffness": 0}})
    r = await ed.call_raw("sample_animation_pose", {"entity": "Hero", "simulate_seconds": 3, "impulse": [0, 0, 2]})
    chain = r.structured["spring_bones"]["chains"][0]
    ed.check(not chain["settled"] and chain["settle_seconds"] is None, f"no damping, no stiffness: it swings on: {chain}")
    ed.check("damping" in r.structured.get("next", "").lower(), f"next suggests more damping: {r.structured.get('next')}")
    await ed.call("remove_component", entity="Hero", component="spring_bones")
