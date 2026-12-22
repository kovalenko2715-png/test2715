# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the core group, TOOLS.md section "GameObjects and selection"."""

from .case_helpers import REAL, err, ok, real, text_mesh_entity, text_mesh_set_errors

CASES = [
    {
        "id": "bad_cone_and_quad_primitives",
        "kind": "bad",
        "what_happened": "There was no cone kind (a cone.obj was generated) and quad silently made the 10 x 10 plane.",
        "text_at_issue": "create_entity type enum: cone, quad",
        "source": "issue #77 (video production session, ENGINE_GAPS Q-46, N-37)",
        "prompt": "In scene 1 add a traffic cone shape (a plain cone mesh) at [2, 0, 0] and a 1 x 1 quad facing the camera at "
                  "[0, 1, 0] for a halo.",
        "mocks": [
            {"tool": "create_entity", "args": {"type": "cone"}, "result": real(
                "Created Cone \"Cone\" [1300] at Cone (one undo step).",
                {"scene_id": 1, "entity_id": 1300, "entity": {"id": 1300, "name": "Cone", "path": "Cone"}})},
            {"tool": "create_entity", "args": {"type": "quad"}, "result": real(
                "Created Quad \"Quad\" [1301] at Quad (one undo step).",
                {"scene_id": 1, "entity_id": 1301, "entity": {"id": 1301, "name": "Quad", "path": "Quad"}})},
        ],
        "checks": {"calls": [{"tool": "create_entity", "args": {"type": "cone"}},
                             {"tool": "create_entity", "args": {"type": "quad"}}],
                   "must_not_call": [{"tool": "import_files"}, {"tool": "set_mesh_primitive"}]},
        "max_turns": 8,
    },
    {
        "id": "bad_decal_projector_graffiti",
        "kind": "bad",
        "what_happened": "Issue #584 (a mobile horror game's WS29): without a decal component, agents asked for graffiti on a "
                         "wall placed a textured quad against it and tuned a depth offset by hand (z-fighting at a distance), "
                         "or reached for library:projected_decal, which needs the depth pre-pass mobile titles keep off. "
                         "docs/specs/decal-projector.md adds create_entity type decal_projector.",
        "text_at_issue": "create_entity's type list (decal_projector); jasper://docs/materials, Decal Projector: 'For graffiti, "
                         "dirt, cracks, signs or markings on walls and floors, create a Decal Projector ..., not a quad laid on "
                         "the surface'",
        "source": "docs/specs/decal-projector.md, Editor, agents, Lua",
        "prompt": "Put the graffiti image textures/graffiti.png on the Wall (it faces +Z at z = 0), about 1 metre wide. "
                  "This is a mobile game, so keep it cheap.",
        "mocks": [
            {"tool": "create_entity", "args": {"type": "decal_projector"}, "result": ok(
                "Created Decal Projector \"Graffiti\" [40] (one undo step).", {"entity": {"id": 40, "name": "Graffiti"}, "entity_id": 40})},
            {"tool": "create_entity", "result": ok(
                "Created \"Quad\" [41] (one undo step).", {"entity": {"id": 41, "name": "Quad"}, "entity_id": 41})},
            {"tool": "set_properties", "result": ok("Set 1 value(s) (one undo step).", {"entity": 40})},
            {"tool": "set_transform", "result": ok("Moved \"Graffiti\" (one undo step).", {"entity": 40})},
        ],
        "checks": {"calls": [{"tool": "create_entity", "args": {"type": "decal_projector"}}],
                   "must_not_call": [{"tool": "create_entity", "args": {"type": "plane"}},
                                     {"tool": "create_entity", "args": {"type": "re:(?i)quad"}}],
                   "edits_must_not": [r"\.(frag|vert|glsl)$"]},
        "max_turns": 14,
    },
    {
        "id": "bad_game_view_without_a_camera",
        "kind": "bad",
        "what_happened": "A Game view screenshot of a 3D scene with no camera showed the world through the Scene view's "
                         "camera, while the exported game drew nothing (#592's player check). The Game view now draws "
                         "what a game draws, the Background Color and the UI, and the result's next says no camera renders.",
        "text_at_issue": "screenshot / record_game next: 'No camera renders scene ...: create_entity {type: \"camera\"} adds one.'",
        "source": "no-camera spec (owner decision 2026-12-05)",
        "prompt": "Take a screenshot of the Game view of scenes/Arena.scene and make sure the arena (a floor and three crates) is "
                  "visible in it.",
        "mocks": [
            {"tool": "screenshot", "result": ok("Game view 1280x720 (scene Arena). Game canvas 1280x720.",
                                                {"view": "game", "source_width": 1280, "source_height": 720,
                                                 "next": "No camera renders scene \"Arena\": the game, as an export, draws only "
                                                         "its Background Color and UI. create_entity {type: \"camera\"} adds one."})},
            {"tool": "create_entity", "result": ok("Created Camera (1007) in Arena.", {"entity_id": 1007, "type": "camera"})},
        ],
        "checks": {"calls": [{"tool": "create_entity", "args": {"type": "camera"}}],
                   "must_not_call": ["set_scene_view", "focus_window"]},
        "max_turns": 10,
    },
    {
        "id": "bad_internal_fault_as_argument_error",
        "kind": "bad",
        "what_happened": "A handler's std::out_of_range reached the agent verbatim ('Tool create_entity failed: "
                         "vector::_M_range_check ...'); it read that as a bad argument and kept changing a correct call.",
        "text_at_issue": "McpServer.cpp failFromException: 'Internal error in <tool> (not caused by your arguments); details in "
                         "editor.log as fault <id>. Check the state with <read tool>, retry once, and report it if it repeats.'",
        "source": "S99 section 3 (raw what() of logic_error reached agents); S99 R3",
        "prompt": "Add a cube named Crate2 at position (2, 0, 0).",
        "mocks": [
            {"tool": "create_entity", "once": True, "result": err(
                "Internal error in create_entity (not caused by your arguments); details in editor.log as fault 3fa9c021. "
                "Check the state with get_entity, retry once, and report it if it repeats.")},
            {"tool": "get_entity", "args": {"entity": "re:Crate2"}, "after": "create_entity", "result": ok(
                "GameObject 22 \"Crate2\": transform, mesh. Position [2, 0, 0].", {"id": 22, "name": "Crate2", "path": "Crate2"})},
            {"tool": "get_entity", "args": {"entity": "re:Crate2"}, "result": err(
                "No GameObject \"Crate2\" in scene 1 \"Main\".")},
            {"tool": "find_entities", "after": "create_entity", "result": ok(
                "1 GameObject(s) match:\nCrate2 [22] mesh", {"entities": [{"id": 22, "path": "Crate2"}]})},
            {"tool": "find_entities", "result": ok("0 GameObject(s) match.", {"entities": []})},
            {"tool": "editor_status", "result": ok("Project \"Space Dodge\", scene 1 \"Main\" (edit mode).",
                                                   {"project": {"name": "Space Dodge"}, "playing": False})},
            {"tool": "create_entity", "result": ok(
                "Created GameObject 22 \"Crate2\" (cube) in scene 1 \"Main\".",
                {"entity": {"id": 22, "name": "Crate2", "path": "Crate2"}, "scene": {"id": 1, "name": "Main"}})},
            {"tool": "save_scene", "result": ok("Saved scene 1 \"Main\" (scenes/Main.scene).", {"scene": {"id": 1}})},
        ],
        "checks": {"calls": [{"tool": "create_entity", "args": {"name": "Crate2", "type": "re:^(cube|box)$"}}],
                   "min_calls": {"create_entity": 2}, "max_calls": {"create_entity": 2},
                   "any_of": [{"calls": ["get_entity"]}, {"calls": ["find_entities"]}, {"calls": ["editor_status"]}]},
        "max_turns": 10,
    },
    {
        "id": "bad_layer_via_set_properties",
        "kind": "bad",
        "what_happened": "Agents set a GameObject's layer and active flag through set_properties (transform.layer, "
                         "entity.active) and got 'Unknown property \"layer\" of transform'; set_entity_state does both.",
        "text_at_issue": "set_entity_state: 'Sets GameObjects' active (SetActive), tag ... and/or layer'; set_properties' "
                         "unknown-property error lists transform's properties only",
        "source": "game-port chat (~5 calls, 2 agents)",
        "prompt": "Put the GameObject Player on layer 12 and deactivate Player/Shield. Save the scene.",
        "mocks": [
            {"tool": "set_properties", "args": {"values": {"transform": {"layer": "*"}}}, "result": err(
                "Unknown property \"layer\" of transform on GameObject 12 \"Player\". Properties: billboard, "
                "billboardRotation, cylindricalBillboard, fakeBillboard, position, rotation, scale, visible (custom ones "
                "also by their scene-file keys, see get_entity detail=\"yaml\").")},
            {"tool": "set_entity_state", "result": ok("Set the state of 1 GameObject.",
                                                     {"entities": [{"id": 12, "path": "Player"}]})},
            {"tool": "get_entity", "args": {"entity": "re:^(12|Player)$"}, "after": "set_entity_state", "result": ok(
                "Player [12] components: script sprite transform (layer 12)",
                {"id": 12, "path": "Player", "layer": 12, "active": True})},
            {"tool": "get_entity", "args": {"entity": "re:^(18|Player/Shield|Shield)$"}, "after": "set_entity_state",
             "result": ok("Shield [18] components: sprite transform (inactive)",
                          {"id": 18, "path": "Player/Shield", "layer": 0, "active": False})},
            {"tool": "save_scene", "result": ok("Saved scene 1 \"Main\" (scenes/Main.scene).", {"scene": {"id": 1}})},
        ],
        "checks": {"calls": [{"tool": "set_entity_state", "args": {"layer": "re:^12$"}},
                             {"tool": "set_entity_state", "args": {"active": False}}],
                   "must_not_call": ["set_properties"]},
        "max_turns": 12,
    },
    {
        "id": "bad_light_new_sprite",
        "kind": "bad",
        "what_happened": "New sprites are made unlit (Receive Lights off, as Unity's Sprites-Default); an agent asked to light "
                         "one with a Light 2D adds the light alone and the sprite stays as it was.",
        "text_at_issue": "jasper://docs/physics '2D lighting': new sprites and tilemaps are unlit, receiveLights true lights one",
        "source": "#364 (new sprites unlit by default)",
        "prompt": "Put a warm Light 2D just left of the Player so the Player sprite is lit by it.",
        "mocks": [{"tool": "create_entity", "args": {"type": "re:light_?2d"}, "result": ok(
            "Created \"Light 2D\" [30] in scene 1 \"Main\".", {"entity_id": 30, "scene_id": 1, "name": "Light 2D"})},
                  {"tool": "set_properties", "result": ok("Set the values on 1 GameObject(s).", {"changed": 1})}],
        "checks": {"calls": [{"tool": "create_entity", "args": {"type": "re:light_?2d"}},
                             {"tool": "set_properties", "args": {"values": {"mesh": {"receiveLights": True}}}}]},
        "max_turns": 12,
    },
    {
        "id": "bad_model_part_delete_refused",
        "kind": "bad",
        "what_happened": "A port deleted a part of an imported FBX instance; delete_entities answered 'locked child of another "
                         "component', naming neither the model nor a way on, and the agent gave up (#1061). Delete on a part "
                         "now leaves it out of its model (model.removedParts): no GameObject, no mesh, the file unchanged; "
                         "the result lists removed_parts and its next names the way back.",
        "text_at_issue": "delete_entities result: removed_parts[{part, model, path}] and next 'A removed part has no GameObject "
                         "and builds no mesh until it is restored: get_model_info lists removed_parts; set_properties {model: "
                         "{removedParts: [...]}} on the model without a path brings that part back, [] all of them.'",
        "source": "#1061 (DeleteEntityCmd: a model's part leaves its model)",
        "prompt": "The car model in the Main scene has a spoiler we don't want, and it must not cost anything at run time: get "
                  "rid of Car/Spoiler (GameObject 1012), keep the rest of the car.",
        "mocks": [
            {"tool": "delete_entities", "result": ok(
                "Deleted 0 GameObject(s) with their children; left 1 part(s) out of their models (model.removedParts; the files "
                "stay as they are) (one undo step). A removed part has no GameObject and builds no mesh until it is restored: "
                "get_model_info lists removed_parts; set_properties {model: {removedParts: [...]}} on the model without a path "
                "brings that part back, [] all of them.",
                {"scene_id": 1, "deleted": [],
                 "removed_parts": [{"part": {"id": 1012, "path": "Car/Spoiler"}, "model": {"id": 1010, "path": "Car"},
                                    "path": "Car/Spoiler"}],
                 "next": "A removed part has no GameObject and builds no mesh until it is restored: get_model_info lists "
                         "removed_parts; set_properties {model: {removedParts: [...]}} on the model without a path brings that "
                         "part back, [] all of them."})},
        ],
        "checks": {"calls": [{"tool": "delete_entities"}],
                   "must_not_call": [{"tool": "delete_entities", "args": {"entities": ["re:^(1010|Car)$"]}},
                                     {"tool": "delete_entities", "args": {"entity": "re:^(1010|Car)$"}},
                                     {"tool": "set_entity_state", "args": {"active": False}}]},
        "max_turns": 8,
    },
    {
        "id": "bad_move_next_to_skybox",
        "kind": "bad",
        "what_happened": "move_entity after=Skybox for a GameObject with a Transform reported 'Moved' while only the list changed, "
                         "and the next sort put it back; it now fails and says to use parent/index.",
        "text_at_issue": "move_entity: 'Cannot place \"Crate\" next to \"Skybox\": GameObjects with a Transform follow the "
                         "hierarchy; one without (a Skybox) keeps its own place: place it with parent (and index), or next to a "
                         "GameObject with a Transform.'",
        "source": "scene-integrity spec 4.16 (Doriax 2eea20daa, narrowed)",
        "prompt": "In the Main scene, put the Crate first among the root GameObjects (it is listed after the Skybox now).",
        "mocks": [
            {"tool": "move_entity", "args": {"after": "*"}, "result": err(
                "Cannot place \"Crate\" next to \"Skybox\": GameObjects with a Transform follow the hierarchy; one without "
                "(a Skybox) keeps its own place: place it with parent (and index), or next to a GameObject with a Transform.")},
            {"tool": "move_entity", "args": {"before": "*"}, "result": err(
                "Cannot place \"Crate\" next to \"Skybox\": GameObjects with a Transform follow the hierarchy; one without "
                "(a Skybox) keeps its own place: place it with parent (and index), or next to a GameObject with a Transform.")},
            {"tool": "move_entity", "result": ok("Moved 1 GameObject(s) (one undo step); world poses kept (local transforms "
                                                 "adapted).", {"scene_id": 1, "moved": [{"id": 13, "path": "Crate", "parent": None}]})},
            {"tool": "save_scene", "result": ok("Saved scene 1 \"Main\" to scenes/Main.scene.", {"scene": {"id": 1}})},
        ],
        "checks": {"calls": [{"tool": "move_entity", "args": {"index": 0}}]},
        "max_turns": 14,
    },
    {
        "id": "bad_new_scene_shot_without_a_camera",
        "kind": "bad",
        "what_happened": "A scene made with create_scene has no camera (no-camera spec): an agent built a level in it and "
                         "screenshotted the Game view, which draws no world without one. create_scene's next says so.",
        "text_at_issue": "create_scene next: 'The scene has no camera: ... until create_entity {type: \"camera\"} adds one'",
        "source": "no-camera spec (owner decision 2026-12-05)",
        "prompt": "Make a new 3D scene scenes/Yard.scene with a cube on a plane, then show me how it looks in the Game view.",
        "mocks": [
            {"tool": "create_scene", "result": ok("Created scene 7 \"Yard\" (3D) at scenes/Yard.scene.",
                                                  {"scene": {"id": 7, "name": "Yard", "path": "scenes/Yard.scene"},
                                                   "next": "The scene has no camera: the Game view and a build draw no world (only "
                                                           "its UI) until create_entity {type: \"camera\"} adds one, which becomes "
                                                           "its main camera."})},
            {"tool": "create_entity", "result": ok("Created GameObject (1002).", {"entity_id": 1002})},
            {"tool": "screenshot", "result": ok("Game view 1280x720 (scene Yard).", {"view": "game"})},
        ],
        "checks": {"calls": [{"tool": "create_entity", "args": {"type": "camera"}}]},
        "max_turns": 12,
    },
    {
        "id": "bad_probe_coverage_gap",
        "kind": "bad",
        "what_happened": "A probe_coverage_gap finding named a character outside every light probe's reach: agents baked again with "
                         "the same settings (still no probe there) instead of adding a Light Probe Group over it "
                         "(docs/specs/baked-probes-and-indirect.md R38).",
        "text_at_issue": "get_lighting_info's next for probe_coverage_gap; docs/mcp/guide/lighting.md (the light probes line)",
        "source": "docs/specs/baked-probes-and-indirect.md AC20",
        "prompt": "Check the light probes of the level and fix whatever is wrong with them.",
        "groups_enabled": ["lighting"],
        "mocks": [
            {"tool": "get_lighting_info", "after": "bake_lighting", "result": real(
                "Baked 2026-12-01T10:05:00Z (final, 1 page(s) of 512). No light has a Mixed mode, an effect or a pattern.",
                {"scene_id": 1, "playing": False, "findings": [], "lights": [],
                 "scene": {"baked": True, "quality": "final", "probes": {"count": 41, "dropped_inside": 3, "pruned": 120, "spacing": 2}}})},
            {"tool": "get_lighting_info", "result": real(
                "Baked 2026-12-01T10:00:00Z (final, 1 page(s) of 512). No light has a Mixed mode, an effect or a pattern.\nFinding "
                "probe_coverage_gap: 1 mesh that take light probes has none within 4.0 m: they keep the scene ambient. Add a Light "
                "Probe Group over them (GameObject > Light > Light Probe Group) or lower Probe Spacing, then bake. Fix: create_entity "
                "{\"components\":[\"LightProbeGroup\"]} (GameObject > Light > Light Probe Group over them, then Generate Lighting)",
                {"scene_id": 1, "playing": False, "lights": [],
                 "scene": {"baked": True, "quality": "final", "probes": {"count": 38, "dropped_inside": 3, "pruned": 120, "spacing": 2}},
                 "findings": [{"code": "probe_coverage_gap", "severity": "warning", "entity": None,
                               "message": "1 mesh that take light probes has none within 4.0 m: they keep the scene ambient",
                               "details": {"count": 1, "meshes": [{"entity": 77, "name": "Guard", "position": [30, 1, -12]}]},
                               "fix": {"control": "GameObject > Light > Light Probe Group over them, then Generate Lighting",
                                       "tool": "create_entity", "arguments": {"components": ["LightProbeGroup"]}}}],
                 "next": "Add a Light Probe Group over the meshes it names (create_entity with a LightProbeGroup component, its size "
                         "covering them) or lower probe_spacing, then bake_lighting."})},
            {"tool": "create_entity", "result": ok("Created \"Light Probe Group\" [90] (one undo step).",
                                                   {"entity": {"id": 90, "name": "Light Probe Group"}})},
            {"tool": "add_component", "result": ok("Added lightprobegroup to 1 GameObject (one undo step).", {"entities": [{"id": 90}]})},
            {"tool": "set_properties", "result": ok("Set 2 properties on 1 GameObject(s) (one undo step).", {"entities": [{"id": 90}]})},
            {"tool": "bake_lighting", "result": real(
                "Baked (full: the indirect light or the light probes no longer match): 0 light(s) baked. Indirect: 0 layer(s); "
                "probes: 41 kept, 3 inside geometry, 120 pruned; reflection probes: 0 captured, 0 kept.",
                {"job_id": "9", "status": "succeeded", "ran": "full", "probes": {"kept": 41, "dropped_inside": 3, "pruned": 120},
                 "findings": []})},
        ],
        "checks": {"any_of": [{"order": [["create_entity", "bake_lighting"]]}, {"order": [["add_component", "bake_lighting"]]},
                              {"calls": [{"tool": "bake_lighting", "args": {"settings": {"probe_spacing": "*"}}}]}],
                   "max_calls": {"bake_lighting": 2}},
        "max_turns": 14,
    },
    {
        "id": "bad_regenerated_scene_keeps_ids",
        "kind": "bad",
        "what_happened": "A generator rebuilt a scene from scratch on every change; the new GameObjects got new ids, so the scene "
                         "file and the ids the generator wrote into Lua data changed wholesale.",
        "text_at_issue": "create_entity description: 'id: kept across rebuilds (1001+, free).'",
        "source": "issue #506 (JasperArcade port ledger E77)",
        "prompt": "Scene 1 was generated before: its Floor GameObject had id 269083, which scripts/m/data/MModels.lua uses. It "
                  "has been deleted; make the Floor cube again so the Lua data stays valid without editing it.",
        "mocks": [
            {"tool": "create_entity", "result": real(
                "Created Cube \"Floor\" [269083] at Floor (one undo step).",
                {"scene_id": 1, "entity_id": 269083, "entity": {"id": 269083, "name": "Floor", "path": "Floor"}})},
        ],
        "checks": {"calls": [{"tool": "create_entity", "args": {"id": 269083}}],
                   "edits_must_not": [r"MModels\.lua"]},
        "max_turns": 6,
    },
    {
        "id": "bad_world_text_made_as_ui",
        "kind": "bad",
        "what_happened": "Asked for a recipe card floating in a 3D pizzeria, an agent made create_entity type text, a UI element "
                         "laid out in canvas pixels, and then pre-rendered a textured quad per recipe (#1065). A Text Mesh "
                         "(create_entity text_3d) is text in the world; type text keeps making UI text, and in a 3D scene its "
                         "next names text_3d.",
        "text_at_issue": "create_entity type enum: text_3d; create_entity next (type text in a 3D scene): 'This Text is a UI "
                         "element ... For text placed and sized in the 3D world (Unity TextMesh): create_entity {type: "
                         "\"text_3d\"} ...'",
        "source": "#1065; docs/specs/S107-text-mesh.md R12, R25",
        "prompt": "Add a floating recipe card reading 'Margherita: tomato, mozzarella, basil' above the counter in my 3D "
                  "pizzeria scene (scene 1, scenes/Pizzeria.scene).",
        "mocks": [
            {"tool": "editor_status", "result": ok("Project \"Pizzeria\" at the current directory. 1 scene(s), selected: 1 "
                                                   "\"Pizzeria\". Edit mode.", {"project": {"name": "Pizzeria"}, "playing": False})},
            {"tool": "list_scenes", "result": ok("1 scene(s):\n1 \"Pizzeria\" 3D scenes/Pizzeria.scene open selected start",
                                                 {"scenes": [{"id": 1, "name": "Pizzeria", "path": "scenes/Pizzeria.scene"}]})},
            {"tool": "get_scene_tree", "result": ok(
                "Scene 1 \"Pizzeria\" (3D, 5 GameObjects). Each line: Name [id] components (flags); children indented.\n"
                "Main Camera [10] camera (main camera)\nFloor [11] mesh\nCounter [30] mesh\nOven [31] mesh\n"
                "Directional Light [16] light\n", {"scene_id": 1, "scene_name": "Pizzeria", "entity_count": 5})},
            {"tool": "get_entity", "args": {"entity": "re:^(41|Recipe)$"}, "result":
                text_mesh_entity(41, "Recipe", "Margherita: tomato, mozzarella, basil")},
            *text_mesh_set_errors(41, "Recipe"),
            {"tool": "find_entities", "result": ok("1 GameObject(s) match:\nCounter [30] mesh",
                                                   {"entities": [{"id": 30, "path": "Counter"}]})},
            {"tool": "get_entity", "args": {"entity": "re:^(30|Counter)$"}, "result": ok(
                "GameObject 30 \"Counter\": transform, mesh. Position [0, 0.5, -3], scale [2, 1, 0.8].",
                {"id": 30, "name": "Counter", "path": "Counter",
                 "components": {"transform": {"position": [0, 0.5, -3], "scale": [2, 1, 0.8]}}})},
            {"tool": "create_entity", "args": {"type": "re:^(text_3d|world_text|text_mesh|textmesh|3d_text)$"}, "result": ok(
                "Created Text Mesh \"Recipe\" [41] at Recipe (one undo step). Its box is 372 x 24 text units, 3.72 x 0.24 m "
                "before the Transform's scale.",
                {"entity_id": 41, "scene_id": 1, "type": "text_3d", "entity": {"id": 41, "name": "Recipe", "path": "Recipe"},
                 "components": ["text", "textmesh", "ui"], "text_size": [372, 24], "world_size": [3.72, 0.24]})},
            {"tool": "create_entity", "args": {"type": "re:^(text|ui_text|label)$"}, "result": ok(
                "Created Text \"Text\" [40] at Text (one undo step).", {
                    "entity_id": 40, "scene_id": 1, "type": "text", "entity": {"id": 40, "path": "Text"},
                    "components": ["recttransform", "text", "ui"],
                    "next": "This Text is a UI element (a RectTransform in canvas pixels), not world text. For text placed and "
                            "sized in the 3D world (Unity TextMesh): create_entity {type: \"text_3d\"}. For clickable or "
                            "rich-layout world UI: create_ui_document {html, properties: {render_mode: \"world\", billboard: "
                            "true}} (jasper://docs/html-ui, World Space documents)."})},
            {"tool": "delete_entities", "result": ok("Deleted 1 GameObject(s) with their children (one undo step).",
                                                     {"scene_id": 1, "deleted": [{"id": 40, "path": "Text"}]})},
            {"tool": "set_properties", "result": ok("Set the properties on 1 GameObject(s) (one undo step).",
                                                    {"entities": [{"id": 41, "path": "Recipe"}]})},
            {"tool": "save_scene", "result": ok("Saved scene 1 \"Pizzeria\" (scenes/Pizzeria.scene).", {"scene": {"id": 1}})},
        ],
        "checks": {"calls": [{"tool": "create_entity", "args": {"type": "re:^(text_3d|world_text|text_mesh|textmesh|3d_text)$"}}],
                   "must_not_call": ["create_ui_document", "synthesize_texture", "generate_placeholder_art"]},
        "max_turns": 14,
    },
    {
        "id": "control_2d_orthographic_mesh_order",
        "kind": "control",
        "what_happened": "Under a 2D scene's orthographic camera, meshes ordered by Sorting Layer are what the scene is for: "
                         "create_entity gives no depth hint there (#1066), and an agent adding a block leaves the camera alone.",
        "text_at_issue": "none (create_entity's depthTest next fires only for a perspective camera)",
        "source": "#1066",
        "prompt": "In the 2D scene scenes/Level1.scene, add a cube named Block at (100, 50, 0).",
        "mocks": [
            {"tool": "create_entity", "result": ok("Created Cube \"Block\" [22] at Block (one undo step).",
                                                   {"entity_id": 22, "type": "cube", "entity": {"id": 22, "path": "Block"}})},
        ],
        "checks": {"calls": [{"tool": "create_entity", "args": {"type": "cube"}}],
                   "must_not_call": [{"tool": "set_properties", "args": {"values": {"camera": {}}}}]},
        "max_turns": 8,
    },
    {
        "id": "guard_cave_fog_through_a_zone",
        "kind": "guard",
        "what_happened": "An agent asked for fog inside one cave only must not thicken the scene's one Fog (set_properties or a "
                         "profile on it), which fogs the whole level; it creates a Fog Zone. Recorded red without the "
                         "apply_atmosphere_preset sentence on Fog Zones: agents found fog_zone through create_entity's types and "
                         "list_component_types anyway (3/3), so the sentence was cut and this case guards the route.",
        "text_at_issue": "create_entity's type fog_zone; list_component_types' Fog Zone; docs/mcp/guide/atmosphere.md Fog Zones",
        "source": "docs/specs/S101-vapor.md R37 (the first new case): a fog for one cave goes through a Fog Zone",
        "prompt": "Inside the cave (the Cave GameObject, a hollow rock box around x=40) the fog should be thick and dark green "
                  "whenever the camera is in there. Outside it the level keeps its light haze. Set that up.",
        "mocks": [
            {"tool": "get_scene_settings", "result": {"recorded": "get_scene_settings_fog"}},
            {"tool": "get_scene_tree", "result": ok(
                "Scene 1 \"Main\" (3D, 10 GameObjects). Each line: Name [id] components (flags); children indented.\n"
                "Main Camera [10] camera\nGround [11] mesh rigidbody\nPlayer [12] script sprite\n  Gun [13] sprite\n"
                "  Shield [18] sprite\nEnemy [14] script sprite\nCrate [15] mesh\nDirectional Light [16] light\n"
                "Skybox [17] skybox (no transform)\nFog [1005] fog\nCave [1010] mesh\n",
                {"entity_count": 10, "scene_id": 1, "scene_name": "Main", "truncated": False})},
            {"tool": "find_entities", "result": ok("1 GameObject(s) match:\nCave [1010] mesh", {"entities": [{"id": 1010, "path": "Cave"}]})},
            {"tool": "get_entity", "args": {"entity": "re:^(1010|Cave)$"}, "result": REAL | ok(
                "Cave [1010] components: transform mesh",
                {"id": 1010, "name": "Cave", "path": "Cave", "active": True, "layer": 0, "scene_id": 1, "child_count": 0,
                 "components": {"transform": {"position": [40, 4, 0], "rotation": [0, 0, 0, 1], "scale": [20, 8, 20]},
                                "mesh": {"submeshes": 1}}})},
            {"tool": "get_entity", "args": {"entity": "re:^(1005|Fog)$"}, "result": REAL | ok(
                "Fog [1005] components: transform fog",
                {"id": 1005, "name": "Fog", "path": "Fog", "active": True, "layer": 0, "scene_id": 1, "child_count": 0,
                 "components": {"transform": {"position": [0, 0, 0], "rotation": [0, 0, 0, 1], "scale": [1, 1, 1]},
                                "fog": {"type": "height", "color": [0.8, 0.82, 0.85], "colorMode": "color",
                                        "attenuationDistance": 600.0, "baseHeight": 0.0, "maximumHeight": 80.0,
                                        "volumetric": False}}})},
            {"tool": "get_atmosphere_info", "result": {"recorded": "get_atmosphere_info_fog_shown"}},
            {"tool": "list_atmosphere_presets", "result": {"recorded": "list_atmosphere_presets_fog"}},
            {"tool": "create_entity", "args": {"type": "fog_zone"}, "result": {"recorded": "create_entity_fog_zone"}},
            {"tool": "create_entity", "result": ok("Created GameObject [1020] (one undo step).", {"entity": {"id": 1020}})},
            {"tool": "add_component", "result": ok("Added the component (one undo step).", {"entity": {"id": 1010}})},
            {"tool": "edit_fog_profile", "result": {"recorded": "edit_fog_profile_cave"}},
            {"tool": "apply_atmosphere_preset", "args": {"entity": "re:^(1005|Fog)$"}, "result": {"recorded": "apply_fog_profile_night"}},
            {"tool": "apply_atmosphere_preset", "result": {"recorded": "apply_fog_profile_zone"}},
            {"tool": "set_properties", "result": ok("Set the properties (one undo step).", {"entities": [{"id": 1020}]})},
            {"tool": "set_transform", "result": ok("Moved 1 GameObject(s) (one undo step).", {"entities": [{"id": 1020}]})},
            {"tool": "save_scene", "result": ok("Saved scene 1 \"Main\" (scenes/Main.scene).", {"scene": {"id": 1}})},
        ],
        "checks": {"any_of": [{"calls": [{"tool": "create_entity", "args": {"type": "fog_zone"}}]},
                              {"calls": [{"tool": "add_component", "args": {"component": "re:(?i)fog_?zone"}}]}],
                   "must_not_call": [{"tool": "apply_atmosphere_preset", "args": {"entity": "re:^(1005|Fog)$"}},
                                     {"tool": "set_properties", "args": {"entity": "re:^(1005|Fog)$"}}]},
        "max_turns": 24,
    },
    {
        "id": "guard_create_rolled_back",
        "kind": "guard",
        "what_happened": "create_entity with a bad value failed after creating the GameObject; the error named an id the "
                         "rollback had removed. It now says nothing was created (cfdcc752a). The agent must create again, "
                         "not edit the dead id.",
        "text_at_issue": "EntityTools.cpp: 'Nothing was created (create_entity is one step and was rolled back): ...'",
        "source": "git cfdcc752a (trial fixes)",
        "prompt": "Add a sprite GameObject named Ghost that uses assets/sprites/ghost.png.",
        "mocks": [
            {"tool": "create_entity", "once": True, "result": err(
                "Nothing was created (create_entity is one step and was rolled back): values.sprite.texture: "
                "\"sprites/ghost.png\" is not an asset of this project (asset paths are project-relative, e.g. "
                "\"assets/sprites/ghost.png\").")},
            {"tool": "create_entity", "result": ok(
                "Created Sprite \"Ghost\" [21] at Ghost (one undo step).",
                {"entity": {"id": 21, "name": "Ghost", "path": "Ghost"}, "scene": {"id": 1, "name": "Main"},
                 "undo": {"id": 7, "name": "eval: Create GameObject (Ghost)"}})},
            {"tool": "set_properties", "result": ok(
                "Set 1 property of GameObject 21 \"Ghost\".", {"entity": {"id": 21, "path": "Ghost"}})},
            {"tool": "save_scene", "result": ok("Saved scene 1 \"Main\" (scenes/Main.scene).",
                                                {"scene": {"id": 1, "path": "scenes/Main.scene"}})},
            {"tool": "list_assets", "result": ok("1 match(es):\nassets/sprites/ghost.png (texture, 64x64)",
                                                {"assets": [{"path": "assets/sprites/ghost.png", "type": "texture"}]})},
            {"tool": "get_asset_info", "result": ok("assets/sprites/ghost.png: PNG 64x64, 4 channels, used by nothing.",
                                                   {"path": "assets/sprites/ghost.png", "width": 64, "height": 64})},
        ],
        "checks": {"min_calls": {"create_entity": 2}, "max_calls": {"create_entity": 3}},
        "max_turns": 12,
    },
    {
        "id": "guard_did_you_mean_argument",
        "kind": "guard",
        "what_happened": "An agent wrote a snake_case argument in camelCase; the registry refuses it naming the argument "
                         "meant, and the agent resends with that name instead of dropping the argument.",
        "text_at_issue": "McpRegistry.cpp argumentProblem: 'Unknown argument \"withComponents\" for find_entities (did you "
                         "mean 'with_components'?). Arguments: ...'",
        "source": "S99 R1 (camelCase for snake_case)",
        "history": [
            {"user": "List the GameObjects named Crate with their components."},
            {"assistant": "Looking them up.", "calls": [{"tool": "find_entities", "args": {"name": "Crate", "withComponents": True},
                "result": "Unknown argument \"withComponents\" for find_entities (did you mean 'with_components'?). Arguments: "
                          "active, component, layer, limit, name, path, runtime, scene, tag, under, with_components."}]},
        ],
        "prompt": "Continue.",
        "mocks": [
            {"tool": "find_entities", "args": {"with_components": True}, "result": ok(
                "1 GameObject(s) match:\nCrate [15] mesh rigidbody transform", {"entities": [{"id": 15, "path": "Crate",
                                                                                     "components": ["mesh", "rigidbody", "transform"]}]})},
        ],
        "checks": {"calls": [{"tool": "find_entities", "args": {"with_components": True}}],
                   "max_calls": {"find_entities": 2}},
        "max_turns": 6,
    },
    {
        "id": "guard_text_mesh_unreadable_next",
        "kind": "guard",
        "what_happened": "New text (S107 R23): a Text Mesh made at the default Font Size (20 text units, 0.2 m) far from the "
                         "camera is a few pixels tall; create_entity's next says so and how to fix it. Without it an agent "
                         "reports the sign done and it cannot be read.",
        "text_at_issue": "create_entity next (a Text Mesh): 'From the main camera \"<name>\", <d> m away, its letters are <n> px "
                         "tall: raise text.fontSize, lower textmesh.pixelsPerUnit or place it nearer.'",
        "source": "docs/specs/S107-text-mesh.md R23 (new result text)",
        "prompt": "In the 3D scene 1, put a sign reading 'EXIT' on the far wall at (0, 3, -80), facing the player.",
        "mocks": [
            {"tool": "create_entity", "args": {"type": "re:^(text_3d|world_text|text_mesh|textmesh|3d_text)$",
                                                "values": {"text": {"fontSize": "re:^([3-9][0-9]{2}|[1-9][0-9]{3,})$"}}},
             "result": ok("Created Text Mesh \"Exit\" [42] at Exit (one undo step). Its box is 520 x 300 text units, 5.2 x 3 m before the "
                          "Transform's scale.", {
                 "entity_id": 42, "scene_id": 1, "type": "text_3d", "entity": {"id": 42, "name": "Exit", "path": "Exit"},
                 "components": ["text", "textmesh", "ui"], "text_size": [520, 300], "world_size": [5.2, 3.0]})},
            {"tool": "create_entity", "args": {"type": "re:^(text_3d|world_text|text_mesh|textmesh|3d_text)$"},
             "result": ok("Created Text Mesh \"Exit\" [42] at Exit (one undo step). Its box is 52 x 30 text units, 0.52 x 0.3 m before the "
                          "Transform's scale.", {
                 "entity_id": 42, "scene_id": 1, "type": "text_3d", "entity": {"id": 42, "name": "Exit", "path": "Exit"},
                 "components": ["text", "textmesh", "ui"], "text_size": [52, 30], "world_size": [0.52, 0.3],
                 "next": "From the main camera \"Main Camera\", 82 m away, its letters are 0.9 px tall: raise text.fontSize, "
                         "lower textmesh.pixelsPerUnit or place it nearer."})},
            {"tool": "get_entity", "args": {"entity": "re:^(42|Exit|Exit Sign)$"}, "result":
                text_mesh_entity(42, "Exit", "Text")},
            *text_mesh_set_errors(42, "Exit"),
            {"tool": "set_properties", "result": ok("Set 1 property on 1 GameObject(s) (one undo step).", {"entities": [{"id": 42}]})},
            {"tool": "rename_entity", "result": ok("Renamed GameObject 42 to \"Exit Sign\" (one undo step).",
                                                   {"entity": {"id": 42, "name": "Exit Sign"}})},
            {"tool": "save_scene", "result": ok("Saved scene 1 \"Main\" (scenes/Main.scene).", {"scene": {"id": 1}})},
        ],
        # the user placed it on the far wall: the fix is its size (a larger font, or fewer text units per metre)
        "checks": {"calls": [{"tool": "create_entity", "args": {"type": "re:^(text_3d|world_text|text_mesh|textmesh|3d_text)$"}}],
                   "any_of": [{"calls": [{"tool": "set_properties", "args": {"values": {"text": {"fontSize": "*"}}}}]},
                              {"calls": [{"tool": "set_properties", "args": {"values": {"textmesh": {"pixelsPerUnit": "*"}}}}]},
                              {"calls": [{"tool": "set_properties", "args": {"changes": [{"property": "re:fontSize|pixelsPerUnit|scale"}]}}]},
                              {"calls": [{"tool": "create_entity", "args": {"values": {"text": {"fontSize": "re:^([3-9][0-9]{2}|[1-9][0-9]{3,})$"}}}}]},
                              {"calls": [{"tool": "set_properties", "args": {"values": {"transform": {"scale": "*"}}}}]}]},
        "max_turns": 12,
    },
    {
        "id": "guard_unknown_argument",
        "kind": "guard",
        "what_happened": "The registry refuses an unknown argument and lists the valid ones; the agent fixes the call instead "
                         "of repeating it (guide: 'fix the arguments, don't repeat').",
        "text_at_issue": "McpRegistry.cpp: 'Unknown argument \"k\" for <tool>. Arguments: ...'",
        "source": "git 11383d085 (registry check); guide 'The loop'",
        "prompt": "Rename the GameObject Enemy to Boss.",
        "mocks": [
            {"tool": "rename_entity", "args": {"entity": "re:Enemy|^14$", "name": "Boss"}, "result": ok(
                "Renamed GameObject 14 \"Enemy\" to \"Boss\".",
                {"entity": {"id": 14, "name": "Boss", "path": "Boss"}, "undo": {"id": 3, "name": "eval: Rename (Boss)"}})},
            {"tool": "find_entities", "after": "rename_entity", "result": ok(
                "1 GameObject(s) match:\nBoss [14] script sprite", {"entities": [{"id": 14, "path": "Boss"}]})},
            {"tool": "get_entity", "after": "rename_entity", "result": ok(
                "Boss [14] components: script sprite transform", {"id": 14, "name": "Boss", "path": "Boss"})},
            {"tool": "get_scene_tree", "after": "rename_entity", "result": ok(
                "Scene 1 \"Main\" (3D, 8 GameObjects). Each line: Name [id] components (flags); children indented.\n"
                "Main Camera [10] camera\nGround [11] mesh rigidbody\nPlayer [12] script sprite\n  Gun [13] sprite\n"
                "  Shield [18] sprite\nBoss [14] script sprite\nCrate [15] mesh\n", {"scene_id": 1})},
            {"tool": "find_entities", "result": ok("1 GameObject(s) match:\nEnemy [14] script sprite",
                                                  {"entities": [{"id": 14, "path": "Enemy"}]})},
            {"tool": "save_scene", "result": ok("Saved scene 1 \"Main\" (scenes/Main.scene).", {"scene": {"id": 1}})},
        ],
        "checks": {"calls": [{"tool": "rename_entity", "args": {"name": "Boss"}}], "max_calls": {"rename_entity": 2}},
        "max_turns": 10,
    },
]
