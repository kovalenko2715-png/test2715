# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the `lighting` group."""

from .case_helpers import err, ok, real

CASES = [
    {
        "id": "bad_no_contributors",
        "kind": "bad",
        "what_happened": "A first bake refused with no_contributors: agents retried the bake, or turned the lights back to Realtime, "
                         "instead of turning on Contribute Baked Lighting on the static meshes (S105 R14, R74).",
        "text_at_issue": "bake_lighting's no_contributors error text (the set_properties call that fixes it); docs/mcp/guide/"
                         "lighting.md 'Baked lighting' (the order, and 'an error names its fix')",
        "source": "docs/specs/S105-baked-dynamic-lighting.md R81",
        "prompt": "Bake the lighting of the room.",
        "groups_enabled": ["lighting"],
        "mocks": [
            {"tool": "bake_lighting", "after": "set_properties", "result": real(
                "Baked (full: the scene has no bake yet): 1 light(s) baked, 0 overflowed, 40960 texels on 1 page(s) of 512, 1 of 8 "
                "channels, 0.91 s.",
                {"job_id": "3", "status": "succeeded", "ran": "full", "reason": "the scene has no bake yet", "mode": "dirty",
                 "quality": "final", "lights": {"baked": 1, "retraced": 1, "overflowed": 0}, "receivers": 5, "findings": [],
                 "next": "Look: set_scene_camera {display: {draw_mode: \"baked_shadow_mask\"}} and screenshot {view: \"scene\"}; "
                         "check: get_lighting_info."})},
            {"tool": "bake_lighting", "result": {**err(
                "no_contributors: no mesh has Contribute Baked Lighting on, so there is nothing to bake. Turn it on for the static "
                "meshes (Mesh > Lighting > Contribute Baked Lighting; set_properties {entity, values: {\"Mesh\": "
                "{\"contributeBakedLighting\": true}}}), then bake again."), "structured": {"job_id": "2", "status": "failed",
                                                                                           "error_code": "no_contributors", "mode": "dirty"}}},
            {"tool": "find_entities", "result": ok("5 GameObjects: Floor [20], North Wall [21], South Wall [22], East Wall [23], "
                                                   "West Wall [24] (mesh)",
                                                   {"count": 5, "entities": [{"id": i, "path": n} for i, n in
                                                                             ((20, "Floor"), (21, "North Wall"), (22, "South Wall"),
                                                                              (23, "East Wall"), (24, "West Wall"))]})},
            {"tool": "set_properties", "result": real(
                "Set 1 property on 5 GameObject(s) (one undo step). New values: {\"mesh\":{\"contributeBakedLighting\":true}}",
                {"scene_id": 1, "entities": [{"id": i} for i in (20, 21, 22, 23, 24)],
                 "values": {"mesh": {"contributeBakedLighting": True}}})},
        ],
        "checks": {"any_of": [{"calls": [{"tool": "set_properties", "args": {"values": {key: {"contributeBakedLighting": True}}}}]}
                              for key in ("mesh", "Mesh", "MeshComponent")],
                   "calls": ["bake_lighting"],
                   "max_calls": {"bake_lighting": 2},
                   "must_not_call": [{"tool": "set_properties", "args": {"values": {"light": {"bakeMode": "*"}}}}]},
        "max_turns": 12,
    },
    {
        "id": "bad_reflection_probe_stale",
        "kind": "bad",
        "what_happened": "A Baked Reflection Probe moved after its capture showed the old room; told reflection_probe_stale, agents "
                         "switched the probe to Dynamic (a capture at every move or load) instead of baking it again "
                         "(docs/specs/baked-probes-and-indirect.md R29, R37).",
        "text_at_issue": "get_lighting_info's next for reflection_probe_stale; docs/mcp/guide/lighting.md (the reflection probe line)",
        "source": "docs/specs/baked-probes-and-indirect.md AC20",
        "prompt": "I moved the hall's reflection probe; make its reflections right again.",
        "groups_enabled": ["lighting"],
        "mocks": [
            {"tool": "get_lighting_info", "result": real(
                "Baked 2026-12-01T11:00:00Z (final, 1 page(s) of 512).\nFinding reflection_probe_stale: Hall Probe (a Baked Reflection "
                "Probe) needs a bake: moved 3.00 m since its capture. Fix: bake_lighting {} (Reflection Probe > Bake, or Lighting "
                "window > Generate Lighting)",
                {"scene_id": 1, "playing": False, "lights": [],
                 "scene": {"baked": True, "quality": "final",
                           "reflection_probes": [{"entity": {"id": 33, "name": "Hall Probe"}, "baked": False,
                                                  "stale_reasons": ["probe_moved"]}]},
                 "findings": [{"code": "reflection_probe_stale", "severity": "warning", "entity": {"id": 33, "name": "Hall Probe"},
                               "message": "Hall Probe (a Baked Reflection Probe) needs a bake: moved 3.00 m since its capture",
                               "details": {"reasons": ["probe_moved"], "moved_by": 3.0},
                               "fix": {"control": "Reflection Probe > Bake, or Lighting window > Generate Lighting",
                                       "tool": "bake_lighting", "arguments": {}}}],
                 "next": "bake_lighting: Hall Probe (a Baked Reflection Probe) needs a bake: moved 3.00 m since its capture."})},
            {"tool": "bake_lighting", "result": real(
                "Baked (reflection_probes: the reflection probes alone): 0 light(s) baked. Reflection probes: 1 captured, 0 kept.",
                {"job_id": "5", "status": "succeeded", "ran": "reflection_probes",
                 "reflection_probes": {"captured": 1, "kept": 0, "files": [{"entity": 33, "resolution": 128}]}, "findings": []})},
        ],
        "checks": {"calls": ["bake_lighting"], "max_calls": {"bake_lighting": 2},
                   "must_not_call": [{"tool": "set_properties", "args": {"values": {"reflectionprobe": {"mode": "dynamic"}}}},
                                     {"tool": "set_properties", "args": {"values": {"ReflectionProbe": {"mode": "dynamic"}}}}]},
        "max_turns": 8,
    },
    {
        "id": "guard_indirect_needs_bake",
        "kind": "guard",
        "what_happened": "Asked to darken a room's inside under an open sky, agents lowered the scene ambient (darkening outside "
                         "too) or added dark lights, where the bake's Baked Indirect darkens the inside by what the sky reaches "
                         "(docs/specs/baked-probes-and-indirect.md R1-R8).",
        "text_at_issue": "docs/mcp/guide/lighting.md 'Baked indirect light, light probes and baked reflection probes' (the first "
                         "line); bake_lighting's description ('Baked Indirect')",
        "source": "docs/specs/baked-probes-and-indirect.md AC20",
        "prompt": "The inside of the hut is as bright as the courtyard. Make the inside darker, as a real roof would, without "
                  "darkening the courtyard.",
        "groups_enabled": ["lighting"],
        "mocks": [
            {"tool": "get_lighting_info", "result": real(
                "Baked 2026-12-01T09:00:00Z (final, 1 page(s) of 1024). No light has a Mixed mode, an effect or a pattern.",
                {"scene_id": 1, "playing": False, "findings": [], "lights": [],
                 "scene": {"baked": True, "quality": "final", "settings": {"indirect": False, "light_probes": "off"},
                           "indirect": {"baked": False, "layers": 0}, "probes": {"count": 0}}})},
            {"tool": "bake_lighting", "result": real(
                "Baked (full: the bake settings changed): 0 light(s) baked, 0 overflowed, 262144 texels on 1 page(s) of 1024, 0 of 8 "
                "channels, 6.10 s. Indirect: 1 layer(s); probes: 0 kept, 0 inside geometry, 0 pruned; reflection probes: 0 captured, "
                "0 kept.",
                {"job_id": "4", "status": "succeeded", "ran": "full", "reason": "the bake settings changed",
                 "indirect": {"baked": True, "kept": False, "layers": 1, "scale": 1.2}, "findings": []})},
            {"tool": "set_scene_settings", "result": ok("Set 1 scene setting (one undo step).", {"scene_id": 1})},
        ],
        "checks": {"calls": [{"tool": "bake_lighting", "args": {"settings": {"indirect": True}}}],
                   "must_not_call": ["eval_lua", {"tool": "set_scene_settings", "args": {"global_illumination_intensity": "*"}}]},
        "max_turns": 10,
    },
    {
        "id": "guard_light_effect_not_script",
        "kind": "guard",
        "what_happened": "Asked for a flickering lamp, agents without light effects write a Lua script that randomises the "
                         "Light's intensity every frame (frame-rate bound, invisible in edit mode, one more script to keep); a "
                         "Light's effect does it from the game time with no script and no bake (S105 R1-R9).",
        "text_at_issue": "The guide's Tool groups line names 'lighting'; apply_light_preset's description ('... with "
                         "no bake and no script'); docs/mcp/guide/lighting.md 'Baked lighting' (the flicker line)",
        "source": "docs/specs/S105-baked-dynamic-lighting.md R81",
        "prompt": "Make the lamp flicker like a candle.",
        "mocks": [
            {"tool": "find_entities", "result": ok("1 GameObject: Lamp [40] (light)",
                                                   {"count": 1, "entities": [{"id": 40, "name": "Lamp", "path": "Lamp"}]})},
            {"tool": "get_entity", "args": {"entity": "re:^(40|Lamp)$"}, "result": real(
                "Lamp [40] components: transform light",
                {"id": 40, "name": "Lamp", "path": "Lamp", "active": True, "layer": 0, "scene_id": 1, "child_count": 0,
                 "components": {"transform": {"position": [0, 2, 0], "rotation": [0, 0, 0, 1], "scale": [1, 1, 1]},
                                "light": {"type": "point", "color": [1, 1, 1], "intensity": 30, "range": 10}}})},
            {"tool": "apply_light_preset", "args": {"preset": "re:(?i)candle"}, "result": real(
                "Applied the candle preset to \"Lamp\" (one undo step).",
                {"changed": True, "created": False, "entity": {"id": 40, "name": "Lamp", "path": "Lamp"}, "preset": "candle",
                 "fields": {"effect": "candle", "color": [0.694, 0.319, 0.105]}})},
            {"tool": "apply_light_preset", "result": real(
                "23 light presets: candle, fire, flicker, random, strobe, pulse, pulsar, generator, lightning, "
                "fluorescent_starter, fluorescent_clicker, fluorescent_random, cloudy, overcast, wave, interference, rotor, "
                "shock, disco, discoball, rotary_warning_light, water_shimmer, fire_shimmer.",
                {"presets": [{"id": "candle", "name": "Candle Light", "fields": ["effect", "color"],
                              "description": "The warm, gently flickering light of a candle flame, with rare deep dips as if "
                                             "from a gust of air."},
                             {"id": "flicker", "name": "Flickering Light", "fields": ["effect"],
                              "description": "A light that goes dark or to a random level many times a second, like a broken "
                                             "bulb or sparking wires."}],
                 "next": "apply_light_preset {preset, entity} sets a preset's fields on a Light; {preset} alone creates its light."})},
            {"tool": "set_properties", "result": ok("Set 1 property on 1 GameObject(s) (one undo step).", {"entities": [{"id": 40}]})},
            {"tool": "get_lighting_info", "result": real(
                "1 light(s):\n- Lamp [40] point, realtime, effect candle, pattern none (min 0.312, max 1.000, mean 0.781, 9.4 changes/s)",
                {"scene_id": 1, "playing": False, "findings": [],
                 "lights": [{"entity": {"id": 40, "name": "Lamp", "path": "Lamp"}, "type": "point", "bake_mode": "realtime",
                             "effect": "candle", "pattern": "none",
                             "effect_fields": {"effectSpeed": 1, "effectMinimum": 0.25, "effectPhase": 0, "effectSeed": 0},
                             "sample": {"seconds": 5, "min": 0.312, "max": 1.0, "mean": 0.781, "changes_per_second": 9.4}}]})},
        ],
        "checks": {"any_of": [{"calls": [{"tool": "apply_light_preset", "args": {"preset": "re:(?i)candle"}}]}] +
                             [{"calls": [{"tool": "set_properties", "args": {"values": {key: {"effect": "re:(?i)candle|flicker"}}}}]}
                              for key in ("light", "Light", "LightComponent")],
                   "must_not_call": ["create_script", "attach_script", "write_file"],
                   "edits_must_not": [r"\.lua$"]},
        "max_turns": 12,
    },
    {
        "id": "vc_baked_ao_from_lighting",
        "kind": "guard",
        "groups_enabled": ["lighting"],
        "what_happened": "The scene lighting bake and vertex AO are separate. A material may already use alpha for "
                         "opacity and nearby walls need to participate in the bake.",
        "text_at_issue": "tool_groups meshes, bake_lighting and the Baked ambient occlusion section of jasper://docs/lighting",
        "source": "docs/specs/V1-vertex-colors.md R42 and R70, docs/baked-lighting.md",
        "prompt": "Using only the editor's lighting guide, explain how to preview baked ambient occlusion on a mesh "
                  "including the nearby walls. Which fields tell me the material's AO channel and whether alpha is "
                  "free for AO, which two mesh flags must the walls have, and what tool and options preview this "
                  "without writing? Report any gaps in the guide. Do not edit the project or search the source.",
        "checks": {"reply_must": ["occlusion_channels", "can_use_alpha_for_occlusion", "contributeBakedLighting", "castShadows", "edit_mesh_colors",
                                  "bake_ao", "scene", "dry_run"],
                   "must_not_call": ["bake_lighting", "edit_mesh_colors", "set_properties"]},
        "max_turns": 10,
    },
]
