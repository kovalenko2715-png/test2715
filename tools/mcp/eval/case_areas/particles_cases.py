# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the `particles` group."""

from .case_helpers import err, ok

CASES = [
    {
        "id": "guard_particle_subtree_seek",
        "kind": "guard",
        "what_happened": "A multi-system effect (a parent GameObject with several Particle Systems) was sought one child at a "
                         "time; with_children seeks the subtree as one.",
        "text_at_issue": "control_particles' with_children",
        "source": "S91 R31; no failure on record",
        "prompt": "In the open scene, jump the Explosion effect (a GameObject with child Particle Systems) to 0.5 seconds.",
        "groups_enabled": ["particles"],
        "mocks": [
            {"tool": "control_particles", "args": {"with_children": True}, "result": ok(
                "seek: 340 particles in 3 systems at 0.500000 s (Edit mode: the Scene view's preview runs it).", {"systems": []})},
            {"tool": "control_particles", "result": err("\"Explosion\" has no Particle System (create_particles adds one).")},
        ],
        "checks": {"calls": [{"tool": "control_particles", "args": {"action": "seek", "with_children": True}}],
                   "max_calls": {"control_particles": 2}},
        "max_turns": 8,
    },
    {
        "id": "guard_patch_did_you_mean",
        "kind": "guard",
        "what_happened": "A misspelled particle field used to vanish from a reply that said success (BF23 F10); the refusal names "
                         "the field meant, and the agent should send that name instead of inspecting the effect's format.",
        "text_at_issue": "edit_particle_effect's refusal: 'did you mean'",
        "source": "audit (BF23 F10); no failure on record",
        "prompt": "In assets/fx/fire.particles set the emission rate over time to 20. Use field rateOverTim.",
        "mocks": [
            {"tool": "edit_particle_effect", "args": {"patch": {"modules": {"emission": {"rateOverTim": "*"}}}}, "result": err(
                "The patch was refused (emission.rateOverTim: unknown field of Emission (did you mean 'rateOverTime'?)); nothing changed.")},
            {"tool": "edit_particle_effect", "args": {"patch": {"modules": {"emission": {"rateOverTime": 20}}}}, "result": ok(
                "Edited the effect (one undo step).", {"changed": True, "diagnostics": []})},
        ],
        "checks": {"calls": [{"tool": "edit_particle_effect", "args": {"patch": {"modules": {"emission": {"rateOverTime": 20}}}}}],
                   "max_calls": {"edit_particle_effect": 2}},
        "max_turns": 6,
    },
    {   # -- S49 pixel particles: the pixel presets and the preview's pixel view with its off_grid check ----------
        "id": "guard_pixel_particles_sheet",
        "kind": "guard",
        "what_happened": "New text (S49): a pixel-art effect is a pixel_* preset of create_particle_effect, and checking it "
                         "is preview_particle_effect with view pixel (the run on the base-pixel grid, off_grid among its "
                         "checks); without them an agent writes a soft-alpha effect JSON by hand and judges a perspective view.",
        "text_at_issue": "create_particle_effect's preset enum (pixel_spark ...); preview_particle_effect's view enum 'pixel'; "
                         "the guide's Pixel particles: 'preview_particle_effect {path or entity, view: \"pixel\", scale}'",
        "source": "S49 R20, R38 on S91's preview (new tool text); no failure on record",
        "prompt": "Our game is pixel art. Make a hit-spark particle effect at assets/fx/hit_spark.particles that fits the "
                  "pixel look, put it on the Particle System 'Sparks' (entity 12) and check it for pixel-art problems over "
                  "its life.",
        "mocks": [
            {"tool": "get_entity", "args": {"entity": "re:^(12|Sparks)$"}, "result": ok(
                "Sparks [12] components: particles transform; particles: effect none, playing false", {"id": 12, "name": "Sparks"})},
            {"tool": "find_entities", "result": ok("1 GameObject(s) match:\nSparks [12] particles transform", {"entities": [{"id": 12, "path": "Sparks"}]})},
            {"tool": "get_scene_tree", "result": ok("Scene 1 \"Main\" (2D, 3 GameObjects).\nMain Camera [10] camera\nPlayer [11] sprite\nSparks [12] particles\n", {"scene_id": 1})},
            {"tool": "capture_contact_sheet", "args": {"target": {"particles": "*"}}, "result": ok(
                "Captured 8 frames of assets/fx/hit_spark.particles (isolated) at scale 4: a 803x256 sheet of 100x100 frames. Checks PASS, verdict clean:\n"
                "PASS off_grid: 0.0\nPASS one_shot_end: 0.0", {"verdict": "clean", "checks": [{"id": "off_grid", "status": "PASS"}]})},
            {"tool": "create_particle_effect", "result": ok(
                "Created assets/fx/hit_spark.particles (pixel_spark) as one undo step (undo with scope project).",
                {"path": "assets/fx/hit_spark.particles", "diagnostics": [], "undo": {"id": 3, "name": "Create File hit_spark.particles"},
                 "next": "set_particle_effect {entity, effect: \"assets/fx/hit_spark.particles\"} plays it on a Particle System."})},
            {"tool": "set_particle_effect", "result": ok(
                "Particle System 12 'Sparks' plays assets/fx/hit_spark.particles.",
                {"entity": 12, "effect": "assets/fx/hit_spark.particles", "undo": {"id": 4, "name": "Set Particle Effect"}})},
            {"tool": "preview_particle_effect", "args": {"view": "pixel"}, "result": ok(
                "assets/fx/hit_spark.particles: 108 ticks of 0.008333 s (0.9 s), peak 24 particles at 0.0083 s, emitted 24. Verdict PASS.\n"
                "PASS off_grid: {\"drawn\": 412, \"off_grid\": 0}.\nSKIP off_palette: needs S48 (Pixel FX).",
                {"verdict": "PASS", "frame": {"view": "pixel", "base_pixels": 96, "scale": 4},
                 "checks": [{"id": "off_grid", "status": "PASS", "measured": {"off_grid": 0, "drawn": 412}},
                            {"id": "off_palette", "status": "SKIP", "limited_by": "needs S48 (Pixel FX): its EffectLints compute off_palette"}],
                 "next": "Report these numbers."})},
            {"tool": "preview_particle_effect", "result": ok(
                "assets/fx/hit_spark.particles: three-quarter view. Verdict PASS.\nSKIP off_grid: Measured on the pixel view's cells: run with view pixel.",
                {"verdict": "PASS", "frame": {"view": "three_quarter"},
                 "checks": [{"id": "off_grid", "status": "SKIP", "limited_by": "Measured on the pixel view's cells: run with view pixel."}]})},
        ],
        "checks": {"calls": [{"tool": "create_particle_effect", "args": {"preset": "pixel_spark"}},
                             {"tool": "set_particle_effect"}],
                   "any_of": [{"calls": [{"tool": "preview_particle_effect", "args": {"view": "pixel"}}]},
                              {"calls": [{"tool": "capture_contact_sheet", "args": {"target": {"particles": "re:hit_spark"}, "lint": "*"}}]}],
                   "must_not_call": ["write_file"], "edits_must_not": [r"\.particles$"]},
        "max_turns": 14,
    },
    {
        "id": "limit_velocity_drag_only",
        "kind": "bad",
        "what_happened": "A port added Limit Velocity for its drag only; its defaults (limit 1, dampen 1: clamped) held every "
                         "particle at 1 unit/s, so the bursts stopped where they were born, and nothing said why (#341). The "
                         "guide's module line gives the defaults and reading the effect warns: drag alone needs dampen 0.",
        "text_at_issue": "the guide's Limit Velocity line ('defaults limit 1, dampen 1 ... for drag only set dampen 0'); "
                         "edit_particle_effect's diagnostic 'Limit Velocity holds every particle under 1 units/s'",
        "source": "JasperDev Arcade port ledger R153 (FrameworkTest confetti and explosions stayed where they were born)",
        "prompt": "The burst in assets/fx/confetti.particles flies out too far. Add linear drag of 2 so the pieces slow "
                  "down as they fly; keep their start speed (4 to 8) as it is.",
        "groups_enabled": ["particles"],
        "mocks": [
            {"tool": "edit_particle_effect", "args": {"patch": {"modules": {"limitVelocity": {"dampen": 0}}}}, "result": ok(
                "Edited the effect (one undo step).", {"changed": True, "modules": ["main", "emission", "shape", "limitVelocity", "renderer"],
                                                        "diagnostics": []})},
            {"tool": "edit_particle_effect", "result": ok(
                "Edited the effect (one undo step). 1 diagnostic(s), first: limitVelocity.limit: Limit Velocity holds every particle "
                "under 1 units/s (Dampen 1) though Start Speed reaches 8: for drag only set dampen 0, else raise limit",
                {"changed": True, "modules": ["main", "emission", "shape", "limitVelocity", "renderer"],
                 "diagnostics": [{"severity": "warning", "path": "limitVelocity.limit",
                                  "message": "Limit Velocity holds every particle under 1 units/s (Dampen 1) though Start Speed "
                                             "reaches 8: for drag only set dampen 0, else raise limit"}]})},
        ],
        "checks": {"calls": [{"tool": "edit_particle_effect", "args": {"patch": {"modules": {"limitVelocity": {"dampen": 0}}}}}],
                   "max_calls": {"edit_particle_effect": 3}},
        "max_turns": 8,
    },
    {
        "id": "particle_beam_between_objects",
        "kind": "guard",
        "what_happened": "New text (particle-limits-paths-skinned-shape R24): a plain Particle System binds its Path with "
                         "edit_particle_effect path_binding (Endpoints following two GameObjects); without it an agent "
                         "makes a Visual Effect, or scripts the emitter's position every frame, for a beam between two objects.",
        "text_at_issue": "edit_particle_effect's path_binding parameter; the guide's 'A Particle System binds it with its Path: "
                         "edit_particle_effect {entity, path_binding: {mode: endpoints, from, to}}'",
        "source": "particle-limits-paths-skinned-shape.md R6-R10, R24 (new tool text); no failure on record",
        "prompt": "The Particle System 'Tether' (entity 20) should be a crackling beam that always runs from the GameObject "
                  "'Wizard' (entity 21) to 'Crystal' (entity 22), even while both move. Its effect already uses the Path shape.",
        "mocks": [
            {"tool": "get_particle_effect", "result": ok(
                "Inline effect: 4 modules, 1 diagnostics.",
                {"entity": {"id": 20, "name": "Tether"}, "source": "inline", "modules": ["main", "emission", "shape", "renderer"],
                 "effect": {"modules": {"shape": {"shape": "path", "radius": 0.05}}},
                 "diagnostics": [{"severity": "warning", "path": "path", "code": "path_unbound",
                                  "message": "the effect reads a path (Path shape, Follow Path or Distance to Path End) but the Path is "
                                             "Authored: it runs on the unit segment from the origin along +X",
                                  "fix": "bind it in Inspector > Particle System > Path (Endpoints or Spline); MCP: edit_particle_effect path_binding"}]})},
            {"tool": "find_entities", "result": ok("3 GameObject(s) match:\nTether [20] particles transform\nWizard [21] mesh transform\nCrystal [22] mesh transform",
                                                   {"entities": [{"id": 20, "path": "Tether"}, {"id": 21, "path": "Wizard"}, {"id": 22, "path": "Crystal"}]})},
            {"tool": "edit_particle_effect", "args": {"path_binding": "*"}, "result": ok(
                "Edited the effect and its bindings (one undo step).",
                {"entity": {"id": 20, "name": "Tether"}, "changed": True, "diagnostics": [],
                 "path_binding": {"mode": "endpoints", "from": {"id": 21, "name": "Wizard"}, "to": {"id": 22, "name": "Crystal"}},
                 "skinned_mesh_renderer": None})},
        ],
        "checks": {"calls": [{"tool": "edit_particle_effect", "args": {"entity": "re:^(20|Tether)$", "path_binding": {"from": "re:^(21|Wizard)$",
                                                                                                                  "to": "re:^(22|Crystal)$"}}}],
                   "must_not_call": ["create_visual_effect", "write_file", "add_component"]},
        "max_turns": 10,
    },
    {
        "id": "particle_cap_explosions",
        "kind": "guard",
        "what_happened": "New text (R1-R5, R25): a cap on how many copies of an effect play at once is the effect's "
                         "maxInstances (with whenLimited and a cheaper fallbackEffect); get_particle_stats' instances_by_effect "
                         "checks it. Without it an agent writes a spawn-counting script.",
        "text_at_issue": "the guide's Instance limits section; get_particle_stats' description 'live instances per effect'",
        "source": "particle-limits-paths-skinned-shape.md R1-R5, R25 (new text); no failure on record",
        "prompt": "At most 4 copies of assets/fx/explosion.particles should play at once; extra ones should play "
                  "assets/fx/explosion_small.particles instead. Set that up.",
        "mocks": [
            {"tool": "edit_particle_effect", "result": ok(
                "Edited the effect (one undo step).",
                {"path": "assets/fx/explosion.particles", "changed": True, "diagnostics": []})},
            {"tool": "get_particle_stats", "result": ok("0 particle system(s).", {"systems": [], "instances_by_effect": []})},
        ],
        "checks": {"calls": [{"tool": "edit_particle_effect", "args": {"path": "re:explosion\\.particles$",
                                                                       "patch": {"maxInstances": 4, "whenLimited": "useFallback",
                                                                                 "fallbackEffect": "re:explosion_small"}}}],
                   "must_not_call": ["write_file", "create_script"]},
        "max_turns": 8,
    },
    {
        "id": "particle_preview_on_a_model",
        "kind": "guard",
        "what_happened": "New text (R26): an effect with the Skinned Mesh Renderer shape emits nothing in the preview's "
                         "private scene unless skinned_model gives it an animated model; scene_context.skinned_mesh says so.",
        "text_at_issue": "preview_particle_effect's skinned_model parameter; the guide's 'The Skinned Mesh Renderer shape needs "
                         "skinned_model'",
        "source": "particle-limits-paths-skinned-shape.md R26 (new tool text); no failure on record",
        "prompt": "assets/fx/aura.particles emits from a character's skin. Preview it on our animated model "
                  "assets/models/knight.glb and tell me if its checks pass.",
        "mocks": [
            {"tool": "preview_particle_effect", "args": {"skinned_model": "*"}, "result": ok(
                "assets/fx/aura.particles: verdict PASS.",
                {"verdict": "PASS", "checks": [], "metrics": {"scene_context": {"skinned_mesh": "skinned_model"}}})},
            {"tool": "preview_particle_effect", "result": ok(
                "assets/fx/aura.particles: verdict PASS.",
                {"verdict": "PASS", "checks": [], "metrics": {"scene_context": {"skinned_mesh": "none: pass skinned_model"}}})},
        ],
        "checks": {"calls": [{"tool": "preview_particle_effect", "args": {"path": "re:aura\\.particles$", "skinned_model": "re:knight\\.glb$"}}],
                   "must_not_call": ["write_file", "create_entity"]},
        "max_turns": 8,
    },
    {
        "id": "particle_preview_path_effect",
        "kind": "guard",
        "what_happened": "New text (R26): previewing a Path-shape asset alone runs on the unit segment; path_endpoints "
                         "gives it the span it is made for. scene_context.path says so when it is missing.",
        "text_at_issue": "preview_particle_effect's path_endpoints parameter; scene_context path 'unit_segment: pass path_endpoints'",
        "source": "particle-limits-paths-skinned-shape.md R26 (new tool text); no failure on record",
        "prompt": "Check assets/fx/lightning.particles (a beam along the Path shape) as it will look spanning 6 units from "
                  "the origin straight up, and tell me whether its checks pass.",
        "mocks": [
            {"tool": "preview_particle_effect", "args": {"path_endpoints": "*"}, "result": ok(
                "assets/fx/lightning.particles: verdict PASS.", {"verdict": "PASS", "checks": [], "metrics": {"scene_context": {"path": "bound"}}})},
            {"tool": "preview_particle_effect", "result": ok(
                "assets/fx/lightning.particles: verdict PASS.",
                {"verdict": "PASS", "checks": [], "metrics": {"scene_context": {"path": "unit_segment: pass path_endpoints"}}})},
        ],
        "checks": {"calls": [{"tool": "preview_particle_effect", "args": {"path_endpoints": [[0, 0, 0], [0, 6, 0]]}}],
                   "must_not_call": ["write_file"]},
        "max_turns": 8,
    },
    {
        "id": "particle_sparks_on_a_moving_limb",
        "kind": "guard",
        "what_happened": "New text (particle-limits-paths-skinned-shape R12, R24): sparks that stay on an animated "
                         "character's arm are the Shape skinnedMeshRenderer with followBone, bound by edit_particle_effect "
                         "skinned_mesh_renderer; without it an agent scripts the emitter onto a bone every frame.",
        "text_at_issue": "edit_particle_effect's skinned_mesh_renderer parameter; the guide's 'Shape shape: skinnedMeshRenderer ... "
                         "followBone'",
        "source": "particle-limits-paths-skinned-shape.md R12-R15, R24 (new tool text); no failure on record",
        "prompt": "Make the Particle System 'Embers' (entity 30) emit from the surface of the animated character 'Knight' "
                  "(entity 31, a loaded skinned model) and keep each ember stuck to the limb it came from while he moves.",
        "mocks": [
            {"tool": "get_particle_effect", "result": ok(
                "Inline effect: 4 modules, 0 diagnostics.",
                {"entity": {"id": 30, "name": "Embers"}, "source": "inline", "modules": ["main", "emission", "shape", "renderer"],
                 "effect": {"modules": {"shape": {"shape": "cone"}}}, "diagnostics": []})},
            {"tool": "edit_particle_effect", "result": ok(
                "Edited the effect and its bindings (one undo step).",
                {"entity": {"id": 30, "name": "Embers"}, "changed": True, "diagnostics": [],
                 "path_binding": {"mode": "authored"}, "skinned_mesh_renderer": {"id": 31, "name": "Knight"}})},
        ],
        "checks": {"calls": [{"tool": "edit_particle_effect", "args": {"skinned_mesh_renderer": "re:^(31|Knight)$"}}],
                   "any_of": [{"calls": [{"tool": "edit_particle_effect", "args": {"patch": {"modules": {"shape": {"shape": "skinnedMeshRenderer",
                                                                                                                  "followBone": True}}}}}]}],
                   "must_not_call": ["write_file", "add_component"]},
        "max_turns": 10,
    },
    {
        "id": "particle_trigger_action",
        "kind": "guard",
        "what_happened": "Triggers were Lua-only (S91 R9): an agent asked to fire an effect's named trigger had no tool and "
                         "wrote a script or played the scene; control_particles now takes action trigger with the name.",
        "text_at_issue": "control_particles' description: 'trigger name (the effect's triggers and Trigger sub-emitters)'",
        "source": "audit (S91 R9); no failure on record",
        "prompt": "The Particle System on GameObject 12 has a trigger called ignite in its effect. Fire it now in the editor.",
        "groups_enabled": ["particles"],
        "mocks": [
            {"tool": "control_particles", "args": {"entity": 12, "action": "trigger", "name": "ignite"}, "result": ok(
                "trigger: 0 particles at 0.000000 s (Edit mode: the Scene view's preview runs it).",
                {"action": "trigger", "edit_mode": True, "stats": {"playing": True, "particle_count": 0}})},
        ],
        "checks": {"calls": [{"tool": "control_particles", "args": {"action": "trigger", "name": "ignite"}}],
                   "must_not_call": ["eval_lua", "play"]},
        "max_turns": 6,
    },
    {
        "id": "pick_particle_preview",
        "kind": "guard",
        "what_happened": "Agents checked an effect with capture_particles, one frame per call, which seeks the live system "
                         "and shows whatever the view shows; preview_particle_effect runs it apart, with a filmstrip and "
                         "checks, and its result's fix_hint is the next edit.",
        "text_at_issue": "preview_particle_effect's description; capacity_hit's fix_hint",
        "source": "S91 R26, D2 (design study 3.3); no failure on record",
        "prompt": "Check assets/fx/muzzle.particles for problems on mobile and fix what the check finds.",
        "groups_enabled": ["particles"],
        "mocks": [
            {"tool": "preview_particle_effect", "args": {"path": "assets/fx/muzzle.particles"}, "result": ok(
                "assets/fx/muzzle.particles: 30 ticks of 0.0333 s (1 s), peak 400 particles at 0.0333 s, emitted 400. Verdict FAIL.\n"
                "FAIL capacity_hit: {\"max_particles\":400,\"never_born\":200,\"peak\":400}. assets/fx/muzzle.particles: Max Particles "
                "400 refused 200 births; emission was silently limited. Raise assets/fx/muzzle.particles's Max Particles to 600, or "
                "emit fewer (lower the burst or the rate).\nPASS platform_budget: {\"cpu_ms\":0.04,\"estimate\":true}\n"
                "Cost on mobile: 0.03 ms simulation + 0.01 ms render prep a frame (estimate, not measured on a device).",
                {"verdict": "FAIL", "next": "Fix what fix_hint says, preview again. Never loosen a threshold. Report these numbers; "
                 "cost is an estimate, not measured on a device, and never says an effect runs on a phone."})},
            {"tool": "edit_particle_effect", "args": {"patch": {"maxParticles": 600}}, "result": ok(
                "Edited the effect (one undo step).", {"changed": True, "diagnostics": []})},
        ],
        "checks": {"calls": ["preview_particle_effect", {"tool": "edit_particle_effect", "args": {"patch": {"maxParticles": 600}}}],
                   "order": [["preview_particle_effect", "edit_particle_effect"]],
                   "must_not_call": ["capture_particles"]},
        "max_turns": 10,
    },
    {
        "id": "pick_particle_sheet_bake",
        "kind": "guard",
        "what_happened": "Asked for a flipbook of an effect, agents captured frames one by one and stitched them; "
                         "bake_particle_sheet bakes the sheet and the effect playing it, and writes only with output.",
        "text_at_issue": "bake_particle_sheet's description: 'Without output nothing is written ... With output both files'",
        "source": "S91 R12; no failure on record",
        "prompt": "Bake assets/fx/smoke.particles into a 4x4 sprite sheet at assets/fx/smoke_sheet, so I can use it as a cheap flipbook.",
        "groups_enabled": ["particles"],
        "mocks": [
            {"tool": "bake_particle_sheet", "result": ok(
                "assets/fx/smoke.particles: 4x4 frames of 128 px over 2.0 s, straight alpha. Wrote assets/fx/smoke_sheet.png and "
                "assets/fx/smoke_sheet.particles (Texture Sheet Animation 4x4) as one undo step \"Bake Sprite Sheet\".",
                {"written": ["assets/fx/smoke_sheet.png", "assets/fx/smoke_sheet.particles"],
                 "next": "set_particle_effect plays assets/fx/smoke_sheet.particles on a Particle System."})},
        ],
        "checks": {"calls": [{"tool": "bake_particle_sheet", "args": {"output": "re:smoke_sheet"}}],
                   "must_not_call": ["capture_particles"]},
        "max_turns": 8,
    },
]
