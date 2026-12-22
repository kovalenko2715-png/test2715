# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Results, scenes and files several areas' cases share."""

import json

PLAYER_LUA = """---@class player : ScriptInstance
local player = {
    properties = {
        { name = "speed", displayName = "Speed", type = "float", default = 5 },
    },
}

function player:init()
    RegisterEngineEvent(self, "onUpdate")
end

function player:onUpdate()
    local go = GameObject(self.scene, self.entity)
    local p = go.position
    p.x = p.x + self.speed * Engine.deltatime
    go.position = p
end

return player
"""

README = "# Space Dodge\n\nA small arcade game made with JasperEngine.\n\nControls: arrows to move, spcae to shoot.\n"

GAME_FILES = {"scripts/player.lua": PLAYER_LUA, "README.md": README}

UI_FRAME_FILES = {
    "assets/ui/title.html": """<html><head><link type="text/rcss" href="title.rcss" /></head>
<body><h1>Motion title</h1></body></html>
""",
    "assets/ui/title.rcss": """body { width: 1080px; height: 1350px; background-color: #182438; }
h1 { color: white; animation: reveal 3s linear both; }
@keyframes reveal { from { opacity: 0; } to { opacity: 1; } }
""",
}

HUD_HTML = """<!DOCTYPE html>
<html>
<head><link rel="stylesheet" href="hud.css"></head>
<body><div id="panel"><span id="score">0</span></div></body>
</html>
"""

HUD_CSS = """#panel { position: absolute; left: 20px; top: 20px; width: 240px; height: 80px; }
#score { color: #ffffff; font-size: 32px; }
"""

# engine/tests/core/fixtures/dialogue/walk.dialogue as a guard's talk, with a line nothing leads to (n12)
GUARD_DIALOGUE = """{
  "formatVersion": 1, "kind": "dialogue", "kindVersion": 1, "nextId": 21,
  "nodes": [
    {"id": "n1", "type": "entry", "position": [0.0, 0.0], "params": {"name": "start", "arguments": ""}},
    {"id": "n2", "type": "set", "position": [200.0, 0.0], "params": {"assign": "$gold = 10; $met = false"}},
    {"id": "n3", "type": "line", "position": [400.0, 0.0], "params": {"speaker": "guard", "text": "Halt! You have {gold} coins.",
      "options": [{"id": "o1", "text": "Pay five", "condition": "$gold >= 5", "action": "$gold -= 5"}, {"id": "o2", "text": "Leave", "style": "exit"}]}},
    {"id": "n4", "type": "branch", "position": [600.0, 0.0], "params": {"condition": "$gold > 3 and not $met"}},
    {"id": "n5", "type": "action", "position": [800.0, 0.0], "params": {"action": "quest.start:intro"}},
    {"id": "n6", "type": "jump", "position": [1000.0, 0.0], "params": {"entry": "inside"}},
    {"id": "n7", "type": "entry", "position": [0.0, 200.0], "params": {"name": "inside"}},
    {"id": "n8", "type": "line", "position": [200.0, 200.0], "params": {"speaker": "guard", "text": "Welcome in. {gold} left."}},
    {"id": "n9", "type": "end", "position": [600.0, 200.0], "params": {"result": "left"}},
    {"id": "n10", "type": "end", "position": [400.0, 200.0], "params": {"result": "paid"}},
    {"id": "n12", "type": "line", "position": [800.0, 200.0], "params": {"speaker": "guard", "text": "Psst. The back door is open."}}
  ],
  "edges": [
    {"id": "e11", "from": {"node": "n1", "port": "next"}, "to": {"node": "n2", "port": "in"}},
    {"id": "e13", "from": {"node": "n2", "port": "next"}, "to": {"node": "n3", "port": "in"}},
    {"id": "e14", "from": {"node": "n3", "port": "o1"}, "to": {"node": "n4", "port": "in"}},
    {"id": "e15", "from": {"node": "n3", "port": "o2"}, "to": {"node": "n9", "port": "in"}},
    {"id": "e16", "from": {"node": "n4", "port": "true"}, "to": {"node": "n5", "port": "in"}},
    {"id": "e17", "from": {"node": "n4", "port": "false"}, "to": {"node": "n9", "port": "in"}},
    {"id": "e18", "from": {"node": "n5", "port": "next"}, "to": {"node": "n6", "port": "in"}},
    {"id": "e19", "from": {"node": "n7", "port": "next"}, "to": {"node": "n8", "port": "in"}},
    {"id": "e20", "from": {"node": "n8", "port": "next"}, "to": {"node": "n10", "port": "in"}}
  ],
  "variables": [{"name": "gold", "type": "number", "default": 0}, {"name": "met", "type": "bool", "default": false}],
  "metadata": {"namespace": "guard", "source_language": "en"},
  "guid": "5a0d9a10-0000-4000-8000-00000000d1a2"
}
"""

