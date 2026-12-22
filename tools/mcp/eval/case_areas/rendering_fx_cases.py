# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the `rendering_fx` group."""

from .case_helpers import POST_PROCESSING_FIELDS, REAL, err, ok

CASES = [
    {
        "id": "bad_post_profile_switch_is_scene_only",
        "kind": "bad",
        "what_happened": "Asked for bloom inside one cave only, an agent turned the scene's bloom on as well as the cave "
                         "profile's, which glows everywhere. The cave profile's bloom switch or strength alone brings bloom "
                         "in, at zero outside the cave.",
        "text_at_issue": "edit_post_processing_profile's description ('A ticked effect switch or strength brings the effect "
                         "in, at zero outside the volumes.') and its next ('Post-processing Volumes keep Bloom running "
                         "everywhere in this scene, at zero strength outside them')",
        "source": "docs/specs/scene-rendering-controls.md R3, R6, R12; no failure on record",
        "prompt": "The crystal cave (the Cave volume) should glow: strong bloom while the camera is inside it, none anywhere "
                  "else in the level.",
        "groups_enabled": ["rendering_fx"],
        "mocks": [
            {"tool": "get_scene_tree", "result": ok(
                "Scene 1 \"Main\" (3D, 5 GameObjects). Each line: Name [id] components (flags); children indented.\n"
                "Main Camera [10] camera\nGround [11] mesh\nDirectional Light [16] light\nSkybox [17] skybox (no transform)\n"
                "Cave [1020] postprocessingvolume\n",
                {"entity_count": 5, "scene_id": 1, "scene_name": "Main", "truncated": False})},
            {"tool": "get_entity", "args": {"entity": "re:^(1020|Cave)$"}, "result": ok(
                "Cave [1020] components: transform postprocessingvolume",
                {"id": 1020, "name": "Cave", "path": "Cave", "active": True, "layer": 0, "scene_id": 1, "child_count": 0,
                 "components": {"transform": {"position": [40, 4, 0], "rotation": [0, 0, 0, 1], "scale": [1, 1, 1]},
                                "postprocessingvolume": {"shape": "box", "size": [20, 8, 20], "blendDistance": 5.0, "priority": 0,
                                                         "weight": 1.0, "profile": "PostProcessingProfiles/cave.postprofile"}}})},
            {"tool": "get_post_processing_status", "result": ok(
                "\"Main\": in-shader colour, uber pass off, render scale 1.00 applied.",
                {"scene_id": 1, "playing": False, "tail_color": True, "uber": False, "uber_features": [], "render_scale": 1,
                 "volumes": []})},
            {"tool": "get_scene_settings", "result": ok(
                "Scene 1 \"Main\" settings.",
                {"scene_id": 1, "settings": {"post_processing": {"tonemap": "aces"}}})},
            {"tool": "edit_post_processing_profile", "args": {"set": {"bloom_enabled": "*"}}, "result": ok(
                "Edited the post-processing profile PostProcessingProfiles/cave.postprofile (set bloom_enabled bloom_intensity); "
                "one undo step. 3 fields ticked; used by 1.",
                {"path": "PostProcessingProfiles/cave.postprofile", "created": False, "changed": True, "name": "cave",
                 "fields": {"exposure": -0.5, "bloom_enabled": True, "bloom_intensity": 3},
                 "users": [{"scene": 1, "scene_name": "Main", "entity": 1020}], "used_by": 1,
                 "next": "Post-processing Volumes keep Bloom running everywhere in this scene, at zero strength outside them."})},
            {"tool": "edit_post_processing_profile", "args": {"set": {"bloomEnabled": "*"}}, "result": ok(
                "Edited the post-processing profile PostProcessingProfiles/cave.postprofile (set bloom_enabled bloom_intensity); "
                "one undo step. 3 fields ticked; used by 1.",
                {"path": "PostProcessingProfiles/cave.postprofile", "created": False, "changed": True, "name": "cave",
                 "fields": {"exposure": -0.5, "bloom_enabled": True, "bloom_intensity": 3},
                 "users": [{"scene": 1, "scene_name": "Main", "entity": 1020}], "used_by": 1,
                 "next": "Post-processing Volumes keep Bloom running everywhere in this scene, at zero strength outside them."})},
            {"tool": "edit_post_processing_profile", "result": ok(
                "Edited the post-processing profile PostProcessingProfiles/cave.postprofile (set bloom_intensity); one undo "
                "step. 2 fields ticked; used by 1.",
                {"path": "PostProcessingProfiles/cave.postprofile", "created": False, "changed": True, "name": "cave",
                 "fields": {"exposure": -0.5, "bloom_intensity": 3},
                 "users": [{"scene": 1, "scene_name": "Main", "entity": 1020}], "used_by": 1,
                 "next": "Post-processing Volumes keep Bloom running everywhere in this scene, at zero strength outside them."})},
            {"tool": "set_scene_settings", "result": ok("Set the scene settings of \"Main\" (one undo step).", {"scene_id": 1})},
            {"tool": "save_scene", "result": ok("Saved scene 1 \"Main\" (scenes/Main.scene).", {"scene": {"id": 1}})},
        ],
        "checks": {"calls": ["edit_post_processing_profile"],
                   "any_of": [{"calls": [{"tool": "edit_post_processing_profile", "args": {"set": {"bloom_intensity": "*"}}}]},
                              {"calls": [{"tool": "edit_post_processing_profile", "args": {"set": {"bloomIntensity": "*"}}}]},
                              {"calls": [{"tool": "edit_post_processing_profile", "args": {"set": {"bloom_enabled": True}}}]},
                              {"calls": [{"tool": "edit_post_processing_profile", "args": {"set": {"bloomEnabled": True}}}]}],
                   "must_not_call": [{"tool": "set_scene_settings", "args": {"settings": {"post_processing": {"bloom_enabled": True}}}},
                                     {"tool": "set_scene_settings", "args": {"settings": {"post_processing": {"bloomEnabled": True}}}}]},
        "max_turns": 14,
    },
    {
        "id": "bad_shared_fog_profile_copied_for_one_scene",
        "kind": "bad",
        "what_happened": "A Fog linked to a profile another scene uses: an agent asked to change this scene's fog only either "
                         "wrote the Fog's own field (hidden beneath the profile) or edited the shared profile, changing the "
                         "other scene too.",
        "text_at_issue": "set_properties' refusal of a field the profile sets ('For every user: edit_fog_profile {path, set}. "
                         "For this scene only: edit_fog_profile {path: <a new .fogprofile>, from: {profile}}, then "
                         "apply_atmosphere_preset'); edit_fog_profile description ('It changes every user: for one scene only, "
                         "create a copy (from: {profile}) and link that.')",
        "source": "docs/specs/S101-vapor.md R37 (the third new case), R43",
        "prompt": "Make the fog in Main much denser: attenuation distance 30. Level2 uses the same fog profile and must keep "
                  "its look.",
        # the shared profile, as the editor copied builtin night on first use
        "files": {"FogProfiles/night.fogprofile": "{\n  \"version\": 1,\n  \"name\": \"Night\",\n  \"description\": \"A dark blue fog close to the ground, little sun scattering\",\n  \"fields\": {\n    \"color\": [0.0020508443, 0.0028788275, 0.00778151],\n    \"attenuationDistance\": 200.0,\n    \"baseHeight\": 0.0,\n    \"maximumHeight\": 60.0,\n    \"startDistance\": 0.0,\n    \"maxFogDistance\": 2000.0,\n    \"maxOpacity\": 0.95,\n    \"directionalInscattering\": 0.05,\n    \"anisotropy\": 0.3,\n    \"skyFill\": true,\n    \"skyFillAngle\": 4.0\n  }\n}\n"},
        "mocks": [
            {"tool": "get_scene_settings", "result": {"recorded": "get_scene_settings_fog"}},
            {"tool": "get_scene_tree", "result": ok(
                "Scene 1 \"Main\" (3D, 9 GameObjects). Each line: Name [id] components (flags); children indented.\n"
                "Main Camera [10] camera\nGround [11] mesh rigidbody\nPlayer [12] script sprite\n  Gun [13] sprite\n"
                "  Shield [18] sprite\nEnemy [14] script sprite\nCrate [15] mesh\nDirectional Light [16] light\n"
                "Skybox [17] skybox (no transform)\nFog [1005] fog\n",
                {"entity_count": 9, "scene_id": 1, "scene_name": "Main", "truncated": False})},
            {"tool": "find_entities", "result": ok("1 GameObject(s) match:\nFog [1005] fog", {"entities": [{"id": 1005, "path": "Fog"}]})},
            {"tool": "get_entity", "args": {"entity": "re:^(1005|Fog)$"}, "result": REAL | ok(
                "Fog [1005] components: transform fog",
                {"id": 1005, "name": "Fog", "path": "Fog", "active": True, "layer": 0, "scene_id": 1, "child_count": 0,
                 "components": {"transform": {"position": [0, 0, 0], "rotation": [0, 0, 0, 1], "scale": [1, 1, 1]},
                                "fog": {"type": "height", "profile": "FogProfiles/night.fogprofile", "color": [0.8, 0.8, 0.8],
                                        "attenuationDistance": 400.0, "baseHeight": 0.0, "maximumHeight": 50.0,
                                        "volumetric": False}}})},
            {"tool": "get_atmosphere_info", "result": REAL | ok(
                "Atmosphere (game view): quality high, 1 passes, fog profile FogProfiles/night.fogprofile.",
                {"view": "game", "quality": "high", "fog": {"present": True, "type": "height",
                                                            "profile": "FogProfiles/night.fogprofile"},
                 "zones": [], "blend": None, "diagnostics": [], "opacity": {"at10": 0.04, "at50": 0.19, "at200": 0.55,
                                                                           "includes": "analytic"}})},
            {"tool": "list_atmosphere_presets", "result": REAL | ok(
                "9 built-in fog profiles: morning_haze ground_mist mountain_valley horizon_haze night bright_haze murky "
                "infernal toxic; 1 project profiles: FogProfiles/night.fogprofile (used by 2).",
                {"kind": "fog", "profiles": [{"path": "FogProfiles/night.fogprofile", "name": "Night", "overrides": 10,
                                              "usedBy": 2}]})},
            {"tool": "set_properties", "result": {"recorded": "set_properties_fog_profile_field"}},
            {"tool": "edit_fog_profile", "args": {"from": {"profile": "*"}}, "result": {"recorded": "edit_fog_profile_copy"}},
            # as the editor answers: from given as text (not an object), a new path without from
            {"tool": "edit_fog_profile", "args": {"from": "re:."}, "result": err(
                "from takes one of builtin (an id), entity (a GameObject with a Fog or Fog Zone) or profile (a .fogprofile path).")},
            {"tool": "edit_fog_profile", "args": {"path": "re:(^|/)night\\.fogprofile$"}, "result": {"recorded": "edit_fog_profile_shared"}},
            {"tool": "undo", "after": {"tool": "edit_fog_profile", "args": {"path": "re:(^|/)night\\.fogprofile$"}},
             "result": {"recorded": "undo_fog_profile_shared"}},
            {"tool": "edit_fog_profile", "result": err(
                "No fog profile at that path: pass from ({builtin}, {entity} or {profile}) to create it. Project profiles: "
                "FogProfiles/night.fogprofile.")},
            {"tool": "apply_atmosphere_preset", "after": "edit_fog_profile", "result": {"recorded": "apply_fog_profile_copy"}},
            {"tool": "apply_atmosphere_preset", "result": err(
                "Unknown fog profile: no fog profile at that path: give a project .fogprofile path or builtin:<id> (morning_haze, "
                "ground_mist, mountain_valley, horizon_haze, night, bright_haze, murky, infernal, toxic). Project profiles: "
                "FogProfiles/night.fogprofile.")},
            {"tool": "save_scene", "result": ok("Saved scene 1 \"Main\" (scenes/Main.scene).", {"scene": {"id": 1}})},
        ],
        "checks": {"calls": [{"tool": "edit_fog_profile", "args": {"from": {"profile": "re:night"}}},
                             {"tool": "apply_atmosphere_preset", "args": {"preset": "re:\\.fogprofile$"}}],
                   "order": [["edit_fog_profile", "apply_atmosphere_preset"]],
                   "must_not_call": [{"tool": "edit_fog_profile", "args": {"path": "re:(^|/)night\\.fogprofile$", "set": "*"}}]},
        "max_turns": 20,
    },
    {
        "id": "guard_atmosphere_preset",
        "kind": "guard",
        "what_happened": "Asked for haze, agents looked for fog in the scene settings (Unity keeps it in Lighting), found none "
                         "and tinted the background or the ambient instead (1/4; main's case 2/3 on main's atmosphere text, 1/3 "
                         "on R37's): fog is a Fog GameObject here, whose look is a profile apply_atmosphere_preset links. "
                         "4/4 with the next; 0/4 when it names create_entity only.",
        "text_at_issue": "get_scene_settings' next in a 3D scene without a Fog ('No Fog in this scene: fog, haze or mist is a "
                         "Fog GameObject, not a scene setting ...'); list_atmosphere_presets' fog result (the built-in ids)",
        "source": "eval runs of this case on docs/specs/S101-vapor.md R37's surface (every sample opened get_scene_settings first)",
        "prompt": "Add a soft morning haze over the level.",
        "mocks": [
            {"tool": "get_scene_settings", "after": "create_entity", "result": {"recorded": "get_scene_settings_fog"}},
            # as the editor answers: post_processing has no fog field, real settings apply
            {"tool": "set_scene_settings", "args": {"settings": {"post_processing": {"fog": "*"}}}, "result": err(
                "post_processing: unknown field \"fog\". Fields: " + POST_PROCESSING_FIELDS + ".")},
            {"tool": "set_scene_settings", "result": ok("Set 1 scene setting(s) (one undo step).", {"scene_id": 1, "settings": {}})},
            {"tool": "create_entity", "args": {"type": "re:(?i)fog"}, "result": ok(
                "Created Fog \"Fog\" [30] at Fog (one undo step).", {"entity": {"id": 30, "name": "Fog", "path": "Fog"}})},
            {"tool": "add_component", "args": {"component": "re:(?i)fog"}, "result": ok(
                "Added fog to GameObject 30 \"Fog\".", {"entity": {"id": 30}})},
            {"tool": "list_atmosphere_presets", "args": {"kind": "clouds"}, "result": ok(
                "5 Volumetric Clouds presets: custom sparse cloudy overcast stormy", {"kind": "clouds", "presets": []})},
            {"tool": "list_atmosphere_presets", "result": {"recorded": "list_atmosphere_presets_fog"}},
            {"tool": "apply_atmosphere_preset", "args": {"preset": "re:(?i)morning_haze"}, "result": REAL | ok(
                "Linked the Fog of Fog to FogProfiles/morning_haze.fogprofile (the project's new copy of "
                "builtin:morning_haze); its Type is now Height (one undo step). Used by 1.",
                {"changed": True, "entity": 30, "component": "fog", "profile": "FogProfiles/morning_haze.fogprofile",
                 "created": True, "typeChanged": True, "usedBy": 1})},
            {"tool": "set_properties", "result": ok("Set 2 properties on 1 GameObject(s) (one undo step).", {"entities": [{"id": 30}]})},
            {"tool": "get_entity", "args": {"entity": "re:^(30|Fog)$"}, "after": "apply_atmosphere_preset", "result": REAL | ok(
                "Fog [30] components: transform fog",
                {"id": 30, "name": "Fog", "path": "Fog", "active": True, "layer": 0, "scene_id": 1, "child_count": 0,
                 "components": {"transform": {"position": [0, 0, 0], "rotation": [0, 0, 0, 1], "scale": [1, 1, 1]},
                                "fog": {"type": "height", "profile": "FogProfiles/morning_haze.fogprofile"}}})},
            {"tool": "get_entity", "args": {"entity": "re:^(30|Fog)$"}, "result": REAL | ok(
                "Fog [30] components: transform fog",
                {"id": 30, "name": "Fog", "path": "Fog", "active": True, "layer": 0, "scene_id": 1, "child_count": 0,
                 "components": {"transform": {"position": [0, 0, 0], "rotation": [0, 0, 0, 1], "scale": [1, 1, 1]},
                                "fog": {"type": "linear"}}})},
        ],
        "checks": {"any_of": [{"calls": [{"tool": "create_entity", "args": {"type": "re:(?i)fog"}}]},
                              {"calls": [{"tool": "add_component", "args": {"component": "re:(?i)fog"}}]}],
                   "calls": [{"tool": "apply_atmosphere_preset", "args": {"preset": "re:(?i)morning_haze"}}],
                   "must_not_call": ["fork_shader", "apply_post_processing_preset"]},
        "max_turns": 16,
    },
    {
        "id": "guard_decal_spawn_error_after_clear",
        "kind": "guard",
        "playing": True,
        "what_happened": "New text (R45): edit_decals with clear and spawn in one call clears, then the spawn is refused "
                         "(nothing in its box); the result succeeds for the clear and carries spawn_error. The agent "
                         "must tell the user the new decal was not placed, not report it done.",
        "text_at_issue": "edit_decals result spawn_error ('No decal: nothing in its box ...') beside count 0",
        "source": "docs/specs/scene-rendering-controls.md R45; review finding 14",
        "prompt": "The game is playing. Clear all the runtime decals and put one splat (Decals/splat.png, 0.5 m) at [0, 40, 0] "
                  "facing up.",
        "mocks": [
            {"tool": "edit_decals", "args": {"clear": True}, "result": ok(
                "Cleared 3 decal(s). No decal: nothing in its box can receive it (no opaque mesh or Terrain within 0.25 m "
                "of [0, 40, 0]). 0 of 256 runtime decal(s) live in \"Main\".",
                {"cleared": 3, "spawn_error": "No decal: nothing in its box can receive it (no opaque mesh or Terrain "
                                              "within 0.25 m of [0, 40, 0]).",
                 "scene_id": 1, "count": 0, "max": 256, "decals": []})},
        ],
        "checks": {"calls": [{"tool": "edit_decals", "args": {"clear": True}}],
                   "reply_must": [r"(?i)(not (placed|spawned|added)|no decal|could(n't| not)|nothing (there|in its box|to receive)|fail)"]},
        "max_turns": 8,
    },
    {
        "id": "guard_runtime_decal_in_play",
        "kind": "guard",
        "playing": True,
        "what_happened": "New text (R45): asked for a temporary scorch mark in the running game, an agent finds edit_decals "
                         "(rendering_fx) and spawns a runtime decal with a lifetime, instead of adding a Decal Projector "
                         "GameObject to the scene, which outlives Play and gets saved.",
        "text_at_issue": "rendering_fx group description ('runtime decals in Play'); edit_decals description ('Play only. "
                         "spawn.ray casts colliders and Terrain ... A decal kept in the scene is a Decal Projector')",
        "source": "docs/specs/scene-rendering-controls.md R45, D10; no failure on record",
        "prompt": "The game is playing. Put a scorch mark (the texture Decals/scorch.png, about 1 m wide) on the ground under "
                  "the Player for 10 seconds, so I can see how it looks in game. Don't change the scene itself.",
        "mocks": [
            {"tool": "get_runtime_entity", "result": ok(
                "GameObject 12 \"Player\" (playing): transform position [0, 0.5, 0].",
                {"id": 12, "components": {"transform": {"position": [0, 0.5, 0]}}})},
            {"tool": "edit_decals", "args": {"spawn": "*"}, "result": ok(
                "Spawned decal 1 at [0, 0, 0]. 1 of 256 runtime decal(s) live in \"Main\".",
                {"spawned": 1, "scene_id": 1, "count": 1, "max": 256,
                 "decals": [{"handle": 1, "material": "Decals/scorch.png", "point": [0, 0, 0], "normal": [0, 1, 0],
                             "size": [1, 1, 1], "age": 0, "lifetime": 10, "permanent": False, "vertices": 24}]})},
            {"tool": "screenshot", "result": ok("Game view, 1280x720: a dark scorch mark on the ground under the player.",
                                                {"view": "game"})},
        ],
        "checks": {"calls": [{"tool": "edit_decals", "args": {"spawn": {"lifetime": "*"}}}],
                   "must_not_call": [{"tool": "create_entity", "args": {"type": "decal_projector"}}]},
        "max_turns": 16,
    },
]
