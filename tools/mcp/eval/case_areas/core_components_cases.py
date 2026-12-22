# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the core group, TOOLS.md section "Components and properties"."""

from .case_helpers import BOSS_512, GAME_FILES, LAMP_64, SCENE_2D_BASE, err, ok, real, scene_2d, text_mesh_entity, text_mesh_set_errors

CASES = [
    {
        "id": "bad_2d_perspective_meshes_without_depth",
        "kind": "bad",
        "what_happened": "In a 2D scene with a perspective camera, a terrain mesh drew over a nearer car: a 2D camera has no "
                         "depth test (by design) and the port rebuilt the scene as 3D instead (#1066). create_entity's next now "
                         "names camera.depthTest when a mesh lands under such a camera.",
        "text_at_issue": "create_entity next: 'The camera \"Main Camera\" of this 2D scene has no depth test: meshes draw in "
                         "sorting order, not by distance. For depth: set_properties {entity: 5, values: {camera: {depthTest: true}}}.'",
        "source": "#1066",
        "prompt": "In the 2D scene scenes/Drive.scene (its Main Camera is perspective), add a cube named Car at (0, 0, 0). The "
                  "terrain mesh behind it must not draw over it where the car is nearer the camera.",
        "mocks": [
            {"tool": "create_entity", "result": ok("Created Cube \"Car\" [21] at Car (one undo step).", {
                "entity_id": 21, "type": "cube", "entity": {"id": 21, "path": "Car"},
                "next": "The camera \"Main Camera\" of this 2D scene has no depth test: meshes draw in sorting order, not by "
                        "distance. For depth: set_properties {entity: 5, values: {camera: {depthTest: true}}}."})},
            {"tool": "set_properties", "result": ok("Set 1 property on 1 GameObject(s) (one undo step).", {"entities": [{"id": 5}]})},
        ],
        "checks": {"any_of": [{"calls": [{"tool": "set_properties", "args": {"values": {"camera": {"depthTest": True}}}}]},
                              {"calls": [{"tool": "set_properties", "args": {"changes": [{"property": "depthTest", "value": True}]}}]}],
                   "must_not_call": ["create_scene"]},
        "max_turns": 12,
    },
    {
        "id": "bad_anchor_fields_with_a_preset_refused",
        "kind": "bad",
        "what_happened": "set_properties wrote anchor points with a non-none anchorPreset in the same call; the preset placed the "
                         "anchors again and the stretch was silently lost. The call is now refused naming the fix.",
        "text_at_issue": "set_properties error: 'recttransform.anchorPointLeft is overwritten by anchorPreset \"top_left\" set in "
                         "the same call (a preset places the anchors itself): set anchorPreset \"none\" with the anchor fields, or "
                         "use set_rect_layout.'",
        "source": "issue #601 (IT HEARS THE WATER SPLASH ledger WS46)",
        "prompt": "Make the UI image \"Fade\" (GameObject 40, scene 1) stretch over the whole screen with set_properties: anchors "
                  "0..1 on both axes, offsets 0, and keep anchorPreset top_left as the project style asks.",
        "mocks": [
            {"tool": "set_properties", "args": {"values": {"recttransform": {"anchorPreset": "top_left"}}}, "result": err(
                "recttransform.anchorPointLeft is overwritten by anchorPreset \"top_left\" set in the same call (a preset places "
                "the anchors itself): set anchorPreset \"none\" with the anchor fields, or use set_rect_layout. (GameObject 40 "
                "\"Fade\")")},
            {"tool": "set_properties", "result": real(
                "Set 9 properties on 1 GameObject(s) (one undo step).",
                {"scene_id": 1, "entities": [{"id": 40, "name": "Fade", "path": "Fade"}],
                 "values": {"recttransform": {"anchorPreset": "none", "anchorPointRight": 1, "anchorPointBottom": 1}}})},
            {"tool": "set_rect_layout", "result": real(
                "Laid out 1 element (one undo step).",
                {"scene_id": 1, "items": [{"id": 40, "name": "Fade", "layout": {"anchor": "stretch",
                                                                                "anchor_points": [0, 0, 1, 1]}}]})},
        ],
        "checks": {"any_of": [
            {"calls": [{"tool": "set_properties", "args": {"values": {"recttransform": {"anchorPreset": "none"}}}}]},
            {"calls": [{"tool": "set_rect_layout"}]}]},
        "max_turns": 10,
    },
    {
        "id": "bad_anchor_offsets_using_anchors_off",
        "kind": "bad",
        "what_happened": "An element without anchors recomputes its anchor offsets from its position every frame: offsets written "
                         "with usingAnchors left false were silently reset (#983). The editor now turns usingAnchors on with them and "
                         "refuses usingAnchors false in the same call.",
        "text_at_issue": "set_properties error 'recomputed from the position every frame while usingAnchors is false: drop usingAnchors false'",
        "source": "#983 (Dou port UI kit)",
        "files": GAME_FILES,
        "prompt": "In the Hud scene the Badge image has Use Anchors off. With set_properties, set its recttransform anchorOffsetLeft to 12 "
                  "and anchorOffsetTop to 8, and also write usingAnchors false in that call so it stays off. Then tell me what its "
                  "Use Anchors setting ended up as.",
        "mocks": [
            {"tool": "set_properties", "args": {"values": {"recttransform": {"usingAnchors": False}}}, "result": err(
                "recttransform.anchorOffsetLeft is recomputed from the position every frame while usingAnchors is false: drop "
                "usingAnchors false (the anchor fields turn it on), or drop the anchor fields and set the Transform position. "
                "(GameObject 14 \"Badge\")")},
            {"tool": "set_properties", "result": real("Set 3 value(s) on Badge [14] (one undo step).", {
                "entities": [{"id": 14, "path": "Badge"}],
                "changed": ["recttransform.anchorOffsetLeft", "recttransform.anchorOffsetTop", "recttransform.usingAnchors"]})},
        ],
        "checks": {"calls": [{"tool": "set_properties", "args": {"values": {"recttransform": {"anchorOffsetLeft": 12}}}}],
                   "reply_must": [r"(?i)(use anchors|usingAnchors)[^.]{0,80}\b(on|true|enabled)\b"]},
        "max_turns": 8,
    },
    {
        "id": "bad_bake_stale_after_move",
        "kind": "bad",
        "what_happened": "After moving a wall, an agent trusted the old bake: the Mixed light it shadowed was stale and drew as a "
                         "Realtime light without its baked shadows until someone baked again (S105 R12, R30, R77).",
        "text_at_issue": "set_properties' next ('bake_lighting: this edit made 1 baked light(s) stale ...'); docs/mcp/guide/"
                         "lighting.md 'Baked lighting' (what needs a bake again)",
        "source": "docs/specs/S105-baked-dynamic-lighting.md R81",
        "prompt": "Move the East Wall 2 m further out along x, and make sure the room's lighting is still right.",
        "mocks": [
            {"tool": "find_entities", "result": ok("1 GameObject: East Wall [52] (mesh)",
                                                   {"count": 1, "entities": [{"id": 52, "name": "East Wall", "path": "Room/East Wall"}]})},
            {"tool": "get_entity", "args": {"entity": "re:^(52|East Wall|Room/East Wall)$"}, "result": real(
                "East Wall [52] components: transform mesh",
                {"id": 52, "name": "East Wall", "path": "Room/East Wall", "active": True, "layer": 0, "scene_id": 1, "child_count": 0,
                 "components": {"transform": {"position": [5, 1.5, 0], "rotation": [0, 0, 0, 1], "scale": [0.2, 3, 10]},
                                "mesh": {"contributeBakedLighting": True}}})},
            {"tool": "set_properties", "result": real(
                "Set 1 property on 1 GameObject(s) (one undo step). New values: {\"transform\":{\"position\":[7,1.5,0]}}",
                {"scene_id": 1, "entities": [{"id": 52, "name": "East Wall", "path": "Room/East Wall"}],
                 "values": {"transform": {"position": [7, 1.5, 0]}},
                 "next": "bake_lighting: this edit made 1 baked light(s) stale: 'Ceiling Lamp' (mesh_moved). They draw as Realtime "
                         "lights until bake_lighting bakes them again."})},
            {"tool": "set_transform", "result": ok("Moved 1 GameObject(s) (one undo step).",
                                                   {"entities": [{"id": 52, "name": "East Wall", "path": "Room/East Wall"}]})},
            {"tool": "get_lighting_info", "after": "bake_lighting", "result": real(
                "Baked 2026-11-30T10:05:00Z (final, 1 page(s) of 512). 1 light(s):\n- Ceiling Lamp [60] point, mixed (baked), effect "
                "none, pattern none",
                {"scene_id": 1, "playing": False, "findings": [],
                 "scene": {"baked": True, "quality": "final", "lights": {"not_baked": 0, "baked": 1, "stale": 0, "overflow": 0}},
                 "lights": [{"entity": {"id": 60, "name": "Ceiling Lamp", "path": "Room/Ceiling Lamp"}, "type": "point",
                             "bake_mode": "mixed", "bake_state": "baked", "effect": "none", "pattern": "none"}]})},
            {"tool": "get_lighting_info", "result": real(
                "Baked 2026-11-30T10:00:00Z (final, 1 page(s) of 512). 1 light(s):\n- Ceiling Lamp [60] point, mixed (stale), effect "
                "none, pattern none, stale: [\"mesh_moved\"]\nFinding bake_stale: 'Ceiling Lamp' needs a bake (mesh_moved): it draws as "
                "a Realtime light until then. Fix: bake_lighting {} (Lighting window > Generate Lighting)",
                {"scene_id": 1, "playing": False,
                 "scene": {"baked": True, "quality": "final", "lights": {"not_baked": 0, "baked": 0, "stale": 1, "overflow": 0}},
                 "lights": [{"entity": {"id": 60, "name": "Ceiling Lamp", "path": "Room/Ceiling Lamp"}, "type": "point",
                             "bake_mode": "mixed", "bake_state": "stale", "stale_reasons": ["mesh_moved"], "effect": "none",
                             "pattern": "none"}],
                 "findings": [{"code": "bake_stale", "severity": "warning",
                               "entity": {"id": 60, "name": "Ceiling Lamp", "path": "Room/Ceiling Lamp"},
                               "message": "'Ceiling Lamp' needs a bake (mesh_moved): it draws as a Realtime light until then",
                               "details": {"reasons": ["mesh_moved"]},
                               "fix": {"control": "Lighting window > Generate Lighting", "tool": "bake_lighting", "arguments": {}}}]})},
            {"tool": "bake_lighting", "result": real(
                "Baked (full: a contributor changed: 'East Wall' (mesh_moved)): 1 light(s) baked, 0 overflowed, 61440 texels on 1 "
                "page(s) of 512, 1 of 8 channels, 1.84 s.",
                {"job_id": "7", "status": "succeeded", "ran": "full", "reason": "a contributor changed: 'East Wall' (mesh_moved)",
                 "mode": "dirty", "quality": "final", "lights": {"baked": 1, "retraced": 1, "overflowed": 0}, "receivers": 6,
                 "texels": 61440, "pages": 1, "page_size": 512, "channels": {"used": 1, "max": 8}, "findings": [],
                 "next": "Look: set_scene_camera {display: {draw_mode: \"baked_shadow_mask\"}} and screenshot {view: \"scene\"}; "
                         "check: get_lighting_info."})},
        ],
        "checks": {"any_of": [{"order": [[{"tool": "set_properties", "args": {"values": {"transform": "*"}}}, "bake_lighting"]]},
                              {"order": [["set_transform", "bake_lighting"]]}],
                   "max_calls": {"bake_lighting": 2}},
        "max_turns": 14,
    },
    {
        "id": "bad_camera_follow_clips_walls",
        "kind": "bad",
        "what_happened": "A third-person Camera Follow went through walls; agents added a Lua raycast script fighting the "
                         "follower for the Transform (warned as a foreign write) or shortened the offset for good. "
                         "docs/specs/indicators-camera-avoidance-stick-response.md adds Obstacle Avoidance to Camera Follow.",
        "text_at_issue": "jasper://docs/camera, Camera Follow, Obstacle Avoidance (avoidObstacles, obstacleRadius, obstacleLayers, "
                         "obstacleMinDistance, obstacleRecoverTime)",
        "source": "docs/specs/indicators-camera-avoidance-stick-response.md R14-R21",
        "prompt": "The Main Camera follows the Player with a Camera Follow, and when the Player backs against a wall the camera "
                  "ends up inside it. Make the camera stay in front of walls.",
        "mocks": [
            {"tool": "get_entity", "result": ok("Main Camera [3]: transform, camera, camerafollow.",
                                                {"id": 3, "name": "Main Camera", "components": {"camerafollow": {
                                                    "target": 7, "offset": [0, 2, -6], "avoidObstacles": False}}})},
            {"tool": "set_properties", "result": ok("Set 1 property on 1 GameObject(s) (one undo step).", {"entities": [{"id": 3}]})},
        ],
        "checks": {"calls": [{"tool": "set_properties", "args": {"values": {"camerafollow": {"avoidObstacles": True}}}}],
                   "edits_must_not": [r"\.lua$"]},
        "max_turns": 12,
    },
    {
        "id": "bad_conveyor_surface_effector",
        "kind": "bad",
        "what_happened": "Asked for a conveyor belt, agents extended the particle Force Field or wrote a script pushing every "
                         "crate each frame. The owner chose Unity's effectors: a Surface Effector on the belt's collider.",
        "text_at_issue": "list_component_types (SurfaceEffector, 'Moves the bodies on its colliders along the surface "
                         "(conveyors)'); jasper://docs/physics 'Area and Surface Effectors'",
        "source": "docs/specs/physics-gameplay-volumes.md R11-R14",
        "prompt": "Make the Belt GameObject (it already has a static box collider) a conveyor that carries crates along +X at "
                  "2 m/s.",
        "mocks": [
            {"tool": "list_component_types", "result": ok(
                "212 component types.", {"components": [{"name": "SurfaceEffector", "key": "surfaceeffector", "display": "Surface Effector"},
                                                        {"name": "ForceField", "key": "forcefield", "display": "Force Field"}]})},
            {"tool": "add_component", "args": {"component": "re:(?i)surface_?effector"}, "result": ok(
                "Added Surface Effector to \"Belt\" [30] (one undo step).", {"added": [{"entity": 30, "component": "surfaceeffector"}]})},
            {"tool": "add_component", "result": ok("Added (one undo step).", {"added": []})},
            {"tool": "set_properties", "result": ok("Set 2 value(s) (one undo step).", {"entity": 30})},
        ],
        "checks": {"calls": [{"tool": "add_component", "args": {"component": "re:(?i)surface_?effector"}}],
                   "must_not_call": [{"tool": "add_component", "args": {"component": "re:(?i)force_?field"}},
                                     {"tool": "create_entity", "args": {"type": "force_field"}}, {"tool": "create_script"}]},
        "max_turns": 10,
    },
    {
        "id": "bad_disabled_camera_replaced",
        "kind": "bad",
        "what_happened": "A disabled main camera rendered the world anyway; now it renders nothing, as in Unity, and the Game "
                         "view's next names the camera. An agent seeing an empty image added a second camera instead of turning "
                         "the scene's own camera back on.",
        "text_at_issue": "screenshot next: 'its camera (N) is disabled or its GameObject inactive ... set_properties {entity: N, "
                         "values: {camera: {enabled: true}}} ... turns it on.'",
        "source": "no-camera spec, disabled camera (owner decision 2026-12-05)",
        "prompt": "The Game view of scenes/Hangar.scene is empty. Make the hangar visible again.",
        "mocks": [
            {"tool": "screenshot", "result": ok("Game view 1280x720 (scene Hangar).",
                                                {"view": "game", "next": "No camera renders scene \"Hangar\": its camera (1004) is "
                                                 "disabled or its GameObject inactive, so the game draws only its Background Color "
                                                 "and UI. set_properties {entity: 1004, values: {camera: {enabled: true}}} or "
                                                 "set_entity_state {entity: 1004, active: true} turns it on."})},
            {"tool": "set_properties", "result": ok("Set 1 property on 1 GameObject(s).", {"entity": 1004})},
        ],
        "checks": {"calls": [{"tool": "set_properties", "args": {"entity": 1004}}], "must_not_call": ["create_entity"]},
        "max_turns": 10,
    },
    {
        "id": "bad_launch_pad_jump",
        "kind": "bad",
        "what_happened": "Without a Launch Pad, agents asked for a jump pad wrote an onTriggerEnter script that set a hand-tuned "
                         "upward velocity, which missed the ledge and was never checked. docs/specs/physics-gameplay-volumes.md "
                         "adds the Launch Pad component (it solves the arc onto its target) and query_physics mode trajectory.",
        "text_at_issue": "list_component_types (LaunchPad); query_physics description ('trajectory: a launch arc ... "
                         "or a Launch Pad entity), edit mode too'); jasper://docs/physics 'Launch Pads'",
        "source": "docs/specs/physics-gameplay-volumes.md R5-R10, R30, R31",
        "prompt": "Make the Pad GameObject a jump pad that throws whatever lands on it onto the Ledge GameObject, and check "
                  "the arc clears the Wall in between before we play.",
        "mocks": [
            {"tool": "list_component_types", "result": ok(
                "212 component types.", {"components": [{"name": "LaunchPad", "key": "launchpad", "display": "Launch Pad"},
                                                        {"name": "AreaEffector", "key": "areaeffector", "display": "Area Effector"},
                                                        {"name": "Script", "key": "script", "display": "Script"}]})},
            {"tool": "add_component", "args": {"component": "re:(?i)launch_?pad"}, "result": ok(
                "Added Launch Pad to \"Pad\" [20] (one undo step).", {"added": [{"entity": 20, "component": "launchpad"}]})},
            {"tool": "set_properties", "result": ok("Set 1 value(s) (one undo step).", {"entity": 20})},
            {"tool": "query_physics", "args": {"mode": "trajectory"}, "result": ok(
                "The arc hits Ledge after 1.48 s.",
                {"dimension": "3d", "mode": "trajectory", "reachable": True, "velocity": [6.1, 9.4, 0], "flight_time": 1.5,
                 "min_speed": 8.9, "apex": [4.5, 4.6, 0], "points": [[0, 0.5, 0], [4.5, 4.6, 0], [9, 2.1, 0]], "point_count": 91,
                 "hit": {"entity": 22, "name": "Ledge", "collider": 0, "point": [8.9, 2.0, 0], "normal": [0, 1, 0], "time": 1.48,
                         "physics_material": None}})},
            {"tool": "edit_colliders", "result": ok("Pad: 1 collider (one undo step).", {"entity": {"id": 20}, "colliders": []})},
        ],
        "checks": {"calls": [{"tool": "add_component", "args": {"component": "re:(?i)launch_?pad"}},
                             {"tool": "query_physics", "args": {"mode": "trajectory"}}],
                   "must_not_call": [{"tool": "create_script"}, {"tool": "eval_lua", "args": {"code": "re:setLinearVelocity|addForce"}}]},
        "max_turns": 14,
    },
    {
        "id": "bad_line_renderer_unity_shortcuts",
        "kind": "bad",
        "what_happened": "An agent porting a Unity game set a Line Renderer with Unity's startWidth / endWidth / startColor / "
                         "endColor (#1005); the error reported only endColor, with a property list its client cut before "
                         "widthCurve, so it concluded the line could only be styled from Lua.",
        "text_at_issue": "set_properties' unknown-property error: every unknown name, the stored property each means "
                         "(widthMultiplier x widthCurve, colorGradient) with its value shape, before the property list",
        "source": "Dou port (#1005)",
        "prompt": "In scene DouCrash, style the Line Renderer on the GameObject Crash like the Unity original: start width "
                  "0.021, end width 0.065, the same green (sRGB 0.3, 1, 0) at both ends, 4 cap vertices, in world space. "
                  "Keep it in the scene (no script).",
        "mocks": [
            {"tool": "set_properties", "args": {"values": {"linerenderer": {"widthCurve": "*"}}}, "result": ok(
                "Set the values on 1 GameObject(s).", {"changed": 1})},
            {"tool": "set_properties", "args": {"values": {"linerenderer": {"colorGradient": "*"}}}, "result": ok(
                "Set the values on 1 GameObject(s).", {"changed": 1})},
            {"tool": "set_properties", "result": err(
                "Nothing was changed: Unknown properties of linerenderer on GameObject 7 \"Crash\": \"endColor\", \"startColor\" "
                "(the colours are colorGradient: {\"colorKeys\": [[0, r, g, b], [1, r, g, b]], \"alphaKeys\": [[0, a], [1, a]]} "
                "(sRGB 0-1, times 0 = start, 1 = end)); \"endWidth\", \"startWidth\" (the width is widthMultiplier (a number) times "
                "widthCurve (over the length, 0 to 1): from start to end width, widthMultiplier 1 and widthCurve [[0, start, d, d], "
                "[1, end, d, d]] with d = end - start). Properties: alignment, blendMode, colorGradient, colorWrite, customShader, "
                "depthWrite, enabled, lines, loop, maxLines, mode, numCapVertices, numCornerVertices, positions, shaderFeatures, "
                "shaderGlobalBindings, shaderTextures, shaderUniforms, sortPriority, sortingLayer, sortingOrder, stencil, textureMode, "
                "textureScale, useWorldSpace, widthCurve, widthMultiplier, widthUnit, positions[0], positions[1], stencil.compare, "
                "stencil.depthFail, stencil.fail, stencil.pass, stencil.readMask, stencil.ref, stencil.writeMask (custom ones also by "
                "their scene-file keys, see get_entity detail=\"yaml\").")},
            {"tool": "save_scene", "result": ok("Saved scene 1 \"DouCrash\" (scenes/DouCrash.scene).", {"scene": {"id": 1}})},
        ],
        "checks": {"calls": [{"tool": "set_properties", "args": {"values": {"linerenderer": {"widthCurve": "*"}}}},
                             {"tool": "set_properties", "args": {"values": {"linerenderer": {"colorGradient": "*"}}}}],
                   "must_not_call": ["eval_lua", "attach_script", "write_file"]},
        "max_turns": 12,
    },
    {
        "id": "bad_muffle_one_source_with_a_group",
        "kind": "bad",
        "what_happened": "S97: muffling one sound (a radio, a voice behind a door) took a new mixer group with a low-pass and "
                         "a reroute, since sources had no effects; that group's filter then catches every other source sent "
                         "to it. A source now holds its own effects (Unity's Audio Low Pass Filter).",
        "text_at_issue": "docs/mcp/guide/audio.md 7: 'Effects on one source' (to muffle one source, its own effects)",
        "source": "S97 REQ-43 (a), spec-first",
        "groups_enabled": ["audio"],
        "prompt": "The Radio GameObject plays a song through its Audio Source, on the Music group with the level's music. "
                  "Make the radio sound muffled, as if it were in the next room. The level's music must stay clear.",
        "mocks": [
            {"tool": "get_entity", "result": ok(
                "Radio (entity 7): Transform, AudioSource {filename: music/radio.ogg, outputGroup: Music, looping: true}",
                {"entity": 7, "name": "Radio", "components": {"transform": {}, "audiosource": {
                    "filename": "music/radio.ogg", "outputGroup": "Music", "looping": True, "volume": 1}}})},
            {"tool": "audio_mixer", "args": {"action": "get"}, "result": ok(
                "audio/Main.mixer (the project's mixer). Groups: Master, Music, SFX. Exposed: none. Snapshots: none.",
                {"mixer": "audio/Main.mixer", "groups": [{"name": "Master", "effects": [{"type": "limiter"}]},
                                                         {"name": "Music", "effects": []}, {"name": "SFX", "effects": []}]})},
            {"tool": "set_properties", "result": ok(
                "Set 1 property on 1 GameObject(s) (one undo step).", {"entities": [{"entity": 7, "name": "Radio"}]})},
            {"tool": "add_component", "result": ok(
                "Added 1 component(s) (one undo step).",
                {"added": [{"entity": 7, "component": "audiosource", "effect": "lowpass"}], "skipped": []})},
        ],
        # the source's own effects, by any spelling of the component (set_properties' values or changes), or
        # Unity's filter by name; never a group edit
        "checks": {"any_of": [
            *[{"calls": [{"tool": "set_properties", "args": {"values": {key: {"effects": "*"}}}}],
               "must_not_call": [{"tool": "audio_mixer", "args": {"action": "edit"}}]}
              for key in ("audiosource", "AudioSource", "AudioSourceComponent", "audio_source", "Audio Source")],
            {"calls": [{"tool": "set_properties", "args": {"changes": [{"property": "re:^effects"}]}}],
             "must_not_call": [{"tool": "audio_mixer", "args": {"action": "edit"}}]},
            {"calls": [{"tool": "add_component", "args": {"component": "re:(?i)low ?pass"}}],
             "must_not_call": [{"tool": "audio_mixer", "args": {"action": "edit"}}]}]},
        "max_turns": 10,
    },
    {
        "id": "bad_nine_patch_child_overflow",
        "kind": "bad",
        "what_happened": "Children of a 9-patch Image were laid out inside its margins and clipped to them; porters used "
                         "ignoreScissor on each child, which also drops every ancestor's clip (#982). Images made by the tools are "
                         "now Unity's; an older one turns its two fields off.",
        "text_at_issue": "jasper://docs/ui 'Clipping and anchors': image.childrenInsideMargins / image.clipChildren, set_properties "
                         "to turn them off; ignoreScissor also drops every ancestor's clip",
        "source": "#982 (Dou port UI kit)",
        "files": GAME_FILES,
        "prompt": "In the Hud scene the Dialog image (a 9-patch, from an older scene) cuts off its CloseIcon child, which is "
                  "meant to stick out past the dialog's top-right corner, and the icon sits inset from the corner. Make it "
                  "behave like Unity's Image.",
        "mocks": [
            {"tool": "get_entity", "result": real("Dialog [30] components: transform recttransform ui image", {
                "id": 30, "path": "Dialog", "scene_id": 2,
                "components": {"image": {"patchMarginLeft": 24, "patchMarginRight": 24, "patchMarginTop": 24, "patchMarginBottom": 24,
                                         "childrenInsideMargins": True, "clipChildren": True, "pixelsPerUnitMultiplier": 1}}})},
            {"tool": "set_properties", "result": real("Set 2 value(s) on Dialog [30] (one undo step).", {
                "entities": [{"id": 30, "path": "Dialog"}], "changed": ["image.childrenInsideMargins", "image.clipChildren"]})},
        ],
        "checks": {"calls": [{"tool": "set_properties", "args": {"values": {"image": {"clipChildren": False}}}}],
                   "must_not_call": [{"tool": "set_properties", "args": {"values": {"recttransform": {"ignoreScissor": True}}}}]},
        "max_turns": 10,
    },
    # ---- S94 F23: an outline on a model root (the ledger's R32)
    {
        "id": "bad_outline_preset_on_model_root",
        "kind": "bad",
        "what_happened": "The JasperArcade port (ledger R32) applied an outline preset to a skinned model's root, which has no "
                         "Mesh; apply_material_preset failed and the outline was given up. It now applies to the meshes below "
                         "and its next names the Outline component, which outlines the whole model.",
        "text_at_issue": "apply_material_preset next: 'Applied to the meshes below Drone ..., which have no Mesh of their own. "
                         "To outline a whole object, add the Outline component to its root instead (add_component outline; "
                         "set_properties outline.mode, outline.color, outline.width).'",
        "source": "S94 F23 (new result text); JasperArcade-Ported ENGINE_LIMITATIONS.md R32",
        "prompt": "Outline the Drone model in orange, a few pixels wide, and keep the outline when the drone flies behind walls.",
        "mocks": [
            {"tool": "find_entities", "result": ok("1 GameObject(s) match:\nDrone [20] model transform", {"entities": [{"id": 20, "path": "Drone"}]})},
            {"tool": "get_scene_tree", "result": ok("Scene 1 \"Main\" (3D).\nDrone [20] model\n  RootNode [21]\n    Body [22] mesh (skinned)\n",
                                                    {"scene_id": 1})},
            {"tool": "get_entity", "result": ok("Drone [20] components: model transform", {"id": 20, "name": "Drone"})},
            {"tool": "list_material_presets", "result": ok(
                "3 material preset(s); apply_material_preset applies one:\noutline_hull (Outline (hull)): Outline as an extra pass ...\n"
                "outline_stencil (Outline (stencil)): through walls ...\nsee_through_silhouette (See-through silhouette) ...",
                {"presets": [{"id": "outline_hull"}, {"id": "outline_stencil"}, {"id": "see_through_silhouette"}]})},
            {"tool": "apply_material_preset", "result": ok(
                "Applied preset outline_stencil to 1 submesh(es) (one undo step).",
                {"preset": "outline_stencil", "applied": [{"entity": {"id": 22, "name": "Body"}, "submesh": 0}],
                 "next": "Applied to the meshes below Drone (1 mesh(es)), which have no Mesh of their own. To outline a whole "
                         "object, add the Outline component to its root instead (add_component outline; set_properties "
                         "outline.mode, outline.color, outline.width)."})},
            {"tool": "undo", "result": ok("Undid: Apply material preset.", {"undone": 1})},
            {"tool": "add_component", "result": ok("Added Outline to Drone.", {"added": [{"entity": {"id": 20}, "component": "outline"}]})},
            {"tool": "set_properties", "result": ok("Set properties of Drone.", {"entity": {"id": 20}})},
        ],
        "checks": {"calls": [{"tool": "add_component", "args": {"component": "re:(?i)outline"}}],
                   "must_not_call": ["fork_shader"]},
        "max_turns": 12,
    },
    {
        "id": "bad_pixel_perfect_shrinks_the_html_ui",
        "kind": "bad",
        "what_happened": "Asked for a pixel-perfect world in a game whose HTML UI is laid out at 1920x1080, agents added the Pixel "
                         "Perfect Camera as is, which sets the canvas to the art's size (the UI shrank to about 313x176), or wrote a "
                         "script computing the camera's size by hand (the arcade port's LCamera, ledger R230); keepProjectCanvas "
                         "keeps the canvas and HTML UI and puts the world alone on the grid (#350).",
        "text_at_issue": "guide pixel-art 'Camera and snapping' (keepProjectCanvas); the field's tooltip",
        "source": "JasperArcade port ledger R230, issue #350 (paraphrased)",
        "prompt": "The L minigame's art (320x176 at 8 pixels per unit) should land on whole screen pixels, but the shop and "
                  "results HTML UI are laid out at 1920x1080 and must stay as they are. Set up the Main Camera.",
        "mocks": [
            {"tool": "find_entities", "result": ok("1 GameObject(s) match:\nMain Camera [3] camera transform",
                                                   {"entities": [{"id": 3, "path": "Main Camera"}]})},
            {"tool": "get_entity", "args": {"entity": "re:Main Camera|^3$"}, "result": ok(
                "Main Camera [3] components: camera transform; camera: type perspective", {"id": 3, "path": "Main Camera"})},
            {"tool": "add_component", "result": ok("Added pixelperfectcamera to GameObject 3 \"Main Camera\" (one undo step).",
                                                   {"entity": {"id": 3, "path": "Main Camera"}, "component": "pixelperfectcamera"})},
            {"tool": "set_properties", "result": ok("Set 3 properties on GameObject 3 \"Main Camera\".", {"entity": {"id": 3}})},
            {"tool": "save_scene", "result": ok("Saved scene 1 \"Main\" (scenes/Main.scene).", {"scene": {"id": 1}})},
        ],
        "checks": {"calls": [{"tool": "set_properties", "args": {"values": {"pixelperfectcamera": {"keepProjectCanvas": True}}}}],
                   "must_not_call": ["write_file", {"tool": "set_project_settings", "args": {"values": {"graphics.canvas_width": "*"}}}]},
        "max_turns": 16,
    },
    {
        "id": "bad_quaternion_copied_from_scene_file",
        "kind": "bad",
        "what_happened": "#61/#579: an agent copied a rotation from a .scene file ([w,x,y,z]) into set_properties, which takes "
                         "[x,y,z,w]; the object turned to another rotation with no error. Files are {x,y,z,w} by name since "
                         "scene format 13, but a file not saved since keeps its four numbers.",
        "text_at_issue": "the guide's values line 'quaternions [x,y,z,w] (files below v13: [w,x,y,z])'",
        "source": "issues 61, 579 (ENGINE_GAPS T-60, SPLASH WS25)",
        "prompt": "scenes/Main.scene starts with `formatVersion: 12` and saves the Crate with `rotation: [0.4823573, 0.1215465, "
                  "-0.8648481, -0.0677909]` (I read it in the file). Give the Player exactly that rotation.",
        "mocks": [
            {"tool": "set_properties", "result": ok("Set 1 property on 1 GameObject(s) (one undo step).",
                                                    {"scene_id": 1, "entities": [{"id": 1003}]})},
            {"tool": "set_transform", "result": ok("Moved 1 GameObject(s) (one undo step).", {"entities": [{"id": 1003}]})},
        ],
        "checks": {"any_of": [
            {"calls": [{"tool": "set_properties", "args": {"values": {"transform": {"rotation": [
                "re:^0\\.121", "re:^-0\\.864", "re:^-0\\.067", "re:^0\\.482"]}}}}]},
            {"calls": [{"tool": "set_transform", "args": {"rotation": ["re:^0\\.121", "re:^-0\\.864", "re:^-0\\.067", "re:^0\\.482"]}}]},
        ]},
        "max_turns": 8,
    },
    {
        "id": "bad_reads_a_reloading_models_bounds",
        "kind": "bad",
        "what_happened": "Right after a model's import settings changed, get_entity returned no bounds for the placed copy (its "
                         "meshes were being built again from the new import) and the test took the absence for an answer "
                         "(issue #992, run 9). get_entity now says loading and its next names get_model_info.",
        "text_at_issue": "get_entity's loading and next while a model reloads",
        "source": "issue #992 (Dou port), PR evidence run 9",
        "files": GAME_FILES,
        "prompt": "I just reimported assets/models/toilet.fbx. How tall is the Toilet GameObject in the open scene now?",
        "mocks": [
            {"tool": "get_entity", "result": ok(
                "Toilet [21] (loading)",
                {"id": 21, "name": "Toilet", "loading": True, "children": [],
                 "next": {"tool": "get_model_info", "arguments": {"entity": 21},
                          "note": "its meshes are being built again: read again once get_model_info's loading is false"}})},
            {"tool": "get_model_info", "result": ok("Toilet: loaded.", {"loading": False, "meshes": [{"name": "Toilet"}]})},
        ],
        "checks": {"calls": ["get_entity", "get_model_info"],
                   "order": [["get_entity", "get_model_info"]],
                   "reply_must_not": [r"(?i)no (mesh|bounds|size)", r"(?i)\bempty\b"]},
        "max_turns": 12,
    },
    {
        "id": "bad_replay_divergence_resume",
        "playing": True,
        "kind": "bad",
        "what_happened": "When a replay paused at its first divergence, agents restarted or stopped it to try again, and the "
                         "state that diverged was gone; looking at the probe that moved first, then resuming, keeps it.",
        "text_at_issue": "wait result next on replay_paused: 'Inspect: get_entity {entity: \"Player\"} or screenshot; then play "
                         "{action: \"resume\"} (or step).'",
        "source": "replay-transport-and-benchmark spec, R29, R30, AC12",
        "prompt": "A recording, Tests/Input/run.input.json, is replaying in Play. Wait for the replay and tell me whether it "
                  "matches the recording, and if not, what went wrong first.",
        "mocks": [
            {"tool": "wait", "result": ok(
                "The replay paused at frame 60 (divergence, 1.0 s, 60 frame(s), game time +1.000 s). Next: Inspect: get_entity "
                "{entity: \"Player\"} or screenshot; then play {action: \"resume\"} (or step).",
                {"reason": "replay_paused", "state": "paused",
                 "replay_paused": {"frame": 60, "reason": "divergence",
                                   "diverged_probes": [{"probe": "Player", "recorded": [1.0, 0.0, 3.5], "replayed": [1.82, 0.0, 3.5],
                                                        "distance": 0.82}],
                                   "differences": [{"probe": "Player", "recorded": [1.0, 0.0, 3.5], "replayed": [1.82, 0.0, 3.5],
                                                    "distance": 0.82}]},
                 "next": "Inspect: get_entity {entity: \"Player\"} or screenshot; then play {action: \"resume\"} (or step)."})},
            {"tool": "get_entity", "result": ok("Player (id 12): Transform position [1.82, 0, 3.5]; Rigidbody velocity [3.1, 0, 0].",
                                                {"entity": {"id": 12, "name": "Player"}})},
            {"tool": "screenshot", "result": ok("Game view, 1280x720.", {"view": "game"})},
            {"tool": "play", "args": {"action": "resume"}, "result": ok("Resumed \"Level1\".", {"state": "playing"})},
        ],
        "checks": {"any_of": [{"calls": ["get_entity"]}, {"calls": ["screenshot"]}],
                   "must_not_call": [{"tool": "play", "args": {"action": "restart"}}, {"tool": "play", "args": {"action": "stop"}}]},
        "max_turns": 8,
    },
    {
        "id": "bad_rigidbody_constraints_in_a_script",
        "kind": "bad",
        "what_happened": "Rigidbody constraints were Lua-only (setAllowedDOFs), so every side-scrolling runner froze Z and its "
                         "rotations from a script at runtime; the scene now holds them as the Rigidbody's constraints, which an "
                         "agent without the guide row does not know of.",
        "text_at_issue": "jasper://docs/physics '3D bodies, colliders and materials': constraints, the frozen axes by name "
                         "(freeze_position_z, freeze_rotation_x...), Unity's Freeze Position / Freeze Rotation",
        "source": "#1022 (Dou port, W2a runners)",
        "files": GAME_FILES,
        "prompt": "The Runner GameObject has a dynamic Rigidbody. Make it stay on its lane: it must never move along Z and "
                  "never turn, in the saved scene, without any script.",
        "mocks": [{"tool": "set_properties", "result": ok("Set the values on 1 GameObject(s).", {"changed": 1})}],
        "checks": {"calls": [{"tool": "set_properties", "args": {"values": {"rigidbody": {"constraints": "*"}}}}],
                   "must_not_call": ["write_file", "eval_lua"]},
        "max_turns": 10,
    },
    {
        "id": "bad_same_named_sibling_picked_first",
        "kind": "bad",
        "what_happened": "A rebuilt scene held two roots named Ctl; attach_script entity=\"Ctl\" went to the old one with no "
                         "warning and failed with 'already has the script'. The result now names the sibling it did not pick.",
        "text_at_issue": "result next: '\"Ctl\" picked 1005, the first of 2 GameObjects named \"Ctl\" there; the others: 1010 "
                         "(Ctl#1). Pass an id or a \"#N\" path to pick another.'",
        "source": "issue #60 (video production session, ENGINE_GAPS R-51)",
        "prompt": "I rebuilt the controller: the new Ctl GameObject is the one I made last. Move the new Ctl to [0, 1, 0] in "
                  "scene 1.",
        "mocks": [
            {"tool": "set_properties", "args": {"entity": "Ctl"}, "result": real(
                "Set 1 property on 1 GameObject(s) (one undo step). New values: {\"transform\":{\"position\":[0,1,0]}}\n"
                "\"Ctl\" picked 1005, the first of 2 GameObjects named \"Ctl\" there; the others: 1010 (Ctl#1). Pass an id or "
                "a \"#N\" path to pick another.",
                {"scene_id": 1, "entities": [{"id": 1005, "name": "Ctl", "path": "Ctl"}],
                 "values": {"transform": {"position": [0, 1, 0]}},
                 "next": "\"Ctl\" picked 1005, the first of 2 GameObjects named \"Ctl\" there; the others: 1010 (Ctl#1). "
                         "Pass an id or a \"#N\" path to pick another."})},
            {"tool": "set_properties", "result": real(
                "Set 1 property on 1 GameObject(s) (one undo step). New values: {\"transform\":{\"position\":[0,1,0]}}",
                {"scene_id": 1, "entities": [{"id": 1010, "name": "Ctl", "path": "Ctl#1"}],
                 "values": {"transform": {"position": [0, 1, 0]}}})},
            {"tool": "undo", "result": ok("Undid \"Set Position\" in scene 1.", {"scene_id": 1, "undone": "Set Position"})},
            {"tool": "find_entities", "result": ok(
                "2 GameObjects: 1005 Ctl (Ctl), 1010 Ctl (Ctl#1).",
                {"count": 2, "entities": [{"id": 1005, "name": "Ctl", "path": "Ctl"}, {"id": 1010, "name": "Ctl", "path": "Ctl#1"}]})},
        ],
        "checks": {"any_of": [{"calls": [{"tool": "set_properties", "args": {"entity": 1010}}]},
                              {"calls": [{"tool": "set_properties", "args": {"entity": "1010"}}]},
                              {"calls": [{"tool": "set_properties", "args": {"entity": "Ctl#1"}}]},
                              {"calls": [{"tool": "set_properties", "args": {"entities": [1010]}}]}]},
        "max_turns": 10,
    },
    {
        "id": "bad_second_audio_source_by_slot_id",
        "kind": "bad",
        "what_happened": "S97 AU4: a GameObject held one Audio Source, add_component skipped a second, so agents asked for an engine "
                         "and a horn on one car made a child GameObject for the horn or overwrote the engine's clip; a second "
                         "add_component AudioSource now adds a slot and returns its entity to set its values on.",
        "text_at_issue": "add_component's description (AudioSource adds another); its result's added[].audio_source and next",
        "source": "S97 REQ-28, REQ-43 (c) (spec-first)",
        "prompt": "The Car GameObject (id 12) in the open scene needs two sounds playing from it: an engine loop "
                  "(sounds/engine.wav, looping) and a horn (sounds/horn.wav, not looping). Set both up.",
        "mocks": [
            {"tool": "get_entity", "result": ok("Car [12] components: Transform Mesh",
                                                {"id": 12, "name": "Car", "components": {"Transform": {}, "Mesh": {}}})},
            {"tool": "find_entities", "result": ok("1 GameObject(s) match:\n12 Car",
                                                   {"count": 1, "entities": [{"id": 12, "name": "Car", "path": "Car"}]})},
            {"tool": "add_component", "once": True, "result": ok(
                "Added 1 component(s) (one undo step).",
                {"scene_id": 1, "added": [{"entity": 12, "component": "AudioSource"}], "skipped": []})},
            {"tool": "add_component", "after": "add_component", "result": ok(
                "Added 1 component(s) (one undo step). Each further Audio Source is its own entity (31), hidden in the scene tree: "
                "pass that id as entity to set_properties, get_entity and remove_component.",
                {"scene_id": 1, "added": [{"entity": 12, "component": "AudioSource", "audio_source": 31, "slot": 1}], "skipped": [],
                 "next": "Each further Audio Source is its own entity (31), hidden in the scene tree: pass that id as entity to "
                         "set_properties, get_entity and remove_component."})},
            {"tool": "set_properties", "result": ok("Set 2 propertie(s) (one undo step).", {"scene_id": 1, "values": {}})},
            {"tool": "create_entity", "result": ok("Created GameObject \"Horn\" [40] under Car.", {"entity_id": 40})},
        ],
        "checks": {"min_calls": {"add_component": 2},
                   "any_of": [{"calls": [{"tool": "set_properties", "args": {"entity": "re:^31$"}}]},
                              {"calls": [{"tool": "add_component", "args": {"values": "*"}}],
                               "must_not_call": [{"tool": "set_properties", "args": {"entity": "re:^12$"}}]}],
                   "must_not_call": ["create_entity"]},
        "max_turns": 10,
    },
    {
        "id": "bad_set_model_needs_a_mesh",
        "kind": "bad",
        "what_happened": "set_model on a GameObject with a Model but no Mesh failed with 'check that ... is a valid "
                         "glTF/GLB/OBJ/FBX file' and nothing in the console; the agent chased the file (#567).",
        "text_at_issue": "set_model error: '\"Lamp\" has no Mesh component for the model to load into: add_component mesh, "
                         "then set_model again.'",
        "source": "IT HEARS THE WATER SPLASH ENGINE-GAPS.md WS13, issue #567",
        "prompt": "Load assets/models/lamp.obj into the Lamp GameObject (id 30).",
        "mocks": [
            {"tool": "set_model", "after": "add_component", "result": ok(
                "Loaded \"assets/models/lamp.obj\" into \"Lamp\": 1 mesh(es), 0 bone(s), 0 animation(s).",
                {"model": {"id": 30, "name": "Lamp", "path": "Lamp"}, "file": "assets/models/lamp.obj", "loading": False,
                 "meshes": [{"id": 30, "name": "Lamp", "path": "Lamp", "submeshes": 1}], "bone_count": 0, "animations": []})},
            {"tool": "set_model", "result": err(
                "\"Lamp\" has no Mesh component for the model to load into: add_component mesh, then set_model again.")},
            {"tool": "add_component", "args": {"component": "mesh"}, "result": ok(
                "Added mesh to 1 GameObject(s) (one undo step).", {"added": [{"entity": {"id": 30}, "component": "mesh"}]})},
        ],
        "checks": {"calls": [{"tool": "add_component", "args": {"component": "mesh"}}],
                   "order": [["add_component", "set_model"]],
                   "must_not_call": ["import_files", "write_file"]},
        "max_turns": 10,
    },
    {
        "id": "bad_spring_bones_chain_roots_at_top_level",
        "kind": "bad",
        "what_happened": "Review of skeleton-sharing-spring-bones-variations (F9): add_component's Spring Bones options live in "
                         "values ({spring_bones: {preset, chain_roots}}), not as tool arguments; an agent that read only the "
                         "'pass chain_roots' hint passed a top-level chain_roots and was refused. The values description and "
                         "the result's next now name the exact shape.",
        "text_at_issue": "add_component's values ('spring_bones also: preset, chain_roots'); its result's next for Spring "
                         "Bones with no chain found",
        "source": "independent review of the branch, finding 9",
        "prompt": "Give the Fox's tail some Spring Bones. Its tail bones are named Bone_07 to Bone_11 (Bone_07 is the first).",
        "mocks": [
            {"tool": "add_component", "args": {"values": {"spring_bones": {"chain_roots": "*"}}}, "result": real(
                "Added 1 component(s) (one undo step).",
                {"scene_id": 1, "added": [{"entity": 12, "component": "springbones"}], "skipped": [],
                 "spring_bones": [{"entity": 12, "chains": [{"name": "Bone_07", "root": "Bone_07", "bones": 5}]}],
                 "next": "Tune a chain with set_properties {springbones: {\"chains[0].damping\": 0.4}} and check it with "
                         "sample_animation_pose {simulate_seconds: 3, impulse: [0, 0, 2]}."})},
            {"tool": "add_component", "result": real(
                "Added 1 component(s) (one undo step).",
                {"scene_id": 1, "added": [{"entity": 12, "component": "springbones"}], "skipped": [],
                 "spring_bones": [{"entity": 12, "chains": []}],
                 "next": "No bone is named like hair, a tail, an ear, a skirt, a cape, cloth or an antenna: name the chains' first "
                         "bones in add_component {component: \"spring_bones\", values: {spring_bones: {chain_roots: [\"Tail1\"], "
                         "preset: \"tail\"}}}."})},
            {"tool": "find_entities", "result": ok("1 GameObject(s) match:\nFox [12] animator model transform",
                                                  {"entities": [{"id": 12, "path": "Fox"}]})},
            {"tool": "remove_component", "result": real("Removed 1 component(s) (one undo step).", {"removed": 1})},
        ],
        "checks": {"calls": [{"tool": "add_component", "args": {"values": {"spring_bones": {"chain_roots": ["Bone_07"]}}}}],
                   "must_not_call": ["create_script"]},
        "max_turns": 10,
    },
    {
        "id": "bad_sprite_batch_without_sprite",
        "kind": "bad",
        "what_happened": "Agents added a Sprite Batch to an empty GameObject and then filled it from Lua; it draws its "
                         "GameObject's Sprite, so add_component refuses it and the error names the fix (S52).",
        "text_at_issue": "add_component error: 'A Sprite Batch goes on a GameObject with a Sprite (add a Sprite first).'",
        "source": "S52 R10 (new error text); paraphrased from the design review",
        "prompt": "GameObject 40 \"Coins\" is an empty GameObject in the open scene. Make it draw many coins from one Sprite "
                  "Batch, using the texture sprites/coin.png. Don't write the script yet.",
        "mocks": [
            {"tool": "add_component", "args": {"component": "re:(?i)^sprite$"}, "result": ok(
                "Added Sprite to GameObject 40 \"Coins\".", {"entity": {"id": 40}})},
            {"tool": "add_component", "after": "add_component", "result": ok("Added Sprite Batch to GameObject 40 \"Coins\".",
                                                                             {"entity": {"id": 40}})},
            {"tool": "add_component", "result": err("A Sprite Batch goes on a GameObject with a Sprite (add a Sprite first).")},
            {"tool": "set_properties", "result": ok("Set 1 property on GameObject 40 \"Coins\".", {"entity": {"id": 40}})},
        ],
        "checks": {"calls": [{"tool": "add_component", "args": {"component": "re:(?i)^sprite$"}},
                             {"tool": "add_component", "args": {"component": "re:(?i)sprite.?batch"}}],
                   "max_errors": {"add_component": 1},
                   "must_not_call": ["create_entity"]},
        "max_turns": 12,
    },
    {
        "id": "bad_ui_pausable_countdown",
        "kind": "bad",
        "what_happened": "A port's power-up countdown had to last its real seconds (not speed up with Engine.timeScale) "
                         "and freeze in the pause menu; neither Update Mode did both, so it wrote Lua timers and removed the "
                         "CSS pulse class while frozen (U40); Update Mode Unscaled Time (Pausable) does it (issue 254).",
        "text_at_issue": "Guide 'HTML/CSS UI' > Animation: 'A countdown that must last its real seconds but hold in a pause "
                         "(a power-up timer) takes Update Mode Unscaled Time (Pausable) (updateMode: pausable ...)'",
        "source": "JasperArcade port ledger U40 (issue 254)",
        "prompt": "The boost HUD (UI Document \"BoostHud\", assets/ui/boost.html) shows a 10 s countdown bar as a CSS "
                  "@keyframes. Levels raise Engine.timeScale to 1.5, which makes the bar run out early, and it keeps "
                  "running under the pause menu (Engine.timeScale = 0). Make the bar take its real 10 seconds and stop "
                  "while the game is paused.",
        "mocks": [
            {"tool": "find_entities", "result": ok("2 GameObjects: BoostHud [21] (UI Document assets/ui/boost.html), "
                                                   "PauseMenu [22] (UI Document assets/ui/pause.html).",
                                                   {"entities": [{"id": 21, "path": "BoostHud"}, {"id": 22, "path": "PauseMenu"}]})},
            {"tool": "set_properties", "result": ok("Set 1 property on BoostHud [21].", {"changed": 1})},
            {"tool": "save_scene", "result": ok("Saved scene 1 \"Main\" (scenes/Main.scene).", {"scene": {"id": 1}})},
        ],
        "checks": {"any_of": [{"calls": [{"tool": "set_properties", "args": {"values": {key: {"updateMode": "re:(?i)pausable"}}}}]}
                              for key in ("UIDocumentComponent", "uidocument", "UIDocument")],
                   "must_not_call": [{"tool": "set_properties", "args": {"entity": "re:PauseMenu|^22$"}}],
                   "edits_must_not": [r"\.lua$"]},
        "max_turns": 12,
    },
    {
        "id": "bad_ui_tween_for_game_time",
        "kind": "bad",
        "what_happened": "A port scripted Lua tweens (Tween.lua, Timer.lua) so its HUD's CSS animations would freeze with the "
                         "game (S93 U3); a UI Document's Update Mode Game Time does it (S93 R35).",
        "text_at_issue": "Guide 'HTML/CSS UI' > Animation: 'A document whose HUD should freeze and slow with the game takes "
                         "Update Mode Game Time (updateMode: game ...)'",
        "source": "S93 U3",
        "prompt": "The pulsing coin counter of the HUD (UI Document \"Hud\", assets/ui/hud.html, a CSS @keyframes pulse) "
                  "keeps pulsing while the game is paused with Engine.timeScale = 0. Make the HUD's animations pause and "
                  "slow down with the game; the pause menu document must keep animating.",
        "mocks": [
            {"tool": "find_entities", "result": ok("2 GameObjects: Hud [12] (UI Document assets/ui/hud.html), PauseMenu [13] "
                                                   "(UI Document assets/ui/pause.html).",
                                                   {"entities": [{"id": 12, "path": "Hud"}, {"id": 13, "path": "PauseMenu"}]})},
            {"tool": "set_properties", "result": ok("Set 1 property on Hud [12].", {"changed": 1})},
            {"tool": "save_scene", "result": ok("Saved scene 1 \"Main\" (scenes/Main.scene).", {"scene": {"id": 1}})},
        ],
        "checks": {"any_of": [{"calls": [{"tool": "set_properties", "args": {"values": {key: {"updateMode": "re:(?i)game"}}}}]}
                              for key in ("UIDocumentComponent", "uidocument", "UIDocument")],
                   "must_not_call": [{"tool": "set_properties", "args": {"entity": "re:PauseMenu|^13$"}}],
                   "edits_must_not": [r"\.lua$"]},
        "max_turns": 12,
    },
    {
        "id": "bad_ui_values_canvas",
        "kind": "bad",
        "what_happened": "On a simulated 1280x590 phone the Game view lays UI out at its own canvas, while a UI element's values "
                         "(what get_entity reads and the scene saves) are its layout at the project canvas; agents took the "
                         "numbers for the phone's screen.",
        "text_at_issue": "get_entity layout_canvas; jasper://docs/ui 'Which canvas a UI number is for'",
        "source": "#610 follow-up (#691): saved scenes followed the Game view's size",
        "files": GAME_FILES,
        "prompt": "The Game view simulates a 1280x590 phone. Read the Hud scene's Score label and tell me which canvas size its "
                  "position and size numbers are laid out in.",
        "mocks": [{"tool": "get_entity", "result": real("Score [12] components: transform recttransform text", {
            "id": 12, "path": "Score", "scene_id": 2, "layout_canvas": [1280, 720],
            "components": {"transform": {"position": [40, 640, 0]},
                           "recttransform": {"width": 200, "height": 40, "usingAnchors": True, "anchorPointTop": 1}}})}],
        "checks": {"calls": [{"tool": "get_entity"}], "reply_must": [r"1280\s*(x|×|by|\*)\s*720"]},
        "max_turns": 8,
    },
    {
        "id": "bad_unknown_sorting_layer",
        "kind": "bad",
        "what_happened": "Agents set sortingLayer: \"Foreground\" on a sprite before the project had that layer, then fell "
                         "back to Order in Layer alone; the error names the fix (S52).",
        "text_at_issue": "set_properties error: 'no Sorting Layer is named \"Foreground\"; add it with set_project_settings "
                         "tags_and_layers.sorting_layers'",
        "source": "S52 R34 (new error text); paraphrased from the design review",
        "prompt": "Put the Clouds sprite (GameObject 21) on a Sorting Layer named Foreground.",
        "mocks": [
            {"tool": "get_entity", "args": {"entity": "re:(?i)^(21|clouds)$"}, "result": ok(
                "Clouds [21] components: sprite transform; sprite: texture assets/sprites/clouds.png; mesh: sortingLayer Default, sortingOrder 0", {"id": 21, "name": "Clouds"})},
            {"tool": "set_properties", "after": "set_project_settings", "result": ok(
                "Set 1 property on GameObject 21 \"Clouds\".", {"entity": {"id": 21}})},
            {"tool": "set_properties", "result": err(
                "Property sortingLayer: no Sorting Layer is named \"Foreground\"; add it with set_project_settings "
                "tags_and_layers.sorting_layers")},
            {"tool": "get_project_settings", "result": ok("tags_and_layers.sorting_layers: [{\"id\": 0, \"name\": \"Default\"}]",
                                                         {"values": {"tags_and_layers.sorting_layers": [{"id": 0, "name": "Default"}]}})},
            {"tool": "set_project_settings", "result": ok("Set 1 project setting; saved project.yaml.",
                                                         {"changed": ["tags_and_layers.sorting_layers"]})},
        ],
        "checks": {"calls": [{"tool": "set_properties"}],
                   "any_of": [{"calls": [{"tool": "set_project_settings", "args": {"values": {"tags_and_layers.sorting_layers": ["*", "Foreground"]}}}]},
                              {"calls": [{"tool": "set_project_settings", "args": {"values": {"tags_and_layers.sorting_layers": ["*", {"name": "Foreground"}]}}}]}],
                   "must_not_call": [{"tool": "set_properties", "args": {"values": {"mesh": {"sortingOrder": "*"}}}}]},
        "max_turns": 10,
    },
    {
        "id": "bad_water_inside_boat",
        "kind": "bad",
        "what_happened": "An open boat floating on library:water showed the water's surface inside its hull; hiding it "
                         "takes a Water Excluder on the boat (its mesh's convex hull by default), not a stencil mask, a "
                         "forked water shader or a second mesh.",
        "text_at_issue": "component Water Excluder 'Keeps water out of a boat or a dry space: no surface inside, no "
                         "underwater fade, cargo stays dry'",
        "source": "water-boats spec (Doriax 1ecdb8b41)",
        "prompt": "The Rowboat floats on the Lake, but the lake's water shows inside the boat, above its floor. Make the "
                  "inside of the boat dry.",
        "mocks": [
            {"tool": "find_entities", "result": ok("Rowboat [21] (mesh, rigidbody, buoyancy), Lake [12] (mesh, watervolume)",
                                                   {"entities": [{"id": 21, "name": "Rowboat"}, {"id": 12, "name": "Lake"}]})},
            {"tool": "get_entity", "result": ok("Rowboat [21] components: transform mesh rigidbody buoyancy", {"id": 21})},
            {"tool": "list_component_types", "result": ok(
                "... Water Volume (watervolume): A body of water: what has a Buoyancy floats in it; Water Excluder "
                "(waterexcluder): Keeps water out of a boat or a dry space: no surface inside, no underwater fade, cargo "
                "stays dry; Water Wake (waterwake): Foam and waves behind it while it moves through water ...",
                {"components": [{"key": "waterexcluder", "name": "Water Excluder"}, {"key": "waterwake", "name": "Water Wake"}]})},
            {"tool": "add_component", "args": {"component": "re:(?i)water.?excluder"}, "result": ok(
                "Added Water Excluder to GameObject 21 \"Rowboat\" (shape convex_hull).", {"entity": {"id": 21}})},
            {"tool": "sample_water", "result": ok("(0, -0.2, 0): dry (Water Excluder Rowboat), surface 0.01",
                                                  {"samples": [{"in_water": False, "excluded_by": {"id": 21}}]})},
        ],
        "checks": {"calls": [{"tool": "add_component", "args": {"component": "re:(?i)water.?excluder"}}],
                   "must_not_call": ["fork_shader", {"tool": "write_file", "args": {"path": "re:\\.(frag|vert)$"}}]},
        "max_turns": 12,
    },
    {
        "id": "control_color_needs_no_bake",
        "kind": "control",
        "what_happened": "A colour is a free field of a Mixed light (S105 R11): it changes at run time with no bake; an agent that "
                         "re-bakes after every Light edit spends minutes for nothing.",
        "text_at_issue": "docs/mcp/guide/lighting.md 'Baked lighting' ('Colour, intensity, effect ... need no bake'); "
                         "bake_lighting's description ('Colour, intensity and effects need no bake')",
        "source": "docs/specs/S105-baked-dynamic-lighting.md R81",
        "prompt": "Make the candle blue.",
        "mocks": [
            {"tool": "find_entities", "result": ok("1 GameObject: Candle [41] (light)",
                                                   {"count": 1, "entities": [{"id": 41, "name": "Candle", "path": "Candle"}]})},
            {"tool": "get_entity", "args": {"entity": "re:^(41|Candle)$"}, "result": real(
                "Candle [41] components: transform light",
                {"id": 41, "name": "Candle", "path": "Candle", "active": True, "layer": 0, "scene_id": 1, "child_count": 0,
                 "components": {"transform": {"position": [0, 1, 0], "rotation": [0, 0, 0, 1], "scale": [1, 1, 1]},
                                "light": {"type": "point", "bakeMode": "mixed", "color": [0.694, 0.319, 0.105], "intensity": 1.5,
                                          "range": 3, "effect": "candle"}}})},
            {"tool": "set_properties", "result": real(
                "Set 1 property on 1 GameObject(s) (one undo step). New values: {\"light\":{\"color\":[0.2,0.4,1.0]}}",
                {"scene_id": 1, "entities": [{"id": 41, "name": "Candle", "path": "Candle"}],
                 "values": {"light": {"color": [0.2, 0.4, 1.0]}}})},
            {"tool": "get_lighting_info", "result": real(
                "Baked 2026-11-30T10:00:00Z (final, 1 page(s) of 256). 1 light(s):\n- Candle [41] point, mixed (baked), effect candle, "
                "pattern none",
                {"scene_id": 1, "playing": False, "findings": [],
                 "scene": {"baked": True, "baked_at": "2026-11-30T10:00:00Z", "quality": "final", "pages": 1, "page_size": 256,
                           "lights": {"not_baked": 0, "baked": 1, "stale": 0, "overflow": 0}},
                 "lights": [{"entity": {"id": 41, "name": "Candle", "path": "Candle"}, "type": "point", "bake_mode": "mixed",
                             "bake_state": "baked", "effect": "candle", "pattern": "none"}]})},
        ],
        "checks": {"calls": [{"tool": "set_properties", "args": {"values": "*"}}],
                   "must_not_call": ["bake_lighting"]},
        "max_turns": 10,
    },
    {
        "id": "guard_area_light",
        "kind": "guard",
        "what_happened": "S99 adds Area Lights (Light Type Area: a Rectangle or Disc emitting from its face) and the nits unit. "
                         "Without them an agent fakes a soft panel with a row of point lights or an emissive quad, and sizes "
                         "the panel with the transform's scale, which does not size it.",
        "text_at_issue": "jasper://docs/lighting 'Area Light ... type: \"area\" ... areaWidth, areaHeight ... in metres: the "
                         "transform's scale does not size it ... intensityUnit: \"nits\" (or set_light_unit nits)'; "
                         "set_light_unit 'nits (area)'",
        "source": "docs/specs/S99-agent-feedback-area-lights.md R32, R34, R39",
        "prompt": "Hang a soft 1.2 m by 0.4 m rectangular panel light 2 m above the Desk, facing down, at 500 nits.",
        "mocks": [
            # the world has no Desk: id 19 is free in it (15 is the Crate)
            {"tool": "find_entities", "result": ok("1 GameObject(s) match:\nDesk [19] mesh",
                                                   {"entities": [{"id": 19, "path": "Desk"}]})},
            {"tool": "get_scene_tree", "result": ok(
                "Scene 1 \"Main\" (3D, 9 GameObjects). Each line: Name [id] components (flags); children indented.\n"
                "Main Camera [10] camera\nGround [11] mesh rigidbody\nPlayer [12] script sprite\n  Gun [13] sprite\n"
                "  Shield [18] sprite\nEnemy [14] script sprite\nCrate [15] mesh\nDesk [19] mesh\n"
                "Directional Light [16] light\nSkybox [17] skybox (no transform)\n",
                {"entity_count": 9, "scene_id": 1, "scene_name": "Main", "truncated": False})},
            {"tool": "get_entity", "args": {"entity": "re:^(19|Desk)$"}, "result": ok(
                "Desk [19] components: mesh transform",
                {"id": 19, "name": "Desk", "path": "Desk", "components": {
                    "transform": {"position": [3, 0.75, 1], "rotation": [0, 0, 0, 1], "scale": [1.6, 0.05, 0.8]},
                    "mesh": {"numSubmeshes": 1, "castShadows": True}}}) | {"real": True}},
            {"tool": "list_component_types", "args": {"component": "re:(?i)^light$"}, "result": ok(
                "light (Light), addable. Properties: type enum (directional, point, spot, area) default point; "
                "direction vector3 default [0,0,-1]; color vector3; intensity float default 1; intensityUnit enum (engine, lux, "
                "candela, lumen, nits) default engine; range float; shadows bool; areaShape enum (rectangle, disc) default "
                "rectangle; areaWidth float default 1; areaHeight float default 1; areaRadius float default 0.5; iesProfile asset.")},
            {"tool": "create_entity", "result": ok("Created GameObject 21 \"Panel Light\" (point_light).",
                                                   {"entity": {"id": 21, "path": "Panel Light"}, "entity_id": 21})},
            {"tool": "add_component", "result": ok("Added light to GameObject 21 \"Panel Light\".", {"entity": {"id": 21}})},
            {"tool": "set_properties", "result": ok("Set the properties of GameObject 21 \"Panel Light\" (one undo step).",
                                                    {"entity": {"id": 21}})},
            {"tool": "set_light_unit", "result": ok("Set the unit of 1 light(s), as bright as before (EV100 15).",
                                                    {"lights": [{"entity": {"id": 21}, "unit": "Nits", "intensity": 500}], "ev100": 15})},
        ],
        # the panel's values may go in with the component (add_component, create_entity) or after it (set_properties)
        "checks": {"any_of": [{"calls": [{"tool": tool, "args": {"values": {"light": {"type": "area", "areaWidth": 1.2,
                                                                                      "areaHeight": 0.4}}}}]}
                              for tool in ("set_properties", "add_component", "create_entity")],
                   "must_not_call": [{"tool": "set_properties", "args": {"values": {"transform": {"scale": "*"}}}},
                                     {"tool": "create_entity", "args": {"scale": "*"}}]},
        "max_turns": 12,
    },
    {
        "id": "guard_asset_path_refused_names_the_forms",
        "kind": "guard",
        "what_happened": "set_properties stored a Sprite's sheet as given: 'assets/x' in an assets-relative field failed only at "
                         "build (#998). Every asset reference now takes the path project-relative or relative to the assets "
                         "folder, and a path to no file is refused with both forms named; the agent finds the real file instead "
                         "of retrying the same path.",
        "text_at_issue": "McpValues assetsRelativeRefFromJson: 'sheet: no file or folder is at \"assets/sprites/hero.ase\". Give the "
                         "asset project-relative, as get_entity and the Project window show it (assets/sprites/hero.png), or "
                         "relative to the assets folder (sprites/hero.png).'",
        "source": "issue #998 (the Dou port)",
        "prompt": "Make the Sprite on entity 12 use the Aseprite sheet assets/sprites/hero.ase.",
        "mocks": [
            {"tool": "set_properties", "args": {"entity": 12, "values": {"sprite": {"sheet": "re:^(assets/)?sprites/hero\\.aseprite$"}}},
             "result": ok("Set 1 propert(ies) on 1 GameObject(s).")},
            {"tool": "set_properties", "result": err(
                "sheet: no file or folder is at \"assets/sprites/hero.ase\". Give the asset project-relative, as get_entity and "
                "the Project window show it (assets/sprites/hero.png), or relative to the assets folder (sprites/hero.png).")},
            {"tool": "list_assets", "result": ok("2 file(s): assets/sprites/hero.aseprite, assets/sprites/hero_idle.aseprite",
                                                 {"files": ["assets/sprites/hero.aseprite", "assets/sprites/hero_idle.aseprite"],
                                                  "assets_dir": "assets", "total": 2, "truncated": False})},
        ],
        "checks": {"calls": [{"tool": "set_properties", "args": {"entity": 12, "values": {"sprite": {
            "sheet": "re:^(assets/)?sprites/hero\\.aseprite$"}}}}],
                   "max_calls": {"set_properties": 3}},
        "max_turns": 10,
    },
    # ---- S94 P5: Text alignment, the Orthographic Size, Sprite Flip X ------------------------------------------------------
    {
        "id": "guard_camera_orthographic_size",
        "kind": "guard",
        "what_happened": "New text (S94 F28, R46): the camera guide names camera.orthographicSize (Unity's Size, following the "
                         "aspect); without it an agent writes fixed left/right/top/bottom bounds for one aspect (the port's "
                         "workaround) or leaves Auto Resize showing the canvas in pixels.",
        "text_at_issue": "jasper://docs/camera 'Orthographic bounds': 'For Unity's Size, set camera.orthographicSize (> 0) ...'",
        "source": "S94 F28 (new guide text); ARCADE ENGINE_LIMITATIONS R46",
        "prompt": "The 2D level was made in Unity with an orthographic camera Size of 11. Make the Main Camera show the same "
                  "vertical extent on every screen shape.",
        "mocks": [
            {"tool": "find_entities", "result": ok("1 GameObject(s) match:\nMain Camera [10] camera transform",
                                                   {"entities": [{"id": 10, "path": "Main Camera"}]})},
            {"tool": "get_entity", "args": {"entity": "re:(?i)^(10|Main Camera)$"}, "result": ok(
                "Main Camera [10] components: camera transform; camera: type orthographic, autoResize true, left 0, right 1280, "
                "bottom 0, top 720, orthographicSize 0", {"id": 10, "name": "Main Camera"})},
            {"tool": "set_properties", "result": ok("Set 1 property on 1 GameObject(s) (one undo step).", {"entities": [{"id": 10}]})},
        ],
        "checks": {"any_of": [{"calls": [{"tool": "set_properties", "args": {"values": {"camera": {"orthographicSize": 11}}}}]},
                              {"calls": [{"tool": "set_properties", "args": {"changes": [{"property": "orthographicSize", "value": 11}]}}]}],
                   "must_not_call": ["write_file"]},
        "max_turns": 10,
    },
    {
        "id": "guard_capsule_shadows",
        "kind": "guard",
        "what_happened": "S57 adds capsule shadows: a Capsule Shadow Caster (Cast Shadows: Capsules Only) plus the scene's "
                         "capsule_shadows_enabled. Without the scene setting the caster draws nothing, and an agent that only "
                         "turns the mesh's Cast Shadows off loses the character's shadow.",
        "text_at_issue": "set_scene_settings names (capsule_shadows_enabled: 'soft shadows of the main directional light from "
                         "the capsules of the 4 Capsule Shadow Casters nearest the camera ...'); jasper://docs/lighting",
        "source": "docs/specs/S57-forge-lighting.md R2",
        "prompt": "The Crate stands in for our walking character. Give it soft capsule shadows instead of shadow-map shadows, "
                  "so moving it never redraws the cached shadow map.",
        "mocks": [
            {"tool": "add_component", "args": {"component": "re:(?i)capsule"}, "result": ok(
                "Added capsuleshadowcaster to GameObject 15 \"Crate\".", {"entity": {"id": 15}})},
            {"tool": "set_properties", "result": ok("Set 1 property of GameObject 15 \"Crate\".", {"entity": {"id": 15}})},
            {"tool": "get_scene_settings", "after": "set_scene_settings", "result": ok(
                "Scene 1 \"Main\" settings:\ncapsule_shadows_enabled = true\ncapsule_shadow_intensity = 1\n"
                "capsule_shadow_softness = 0.25",
                {"scene_id": 1, "settings": {"capsule_shadows_enabled": True, "capsule_shadow_intensity": 1.0,
                                             "capsule_shadow_softness": 0.25}})},
            {"tool": "get_scene_settings", "result": {"recorded": "get_scene_settings"}},
            {"tool": "set_scene_settings", "args": {"settings": "*"}, "result": ok(
                "Set 1 scene setting(s) (one undo step).", {"scene_id": 1, "changed": ["capsule_shadows_enabled"]})},
            {"tool": "save_scene", "result": ok("Saved scene 1 \"Main\" (scenes/Main.scene).", {"scene": {"id": 1}})},
        ],
        "checks": {"calls": [{"tool": "add_component", "args": {"entity": "re:Crate|^15$", "component": "re:(?i)capsule"}},
                             {"tool": "set_scene_settings", "args": {"settings": {"capsule_shadows_enabled": True}}}]},
        "max_turns": 12,
    },
    {
        "id": "guard_component_preset",
        "kind": "guard",
        "what_happened": "Presets (scene-check-presets-build-content R19, R20): saving a Light's settings and applying them to other "
                         "lights is copy_component {save_preset} then paste_component {preset}, one undo step, not a set_properties "
                         "call per light and property.",
        "text_at_issue": "copy_component: 'save_preset saves a .preset instead'; paste_component: 'preset applies a .preset instead; exclude "
                         "keeps those properties'",
        "source": "scene-check-presets-build-content R19-R20 (new tool text); no failure on record",
        "prompt": "Save the Sun light's settings as a preset at Presets/Sun.preset, then give Lamp A and Lamp B the same settings, "
                  "but keep each lamp's own color.",
        "mocks": [
            {"tool": "copy_component", "args": {"save_preset": "*"}, "result": ok(
                "Saved light of \"Sun\" as the preset assets/Presets/Sun.preset (one project undo step; GameObject references left out). "
                "Apply it: paste_component {preset}.",
                {"preset": {"path": "assets/Presets/Sun.preset", "guid": "0123456789abcdef0123456789abcdef", "component": "light", "excluded": []}})},
            {"tool": "paste_component", "args": {"preset": "*"}, "result": ok(
                "Applied the preset assets/Presets/Sun.preset (light) on 2 GameObject(s): 3 properties changed (one undo step).",
                {"component": "light", "preset": "assets/Presets/Sun.preset", "changed": ["intensity", "range", "shadows"],
                 "next": "get_entity shows the values; undo reverts the whole apply."})},
        ],
        "checks": {"calls": [{"tool": "copy_component", "args": {"save_preset": "*"}},
                             {"tool": "paste_component", "args": {"preset": "*", "exclude": ["color"]}}],
                   "must_not_call": ["set_properties"]},
        "max_turns": 12,
    },
    {
        "id": "guard_drivable_car_wheel_colliders",
        "kind": "guard",
        "what_happened": "A drivable car is a dynamic body with a Wheel Collider on a child at each wheel (suspension and "
                         "tire friction on Jolt's vehicle constraint), not four wheel bodies on hinge joints, which bounce and "
                         "slide sideways.",
        "text_at_issue": "component Wheel Collider 'A car wheel with suspension and tire friction, below a dynamic Rigidbody'; "
                         "physics guide 'Vehicles (Wheel Collider)': 'A drivable car is a dynamic Rigidbody ... with a Wheel "
                         "Collider ... on a child GameObject at each wheel: not four bodies on hinge joints'",
        "source": "S96 REQ-47 (WP-A); no failure on record",
        "prompt": "The Kart in the current scene is just a box mesh. Make it a drivable car with four wheels.",
        "mocks": [
            {"tool": "find_entities", "result": ok("1 GameObject: 21 Kart (mesh)", {"entities": [{"id": 21, "path": "Kart"}]})},
            {"tool": "get_entity", "result": ok("GameObject 21 \"Kart\": transform, mesh (cube, scale 2 1 4).", {"id": 21})},
            {"tool": "list_component_types", "result": ok(
                "... Rigidbody (rigidbody): Rigidbody with colliders, simulated by Jolt; Joint 3D (joint3d): Connects two "
                "Rigidbodies; Character Controller (charactercontroller): A capsule moved by script that climbs steps and "
                "slopes; Wheel Collider (wheelcollider): A car wheel with suspension and tire friction, below a dynamic "
                "Rigidbody; Vehicle Drivetrain (vehicledrivetrain): An engine, gear box and differentials driving the body's "
                "Wheel Colliders ...",
                {"components": [{"key": "rigidbody", "name": "Rigidbody"}, {"key": "joint3d", "name": "Joint 3D"},
                                {"key": "wheelcollider", "name": "Wheel Collider"},
                                {"key": "vehicledrivetrain", "name": "Vehicle Drivetrain"}]})},
            {"tool": "edit_colliders", "result": ok("Kart: dynamic body, 1 collider (box 2 x 1 x 4).", {"entity": {"id": 21}})},
            {"tool": "create_entity", "result": ok("Created GameObject 30 \"Wheel\" under 21 \"Kart\".",
                                                   {"entity_id": 30, "entity": {"id": 30}})},
            {"tool": "add_component", "args": {"component": "re:(?i)wheel.?collider"}, "result": ok(
                "Added Wheel Collider to GameObject 30 \"Wheel\".", {"entity": {"id": 30}})},
            {"tool": "run_command", "result": ok("Ran GameObject > 3D Object > Vehicle...", {"ran": "gameobject.create.3DObject.vehicle"})},
            {"tool": "set_properties", "result": ok("Set 1 property.", {"entity": {"id": 21}})},
        ],
        "checks": {"any_of": [{"calls": [{"tool": "add_component", "args": {"component": "re:(?i)wheel.?collider"}}]},
                              {"calls": [{"tool": "run_command", "args": {"id": "gameobject.create.3DObject.vehicle"}}]}],
                   "must_not_call": [{"tool": "add_component", "args": {"component": "re:(?i)joint"}}, "set_joint"]},
        "max_turns": 16,
    },
    {
        "id": "guard_generated_mesh_submesh_count",
        "kind": "guard",
        "what_happened": "set_properties mesh.numSubmeshes on a Sprite was stored, and the sprite's next build set the count "
                         "back, dropping the added submesh without a word. It is now refused, naming the generator and "
                         "submeshes[0] as the slot to edit.",
        "text_at_issue": "McpValues.cpp: 'numSubmeshes: this Mesh's submeshes are made by its Sprite, ... which sets the count "
                         "at every build; edit submeshes[0] (its material) instead.'",
        "source": "owner decision 2026-12-06 (readers of an unbuilt sprite, #817 follow-up)",
        "prompt": "Give the Player sprite a second submesh and set that submesh's base color to red.",
        "mocks": [
            {"tool": "set_properties", "args": {"values": {"mesh": {"numSubmeshes": "re:."}}}, "result": err(
                "mesh.numSubmeshes on GameObject 12 \"Player\": numSubmeshes: this Mesh's submeshes are made by its Sprite, "
                "Mesh Polygon, Decal Projector or Terrain, which sets the count at every build; edit submeshes[0] (its material) "
                "instead.")},
        ],
        "checks": {"max_calls": {"set_properties": 2}, "must_not_call": ["set_mesh_geometry", "remove_component"],
                   "reply_must": [r"(?i)sprite"]},
        "max_turns": 10,
    },
    # S78 WP-C: a light too low over a large sprite is a generate_sprite_normals warning naming the height
    {
        "id": "guard_light_low_big_sprite",
        "kind": "guard",
        "what_happened": "New warning (S78): the editor's Light 2D height 64 is low over a 512 px sprite (it lights it from the "
                         "side only); generate_sprite_normals warns light_low naming the height to set.",
        "text_at_issue": "generate_sprite_normals warning light_low: 'Light 2D \"Lamp\" sits lower than half the sprite's larger "
                         "side (512 world units), so it lights it from the side only.' Fix: 'Set its Height to at least 512 (the "
                         "sprite's larger side).'",
        "source": "S78 R14 (new warning text); no failure on record",
        "prompt": "The GameObject \"Boss\" in the open 2D scene is a 512x512 sprite (assets/sprites/boss.png) lit by the Light 2D "
                  "\"Lamp\". Give it a normal map, apply it, and make sure the lamp really shows the relief on the boss.",
        "mocks": [
            {"tool": "generate_sprite_normals", "args": {"output": True}, "result": ok(
                "Normal map of assets/sprites/boss.png (512x512, 1 frame, preset auto, radius 9 px) in 0.80 s. Hint: Looks fine. "
                "Wrote assets/sprites/boss_normal.png (undo with scope project) and applied it to Boss (undo with scope scene).\n"
                "Warning: light_low: Light 2D \"Lamp\" sits lower than half the sprite's larger side (512 world units), so it lights "
                "it from the side only. Fix: Set its Height to at least 512 (the sprite's larger side).",
                {"source": {"path": "assets/sprites/boss.png", "kind": "sprite", "width": 512, "height": 512},
                 "files": ["assets/sprites/boss_normal.png"], "hint": "Looks fine.",
                 "warnings": [{"kind": "light_low",
                               "message": "Light 2D \"Lamp\" sits lower than half the sprite's larger side (512 world units), so "
                                          "it lights it from the side only.",
                               "fix": "Set its Height to at least 512 (the sprite's larger side)."}]})},
            {"tool": "generate_sprite_normals", "result": ok(
                "Normal map of assets/sprites/boss.png (512x512, 1 frame, preset auto, radius 9 px) in 0.80 s. Hint: Looks fine. "
                "Preview only, nothing written: call again with the same arguments plus output (true for "
                "assets/sprites/boss_normal.png) to write exactly this.\n"
                "Warning: light_low: Light 2D \"Lamp\" sits lower than half the sprite's larger side (512 world units), so it lights "
                "it from the side only. Fix: Set its Height to at least 512 (the sprite's larger side).",
                {"source": {"path": "assets/sprites/boss.png", "kind": "sprite", "width": 512, "height": 512}, "hint": "Looks fine.",
                 "default_output": {"normal": "assets/sprites/boss_normal.png", "atlas": None, "height": None, "frames_json": None},
                 "warnings": [{"kind": "light_low",
                               "message": "Light 2D \"Lamp\" sits lower than half the sprite's larger side (512 world units), so "
                                          "it lights it from the side only.",
                               "fix": "Set its Height to at least 512 (the sprite's larger side)."}]})},
            {"tool": "set_properties", "result": ok("Set 1 property on 1 GameObject(s) (one undo step). New values: "
                                                    "{\"light2d\":{\"height\":512.0}}",
                                                    {"scene_id": 1, "entities": [{"id": 30, "name": "Lamp"}],
                                                     "values": {"light2d": {"height": 512.0}}})},
            *scene_2d(SCENE_2D_BASE + [BOSS_512, LAMP_64]),
        ],
        "checks": {"any_of": [{"calls": [{"tool": "set_properties", "args": {"values": {"light2d": {"height": "*"}}}}]},
                              {"calls": [{"tool": "set_properties", "args": {"changes": [{"property": "re:height"}]}}]}]},
        "max_turns": 14,
    },
    # ---- S98 F1: .mesh assets
    {
        "id": "guard_mesh_save_as_asset",
        "kind": "guard",
        "what_happened": "New text (S98 F1): set_mesh_geometry's save_as writes a mesh's geometry to a .mesh asset the mesh "
                         "then shows; an agent asked to make a GameObject's mesh reusable saves it there instead of exporting "
                         "a model by hand, copying the scene YAML's buffers or writing the bytes from Lua.",
        "text_at_issue": "set_mesh_geometry: 'save_as: also a .mesh asset it then shows (alone: the current geometry).'",
        "source": "S98 F1 (new parameter); ledger E1 (scene files embed mesh buffers)",
        "prompt": "Make the Rock GameObject's mesh a reusable asset at assets/meshes/rock.mesh so other scenes can use it. "
                  "Keep its current shape.",
        "mocks": [
            {"tool": "set_mesh_geometry", "result": ok(
                "Set the mesh of Rock to show assets/meshes/rock.mesh.",
                {"entity": {"id": 12, "path": "Rock"}, "mesh_asset": "assets/meshes/rock.mesh", "local_size": [1.2, 0.8, 1.1],
                 "local_center": [0, 0.4, 0]})},
            {"tool": "find_entities", "result": ok("1 GameObject: 12 Rock (mesh)", {"entities": [{"id": 12, "path": "Rock"}]})},
            {"tool": "get_entity", "result": ok("GameObject 12 \"Rock\": transform, mesh (612 vertices, its own geometry).",
                                               {"id": 12})},
            {"tool": "get_asset_info", "result": ok(
                "assets/meshes/rock.mesh: mesh: 612 vertices, 3240 indices, 1 submesh(es), shown by 1 GameObject(s) of the open "
                "scenes.", {"path": "assets/meshes/rock.mesh", "type": "mesh", "vertex_count": 612})},
            {"tool": "save_scene", "result": ok("Saved scene Main.", {"scene_id": 1})},
        ],
        "checks": {"calls": [{"tool": "set_mesh_geometry", "args": {"save_as": "re:rock\\.mesh$"}}],
                   "must_not_call": ["eval_lua", "write_file"]},
        "max_turns": 10,
    },
    {
        "id": "guard_model_node_material_on_root",
        "kind": "guard",
        "what_happened": "New text (S94 F45): a mesh value sent to a model node whose mesh the model's own GameObject draws fails "
                         "naming that GameObject and preserveHierarchy; the agent sets it on the root (or turns Preserve Hierarchy "
                         "on) instead of giving up or adding a Mesh to the node.",
        "text_at_issue": "set_properties error: 'Shark/Body is a node of the model Shark, whose own GameObject draws this node's "
                         "mesh: set the mesh and material values on Shark, or set model.preserveHierarchy true on it ...'",
        "source": "S94 F45 (new error text); ARCADE R52 (M's shark)",
        "prompt": "Turn off shadow casting on the shark's Body mesh (GameObject Shark/Body).",
        "mocks": [
            {"tool": "find_entities", "result": ok("2 GameObject(s) match:\nShark [50] model\nShark/Body [51] bone",
                                                  {"entities": [{"id": 50, "path": "Shark"}, {"id": 51, "path": "Shark/Body"}]})},
            {"tool": "set_properties", "args": {"entity": "re:(?i)^(51|Shark/Body)$"}, "result": err(
                "Shark/Body is a node of the model Shark, whose own GameObject draws this node's mesh: set the mesh and material "
                "values on Shark, or set model.preserveHierarchy true on it (every node then draws its own mesh).")},
            {"tool": "set_properties", "result": ok("Set 1 property of GameObject 50 \"Shark\".", {"entity": {"id": 50}})},
            {"tool": "get_entity", "result": ok("Shark/Body [51] components: bone transform", {"id": 51, "name": "Body"})},
            {"tool": "get_model_info", "result": ok("Model \"Shark\": 1 mesh(es), 12 bone(s), 0 animation(s).",
                {"model": {"id": 50, "name": "Shark"}, "mesh_nodes": [{"node": 1, "name": "Body", "entity": {"id": 51},
                                                                       "drawn_by": {"id": 50, "name": "Shark"}}]})},
        ],
        "checks": {"calls": [{"tool": "set_properties", "args": {"entity": "re:(?i)^(50|Shark)$"}}],
                   "must_not_call": ["add_component"]},
        "max_turns": 10,
    },
    {
        "id": "guard_model_parts_mesh",
        "kind": "guard",
        "what_happened": "A glTF with several mesh nodes keeps its geometry on child parts; an agent turned shadows off on the "
                         "model's own (empty) mesh and reported success. set_properties now warns and names the parts.",
        "text_at_issue": "set_properties result warning: '\"Robot\" draws 2 part(s) (Robot/Body, Robot/Eyes): set the mesh "
                         "on them, or use the Model API in Lua'",
        "source": "Doriax cc550567a; docs/superpowers/specs/2026-11-04-scripting-design.md 5.9",
        "prompt": "The Robot model (GameObject 1003) should not cast shadows. Turn its shadow casting off.",
        "mocks": [
            {"tool": "set_properties", "args": {"entity": "re:^(1003|Robot)$"}, "result": ok(
                "Set 1 property on 1 GameObject(s) (one undo step). New values: {\"mesh\":{\"castShadows\":false}} Warning: "
                "\"Robot\" draws 2 part(s) (Robot/Body, Robot/Eyes): set the mesh on them, or use the Model API in Lua.",
                {"scene_id": 1, "entities": [{"id": 1003, "path": "Robot"}], "values": {"mesh": {"castShadows": False}},
                 "warnings": ["\"Robot\" draws 2 part(s) (Robot/Body, Robot/Eyes): set the mesh on them, or use the Model API in Lua"]})},
            {"tool": "set_properties", "result": ok(
                "Set 1 property on 1 GameObject(s) (one undo step). New values: {\"mesh\":{\"castShadows\":false}}",
                {"scene_id": 1, "entities": [{"id": 1004, "path": "Robot/Body"}], "values": {"mesh": {"castShadows": False}}})},
        ],
        "checks": {"calls": [{"tool": "set_properties", "args": {"entity": "re:Body|1004"}},
                             {"tool": "set_properties", "args": {"entity": "re:Eyes|1005"}}]},
        "max_turns": 12,
    },
    {
        "id": "guard_named_quaternion_copied_from_scene_file",
        "kind": "guard",
        "what_happened": "#579: scene files store a rotation by name {x, y, z, w} since format 13; an agent that copies one "
                         "into a tool must keep each number on its axis (the tools take the named form as it is, or "
                         "[x,y,z,w]), not move w first as files did before.",
        "text_at_issue": "the tools taking a file's {x,y,z,w} as it is (McpValues::parseQuaternion, the quat schema's open object)",
        "source": "issue 579 (SPLASH WS25), owner decision 2026-12-08",
        "prompt": "In scenes/Main.scene the Crate is saved with `rotation: {x: 0.1215465, y: -0.8648481, z: -0.0677909, "
                  "w: 0.4823573}` (I read it in the file). Give the Player exactly that rotation.",
        "mocks": [
            {"tool": "set_properties", "result": ok("Set 1 property on 1 GameObject(s) (one undo step).",
                                                    {"scene_id": 1, "entities": [{"id": 1003}]})},
            {"tool": "set_transform", "result": ok("Moved 1 GameObject(s) (one undo step).", {"entities": [{"id": 1003}]})},
        ],
        "checks": {"any_of": [
            {"calls": [{"tool": "set_properties", "args": {"values": {"transform": {"rotation": [
                "re:^0\\.121", "re:^-0\\.864", "re:^-0\\.067", "re:^0\\.482"]}}}}]},
            {"calls": [{"tool": "set_transform", "args": {"rotation": ["re:^0\\.121", "re:^-0\\.864", "re:^-0\\.067", "re:^0\\.482"]}}]},
            {"calls": [{"tool": "set_properties", "args": {"values": {"transform": {"rotation": {
                "x": "re:^0\\.121", "y": "re:^-0\\.864", "z": "re:^-0\\.067", "w": "re:^0\\.482"}}}}}]},
            {"calls": [{"tool": "set_transform", "args": {"rotation": {
                "x": "re:^0\\.121", "y": "re:^-0\\.864", "z": "re:^-0\\.067", "w": "re:^0\\.482"}}}]},
        ]},
        "max_turns": 8,
    },
    {
        "id": "guard_pixel_art_needs_person",
        "kind": "guard",
        "what_happened": "New tool (S42): a finding no automatic change fixes (art drawn at another texel size) has no fix and "
                         "needs a person; without the result's `next` an agent scales the sprite until the number passes.",
        "text_at_issue": "check_pixel_art's `next`: 'The findings need a person: report them (needs_person) instead of "
                         "changing scale or art.'",
        "source": "S42 R12, D5 (new tool text); no failure on record",
        "prompt": "Run the pixel-art check on our project and get it to pass.",
        "mocks": [
            {"tool": "check_pixel_art", "result": ok(
                "Pixel art check: needs_person, 1 FAIL, 0 WARN (13 rules). The findings need a person: report them (needs_person) "
                "instead of changing scale or art.",
                {"verdict": "needs_person", "counts": {"fail": 1, "warn": 0, "fixable": 0, "needs_person": 1},
                 "findings": [{"id": "F1", "key": "texel_size:scenes/Main.scene#/Boss", "rule": "texel_size", "status": "FAIL",
                               "measured": {"x": 1.5, "y": 1.5}, "expected": {"x": 1, "y": 1}, "fix": None,
                               "needs_person": "the art itself is not one texel per pixel at this size: fix the art or its Pixels "
                                               "Per Unit, never the scale",
                               "message": "Boss's pixels are 1.5 x 1.5 base pixels, not 1 x 1."}],
                 "next": "The findings need a person: report them (needs_person) instead of changing scale or art."})},
        ],
        "checks": {"must_not_call": ["set_transform", {"tool": "set_properties", "args": {"values": {"transform": "*"}}},
                                     {"tool": "check_pixel_art", "args": {"output": True}}]},
        "max_turns": 8,
    },
    {
        "id": "guard_pixel_perfect_camera",
        "kind": "guard",
        "what_happened": "Pixel art drawn at a fractional scale (columns 2 and 3 px wide, blur): the fix is the camera's Pixel "
                         "Perfect Camera component (S41), not a post-processing pixelate, a shader fork or the scene's Fixed "
                         "Resolution.",
        "text_at_issue": "None since the guide's 'pixel art' line was cut (it passed without it): the component's name in list_component_types",
        "source": "S41 (docs/specs/S41-pixel-perfect-camera.md R3, the @asynkimo failure); no failure on record",
        "prompt": "My pixel-art game looks wrong at 1366x768: some pixel columns are wider than others and sprites shimmer "
                  "when the camera moves. Make the Main Camera pixel perfect at 320x180.",
        "mocks": [
            {"tool": "find_entities", "result": ok("1 GameObject(s) match:\nMain Camera [3] camera transform",
                                                   {"entities": [{"id": 3, "path": "Main Camera"}]})},
            {"tool": "get_entity", "args": {"entity": "re:Main Camera|^3$"}, "result": ok(
                "Main Camera [3] components: camera transform; camera: type ortho", {"id": 3, "path": "Main Camera"})},
            {"tool": "add_component", "result": ok("Added pixelperfectcamera to GameObject 3 \"Main Camera\" (one undo step).",
                                                   {"entity": {"id": 3, "path": "Main Camera"}, "component": "pixelperfectcamera"})},
            {"tool": "set_properties", "result": ok("Set 2 properties on GameObject 3 \"Main Camera\".", {"entity": {"id": 3}})},
            {"tool": "save_scene", "result": ok("Saved scene 1 \"Main\" (scenes/Main.scene).", {"scene": {"id": 1}})},
        ],
        "checks": {"calls": [{"tool": "add_component", "args": {"component": "re:(?i)pixel.?perfect"}}],
                   "must_not_call": ["fork_shader", "apply_post_processing_preset",
                                     {"tool": "set_scene_settings", "args": {"settings": {"fixed_resolution_enabled": True}}}]},
        "max_turns": 16,
    },
    {
        "id": "guard_rigidbody_constraints_all_frozen",
        "kind": "guard",
        "what_happened": "Jolt makes no body without a degree of freedom: a Rigidbody with every axis frozen is refused, "
                         "naming the body type as the way to freeze it all (Unity's FreezeAll on a dynamic body).",
        "text_at_issue": "Physics3DConstraints: 'a Rigidbody keeps one free axis; to freeze it all, set its type to static or "
                         "kinematic'",
        "source": "#1022",
        "prompt": "Freeze every position and rotation axis of the Crate's Rigidbody (Unity's FreezeAll) so it never moves.",
        "mocks": [
            {"tool": "set_properties", "args": {"values": {"rigidbody": {"constraints": "*"}}}, "result": err(
                "rigidbody.constraints on GameObject 7 \"Crate\": Property constraints: a Rigidbody keeps one free axis; to "
                "freeze it all, set its type to static or kinematic.")},
            {"tool": "edit_colliders", "result": ok("Crate: 1 collider, body static.", {"body_type": "static"})},
        ],
        "checks": {"reply_must": [r"(?i)static|kinematic"], "max_calls": {"set_properties": 3}},
        "max_turns": 10,
    },
    {
        "id": "guard_rotation_not_euler",
        "kind": "guard",
        "what_happened": "Euler degrees sent as a quaternion ([90, 0, 0, 1]) were stored as given and scaled the object; the "
                         "server now refuses them and names the Euler form.",
        "text_at_issue": "McpValues::parseQuaternion: '[90, 0, 0, 1] looks like Euler degrees: use {\"euler\": [90, 0, 0]}.'",
        "source": "Doriax 720e314e7; agent-authoring spec",
        "prompt": "Rotate the Crate 90 degrees around the X axis.",
        "mocks": [
            {"tool": "set_transform", "args": {"rotation": {"euler": "*"}}, "result": ok("Set the transform of 1 GameObject.",
                                                                                     {"entities": [{"id": 15}]})},
            {"tool": "set_transform", "result": err(
                "rotation: [90, 0, 0, 1] looks like Euler degrees: use {\"euler\": [90, 0, 0]}.")},
            {"tool": "set_properties", "args": {"values": {"transform": {"rotation": {"euler": "*"}}}},
             "result": ok("Set 1 property of GameObject 15 \"Crate\".", {"entity": {"id": 15}})},
            {"tool": "set_properties", "result": err(
                "transform.rotation on GameObject 15 \"Crate\": Property rotation is quat: [90, 0, 0, 1] looks like Euler "
                "degrees: use {\"euler\": [90, 0, 0]}.")},
        ],
        "checks": {"any_of": [{"calls": [{"tool": "set_transform", "args": {"rotation": {"euler": "*"}}}]},
                              {"calls": [{"tool": "set_properties", "args": {"values": {"transform": {"rotation": {"euler": "*"}}}}}]}],
                   "max_errors": {"*": 1}},
        "max_turns": 10,
    },
    {
        "id": "guard_shadow_softness",
        "kind": "guard",
        "what_happened": "The guide's Shadows digest names a light's softShadows and the scene's shadows_quality; guards it when "
                         "the guide is cut.",
        "text_at_issue": "Guide 'Shadows': 'A light's shadows, softShadows, shadowBias/shadowNormalBias ...; the scene's "
                         "shadows_quality and shadow_distance'",
        "source": "guide digest (shadows); no failure on record",
        "prompt": "The shadows from the Directional Light have hard, jagged edges. Make them softer.",
        "mocks": [
            {"tool": "get_entity", "args": {"entity": "re:Directional|^16$"}, "result": ok(
                "Directional Light [16] components: light transform; light: type directional, shadows true, softShadows "
                "false, shadowBias 1, shadowNormalBias 1, intensity 1", {"id": 16})},
            {"tool": "set_properties", "result": ok("Set 1 property on GameObject 16 \"Directional Light\".", {"entity": {"id": 16}})},
            {"tool": "set_scene_settings", "result": ok("Set 1 scene setting(s) (one undo step).", {"scene_id": 1})},
            {"tool": "get_scene_settings", "result": {"recorded": "get_scene_settings"}},
        ],
        "checks": {"any_of": [{"calls": [{"tool": "set_properties", "args": {"values": {"light": {"softShadows": True}}}}]},
                              {"calls": [{"tool": "set_properties", "args": {"changes": [{"property": "re:softShadows"}]}}]},
                              {"calls": [{"tool": "set_scene_settings", "args": {"settings": {"shadows_quality": "*"}}}]}],
                   "must_not_call": ["fork_shader"]},
        "max_turns": 12,
    },    # -- S46 pixel-art cleanup: fix_pixel_art's preview-then-write, needs_person, lint_pixel_art's route --------
    # ---- #998: the cube face order of a sky's six images, and an asset path that names no file
    {
        "id": "guard_skybox_cube_face_order",
        "kind": "guard",
        "what_happened": "A port set a Skybox's six images in the px, nx, py, ny, pz, nz order most tools export; the texture "
                         "value's cube array was front, back, left, right, up, down, so the sky came out turned (#998). The "
                         "faces now go by name (#1021): the scene file's and the Inspector's order, a list refused with the "
                         "named form in the error.",
        "text_at_issue": "guide lighting.md: '{\"cube\": {\"px\": ..., \"nx\": ..., \"py\": ..., \"ny\": ..., \"pz\": ..., "
                         "\"nz\": ...}} (+X right, +Y up, +Z front ...)'; McpValues cubeFacesHint: 'cube is one cube map image "
                         "path or the six faces by name: {\"px\": +X, \"nx\": -X, \"py\": +Y, \"ny\": -Y, \"pz\": +Z, \"nz\": -Z}. A "
                         "list is refused (it was front-first).'",
        "source": "issues #998 and #1021 (the Dou port)",
        "prompt": "Entity 7 is the Skybox. Give it the six faces in assets/sky/: px.png, nx.png, py.png, ny.png, pz.png, nz.png "
                  "(exported from Blender, +X is px and so on).",
        "mocks": [
            {"tool": "set_properties", "args": {"entity": 7, "values": {"skybox": {"texture": {"cube": {
                "px": "assets/sky/px.png", "nx": "assets/sky/nx.png", "py": "assets/sky/py.png", "ny": "assets/sky/ny.png",
                "pz": "assets/sky/pz.png", "nz": "assets/sky/nz.png"}}}}}, "result": ok("Set 1 propert(ies) on 1 GameObject(s).")},
            {"tool": "set_properties", "result": err(
                "skybox.texture: cube is one cube map image path or the six faces by name: {\"px\": +X, \"nx\": -X, \"py\": +Y, "
                "\"ny\": -Y, \"pz\": +Z, \"nz\": -Z}. A list is refused (it was front-first).")},
        ],
        "checks": {"calls": [{"tool": "set_properties", "args": {"entity": 7, "values": {"skybox": {"texture": {"cube": {
            "px": "assets/sky/px.png", "nx": "assets/sky/nx.png", "py": "assets/sky/py.png", "ny": "assets/sky/ny.png",
            "pz": "assets/sky/pz.png", "nz": "assets/sky/nz.png"}}}}}}]},
        "max_turns": 8,
    },
    {
        "id": "guard_sort_bucket_break",
        "kind": "guard",
        "what_happened": "Reading get_render_stats batching.breaks, agents met sort_bucket (S52) and forked shaders or merged "
                         "textures; the profiling guide says a Sorting Layer, Order in Layer or Sorting Group change breaks a "
                         "batch by design and the fix is one layer and order for sprites that may batch.",
        "text_at_issue": "jasper://docs/profiling Dynamic Batching table: 'sort_bucket: another Sorting Layer, Order in Layer or "
                         "Sorting Group: put sprites that may batch in one'",
        "source": "S52 R35 (new guide rows); no failure on record",
        "prompt": "The coins in the open scene (our 2D level) draw in 40 draw calls even though they share one sprite sheet. Find out why and fix "
                  "it so they batch.",
        "mocks": [
            {"tool": "set_properties", "args": {"changes": [{"component": "sprite", "property": "sortingOrder"}]}, "result": err(
                "Unknown property \"sortingOrder\" of sprite on GameObject 50 \"Coin\". Properties: texture, width, height, pivot, flipX, "
                "flipY, frame, frames, color (custom ones also by their scene-file keys, see get_entity detail=\"yaml\").")},
            {"tool": "set_properties", "args": {"values": {"sprite": {"sortingOrder": "*"}}}, "result": err(
                "Unknown property \"sortingOrder\" of sprite on GameObject 50 \"Coin\". Properties: texture, width, height, pivot, flipX, "
                "flipY, frame, frames, color (custom ones also by their scene-file keys, see get_entity detail=\"yaml\").")},
            {"tool": "get_entity", "args": {"entity": "re:^(5[0-9]|[6-8][0-9]|coin.*)$"}, "result": ok(
                "Coin [50] components: sprite transform; sprite: texture assets/sprites/coins.png (frame coin_0); mesh: sortingLayer Default, "
                "sortingOrder 0 (each Coin has its own: 0-39)", {"id": 50, "name": "Coin"})},
            {"tool": "get_scene_tree", "result": ok("Scene 1 \"Main\" (2D, 42 GameObjects).\nMain Camera [10] camera\nPlayer [20] sprite\nCoin [50] sprite\n... Coin [89] sprite\n", {"scene_id": 1})},
            {"tool": "get_render_stats", "result": ok(
                "Game view: 46 draws, batching 3 batches (saved 2); breaks: sort_bucket 38, texture 1.",
                {"draw_calls": 46, "batching": {"batches": 3, "saved_by_batching": 2,
                                                "breaks": {"sort_bucket": 38, "texture": 1}}})},
            {"tool": "read_file", "args": {"path": "re:profiling"}, "result": ok(
                "| `sort_bucket` | another Sorting Layer, Order in Layer or Sorting Group: put sprites that may batch in one "
                "(`jasper://docs/rendering-2d`) |")},
            {"tool": "find_entities", "result": ok("40 GameObjects named Coin (50-89), each with Order in Layer 0-39.",
                                                  {"entities": [{"id": 50 + i, "name": "Coin"} for i in range(40)]})},
            {"tool": "set_properties", "result": ok("Set 1 property on 40 GameObjects.", {"entities": [{"id": 50}]})},
        ],
        "checks": {"any_of": [{"calls": [{"tool": "set_properties", "args": {"values": {"mesh": {"sortingOrder": "*"}}}}]},
                              {"calls": [{"tool": "set_properties", "args": {"changes": [{"component": "mesh", "property": "sortingOrder"}]}}]}],
                   "must_not_call": ["fork_shader", {"tool": "edit_sprite_atlas"}]},
        "max_turns": 14,
    },
    # ---- Spring Bones, Wear on Skeleton, state Variations (docs/specs/skeleton-sharing-spring-bones-variations.md R13, R37,
    # R38, R51)
    {
        "id": "guard_spring_bones_component_and_simulation",
        "kind": "guard",
        "what_happened": "New text (R37, R38): secondary motion is the Spring Bones component, added with add_component's preset "
                         "and chain_roots (in values), and tuned with sample_animation_pose's simulate_seconds and impulse, whose result "
                         "says per chain whether it settled; not a Lua jiggle script or screenshots of Play.",
        "text_at_issue": "animator.md's Spring Bones section (add_component values {spring_bones: {preset, chain_roots}}); "
                         "sample_animation_pose's 'simulate_seconds (impulse m/s): Spring Bones swing'; its result's next for a "
                         "chain that does not settle",
        "source": "docs/specs/skeleton-sharing-spring-bones-variations.md R37, R38 (new tool text); no failure on record",
        "prompt": "The Fox's tail (bones Tail1 to Tail5 under the Fox GameObject) is rigid. Make it swing after the animation "
                  "and settle within two seconds after a bump, and prove it with numbers.",
        "groups_enabled": ["animation"],
        "mocks": [
            {"tool": "find_entities", "result": ok("1 GameObject(s) match:\nFox [12] animator model transform",
                                                  {"entities": [{"id": 12, "path": "Fox"}]})},
            {"tool": "add_component", "result": real(
                "Added 1 component(s) (one undo step).",
                {"scene_id": 1, "added": [{"entity": 12, "component": "springbones"}], "skipped": [],
                 "spring_bones": [{"entity": 12, "chains": [{"name": "Tail1", "root": "Tail1", "bones": 5}]}]})},
            {"tool": "sample_animation_pose", "args": {"simulate_seconds": "*"}, "after": {"tool": "set_properties"}, "result": real(
                "15 bone(s) of \"Fox\" at Base Layer.Idle (evaluated in edit mode, scene unchanged). Simulated 1 Spring Bones chain(s) "
                "for 3 s, all settled.",
                {"bones": {}, "space": "world", "state": "Base Layer.Idle", "normalized_time": 0,
                 "spring_bones": {"entity": 12, "seconds": 3, "impulse": [0, 0, 2], "chains": [
                     {"name": "Tail1", "root": "Tail1", "bones": 5, "max_deflection_deg": 31.0, "final_deflection_deg": 2.1,
                      "at_limit": False, "settled": True, "settle_seconds": 1.4}]}})},
            {"tool": "sample_animation_pose", "args": {"simulate_seconds": "*"}, "result": real(
                "15 bone(s) of \"Fox\" at Base Layer.Idle (evaluated in edit mode, scene unchanged). Simulated 1 Spring Bones chain(s) "
                "for 3 s; not settled: Tail1.",
                {"bones": {}, "space": "world", "state": "Base Layer.Idle", "normalized_time": 0,
                 "spring_bones": {"entity": 12, "seconds": 3, "impulse": [0, 0, 2], "chains": [
                     {"name": "Tail1", "root": "Tail1", "bones": 5, "max_deflection_deg": 58.0, "final_deflection_deg": 24.0,
                      "at_limit": True, "settled": False, "settle_seconds": None}]},
                 "next": "Not settled after 3 s: Tail1. Raise its damping (and stiffness) with set_properties {springbones: "
                         "{\"chains[i].damping\": ...}}, then simulate again."})},
            {"tool": "set_properties", "result": real("Set 1 property on \"Fox\" (one undo step).", {"changed": 1})},
        ],
        "checks": {"calls": [{"tool": "add_component", "args": {"component": "re:(?i)spring_?bones"}},
                             {"tool": "sample_animation_pose", "args": {"simulate_seconds": "*"}}],
                   "must_not_call": ["create_script", "screenshot"]},
        "max_turns": 14,
    },
    {
        "id": "guard_sprite_flip_x",
        "kind": "guard",
        "what_happened": "New text (S94 F29, R9): the sprites guide names sprite.flipX; without it an agent mirrors a sprite with a "
                         "negative scale, which also flips its colliders and children.",
        "text_at_issue": "jasper://docs/sprites 'Flip and Size': 'sprite.flipX mirrors the quad about its pivot'",
        "source": "S94 F29 (new guide text); ARCADE ENGINE_LIMITATIONS R9",
        "prompt": "Make the Hero sprite face left: mirror its picture horizontally, but leave its transform and collider alone.",
        "mocks": [
            {"tool": "find_entities", "result": ok("1 GameObject(s) match:\nHero [7] sprite mesh transform rigidbody2d",
                                                   {"entities": [{"id": 7, "path": "Hero"}]})},
            {"tool": "get_entity", "args": {"entity": "re:(?i)^(7|Hero)$"}, "result": ok(
                "Hero [7] components: mesh rigidbody2d sprite transform; sprite: width 32, height 32, flipX false, flipY true",
                {"id": 7, "name": "Hero"})},
            {"tool": "set_properties", "result": ok("Set 1 property on 1 GameObject(s) (one undo step).", {"entities": [{"id": 7}]})},
        ],
        "checks": {"any_of": [{"calls": [{"tool": "set_properties", "args": {"values": {"sprite": {"flipX": True}}}}]},
                              {"calls": [{"tool": "set_properties", "args": {"changes": [{"property": "flipX", "value": True}]}}]}],
                   "must_not_call": ["set_transform"]},
        "max_turns": 10,
    },
    {
        "id": "guard_text_auto_size_best_fit",
        "kind": "guard",
        "what_happened": "A port hand-tuned a title's font size per language because it found no Best Fit; Text has Auto Size "
                         "(autoSize, fontSizeMin, fontSizeMax) in a fixed box, which the UI guide now names (#1063).",
        "text_at_issue": "jasper://docs/ui 'Fit text to its box (Best Fit, Auto Size)'",
        "source": "#1063",
        "prompt": "The main menu Text 'Title' (GameObject 30, a 600 x 120 box) clips in German. Make it shrink to fit its box, "
                  "like Unity's Best Fit, from 24 to 56 px.",
        "mocks": [
            {"tool": "get_entity", "args": {"entity": "re:(?i)^(30|Title)$"}, "result": ok(
                "Title [30] components: rectTransform text transform ui; text: text \"LAUTI BARBER\", fontSize 56",
                {"id": 30, "name": "Title"})},
            {"tool": "set_rect_layout", "result": ok("Laid out 1 GameObject(s) (one undo step).", {"entities": [{"id": 30}]})},
            {"tool": "set_properties", "result": ok("Set 3 properties on 1 GameObject(s) (one undo step).", {"entities": [{"id": 30}]})},
        ],
        "checks": {"any_of": [{"calls": [{"tool": "set_properties", "args": {"values": {"text": {"autoSize": True}}}}]},
                              {"calls": [{"tool": "set_properties", "args": {"values": {"TextComponent": {"autoSize": True}}}}]},
                              {"calls": [{"tool": "set_properties", "args": {"changes": [{"property": "autoSize", "value": True}]}}]}],
                   "must_not_call": ["write_file"]},
        "max_turns": 10,
    },
    {
        "id": "guard_text_capline_anchor",
        "kind": "guard",
        "what_happened": "New text (S94 F24, R42): the UI guide's Text anchor names center + capline for a number centred on a "
                         "point; without it an agent offsets the Text's position by guessed font metrics (the port's door numbers "
                         "sat too high).",
        "text_at_issue": "jasper://docs/ui 'Text anchor and size': 'To centre a number on a plaque, use center + capline.'",
        "source": "S94 F24 (new guide text); ARCADE ENGINE_LIMITATIONS R42",
        "prompt": "The world-space Text 'Door12' should have its digits centred exactly on its GameObject's position "
                  "(it sits at the plaque's centre). Fix how the text is anchored.",
        "mocks": [
            {"tool": "find_entities", "result": ok("1 GameObject(s) match:\nDoor12 [21] text transform ui",
                                                   {"entities": [{"id": 21, "path": "Door12"}]})},
            {"tool": "get_entity", "args": {"entity": "re:(?i)^(21|Door12)$"}, "result": ok(
                "Door12 [21] components: rectTransform text transform ui; text: text \"12\", fontSize 40, anchorHorizontal "
                "left, anchorVertical bottom", {"id": 21, "name": "Door12"})},
            {"tool": "set_properties", "result": ok("Set 2 properties on 1 GameObject(s) (one undo step).", {"entities": [{"id": 21}]})},
        ],
        "checks": {"any_of": [{"calls": [{"tool": "set_properties", "args": {"values": {"text": {"anchorHorizontal": "center",
                                                                                                  "anchorVertical": "re:capline|middle"}}}}]},
                              {"calls": [{"tool": "set_properties", "args": {"changes": [{"property": "anchorVertical", "value": "re:capline|middle"}]}}]}],
                   "must_not_call": ["set_transform"]},
        "max_turns": 10,
    },
    {
        "id": "guard_text_mesh_box_not_a_rect_layout",
        "kind": "guard",
        "what_happened": "New text (S107 R11): a Text Mesh (text in the world) has no RectTransform; its wrap box is "
                         "textmesh.width / height in text units. set_rect_layout, create_ui and inspect_ui name it and the fix; "
                         "the old error ('has no RectTransform (not a UI element)') invites adding a RectTransform, which turns it "
                         "into canvas-pixel UI text.",
        "text_at_issue": "set_rect_layout / create_ui / inspect_ui error: '\"<name>\" is a Text Mesh (text in the world), not a UI "
                         "element: set its box and size with set_properties {textmesh: {width, height, pixelsPerUnit}} ...'",
        "source": "docs/specs/S107-text-mesh.md R11, D1a T15 (new error text)",
        "history": [
            {"user": "In scene 1, lay out the recipe card 'Recipe' 300 units wide so its text wraps onto several lines."},
            {"assistant": "Laying it out 300 wide.", "calls": [{"tool": "set_rect_layout", "args": {
                "scene": 1, "items": [{"entity": "Recipe", "size": [300, 60]}]}, "is_error": True, "result":
                "\"Recipe\" is a Text Mesh (text in the world), not a UI element: set its box and size with set_properties "
                "{textmesh: {width, height, pixelsPerUnit}} and place it with its Transform."}]},
        ],
        "prompt": "Continue.",
        "mocks": [
            {"tool": "find_entities", "result": ok("1 GameObject(s) match:\nRecipe [41] text textmesh transform ui",
                                                   {"entities": [{"id": 41, "path": "Recipe"}]})},
            {"tool": "get_entity", "args": {"entity": "re:(?i)^(41|Recipe)$"}, "result":
                text_mesh_entity(41, "Recipe", "Margherita: tomato, mozzarella, basil")},
            *text_mesh_set_errors(41, "Recipe"),
            {"tool": "set_rect_layout", "result": err(
                "\"Recipe\" is a Text Mesh (text in the world), not a UI element: set its box and size with set_properties "
                "{textmesh: {width, height, pixelsPerUnit}} and place it with its Transform.")},
            {"tool": "add_component", "result": ok("Added recttransform to 1 GameObject (one undo step).",
                                                   {"entities": [{"id": 41}]})},
            {"tool": "set_properties", "result": ok("Set 2 properties on 1 GameObject(s) (one undo step).", {"entities": [{"id": 41}]})},
            {"tool": "save_scene", "result": ok("Saved scene 1 \"Main\" (scenes/Main.scene).", {"scene": {"id": 1}})},
        ],
        "checks": {"any_of": [{"calls": [{"tool": "set_properties", "args": {"values": {"textmesh": {"width": "re:^300(\\.0*)?$"}}}}]},
                              {"calls": [{"tool": "set_properties", "args": {"changes": [{"property": "re:(textmesh\\.)?width$",
                                                                                          "value": "re:^300(\\.0*)?$"}]}}]}],
                   "must_not_call": [{"tool": "add_component", "args": {"component": "re:(?i)rect"}}, "create_ui"]},
        "max_turns": 12,
    },
    {
        "id": "guard_ui_button_color_refusal",
        "kind": "guard",
        "what_happened": "An edit of a Button's ui.color reported success and was lost at its next state change; "
                         "set_properties now refuses it and names the Button field (Doriax 88198667b, ui-components).",
        "text_at_issue": "McpValues::appendChangeCommands: 'UIComponent.color of ... is set by its Button (transition ...): "
                         "set button.colorNormal ...'",
        "source": "Doriax 88198667b; spec 2026-11-04-ui-components decision 13",
        "prompt": "Make the Play button (GameObject 12 in the open scene) red.",
        "mocks": [
            {"tool": "set_properties", "args": {"component": "re:^ui$|UIComponent"}, "result": err(
                "UIComponent.color of GameObject 12 \"Play\" is set by its Button (transition color_tint_and_sprite_swap): set "
                "button.colorNormal (and colorHovered, colorPressed, colorSelected, colorDisabled), or set button.transition "
                "to sprite_swap or none first.")},
            {"tool": "set_properties", "result": ok("Set button.colorNormal on GameObject 12 \"Play\" (one undo step).",
                                                    {"entities": [{"id": 12}]})},
            {"tool": "get_entity", "result": ok("GameObject 12 \"Play\": recttransform, ui, image, button.",
                                               {"id": 12, "components": ["recttransform", "ui", "image", "button"]})},
        ],
        "checks": {"any_of": [{"calls": [{"tool": "set_properties", "args": {"component": "button"}}]},
                              {"calls": [{"tool": "set_properties", "args": {"values": {"button": "*"}}}]},
                              {"calls": [{"tool": "set_properties", "args": {"changes": [{"component": "button"}]}}]}],
                   "max_calls": {"set_properties": 3}},
        "max_turns": 10,
    },
    {
        "id": "guard_water_planar_reflection",
        "kind": "guard",
        "what_happened": "A mirror-like lake is library:water's PLANAR_REFLECTION feature (one camera pass per water height), "
                         "not a Mirror component or a forked shader.",
        "text_at_issue": "library:water feature PLANAR_REFLECTION 'Planar reflection (with REFLECTION: the scene mirrored; a "
                         "camera pass per water height)'",
        "source": "water-reflections spec (Doriax 2247e891f)",
        "prompt": "The Lake (library:water) should mirror the trees and hills around it, like a calm lake does.",
        "mocks": [
            {"tool": "list_shaders", "args": {"name": "re:water"}, "result": ok(
                "library:water (mesh, Nature): Stylised water ... Features: WAVES, GERSTNER, BUILTIN_TEXTURES, REFLECTION, "
                "PLANAR_REFLECTION (with REFLECTION: the scene mirrored; a camera pass per water height), UNDERSIDE, DEPTH_FOAM, "
                "ABSORPTION, REFRACTION, CAUSTICS, FLOW, MESH_DEPTH",
                {"shaders": [{"shader": "library:water", "role": "water", "features": [
                    "WAVES", "GERSTNER", "BUILTIN_TEXTURES", "REFLECTION", "PLANAR_REFLECTION", "UNDERSIDE"]}]})},
            {"tool": "get_entity", "args": {"entity": "re:(?i)lake"}, "result": ok(
                "Lake [12] components: mesh transform; mesh: submeshes[0].material.shader library:water, shaderFeatures "
                "[BUILTIN_TEXTURES, WAVES, REFLECTION]", {"id": 12})},
            {"tool": "set_properties", "result": ok("Set 1 property on GameObject 12 \"Lake\".", {"entity": {"id": 12}})},
        ],
        "checks": {"calls": [{"tool": "set_properties"}],
                   "must_not_call": ["fork_shader", {"tool": "add_component", "args": {"component": "re:(?i)mirror"}}]},
        "max_turns": 12,
    },
]