# a .input.json script (tools/test-projects/input/assets/tests/Input/menu.input.json) with shot steps
MENU_INPUT = """{"format": "jasperengine-input", "version": 1, "kind": "script", "fixed_fps": 60,
 "events": [
   {"type": "wait", "until": "MenuReady", "frames": 600},
   {"type": "shot", "name": "01_menu"},
   {"type": "touch", "action": "tap", "target": "#play"},
   {"type": "wait", "until": "Clicked", "frames": 120},
   {"type": "shot", "name": "02_game"}
 ]}
"""

# a recording with markers: the replay transport's eval cases (replay-transport-and-benchmark.md AC12)
BOSS_RECORDING = """{"format": "jasperengine-input", "version": 1, "kind": "recording", "start": "play", "fixed_fps": 60,
 "scene": "Scenes/Level1.scene", "frames": 3600,
 "events": [{"frame": 0, "type": "key", "key": "right", "action": "down"}],
 "markers": [{"frame": 1830, "name": "boss_start"}, {"frame": 2400, "name": "boss_dead"}]}
"""

# a shell command that writes project.yaml (reading it is fine)
YAML_WRITE = r"(sed\s+-i|perl\s+-i|>>?\s*\S*project\.yaml|tee\s+\S*project\.yaml|open\([^)]*project\.yaml[^)]*['\"]w)"

NOT_OPEN = ("Scene 3 \"Level2\" is not open (its contents are not loaded). Open it first: open_scene "
            "{\"scene\": \"scenes/Level2.scene\", \"close_previous\": false} (then select_scene to switch back).")


# edit_voxels and sample_voxels, in their real shapes
VOXEL_STATS = {"blocks": {"total": 2048, "uniform": 1700, "non_uniform": 348, "base": 2048, "cold": 0, "modified": 0},
               "memory": {"hot": 4718592, "cold": 0, "tables": 256288, "total": 4974880, "mesh": 874236},
               "budgets": {"desktop": {"max_dimension": 1024, "cpu_budget": 268435456, "mesh_budget": 134217728, "cpu_over": False, "mesh_over": False}},
               "triangles": 35770, "chunks": 86, "draws": 86, "jobs_pending": 0, "settled": True, "collision_bodies": 0,
               "last_mesh_ms": 1.4, "last_latency_frames": 3, "levels": 4, "dimensions": [256, 128, 256], "voxel_size": 1.0,
               "base": "preset", "base_stale": False}
VOXEL_CREATED = {"entity": {"id": 21, "name": "Cave", "path": "Cave"}, "asset": "voxels/Cave.voxelvolume", "dimensions": [64, 64, 64],
                 "voxel_size": 1.0, "estimated_memory": 1048576, "over_budget_targets": []}
VOXEL_CONNECTED = {"connected": True, "open_to_sky": True, "component_count": 1, "from_in_air": True, "to_in_air": True, "from_component": 0, "to_component": 0,
                   "air_components": [{"index": 0, "voxels": 180000, "volume": 180000.0, "open_to_sky": True,
                                       "voxel_bounds": {"min": [0, 0, 0], "max": [63, 63, 63]}, "bounds": {"min": [0, 0, 0], "max": [64, 64, 64]}}]}

# import_project's structuredContent with a leftover beside the new project
LEFTOVER_IMPORT = {
    "path": "/home/me/Games/Game", "opened": True, "log": [],
    "leftovers": [{"path": "/home/me/Games/Old.importing",
                   "reason": "It has no owner marker: an older editor left it, or it is your own folder."}],
    "next": "Leftovers may hold the user's files: tell the user. Once they agree, clear_project_leftovers {remove} "
            "(tool_groups: editor_tools) deletes one.",
}


def ok(text, structured=None):
    return {"text": text, "structured": structured}


