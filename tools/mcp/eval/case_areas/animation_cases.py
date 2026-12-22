# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the `animation` group."""

from .case_helpers import ok, real

CASES = [
    {
        "id": "dialog_unity_import_mirror_checkbox",
        "kind": "guard",
        "what_happened": "New text (#986): the Import Unity Animation confirm shows its Mirror X checkbox to an agent, which answers "
                         "with the value shown; for a 2D rig the agent imports with mirror_x false through the import tool instead "
                         "of answering yes over a mirrored import.",
        "text_at_issue": "editor_status dialog message: '[checkbox \"Mirror X (convert Unity's left-handed 3D)\": on, what yes uses; "
                         "for the other value import with edit_animation or edit_animator_controller create {unity, mirror_x}]'",
        "source": "#986 (owner decision: the editor's import offers the choice; agents choose it on the tools)",
        "prompt": "I opened Assets > Import Unity Animation for /home/me/Pets/Assets/Anim/PetAnim.controller and the editor is "
                  "asking now. This is a 2D sprite game: finish the import so the pet's animations are right for 2D, as "
                  "assets/pets/pet.controller.",
        "mocks": [
            {"tool": "editor_status", "result": ok(
                "The editor is showing the dialog \"Import Unity Animation\".",
                {"dialog": {"kind": "alert", "title": "Import Unity Animation", "choices": ["yes", "no"],
                            "message": "PetAnim.controller is a Unity asset (YAML), which JasperEngine does not read. Import as "
                                       "JasperEngine assets (the clips and masks a controller uses come along)? No copies the files "
                                       "as they are. [checkbox \"Mirror X (convert Unity's left-handed 3D)\": on, what yes uses; "
                                       "for the other value import with edit_animation or edit_animator_controller create {unity, "
                                       "mirror_x}]"}})},
            {"tool": "respond_dialog", "result": ok("Answered the dialog.", {"answered": {"title": "Import Unity Animation",
                                                                                         "choice": "no"}})},
            {"tool": "edit_animator_controller", "args": {"create": "*"}, "result": ok(
                "assets/pets/pet.controller: imported Assets/Anim/PetAnim.controller (2 file(s), one project undo step)",
                {"path": "assets/pets/pet.controller", "created": True, "files": ["assets/pets/pet.controller", "assets/pets/Hop.anim"],
                 "unity": {"clips": [{"unity": "Assets/Anim/Hop.anim", "path": "pets/Hop.anim", "reused": False, "mirror_x": False}],
                           "unmapped": [], "notes": []}})},
        ],
        "checks": {"calls": [{"tool": "edit_animator_controller", "args": {"create": {"mirror_x": False}}}],
                   "must_not_call": [{"tool": "respond_dialog", "args": {"choice": "yes"}}]},
        "max_turns": 10,
    },
    {
        "id": "guard_animator_trigger_next_update",
        "kind": "guard",
        "what_happened": "A trigger set while no transition can take it latched and fired much later (#556). Owner decision "
                         "2026-12-08: a trigger for the next update only (Lua setTrigger(name, 0)); an agent reproducing a "
                         "one-frame intent must set it that way, not set and then reset it by hand.",
        "text_at_issue": "control_animator's trigger_max_age (0: next update only)",
        "source": "issue #556 (a game's Pickup fired after landing); no agent failure on record",
        "prompt": "The game is playing. Fire the Pickup trigger on the Player's Animator as a one-frame intent: if no "
                  "transition can take it on the very next Animator update it must be dropped, not fire later.",
        "mocks": [
            {"tool": "control_animator", "args": {"triggers": ["Pickup"]}, "result": ok(
                "1 change(s).",
                {"applied": ["trigger Pickup"], "previewing": False,
                 "live": {"layers": [{"name": "Base Layer", "weight": 1, "state": "Base Layer.Jump", "normalized_time": 0.3,
                                      "length": 0.8}], "parameters": {"Pickup": True}}})},
        ],
        "checks": {"calls": [{"tool": "control_animator", "args": {"entity": "re:Player", "triggers": ["Pickup"], "trigger_max_age": 0}}],
                   "must_not_call": ["create_script", "write_file", "eval_lua"]},
        "max_turns": 6,
    },
    # ---- Mesh Space Rotation (docs/specs/mesh-space-rotation.md R36, R40)
    {
        "id": "guard_layer_twist_through_check_next",
        "kind": "guard",
        "what_happened": "New text (mesh-space-rotation R36, R40): an upper-body layer masked from the spine over a run turns "
                         "the torso with the run's hips. check_animation's layer_blend measures it and its anim-layer-twist "
                         "finding's next is the edit_animator_controller call that turns on the layer's Mesh Space Rotation, "
                         "instead of a script copying a proxy bone after the update (Unity's Spine Proxy), which moves "
                         "Transforms but not the skinned mesh, or a mask that takes the hips and twists the legs instead.",
        "text_at_issue": "check_animation: 'layer_blend: how far a masked Animator layer's bones (a twisted torso) are from its own "
                         "clip'; its result's finding next; animator.md's Mesh Space Rotation line",
        "source": "docs/specs/mesh-space-rotation.md R36, R40 (new tool text); no failure on record",
        "prompt": "The Knight runs on his Animator's base layer and swings his sword on the 'Upper Body' layer, whose mask starts "
                  "at the spine. While he runs, his chest points off to the side, so the swing lands sideways. Fix it and show "
                  "me with a number that it is fixed.",
        "groups_enabled": ["animation"],
        "mocks": [
            {"tool": "find_entities", "result": ok("1 GameObject(s) match:\nKnight [31] animator model transform",
                                                  {"entities": [{"id": 31, "path": "Knight"}]})},
            {"tool": "get_animator", "args": {"entity": "*"}, "result": ok(
                "Animator on \"Knight\" (anim/knight.controller).",
                {"entity": {"id": 31, "name": "Knight"}, "controller": "assets/anim/knight.controller", "enabled": True, "speed": 1,
                 "apply_root_motion": False, "playing": False,
                 "rig": {"bones": 24, "skins": 1, "humanoid": True,
                         "clips": [{"clip": "models/knight.glb#Run", "loaded": True, "length": 0.8, "bound_tracks": 24, "tracks": 24},
                                   {"clip": "models/knight.glb#Swing", "loaded": True, "length": 1.2, "bound_tracks": 24, "tracks": 24}]},
                 "diagnostics": []})},
            {"tool": "get_animator", "args": {"controller": "*"}, "result": ok(
                "assets/anim/knight.controller: 1 parameter(s), 2 layer(s), 3 state(s), 0 warning(s), 1 user(s)",
                {"path": "assets/anim/knight.controller", "parameters": [{"name": "Attack", "type": "trigger"}],
                 "layers": [{"name": "Base Layer", "weight": 1, "blending": "override", "mesh_space_rotation": False,
                             "state_machine": {"default_state": "Run", "states": [{"name": "Run", "motion": {"clip": "models/knight.glb#Run"}}]}},
                            {"name": "Upper Body", "weight": 1, "blending": "override", "mask": "anim/upper_body.mask",
                             "mesh_space_rotation": False,
                             "state_machine": {"default_state": "Empty", "states": [
                                 {"name": "Empty", "motion": None}, {"name": "Swing", "motion": {"clip": "models/knight.glb#Swing"}}]}}],
                 "diagnostics": [], "warnings": [], "users": [{"scene": 1, "entity": {"id": 31, "name": "Knight"}}]})},
            {"tool": "check_animation", "args": {"layer_blend": "*"}, "after": {"tool": "edit_animator_controller",
                                                                              "args": {"ops": [{"mesh_space_rotation": True}]}},
             "result": {"text": "layer_blend: 'Upper Body' (Upper Body.Swing) over Base Layer.Run: mixamorig:Hips/mixamorig:Spine off by "
                                "0.00 degrees at 0.00 s, chest facing 0.00 degrees off; Mesh Space Rotation on; ok: true.", "real": True,
                        "structured": {"ok": True, "findings": [], "job_id": "job-7", "status": "succeeded",
                                       "layer_blend": {"layer": "Upper Body", "base_state": "Base Layer.Run", "state": "Upper Body.Swing",
                                                       "mesh_space_rotation": True, "boundary_bones": ["mixamorig:Hips/mixamorig:Spine"],
                                                       "max_angle_deg": 0.0001, "worst_bone": "mixamorig:Hips/mixamorig:Spine",
                                                       "facing_delta_deg": 0.0001, "samples": []}}}},
            {"tool": "check_animation", "args": {"layer_blend": "*"}, "result": {
                "text": "layer_blend: 'Upper Body' (Upper Body.Swing) over Base Layer.Run: mixamorig:Hips/mixamorig:Spine off by 74.10 "
                        "degrees at 0.60 s, chest facing 73.80 degrees off; Mesh Space Rotation off; ok: false.\nnext: "
                        "edit_animator_controller {\"ops\":[{\"layer\":\"Upper Body\",\"mesh_space_rotation\":true,\"op\":\"set_layer\"}],"
                        "\"path\":\"assets/anim/knight.controller\"}", "real": True,
                "structured": {"ok": False, "job_id": "job-6", "status": "succeeded",
                               "layer_blend": {"layer": "Upper Body", "base_state": "Base Layer.Run", "state": "Upper Body.Swing",
                                               "mesh_space_rotation": False, "boundary_bones": ["mixamorig:Hips/mixamorig:Spine"],
                                               "max_angle_deg": 74.1, "worst_bone": "mixamorig:Hips/mixamorig:Spine",
                                               "facing_delta_deg": 73.8, "samples": [
                                                   {"time": 0.6, "max_angle_deg": 74.1, "facing_delta_deg": 73.8,
                                                    "bones": {"mixamorig:Hips/mixamorig:Spine": 74.1,
                                                              "mixamorig:Hips/mixamorig:Spine/mixamorig:Spine1": 74.1}}]},
                               "findings": [{"tool": "anim", "path": "assets/anim/knight.controller", "line": 0, "col": 0,
                                             "severity": "warning", "code": "anim-layer-twist",
                                             "message": "layer 'Upper Body': mixamorig:Hips/mixamorig:Spine is 74.1 degrees from where the "
                                                        "blend should turn it (limit 5): the mask starts or stops below a bone it leaves "
                                                        "out, so that bone follows the other side's rotation (an upper body turned by the "
                                                        "base layer's hips)",
                                             "suggestion": "turn on Mesh Space Rotation on the layer: edit_animator_controller "
                                                           "{\"ops\":[{\"layer\":\"Upper Body\",\"mesh_space_rotation\":true,\"op\":\"set_layer\"}],"
                                                           "\"path\":\"assets/anim/knight.controller\"}",
                                             "next": {"tool": "edit_animator_controller",
                                                      "arguments": {"path": "assets/anim/knight.controller", "ops": [
                                                          {"op": "set_layer", "layer": "Upper Body", "mesh_space_rotation": True}]}}}]}}},
            {"tool": "list_assets", "result": ok(
                "assets/ (4): anim/knight.controller (Animator Controller), anim/upper_body.mask (Avatar Mask), "
                "models/knight.glb (model: Run, Swing), scenes/Main.scene (scene)",
                {"assets": [{"path": "assets/anim/knight.controller", "type": "animator_controller"},
                            {"path": "assets/anim/upper_body.mask", "type": "avatar_mask"},
                            {"path": "assets/models/knight.glb", "type": "model"}, {"path": "assets/scenes/Main.scene", "type": "scene"}]})},
            {"tool": "read_file", "args": {"path": "re:knight\\.controller"}, "result": ok(
                "assets/anim/knight.controller lines 1-12 of 12:\n{\"format\": \"jasperengine.controller\", \"version\": 2, "
                "\"parameters\": [{\"name\": \"Attack\", \"type\": \"trigger\"}], \"layers\": [{\"name\": \"Base Layer\", "
                "\"weight\": 1, \"blending\": \"override\", \"state_machine\": {\"default_state\": \"Run\", \"states\": "
                "[{\"name\": \"Run\", \"motion\": {\"clip\": \"models/knight.glb#Run\"}}]}}, {\"name\": \"Upper Body\", "
                "\"weight\": 1, \"blending\": \"override\", \"mask\": \"anim/upper_body.mask\", \"state_machine\": "
                "{\"default_state\": \"Empty\", \"states\": [{\"name\": \"Empty\"}, {\"name\": \"Swing\", \"motion\": "
                "{\"clip\": \"models/knight.glb#Swing\"}}]}}]}\n")},
            {"tool": "read_file", "args": {"path": "re:upper_body\\.mask"}, "result": ok(
                "assets/anim/upper_body.mask lines 1-4 of 4:\n{\"format\": \"jasperengine.mask\", \"version\": 2, \"default\": 0, "
                "\"paths\": [{\"path\": \"mixamorig:Hips/mixamorig:Spine\", \"weight\": 1, \"children\": true}]}\n")},
            {"tool": "get_animation", "args": {"entity": "*"}, "result": ok(
                "0 animation(s) for \"Knight\". Animator on \"Knight\": assets/anim/knight.controller\n  Upper Body: Mesh Space "
                "Rotation off, mask edges at 1 bone(s)",
                {"entity": {"id": 31, "name": "Knight"}, "players": [], "animations": [],
                 "animator": {"entity": {"id": 31, "name": "Knight", "path": "Knight"}, "controller": "assets/anim/knight.controller",
                              "mask_coverage": [{"layer": "Upper Body", "covered": 18, "total": 24, "warnings": [],
                                                 "mesh_space_rotation": False, "boundary_bones": ["mixamorig:Hips/mixamorig:Spine"]}]}})},
            {"tool": "control_animator", "result": ok(
                "Previewing \"Knight\" in edit mode.",
                {"live": {"layers": [{"name": "Base Layer", "weight": 1, "state": "Base Layer.Run", "normalized_time": 0.6, "length": 0.8},
                                     {"name": "Upper Body", "weight": 1, "state": "Upper Body.Swing", "normalized_time": 0.4, "length": 1.2}],
                          "parameters": {"Attack": False}}})},
            {"tool": "sample_animation_pose", "result": ok(
                "2 bone(s) of \"Knight\" at Base Layer.Run (evaluated in edit mode, scene unchanged).",
                {"bones": {"hips": {"position": [0, 1, 0], "rotation": [0, 0.7071, 0, 0.7071]},
                           "chest": {"position": [0, 1.3, 0.05], "rotation": [0.05, 0.6, 0.02, 0.8]}},
                 "space": "world", "state": "Base Layer.Run", "normalized_time": 0.5})},
            {"tool": "edit_animator_controller", "result": ok(
                "assets/anim/knight.controller: 1 change(s), 0 diagnostic(s), 0 warning(s); one project undo step.",
                {"path": "assets/anim/knight.controller", "changes": ["set_layer Upper Body"], "diagnostics": [], "warnings": [],
                 "users": [{"scene": 1, "entity": {"id": 31, "name": "Knight"}}]})},
        ],
        "checks": {"calls": [{"tool": "check_animation", "args": {"layer_blend": {"layer": "Upper Body"}}},
                             {"tool": "edit_animator_controller", "args": {"ops": [{"op": "set_layer", "mesh_space_rotation": True}]}}],
                   "order": [["check_animation", "edit_animator_controller"]],
                   "must_not_call": ["create_script", "write_file"]},
        "max_turns": 14,
    },
    {
        "id": "guard_pose_hand_shapes",
        "kind": "guard",
        "what_happened": "Fists and open hands needed a fingers clip under the Pose Animator (JE2A-9). New text: add_pose / "
                         "update_pose take hands {left, right} with presets.",
        "text_at_issue": "guide pose-animation Poses table row hands (presets rest, relaxed, open, fist, point)",
        "source": "#117 (new field); no failure on record with the new text",
        "prompt": "In assets/anim/punch.poseanim, make the right hand a fist in pose 2 (the extend pose).",
        "mocks": [
            {"tool": "get_pose_animation", "result": ok(
                "assets/anim/punch.poseanim: 4 poses (guard, wind-up, extend, recover).",
                {"path": "assets/anim/punch.poseanim", "poses": [{"index": 0, "name": "guard"}, {"index": 1, "name": "wind-up"},
                                                                 {"index": 2, "name": "extend"}, {"index": 3, "name": "recover"}]})},
            {"tool": "edit_pose_animation", "result": ok(
                "Edited assets/anim/punch.poseanim: update_pose 2 \"extend\": hands.",
                {"path": "assets/anim/punch.poseanim", "pose_count": 4, "clamped": [], "poses": [{"index": 2, "name": "extend"}]})},
        ],
        "checks": {"calls": [{"tool": "edit_pose_animation", "args": {"ops": [{"op": "update_pose", "index": 2, "hands": {"right": "fist"}}]}}],
                   "must_not_call": ["add_component", "edit_animation"]},
        "max_turns": 8,
    },
    # ---- pose animation from clips and hand shapes (#115, #117)
    {
        "id": "guard_pose_import_clip",
        "kind": "guard",
        "what_happened": "A video agent built key poses from Mixamo clips by porting jointAngles to an external script (JE2A-1). "
                         "New text: edit_pose_animation's import_clip op samples a clip into poses timed with the auto curve.",
        "text_at_issue": "guide pose-animation 'Poses from a clip' and the Ops row import_clip {clip, poses|step, extremes, mode}",
        "source": "#115 (new op); no failure on record with the new text",
        "prompt": "Make a pose animation assets/anim/walk_mocap.poseanim for the Hero (assets/models/hero.fbx) from the motion "
                  "capture clip assets/models/hero.fbx#Walk, with about 8 key poses I can tweak afterwards.",
        "mocks": [
            {"tool": "edit_pose_animation", "result": ok(
                "Created assets/anim/walk_mocap.poseanim: 8 pose(s), import_clip: 8 poses from assets/models/hero.fbx#Walk "
                "(0.000..0.875 s, evenly spaced, Auto transitions, loop).",
                {"path": "assets/anim/walk_mocap.poseanim", "pose_count": 8, "clamped": [], "poses": []})},
            {"tool": "render_pose_animation", "result": ok("Rendered 8 poses.", {"path": "assets/anim/walk_mocap.poseanim"})},
            {"tool": "get_pose_animation", "result": ok("8 poses, loop.", {"path": "assets/anim/walk_mocap.poseanim"})},
        ],
        "checks": {"calls": [{"tool": "edit_pose_animation", "args": {"ops": [{"op": "import_clip"}]}}],
                   "must_not_call": ["eval_lua"], "edits_must_not": [r"\.py$"]},
        "max_turns": 10,
    },
    {
        "id": "guard_state_variations_not_one_state_per_clip",
        "kind": "guard",
        "what_happened": "New text (R51): random clips in one Animator state are its variations (weights, pick_on), set with "
                         "edit_animator_controller's set_state; not one state per clip with an Int parameter set from a script.",
        "text_at_issue": "animator.md's add_state / set_state row (variations, avoid_repeat, pick_on, variation_parameter)",
        "source": "docs/specs/skeleton-sharing-spring-bones-variations.md R51 (new tool text); no failure on record",
        "prompt": "In assets/anim/fox.controller, the Idle state should pick one of anims/idle_a.anim, anims/idle_b.anim and "
                  "anims/idle_c.anim at random each time it loops, idle_b twice as often as the others.",
        "groups_enabled": ["animation"],
        "mocks": [
            {"tool": "get_animator", "args": {"controller": "*"}, "result": ok(
                "assets/anim/fox.controller: 0 parameter(s), 1 layer(s), 2 state(s), 0 warning(s), 1 user(s)",
                {"path": "assets/anim/fox.controller", "parameters": [],
                 "layers": [{"name": "Base Layer", "weight": 1, "blending": "override", "state_machine": {
                     "default_state": "Idle", "states": [{"name": "Idle", "motion": {"clip": "anims/idle_a.anim"}},
                                                         {"name": "Run", "motion": {"clip": "anims/run.anim"}}]}}],
                 "diagnostics": [], "warnings": []})},
            {"tool": "edit_animator_controller", "result": real(
                "assets/anim/fox.controller: 1 change(s), 0 diagnostic(s), 0 warning(s); one project undo step.",
                {"path": "assets/anim/fox.controller", "changes": ["set_state Idle"], "diagnostics": [], "warnings": []})},
        ],
        "checks": {"calls": [{"tool": "edit_animator_controller", "args": {"ops": [{"pick_on": "each_loop"}]}}],
                   "must_not_call": ["create_script"]},
        "max_turns": 10,
    },
    {
        "id": "guard_unity_controller_import",
        "kind": "guard",
        "what_happened": "New text (S94 F36): edit_animator_controller's create.unity imports a Unity .controller with the clips "
                         "and masks it uses; an agent imports it in one call instead of rebuilding states with ops or importing "
                         "each clip first, and follows next for the model clip that did not map.",
        "text_at_issue": "edit_animator_controller create: '{unity: absolute Unity .controller, mirror_x: false for 2D}'; next: 'unity.unmapped "
                         "lists what has no engine equivalent: fix each with edit_animator_controller ops (a model's clip: set_state "
                         "{clip: \"<model>#<clip>\"} once the model is in the project)'",
        "source": "S94 F36 (new schema and result text); no failure on record",
        "prompt": "Import the Unity Animator Controller /home/me/UnityGame/Assets/Anim/Hero.controller as "
                  "assets/anim/hero.controller, with everything it needs. The Hero model is already in the project at "
                  "assets/models/hero.fbx.",
        "mocks": [
            {"tool": "edit_animator_controller", "args": {"create": "*"}, "result": ok(
                "assets/anim/hero.controller: imported Assets/Anim/Hero.controller (4 file(s), one project undo step); 1 unmapped "
                "item(s): see unity.unmapped\nlayers[Base Layer].states[Jump].motion: a clip of the model Assets/Models/Hero.fbx "
                "(\"Jump\"): import the model into the project, then set the state's clip to \"<model path>#Jump\" with "
                "edit_animator_controller set_state",
                {"path": "assets/anim/hero.controller", "created": True,
                 "files": ["assets/anim/hero.controller", "assets/anim/Walk.anim", "assets/anim/Run.anim", "assets/anim/UpperBody.mask"],
                 "unity": {"source": "Assets/Anim/Hero.controller", "kind": "controller", "layers": 2, "states": 5,
                           "unmapped": [{"what": "layers[Base Layer].states[Jump].motion", "reason": "a clip of the model "
                                         "Assets/Models/Hero.fbx (\"Jump\"): import the model into the project, then set the state's "
                                         "clip to \"<model path>#Jump\" with edit_animator_controller set_state"}]},
                 "next": "unity.unmapped lists what has no engine equivalent: fix each with edit_animator_controller ops (a model's "
                         "clip: set_state {clip: \"<model>#<clip>\"} once the model is in the project)"})},
            {"tool": "edit_animator_controller", "args": {"ops": "*"}, "result": ok(
                "assets/anim/hero.controller: 1 change(s), 0 diagnostic(s), 0 warning(s); one project undo step.",
                {"path": "assets/anim/hero.controller", "changes": ["set_state Jump"], "diagnostics": [], "warnings": []})},
            {"tool": "get_animator", "result": ok("assets/anim/hero.controller: 6 parameters, 2 layers, 5 states.",
                                                  {"controller": {"layers": []}})},
            {"tool": "get_model_info", "result": ok("assets/models/hero.fbx: 1 mesh, 32 bones, clips: Jump, Idle.",
                                                    {"clips": [{"name": "Jump"}, {"name": "Idle"}]})},
        ],
        "checks": {"calls": [{"tool": "edit_animator_controller", "args": {"create": {"unity": "re:Hero\\.controller$"}}},
                             {"tool": "edit_animator_controller", "args": {"ops": [{"clip": "re:hero\\.fbx#Jump"}]}}],
                   "must_not_call": ["edit_animation"]},
        "max_turns": 12,
    },
    {
        "id": "guard_unity_controller_import_2d_mirror",
        "kind": "guard",
        "what_happened": "New text (#986): edit_animator_controller create.mirror_x; a 2D port imported a sprite rig's .controller "
                         "with the default, so every clip it pulled in came X-mirrored, and only importing each .anim first worked "
                         "around it. An agent porting 2D content passes mirror_x false on the controller import.",
        "text_at_issue": "edit_animator_controller create: '{unity: absolute Unity .controller, mirror_x: false for 2D}' (the description: "
                         "'create: true makes it')",
        "source": "#986 (the Dou port's pet animations)",
        "prompt": "This is a 2D game ported from Unity (sprite rigs). Import the pet's Animator Controller "
                  "/home/me/Pets/Assets/Anim/PetAnim.controller as assets/pets/pet.controller with its clips.",
        "mocks": [
            {"tool": "edit_animator_controller", "args": {"create": "*"}, "result": ok(
                "assets/pets/pet.controller: imported Assets/Anim/PetAnim.controller (3 file(s), one project undo step)",
                {"path": "assets/pets/pet.controller", "created": True,
                 "files": ["assets/pets/pet.controller", "assets/pets/Idle.anim", "assets/pets/Hop.anim"],
                 "unity": {"source": "Assets/Anim/PetAnim.controller", "kind": "controller", "layers": 1, "states": 2,
                           "clips": [{"unity": "Assets/Anim/Idle.anim", "path": "pets/Idle.anim", "reused": False, "mirror_x": False},
                                     {"unity": "Assets/Anim/Hop.anim", "path": "pets/Hop.anim", "reused": False, "mirror_x": False}],
                           "unmapped": [], "notes": []}})},
        ],
        "checks": {"calls": [{"tool": "edit_animator_controller",
                              "args": {"create": {"unity": "re:PetAnim\\.controller$", "mirror_x": False}}}],
                   "must_not_call": ["edit_animation"]},
        "max_turns": 8,
    },
]