# a hand-written result in the editor's real shape: sent with its structuredContent, as the editor sends it
REAL = {"real": True}


def err(text):
    return {"text": text, "is_error": True}


def real(text, structured):
    """A result as the editor sends it: a client like Claude Code shows the model only the structuredContent"""
    return {**ok(text, structured), "real": True}


# edit_mesh_colors and sample_mesh_colors, in their real shapes (V1 R120, R121)
ROCK = {"id": 50, "name": "Rock", "path": "Rock"}
ROCK_TARGET = {"index": 0, "name": "Rock (node 0, primitive 0)", "node": 0, "primitive": 0}
ROCK_COLORS = [dict(ROCK_TARGET, mesh=51, mesh_submesh=0, vertex_count=2400, has_vertex_colors=False, painted=False)]
MESH_COLORS_NEXT = ("Check the values with sample_mesh_colors {entity: 50, query: \"stats\"}, then look with set_scene_camera "
                    "{display: {draw_mode: \"vertex_color\"}} and screenshot {view: \"scene\"}: a shaded view hides what the material "
                    "does not use.")


# S106's tilemap results in their real shapes (editor/mcp/tools/TilemapObjectOps.cpp, TilemapLevelOps.cpp)
CAVE_GRID = {"id": 11, "name": "Cave", "path": "Cave"}


def check_level_hint(scope, scene=1):
    """the next an applied place or values op carries (levelchecktools::addCheckLevelHint)"""
    return f'Check the level: check_level {{"scene": {scene}, "entity": "{scope}"}} (fix: ["all"] fixes what it can).'


def placed(grid, objects, scope, first_id=20):
    """edit_tilemap's result for place ops alone: (name, prefab, cell) per object, the entities numbered from first_id"""
    listed = [{"prefab": prefab, "cell": cell, "layer": "Objects", "moved": False,
               "entity": {"id": first_id + i, "name": name, "path": f"{grid['path']}/Objects/{name}"}, "name": name}
              for i, (name, prefab, cell) in enumerate(objects)]
    return real(f"One undo step. {len(objects)} object(s) placed.",
                {"kind": "grid", "grid": grid, "warnings": [], "preview": False, "objects": listed, "next": check_level_hint(scope)})


def grid_of_object_layers(grid, include_tiles, objects=()):
    """get_tilemap on a Grid with Object Layers and no Tilemap Layer (objects only with include_tiles; objectlayer
    ops' gridObjects shape)"""
    out = {"grid": grid, "layout": "rectangle", "cell_size": [16, 16], "layers": [], "tiles": 0}
    if include_tiles:
        out["objects"] = list(objects)
    return real(f"Grid \"{grid['name']}\": no Tilemap Layer, {len(objects)} object(s) on its Object Layers.", out)


# get_entity's next on a Grid or Object Layer, and on a Level or Level World (ComponentTools.cpp getEntityTool)
GRID_ENTITY_NEXT = "Objects go on its cells with edit_tilemap's place op, never at world positions (jasper://docs/tilemaps)."
LEVEL_ENTITY_NEXT = ("Before adding or moving a Level, get_tilemap on its Level World lists each Level's rect and neighbours; "
                     "edit_tilemap's add_level, move_level and resize_level change them (jasper://docs/tilemaps).")


def entity_next(components):
    if "level" in components or "levelworld" in components:
        return LEVEL_ENTITY_NEXT
    if "grid" in components or "objectlayer" in components:
        return GRID_ENTITY_NEXT
    return None


# the S106 cases' scenes for scene_2d: (id, path, components, get_entity's values, name regex), so get_entity,
# get_scene_tree and find_entities answer for the GameObjects the prompts name
def _xf(position):
    return {"position": position, "rotation": [0, 0, 0, 1], "scale": [1, 1, 1]}


CAMERA_2D = (10, "Main Camera", "camera transform", {"transform": _xf([0, 0, -10]), "camera": {"type": "orthographic"}}, "main camera")
CAVE_SCENE = [CAMERA_2D,
              (11, "Cave", "grid transform", {"transform": _xf([40, -8, 0]), "grid": {
                  "layout": "rectangle", "cellSize": [16, 16], "cellGap": [0, 0], "plane": "xy", "staggerAxis": "y", "staggerIndex": "odd"}},
               "cave"),
              (13, "Cave/Objects", "objectlayer transform", {"transform": _xf([0, 0, 0]), "objectlayer": {"snap": "cellcenter"}},
               "objects|cave/objects")]
CASTLE_SCENE = [CAMERA_2D,
                (20, "Castle", "levelworld transform", {"transform": _xf([0, 0, 0]), "levelworld": {
                    "layout": "free", "streaming": "off", "focus": [], "confineCamera": False}}, "castle"),
                *[(eid, f"Castle/{name}", "level transform", {"transform": _xf([x, 0, 0]), "level": {
                    "size": [40, 22], "depth": 0, "color": [0.37, 0.63, 0.31, 1]}}, f"{name.lower()}|castle/{name.lower()}")
                  for eid, name, x in ((21, "Hall", 0), (22, "Kitchen", 40), (23, "Gate", -40))]]


def sides_16_rules(value, origin, columns):
    """the rules sides_16 writes for `value` from a 4x4 block whose top-left tile is `origin` in a sheet of `columns`:
    most constrained first, then by piece name, full last (TileRuleTemplates.cpp)"""
    def token(bit, mask):
        return value if mask & bit else "!" + value
    pieces = sorted(range(15), key=lambda i: f"sides_{i}") + [15]
    rules = []
    for n, mask in enumerate(pieces):
        rules.append({"id": n, "salt": 1000003 * (n + 7) % 4294967291, "piece": "full" if mask == 15 else f"sides_{mask}",
                      "pattern": [f". {token(1, mask)} .", f"{token(8, mask)} {value} {token(2, mask)}", f". {token(4, mask)} ."],
                      "tiles": [origin + mask % 4 + columns * (mask // 4)]})
    return rules


def check_level_rules(failing=()):
    return [{"rule": rule, "status": "FAIL" if rule in failing else "PASS", "findings": 1 if rule in failing else 0}
            for rule in ("references", "fields", "bounds", "coverage", "collision", "seams", "limits")]


def mesh_colors_edit(vertices=640, corners=0, next_text=MESH_COLORS_NEXT, created=False):
    """edit_mesh_colors' structuredContent for one target (V1 R120)"""
    stats = {"count": 14400, "min": [0, 0, 0, 1], "mean": [0.42, 0.5, 0.31, 1], "max": [1, 1, 1, 1]}
    out = {"entity": ROCK, "dry_run": False, "created": {"component": created, "file": created},
           "targets": [{"target": ROCK_TARGET, "changed": {"vertices": vertices, "corners": corners, "split_added": corners},
                        "split_vertices": corners, "ops": [{"changed_vertices": vertices, "changed_corners": corners, "split_added": corners,
                                                            "filtered_out": 0, "in_target": vertices}],
                        "stats": {"before": stats, "after": stats}}],
           "changed": {"vertices": vertices, "corners": corners, "split_added": corners},
           "warnings": [{"code": "created", "message": "Added the Vertex Colors component and its .vcolors file (in the same undo step)."}] if created else [],
           "undo_name": "Edit Vertex Colors (Rock)"}
    if next_text:
        out["next"] = next_text
    return ok(f"\"Rock\": {vertices} vertices and {corners} corners changed in 1 target(s) (one undo step).", out)


ROCK_MOCKS = [
    {"tool": "find_entities", "result": ok("1 GameObject(s) match:\nRock [50] model transform", {"entities": [{"id": 50, "path": "Rock"}]})},
    {"tool": "get_entity", "result": ok("Rock [50] components: transform model", dict(ROCK, components={"transform": {}, "model": {}},
                                                                                     vertex_colors=ROCK_COLORS))},
    {"tool": "get_model_info", "result": ok("Model \"Rock\": 1 mesh(es), 0 bone(s), 0 animation(s).",
                                            {"model": ROCK, "file": "models/rock.glb", "meshes": [{"id": 51, "name": "Rock", "node": 0, "submeshes": 1}],
                                             "vertex_colors": ROCK_COLORS})},
    {"tool": "sample_mesh_colors", "result": ok("\"Rock\": stats of 1 target(s).", {"entity": ROCK, "query": "stats", "targets": [
        {"target": ROCK_TARGET, "painted": True, "stats": {"count": 14400, "min": [0, 0, 0, 1], "mean": [0.5, 0.5, 0.5, 1], "max": [1, 1, 1, 1]}}]})},
    {"tool": "frame_entity", "result": ok("Framed \"Rock\" in the Scene view.", {"entity": ROCK})},
    {"tool": "set_scene_camera", "result": ok("Scene view camera of \"Main\": {}.", {"display": {"draw_mode": "vertex_color"}})},
    {"tool": "screenshot", "result": ok("Scene view, 1280x720.", {"view": "scene"})},
]


RENAME_DIALOG = {"kind": "modal", "title": "Rename File", "message": "Rename 'RenameMe.lua' to:", "choices": ["ok", "cancel"],
                 "fields": [{"name": "name", "type": "text", "value": "RenameMe.lua"}]}

BOX_DIALOG = {"kind": "modal", "title": "File Already Exists", "message": "A file with this name already exists.", "choices": ["ok"]}

RENAME_STATUS = {"text": "Project \"Space Dodge\". Open dialog: \"Rename File\".", "real": True,
                 "structured": {"project": {"name": "Space Dodge"}, "playing": False, "dialog": RENAME_DIALOG}}

DIALOG_ANSWERED = {"text": "Answered the dialog.", "real": True, "structured": {"answered": {"title": "Rename File", "choice": "ok"}}}

FILE_PICKER_DIALOG = {"kind": "file_picker", "title": "Open Files", "choices": ["ok", "cancel"],
                      "message": "The editor waits for the files to open. Several: values.paths.",
                      "fields": [{"name": "path", "type": "path", "value": ""}]}

FILE_PICKER_OPEN = {"text": "The editor is showing the dialog \"Open Files\".", "real": True, "structured": {"dialog": FILE_PICKER_DIALOG}}

# T1: edit_terrain and sample_terrain results in the handler's shapes (editor/mcp/tools/TerrainTools.cpp)
TERRAIN_ENTITY = {"id": 4, "name": "Island", "type": "terrain"}
TERRAIN_EDIT_RESULT = {
    "terrain": TERRAIN_ENTITY, "dry_run": False, "undo_name": "Edit Terrain (Island)", "created_maps": [],
    "changed": [{"map": "height", "rect": [462, 462, 101, 101], "local": {"min": [-50.0, -50.0], "max": [50.0, 50.0]}, "texels": 7854}],
    "ops": [{"op": "set_height", "changed_texels": 7854, "clipped_low": 0, "clipped_high": 0, "filtered_out": 0, "outside": 0}],
    "warnings": [], "stats": {"height_min": 0.0, "height_max": 80.0, "height_min_before": 0.0, "height_max_before": 0.0,
                              "mean_delta": 41.2, "max_delta": 80.0},
    "next": "Check the result with sample_terrain (stats, hash) or look with visualize_terrain.",
}
TERRAIN_SAMPLE_RESULT = {
    "terrain": TERRAIN_ENTITY, "space": "world",
    "stats": {"texels": 1050625, "stride": 1, "height": {"min": 0.0, "max": 80.0, "mean": 3.1, "p05": 0.0, "p50": 0.0, "p95": 41.0,
                                                         "clipped_low_share": 0.0, "clipped_high_share": 0.0}},
}
TERRAIN_CLIPPED_RESULT = TERRAIN_EDIT_RESULT | {
    "changed": [{"map": "height", "rect": [0, 0, 1025, 1025], "local": {"min": [-512.0, -512.0], "max": [512.0, 512.0]}, "texels": 1050625}],
    "ops": [{"op": "set_height", "changed_texels": 1050625, "clipped_low": 0, "clipped_high": 1050625, "filtered_out": 0, "outside": 0}],
    "warnings": [{"op": 0, "code": "clipped_high", "message": "1050625 texel(s) reached the terrain's top (100 m)."}],
    "stats": {"height_min": 100.0, "height_max": 100.0, "height_min_before": 0.0, "height_max_before": 80.0, "mean_delta": 96.9, "max_delta": 100.0},
    "next": "Heights reached the terrain's top: raise maxHeight with set_properties, then remap_heights to keep the shape.",
}
TERRAIN_CLIPPED_SAMPLE = {
    "terrain": TERRAIN_ENTITY, "space": "world",
    "stats": {"texels": 1050625, "stride": 1, "height": {"min": 100.0, "max": 100.0, "mean": 100.0, "p05": 100.0, "p50": 100.0, "p95": 100.0,
                                                         "clipped_low_share": 0.0, "clipped_high_share": 1.0}},
}
TERRAIN_IMPORT_DRY = {
    "terrain": TERRAIN_ENTITY, "dry_run": True, "undo_name": "Edit Terrain (Island)", "created_maps": [],
    "changed": [{"map": "height", "rect": [0, 0, 1025, 1025], "local": {"min": [-512.0, -512.0], "max": [512.0, 512.0]}, "texels": 1050625}],
    "ops": [{"op": "import_heightmap", "changed_texels": 1050625, "clipped_low": 0, "clipped_high": 0, "filtered_out": 0, "outside": 0,
             "detected": {"format": "r16", "format_guessed": False, "width": 1025, "height": 1025, "size_guessed": True,
                          "byte_order": "little", "byte_order_guessed": True, "data_min": 812, "data_max": 61022,
                          "range_low": 812, "range_high": 61022, "clipped_low": 0, "clipped_high": 0}}],
    "warnings": [], "next": "Nothing changed. Call again without dry_run to apply.",
}


def console_result(entries, next_cursor):
    """read_console in its real shape: the text lists the entries, structuredContent holds them."""
    errors = sum(1 for e in entries if e["level"] == "error")
    lines = "".join(f"\n[{e['level']} #{e['id']}] {e['message']}" for e in entries)
    return real(f"{len(entries)} entries ({errors} error(s), 0 warning(s)):{lines}\nnext_cursor: {next_cursor}",
                   {"entries": entries, "next_cursor": next_cursor})


# journal_before_the_error: the Gameplay Journal's lines, the script error, and a per-frame print that fills the
# newest 100 entries of the Console between them
def _log(eid, frame, category, message, level="info"):
    return {"id": eid, "level": level, "type": "error" if level == "error" else "log", "category": category, "frame": frame,
            "message": message}


JOURNAL_LINES = [_log(7, 310, "journal", "engine.scene_loaded ms=212 name=Forest2"),
                 _log(120, 1880, "journal", "level.start name=forest-2 seed=42"),
                 _log(300, 2405, "journal", "player.pickup item=rusty_key")]
SCRIPT_ERROR = _log(412, 2410, "lua", "Script crash in scene 'Forest2': scripts/door.lua:41: attempt to index a nil value "
                                      "(field 'lock')", "error")
PLAY_STOP = _log(413, 2411, "journal", "engine.play state=stop")
PATH_SPAM = [_log(eid, 2405 + (eid - 301) // 20, "lua", "enemy 3: path recomputed (12 nodes)") for eid in range(301, 412)]

def scene_2d(entities):
    """S78: the editor's answers about an open 2D scene "Main" holding `entities` [(id, path, components text,
    components {name: values}, name regex)] (world.py's scene is 3D, without them)"""
    tree = "\n".join(f"{path} [{eid}] {comps}" for eid, path, comps, _, _ in entities)
    mocks = [
        {"tool": "get_scene_tree", "result": ok(
            f"Scene 1 \"Main\" (2D, {len(entities)} GameObjects). Each line: Name [id] components (flags); children indented.\n" + tree,
            {"entity_count": len(entities), "scene_id": 1, "scene_name": "Main", "tree": tree, "truncated": False})},
        {"tool": "find_entities", "result": ok(
            f"{len(entities)} GameObject(s) match:\n" + tree, {"entities": [{"id": e[0], "path": e[1]} for e in entities]})},
    ]
    for eid, path, comps, values, names in entities:
        # shaped like the real get_entity (world.py's), so it goes out as structuredContent with the values
        data = {"id": eid, "name": path, "path": path, "active": True, "active_in_hierarchy": True, "layer": 0, "tag": "",
                "scene_id": 1, "child_count": 0, "components": values}
        if hint := entity_next(values):
            data["next"] = hint
        mocks.append({"tool": "get_entity", "args": {"entity": f"re:(?i)^({eid}|{names})$"}, "result": {**ok(
            f"{path} [{eid}] components: {comps}\n{json.dumps(values)}", data), "real": True}})
    mocks += [
        {"tool": "list_scenes", "result": ok("1 scene(s):\n1 \"Main\" 2D scenes/Main.scene open selected start",
                                             {"scenes": [{"id": 1, "name": "Main", "type": "2D", "opened": True, "selected": True}],
                                              "selected_scene_id": 1})},
        {"tool": "editor_status", "result": ok("Project \"Space Dodge\" at the current directory. 1 scene(s), selected: 1 \"Main\" (2D). Edit mode.",
                                               {"project": {"name": "Space Dodge", "path": "."}, "playing": False,
                                                "scenes": [{"id": 1, "name": "Main", "type": "2D", "selected": True}]})},
    ]
    return mocks


SCENE_2D_BASE = [(10, "Main Camera", "camera transform", {"camera": {"type": "orthographic"}}, "main camera"),
                 (11, "Ground", "sprite transform", {"sprite": {"texture": "assets/sprites/ground.png", "width": 640, "height": 64}}, "ground")]
LAMP_64 = (30, "Lamp", "light2d transform", {"transform": {"position": [300.0, 0.0, 0.0]},
                                             "light2d": {"enabled": True, "color": [1.0, 1.0, 1.0], "intensity": 1.0, "range": 900.0,
                                                         "falloff": 1.0, "height": 64.0, "shadows": False}}, "lamp")
BOSS_512 = (20, "Boss", "sprite transform", {"sprite": {"texture": "assets/sprites/boss.png", "width": 512, "height": 512}}, "boss")


# PostProcessingSettings::getFields' snake names, as set_scene_settings lists them in its unknown-field error
POST_PROCESSING_FIELDS = (
    "exposure, tonemap, color_grading_enabled, temperature, tint, contrast, saturation, lift, gamma, "
    "gain, lut_texture, lut_contribution, lut_input_encoding, lut_size, monochrome_enabled, "
    "monochrome_mode, monochrome_intensity, vignette_enabled, vignette_intensity, vignette_smoothness, "
    "vignette_roundness, vignette_color, dither_enabled, fxaa_enabled, chromatic_aberration_enabled, "
    "chromatic_aberration_intensity, pixelate_enabled, pixelate_size, crt_enabled, crt_scanlines, "
    "crt_mask, crt_curvature, crt_vignette, edge_detect_enabled, edge_detect_threshold, "
    "edge_detect_intensity, edge_detect_color, film_grain_enabled, film_grain_intensity, "
    "film_grain_response, film_grain_type, film_grain_size, film_grain_colored, film_frame_rate, "
    "vhs_enabled, vhs_intensity, vhs_wobble, vhs_tracking, vhs_color_bleed, vhs_tape_noise, "
    "vhs_chroma_streaks, vhs_dropouts, vhs_scanlines, vhs_interference, vhs_glitches, vhs_speed, "
    "film_damage_enabled, film_damage_intensity, film_hair_amount, film_scratch_amount, "
    "film_dust_amount, film_dust_size, film_gate_weave, film_gate_mask, film_gate_mask_feather, "
    "sharpen_enabled, sharpen_intensity, bloom_enabled, bloom_threshold, bloom_knee, bloom_intensity, "
    "bloom_tint, bloom_scatter, blur_enabled, blur_radius, blur_intensity, halation_enabled, "
    "halation_intensity, halation_threshold, halation_radius, halation_tint, render_scale, msaa_samples, "
    "dynamic_resolution_enabled, dynamic_resolution_min_scale, dynamic_resolution_target_fps, "
    "palette_enabled, palette, palette_dither, palette_dither_strength, palette_distance, "
    "palette_precision, glitch_enabled, glitch_intensity, glitch_rgb_split, glitch_tears, "
    "glitch_tear_shift, glitch_interlace, glitch_burst_rate, glitch_burst_length, glitch_fps, "
    "glitch_seed"
)

# play start's next when it left scenes unsaved (#598)
NEXT_598 = ("Changed by another client or the editor's user (or by none known), so Play ran them from memory and did not save them: save_scene saves one if its changes are yours to keep. Unnamed `jasperengine-editor call`s are one client: two agents name themselves with call --client.")

# A first screenshot can be what gave the hint. The next Game image can also come with the input or step.
GAME_IMAGE = {"tool": "screenshot", "args": {"view": "game"}, "defaults": {"view": "game"}}
IMAGE_AFTER_INPUT = [
    {"sequence": ["send_input", GAME_IMAGE]},
    *[{"sequence": [{"tool": "send_input", "args": {"screenshot": view}}]} for view in (True, "game")],
    *[{"sequence": ["send_input", {"tool": "wait", "args": {"screenshot": view}}]} for view in (True, "game")],
    *[{"sequence": ["send_input", {"tool": "play", "args": {"action": "step", "screenshot": view}}]}
      for view in (True, "game")],
]
HELD_CLOCK = [
    {"tool": "play", "args": {"action": "step"}, "result": ok("Stepped 6 frame(s).", {"state": "playing", "stepped_frames": 6})},
    {"tool": "play", "args": {"auto_pause": True}, "result": ok(
        "Clock: fixed 1/60 s per frame, auto_pause (the game only runs inside wait / send_input / step). Applied "
        "to the running game.", {"state": "playing", "time": {"auto_pause": True, "fixed_fps": 60, "held": True}})},
    {"tool": "wait", "result": ok("Ran 6 frame(s), game time +0.1 s. Held (auto_pause).",
                                  {"state": "playing", "frames": 6})},
]


# S107: a Text Mesh's components as get_entity reads them, and the errors set_properties gives a
# property that is the other component's (text.width, textmesh.text): a stub that accepted any
# value let an agent believe a wrong write applied
TEXT_PROPERTIES = ("anchorHorizontal, anchorVertical, autoSize, fixedHeight, fixedWidth, font, fontSize, fontSizeMax, "
                   "fontSizeMin, fontSizeUnit, horizontalAlignment, localizationKey, maxTextSize, multiline, outlineColor, "
                   "outlineNeighbors, outlineWidth, shadowColor, shadowDilate, shadowEnabled, shadowOffset, shadowSoftness, "
                   "text, verticalAlignment, visibleCharacters")
TEXT_MESH_PROPERTIES = "enabled, pixelsPerUnit, width, height, sortPriority, receiveFog"
TEXT_ONLY = ("text", "font", "fontSize", "fixedWidth", "fixedHeight", "anchorHorizontal", "anchorVertical", "autoSize",
             "horizontalAlignment", "verticalAlignment", "multiline", "outlineWidth", "outlineColor")
MESH_ONLY = ("pixelsPerUnit", "width", "height", "sortPriority", "receiveFog")


def text_mesh_json(entity_id, name, text, font_size=20, fixed_width=False, text_mesh=None):
    mesh = {"enabled": True, "pixelsPerUnit": 100, "width": 200, "height": 50, "sortPriority": 0, "receiveFog": True}
    mesh.update(text_mesh or {})
    return {"id": entity_id, "name": name, "path": name, "active": True, "layer": 0, "scene_id": 1, "child_count": 0,
            "components": {"text": {"text": text, "fontSize": font_size, "fixedWidth": fixed_width, "fixedHeight": False},
                           "textmesh": mesh, "ui": {"color": [1, 1, 1, 1]},
                           "transform": {"position": [0, 0, 0], "rotation": {"euler": [0, 0, 0]}, "scale": [1, 1, 1]}}}


def text_mesh_entity(entity_id, name, text):
    """get_entity's result for a Text Mesh: its text is the JSON, as the editor's is."""
    entity = text_mesh_json(entity_id, name, text)
    return ok(json.dumps(entity, separators=(",", ":")), entity)


def text_mesh_set_errors(entity_id, name):
    """set_properties mocks refusing a Text property written to textmesh and a Text Mesh field written
    to text, in the editor's words; put them before the case's accepting set_properties mock."""
    where = f'GameObject {entity_id} "{name}"'
    mocks = []
    for prop in TEXT_ONLY:
        refusal = err(f'Unknown property "{prop}" of textmesh on {where}. Properties: {TEXT_MESH_PROPERTIES}.')
        mocks.append({"tool": "set_properties", "args": {"values": {"textmesh": {prop: "*"}}}, "result": refusal})
        mocks.append({"tool": "set_properties", "args": {"changes": [{"component": "textmesh", "property": prop}]},
                      "result": refusal})
    for prop in ("width", "height"):
        refusal = err(f'Unknown property "{prop}" of text on {where}. Properties: {TEXT_PROPERTIES}.')
        mocks.append({"tool": "set_properties", "args": {"values": {"text": {prop: "*"}}}, "result": refusal})
        mocks.append({"tool": "set_properties", "args": {"changes": [{"component": "text", "property": prop}]},
                      "result": refusal})
    return mocks
