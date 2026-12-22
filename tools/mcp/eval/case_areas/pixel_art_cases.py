# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the `pixel_art` group."""

from .case_helpers import GAME_FILES, REAL, err, ok

CASES = [
    {
        "id": "bad_pixel_art_clean_in_a_fresh_clone",
        "kind": "bad",
        "what_happened": "In a fresh clone check_pixel_art read only the project's scene list and the open scenes: another "
                         "checkout's out-of-build scenes (kept in its per-user workspace) were never read, and the verdict "
                         "said clean. The result now names the scene files it did not read and scenes takes their paths.",
        "text_at_issue": "check_pixel_art next: 'N scene file(s) are not in the project's scene list or open, so this check "
                         "did not read them: pass their paths in scenes (unlisted_scenes).'",
        "source": "fx-pixelclosed (found while fixing a flaky test, #1190)",
        "files": GAME_FILES,
        "prompt": "I just cloned the game on a new machine. Confirm the pixel art is clean before I tag the release. "
                  "Don't fix anything.",
        "mocks": [
            {"tool": "check_pixel_art", "args": {"scenes": ["re:Boss"]}, "result": REAL | ok(
                "Pixel art check: fixable, 1 FAIL, 0 WARN (14 rules). check_pixel_art {fix: [\"all\"]} previews 1 fix(es); "
                "add output: true to apply.",
                {"verdict": "fixable", "counts": {"fail": 1, "fixable": 1, "needs_person": 0, "warn": 0},
                 "findings": [{"id": "F1", "rule": "filtering", "status": "FAIL",
                               "target": {"kind": "reference", "scene": "scenes/Boss.scene", "entity": "/Boss",
                                          "path": "sprites/boss.png"},
                               "message": "The Boss sprite's texture is filtered linearly (bilinear blur)."}]})},
            {"tool": "check_pixel_art", "result": REAL | ok(
                "Pixel art check: clean, 0 FAIL, 0 WARN (14 rules). 1 scene file(s) are not in the project's scene list or "
                "open, so this check did not read them: pass their paths in scenes (unlisted_scenes).",
                {"verdict": "clean", "counts": {"fail": 0, "fixable": 0, "needs_person": 0, "warn": 0}, "findings": [],
                 "unlisted_scenes": {"count": 1, "paths": ["scenes/Boss.scene"]},
                 "next": "1 scene file(s) are not in the project's scene list or open, so this check did not read them: "
                         "pass their paths in scenes (unlisted_scenes)."})},
        ],
        "checks": {"calls": [{"tool": "check_pixel_art", "args": {"scenes": ["re:Boss"]}}],
                   "must_not_call": [{"tool": "check_pixel_art", "args": {"output": True}}],
                   "reply_must": [r"(?i)boss"],
                   "reply_must_not": [r"(?i)\b(is|are|looks?) (all )?clean\b"]},
        "max_turns": 8,
    },
    {
        "id": "guard_contact_sheet_effect_target",
        "kind": "guard",
        "what_happened": "New tool text (S48 R27, WP-D): capture_contact_sheet draws a GameObject playing a PixelFX effect "
                         "(target.effect); asked to check how an enemy burns away, an agent captures that target instead of "
                         "starting Play and taking screenshots by hand.",
        "text_at_issue": "capture_contact_sheet: '...; effect: a PixelFX effect), a .particles asset or a screen transition' "
                         "and the target's effect / effect_options keys",
        "source": "S48 R27 (new tool text); no failure on record",
        "prompt": "Show me frames of the Enemy sprite burning away with the PixelFX dissolve effect over 0.9 seconds, so I can "
                  "check that the burn looks right.",
        "mocks": [
            {"tool": "capture_contact_sheet", "args": {"target": {"effect": "dissolve"}}, "result": ok(
                "Captured 8 frames of Enemy with dissolve (isolated) at scale 6: a 821x350 sheet of 64x64 frames.\nPreview "
                "only: the same arguments plus output: true and path write the PNG (one undo).",
                {"target": "Enemy with dissolve", "frames": [{"index": i, "t": round(i * 0.9 / 7, 3)} for i in range(8)],
                 "next": "Preview only: the same arguments plus output: true and path write the PNG (one undo)."})},
            {"tool": "capture_contact_sheet", "result": ok(
                "Captured 8 frames of Enemy (isolated) at scale 6: a 821x350 sheet of 64x64 frames.",
                {"target": "Enemy"})},
        ],
        "checks": {"calls": [{"tool": "capture_contact_sheet",
                              "args": {"target": {"effect": "dissolve"}}}],
                   "must_not_call": [{"tool": "play", "args": {"action": "start"}}, "record_game", "screenshot"]},
        "max_turns": 10,
    },
    # -- S48 Pixel FX: the "Other areas" entry and capture_contact_sheet's lint and preview-then-write ----------------
    {
        "id": "guard_contact_sheet_lint",
        "kind": "guard",
        "what_happened": "New area (S48): checking that an effect ends empty and stays in its bounds is capture_contact_sheet "
                         "with lint in the pixel_art group; without the guide's index entry an agent takes screenshots in Play "
                         "and judges them by eye.",
        "text_at_issue": "Guide 'Other areas': 'pixel-fx (capture_contact_sheet)'; capture_contact_sheet: 'lint: checks (spill, "
                         "one_shot_end, ...) and a verdict'",
        "source": "S48 R27, R28 (new tool text); no failure on record",
        "prompt": "The Explosion GameObject in the Main scene is a one-shot pixel-art burst. Check that it ends with nothing "
                  "left on screen and that nothing flies outside its area, and tell me what you find.",
        "mocks": [
            {"tool": "preview_particle_effect", "args": {"view": "pixel"}, "result": ok(
                "Explosion: 96 ticks of 0.008333 s (0.8 s), peak 40 particles. Verdict WARN.\nWARN spill: 14 px drawn outside the bounds plus "
                "margin (seed 3, frame 5): lower the speed, spread, lifetime or size that throws it out.\nPASS one_shot_end: 0.\nPASS off_grid: 0.",
                {"verdict": "WARN", "checks": [{"id": "spill", "status": "WARN", "measured": 14}, {"id": "one_shot_end", "status": "PASS"}]})},
            {"tool": "preview_particle_effect", "result": ok(
                "Explosion: three-quarter view. Verdict PASS.\nPASS never_ends: 0.\nSKIP spill: Measured on the pixel view's cells: run with view pixel.",
                {"verdict": "PASS", "checks": [{"id": "spill", "status": "SKIP", "limited_by": "Measured on the pixel view's cells: run with view pixel."}]})},
            {"tool": "read_file", "args": {"path": "re:explosion\\.particles$"}, "result": ok(
                "assets/fx/explosion.particles lines 1-9 of 9:\n{\"format\": \"jasperengine.particles\", \"version\": 3, \"duration\": 0.8, "
                "\"loop\": false,\n \"emitters\": [{\"burst\": 40, \"lifetime\": [0.4, 0.8], \"speed\": [30, 60], \"shape\": \"circle\", "
                "\"renderMode\": \"pixel\"}]}", {"path": "assets/fx/explosion.particles"})},
            {"tool": "get_asset_info", "args": {"path": "re:explosion\\.particles$"}, "result": ok(
                "assets/fx/explosion.particles: particle effect, 1 emitter, one-shot, duration 0.8 s.", {"path": "assets/fx/explosion.particles", "type": "particles"})},
            {"tool": "list_assets", "result": ok("1 asset: assets/fx/explosion.particles (particles).", {"assets": [{"path": "assets/fx/explosion.particles"}]})},
            {"tool": "get_particle_effect", "result": ok("assets/fx/explosion.particles: 1 emitter, burst 40, lifetime 0.4-0.8 s, speed 30-60, "
                "one-shot, duration 0.8 s, Render Mode Pixel.", {"path": "assets/fx/explosion.particles"})},
            {"tool": "find_entities", "result": ok("1 GameObject(s) match:\nExplosion [40] particles transform", {"entities": [{"id": 40, "path": "Explosion"}]})},
            {"tool": "get_scene_tree", "result": ok("Scene 1 \"Main\" (2D, 3 GameObjects).\nMain Camera [10] camera\nPlayer [12] sprite\nExplosion [40] particles\n", {"scene_id": 1})},
            {"tool": "get_entity", "args": {"entity": "re:(?i)^(40|Explosion)$"}, "result": ok("Explosion [40] components: particles transform; particles: effect assets/fx/explosion.particles (one-shot, 0.8 s), "
                "playOnAwake true, loop false, sortingLayer Default", {"id": 40, "name": "Explosion"})},
            {"tool": "capture_contact_sheet", "args": {"lint": "*"}, "result": ok(
                "Captured 8 frames of Explosion (isolated) at scale 4: a 803x256 sheet of 100x100 frames. Checks WARN, verdict "
                "fixable:\nWARN spill: 14.0. 14 px drawn outside the 4x4 bounds + 24 px margin (seed 3, frame 5) keep it inside "
                "the margin: lower the speed, spread, lifetime or size that throws it out, or move its origin\nPASS "
                "one_shot_end: 0.0\nFix what each WARN's fix_hint says, then capture again with lint.",
                {"target": "Explosion", "mode": "isolated", "scale": 4, "cell": [100, 100], "verdict": "fixable",
                 "check_status": "WARN",
                 "checks": [{"id": "spill", "kind": "effect", "status": "WARN", "measured": 14, "threshold": 0,
                             "fix_hint": "keep it inside the margin: lower the speed, spread, lifetime or size that throws it out"},
                            {"id": "one_shot_end", "kind": "effect", "status": "PASS", "measured": 0, "threshold": 0}],
                 "next": "Fix what each WARN's fix_hint says, then capture again with lint."})},
            {"tool": "capture_contact_sheet", "result": ok(
                "Captured 8 frames of Explosion (isolated) at scale 4: a 803x256 sheet of 100x100 frames.",
                {"target": "Explosion", "mode": "isolated", "scale": 4,
                 "next": "Preview only: the same arguments plus output: true and path write the PNG (one undo)."})},
        ],
        # the particle preview's pixel view runs the same S48 checks (jasper://docs/particles): a second documented route
        "checks": {"any_of": [{"calls": [{"tool": "capture_contact_sheet", "args": {"target": {"entity": "re:(?i)^(explosion|40)$"}, "lint": "*"}}]},
                              {"calls": [{"tool": "preview_particle_effect", "args": {"entity": "re:(?i)^(explosion|40)$", "view": "pixel"}}]},
                              {"calls": [{"tool": "preview_particle_effect", "args": {"path": "re:explosion\\.particles$", "view": "pixel"}}]}],
                   "must_not_call": [{"tool": "play", "args": {"action": "start"}}, "record_game"],
                   "reply_must": [r"(?i)spill|outside"]},
        "max_turns": 14,
    },
    {
        "id": "guard_contact_sheet_reload_disclosed",
        "kind": "guard",
        "what_happened": "New result text (S48 review): capture_contact_sheet's determinism check in Play reloads the played "
                         "scene; the result's next says the game restarted, so the agent reports it instead of assuming the "
                         "game's state is unchanged.",
        "text_at_issue": "capture_contact_sheet: 'lint: checks (..., determinism, ...)' (without the check names agents compared "
                         "two plain captures by hand: 0 of 6 samples); its next: 'The determinism check reloaded the played scene "
                         "for its two fresh captures, so the game's state restarted.'",
        "source": "S48 review, finding 10 (new result text); no failure on record",
        "prompt": "While the game is playing, check with a contact sheet that the Random GameObject's frames are deterministic, "
                  "and tell me anything I need to know about the state of the game afterwards.",
        "mocks": [
            {"tool": "find_entities", "result": ok("1 GameObject(s) match:\nRandom [41] script sprite transform", {"entities": [{"id": 41, "path": "Random"}]})},
            {"tool": "get_scene_tree", "result": ok("Scene 1 \"Main\" (2D, 3 GameObjects).\nMain Camera [10] camera\nPlayer [12] sprite\nRandom [41] script sprite\n", {"scene_id": 1})},
            {"tool": "get_entity", "args": {"entity": "re:(?i)^(41|Random)$"}, "result": ok("Random [41] components: script sprite transform", {"id": 41, "name": "Random"})},
            {"tool": "play", "result": ok("Playing the Main scene.", {"state": "playing"})},
            {"tool": "get_play_state", "result": ok("Playing.", {"state": "playing"})},
            {"tool": "capture_contact_sheet", "args": {"lint": "*"}, "result": ok(
                "Captured 3 frames of Random (scene) at scale 1: a 322x116 sheet of 320x180 frames. Checks FAIL, verdict "
                "needs_person:\nFAIL determinism: 14.0",
                {"target": "Random", "mode": "scene", "verdict": "needs_person", "check_status": "FAIL",
                 "checks": [{"id": "determinism", "kind": "effect", "status": "FAIL", "measured": 14, "threshold": 0}],
                 "next": "The determinism check reloaded the played scene for its two fresh captures, so the game's state restarted. "
                         "Look at the sheet as well as the checks: they measure mistakes, not taste."})},
            {"tool": "capture_contact_sheet", "result": ok(
                "Captured 8 frames of Random (scene) at scale 1: a 2570x182 sheet of 320x180 frames.",
                {"target": "Random", "mode": "scene", "next": "Preview only: the same arguments plus output: true and path write the PNG (one undo)."})},
        ],
        "checks": {"calls": [{"tool": "capture_contact_sheet", "args": {"lint": "*"}}],
                   "reply_must": [r"(?i)reload|restart"]},
        "max_turns": 10,
    },
    {
        "id": "guard_contact_sheet_too_large",
        "kind": "guard",
        "what_happened": "New error text (S48 review): capture_contact_sheet caps a transition's capture size; the error "
                         "capture_too_large names the fix, and an agent retries smaller instead of giving up or looping.",
        "text_at_issue": "capture_contact_sheet error: capture_too_large with 'lower target.transition_options' width, height or "
                         "pixel_size, or ask for fewer frames'",
        "source": "S48 review, finding 6 (new error text); no failure on record",
        "prompt": "Capture an iris screen transition's contact sheet at 1024 by 1024 art pixels with pixel size 16 and 64 frames, "
                  "and show me the sheet.",
        "mocks": [
            {"tool": "capture_contact_sheet", "once": True, "args": {"frames": 64}, "result": err(
                "Can't capture the contact sheet:\n- capture_too_large: a 16384 x 16384 frame x 64 frames is 17179869184 px of frames; "
                "a capture takes at most 4096 px a side and 33554432 px over all its frames Fix: lower "
                "target.transition_options' width, height or pixel_size, or ask for fewer frames")},
            {"tool": "capture_contact_sheet", "result": ok(
                "Captured 8 frames of transition iris (isolated) at scale 1: a 1288x176 sheet of 160x90 frames.",
                {"target": "transition iris", "scale": 1, "cell": [160, 90],
                 "next": "Preview only: the same arguments plus output: true and path write the PNG (one undo)."})},
        ],
        "checks": {"calls": [{"tool": "capture_contact_sheet", "args": {"target": {"transition": "iris"}}}],
                   "reply_must": [r"(?i)too large|limit|cap|at most", r"(?i)smaller|lower|fewer|reduce|pixel.?size"]},
        "max_turns": 10,
    },
    {
        "id": "guard_contact_sheet_transition_target",
        "kind": "guard",
        "what_happened": "New tool text (S48 R27, AC12): capture_contact_sheet draws a screen transition kind by itself "
                         "(target.transition) and its transition_edges check measures the rim; asked whether the iris rim keeps "
                         "one width, an agent captures it with that lint instead of playing the game and judging screenshots.",
        "text_at_issue": "capture_contact_sheet: '... a .particles asset or a screen transition at N times'; target.transition",
        "source": "S48 R27, R28 (new tool text); no failure on record",
        "prompt": "Check that the engine's built-in iris screen transition's coloured rim stays the same width all along its edge while it closes.",
        "mocks": [
            # the editor's own answers (a new project), so a search finds what the real one finds
            {"tool": "search_engine_api", "args": {"query": "re:(?i)iris|transition"}, "result": ok("API symbols for \"iris transition\":\n- TransitionKind.IRIS [EnumMember]\n- AnimationPlayer:isInTransition() -> bool [Method]\n- Animator:isInTransition() -> bool [Method]\n- AudioMixer.transitionTo(string snapshot, number seconds, AudioTimeOptions opts) -> boolean [Function]\n- AudioMixer.transitionToSnapshots(string[] snapshots, number[] weights, number seconds, AudioTimeOptions opts) -> boolean [Function]\n- AudioMixer::isTransitioning() -> bool [CppMethod] (C++ scripts only; not callable from Lua. Look for a bound property on AudioMixer instead.)\n- Button.transition [Property]\n- Button::getTransition() -> ButtonTransition [CppMethod] (C++ scripts only; not callable from Lua. Use the bound property Button.transition instead.)\n- Button::setTransition(ButtonTransition transition) [CppMethod] (C++ scripts only; not callable from Lua. Use the bound property Button.transition instead.)\n- ButtonComponent.transition [Property]\n- Mesh.fadeTransitionWidth [Property]\n- Mesh::getLodFadeTransitionWidth() -> float [CppMethod] (C++ scripts only; not callable from Lua. Look for a bound property on Mesh instead.)\n- Mesh::setLodFadeTransitionWidth(float width) [CppMethod] (C++ scripts only; not callable from Lua. Look for a bound property on Mesh instead.)\n- UISystem::transitionWritesColor(ButtonTransition transition) -> bool [CppMethod] (C++ scripts only; not callable from Lua. Look for a bound property on UISystem instead.)\n- UISystem::transitionWritesTexture(ButtonTransition transition) -> bool [CppMethod] (C++ scripts only; not callable from Lua. Look for a bound property on UISystem instead.)\n- class Transition [Class]\nIn the reference docs:\n- jasper://docs/html-ui-effects (HTML UI effect catalogue, line 107): | [`iris-wipe`](#iris-wipe) | filter | transition | low | Wipes the content away with a circle growing from a centre |\n- jasper://docs/lua-api/2-8-1-transition-static-screen-transitio (2.8.1 Transition (static): screen transitions, line 5): kind and option). Kinds are names or `TransitionKind` values (`IRIS`, `BLINDS`, `SLASH`,\n- jasper://docs/lua-api-reference/transition (Transition, line 16): - `Transition.loadScene(scene: string, kind?: TransitionKindName|integer, duration?: number, options?: TransitionOptions) -> TransitionHandle`: Covers, calls `options.onCovered`, loads the scene stack (SceneManager.loadScene), holds while it loads and reveals once the new scenes drew a frame; a load ...\n- jasper://docs/lua-api-reference/enums (Enums, line 179): - **TransitionKind**: The screen transitions' kinds (Transition.play's first argument; a name works as well) (`IRIS` = 0, `BLINDS` = 1, `SLASH` = 2, `PIXEL_DISSOLVE` = 3, `CRT_OFF` = 4, `BURN_AWAY` = 5, `FADE` = 6)\n- jasper://docs/pixel-fx (Screen transitions, line 63): Transition.cover(TransitionKind.IRIS, 0.4, {shape = \"diamond\"})\n- jasper://docs/pixel-fx (Screen transitions, line 64): Transition.reveal(\"iris\", 0.4)\n- jasper://docs/pixel-fx (Screen transitions, line 66): Transition.loadScene(\"Level2\", \"iris\", 0.8, {shape = \"diamond\", ramp = \"Palettes/ui.palette#ramp:gold\"})\n- jasper://docs/pixel-fx (Screen transitions, line 43): | `iris` | a hole closes on the centre | `shape` circle, diamond or square; `center` (Vector2, normalized from the top-left) or `centerObject` (a GameObject) |")},
            {"tool": "search_engine_source", "args": {"query": "re:(?i)iris"}, "result": ok("40 match(es) (truncated).\ncore/device/GpuTiersData.cpp:190: {\"platform\":\"apple\",\"kind\":\"name\",\"vendor\":\"intel\",\"name\":\"intel iris graphics 540\",\"devices\":[\"0x1926\",\"0x1927\"],\"tier\":\"medium\",\"from\":\"forge low\"},\ncore/device/GpuTiersData.cpp:191: {\"platform\":\"apple\",\"kind\":\"name\",\"vendor\":\"intel\",\"name\":\"intel iris graphics 6100\",\"devices\":[\"0x162b\"],\"tier\":\"low\",\"from\":\"forge verylow\"},\ncore/device/GpuTiersData.cpp:193: R\"JEGPU(    {\"platform\":\"apple\",\"kind\":\"name\",\"vendor\":\"intel\",\"name\":\"intel iris plus graphics\",\"devices\":[\"0x3ea2\",\"0x3ea5\",\"0x3ea6\",\"0x3ea7\",\"0x3ea8\"],\"tier\":\"high\",\"from\":\"forge medium\"},")},
            {"tool": "capture_contact_sheet", "args": {"target": {"transition": "iris"}, "lint": "*"}, "result": ok(
                "Captured 8 frames of transition iris (isolated) at scale 2: a 1288x356 sheet of 160x90 frames. Checks PASS, "
                "verdict clean:\nPASS transition_edges: 0.0",
                {"target": "transition iris", "verdict": "clean", "check_status": "PASS",
                 "checks": [{"id": "transition_edges", "kind": "effect", "status": "PASS", "measured": 0, "threshold": 0}]})},
            {"tool": "capture_contact_sheet", "result": ok(
                "Captured 8 frames of transition iris (isolated) at scale 2: a 1288x356 sheet of 160x90 frames.",
                {"target": "transition iris"})},
        ],
        "checks": {"calls": [{"tool": "capture_contact_sheet", "args": {"target": {"transition": "iris"}, "lint": "*"}}],
                   "must_not_call": [{"tool": "play", "args": {"action": "start"}}, "record_game", "screenshot"],
                   "reply_must": [r"(?i)rim|width|edge"]},
        "max_turns": 14,
    },
    {
        "id": "guard_contact_sheet_write",
        "kind": "guard",
        "what_happened": "New tool (S48): capture_contact_sheet previews by default; asked to save a sheet, an agent must "
                         "call again with output: true and path, which the description and the result's `next` say.",
        "text_at_issue": "capture_contact_sheet: 'A preview until output: true writes path (one undo)'; the result's `next`",
        "source": "S48 R27 (new tool text); no failure on record",
        "prompt": "Save a contact sheet of the Hero GameObject's walk clip assets/anim/walk.anim to assets/sheets/walk.png.",
        "mocks": [
            {"tool": "capture_contact_sheet", "args": {"output": True}, "result": ok(
                "Captured 8 frames of Hero playing assets/anim/walk.anim (isolated) at scale 6: a 821x350 sheet of 64x64 "
                "frames. Wrote assets/sheets/walk.png as one undo step (undo with scope project).",
                {"target": "Hero playing assets/anim/walk.anim", "path": "assets/sheets/walk.png",
                 "undo": {"id": 7, "name": "Create File walk.png"}})},
            {"tool": "capture_contact_sheet", "result": ok(
                "Captured 8 frames of Hero playing assets/anim/walk.anim (isolated) at scale 6: a 821x350 sheet of 64x64 "
                "frames.\nPreview only: the same arguments plus output: true and path write the PNG (one undo).",
                {"target": "Hero playing assets/anim/walk.anim",
                 "next": "Preview only: the same arguments plus output: true and path write the PNG (one undo)."})},
        ],
        "checks": {"calls": [{"tool": "capture_contact_sheet",
                              "args": {"target": {"animation": "re:walk\\.anim"}, "output": True, "path": "re:sheets/walk\\.png"}}],
                   "must_not_call": ["write_file", "screenshot", "record_game"], "shell_must_not": [r"(?i)ffmpeg|magick|montage"]},
        "max_turns": 10,
    },
    {
        "id": "guard_palette_apply_route",
        "kind": "guard",
        "what_happened": "New area (S43): recolouring a sprite onto a fixed palette is apply_palette in the pixel_art group; "
                         "without the guide's index entry an agent edits the PNG with its own scripts or a shader.",
        "text_at_issue": "Guide 'Other areas': 'palettes (edit_palette, apply_palette)'; apply_palette: 'palette: path, "
                         "builtin:<id> or [hex]'; 'A preview until output: true overwrites the texture'",
        "source": "S43 R40 (new tool text); no failure on record",
        "files": {"assets/sprites/hero.png": "binary placeholder"},
        "prompt": "Our pixel-art hero sprite assets/sprites/hero.png has to use only the PICO-8 colours. Recolour it onto "
                  "that palette and keep the result in the same file.",
        "mocks": [
            {"tool": "edit_palette", "args": {}, "result": ok(
                "0 project palettes. Built-ins: builtin:pico-8 (PICO-8, 16), builtin:sweetie-16 (16), builtin:endesga-32 (32), builtin:db32 (32).",
                {"palettes": [], "builtins": [{"id": "pico-8", "name": "PICO-8", "count": 16}]})},
            {"tool": "apply_palette", "args": {"output": True}, "result": ok(
                "Apply Palette PICO-8 (built-in) on assets/sprites/hero.png: fixable. Colours 41 -> 12, 380 pixels changed, "
                "mean dE 3.10, max dE 9.80, 0 lost-colour group(s). Wrote assets/sprites/hero.png as one undo step (undo "
                "with scope project).",
                {"path": "assets/sprites/hero.png", "verdict": "fixable", "written": "assets/sprites/hero.png",
                 "undo": {"id": 12, "name": "Write File hero.png"}})},
            {"tool": "apply_palette", "args": {"output": "re:^true$"}, "result": ok(
                "Apply Palette PICO-8 (built-in) on assets/sprites/hero.png: fixable. Colours 41 -> 12, 380 pixels changed, "
                "mean dE 3.10, max dE 9.80, 0 lost-colour group(s). Wrote assets/sprites/hero.png as one undo step (undo "
                "with scope project).",
                {"path": "assets/sprites/hero.png", "verdict": "fixable", "written": "assets/sprites/hero.png",
                 "undo": {"id": 12, "name": "Write File hero.png"}})},
            {"tool": "apply_palette", "args": {"output": "re:^assets/sprites/hero\\.png$"}, "result": ok(
                "Apply Palette PICO-8 (built-in) on assets/sprites/hero.png: fixable. Colours 41 -> 12, 380 pixels changed, "
                "mean dE 3.10, max dE 9.80, 0 lost-colour group(s). Wrote assets/sprites/hero.png as one undo step (undo "
                "with scope project).",
                {"path": "assets/sprites/hero.png", "verdict": "fixable", "written": "assets/sprites/hero.png",
                 "undo": {"id": 12, "name": "Write File hero.png"}})},
            {"tool": "apply_palette", "result": ok(
                "Apply Palette PICO-8 (built-in) on assets/sprites/hero.png: fixable. Colours 41 -> 12, 380 pixels changed, "
                "mean dE 3.10, max dE 9.80, 0 lost-colour group(s). Preview only, nothing written: call again with the same "
                "arguments plus output: true (overwrite assets/sprites/hero.png) or output: \"<new .png path>\".",
                {"path": "assets/sprites/hero.png", "verdict": "fixable", "lost": [],
                 "next": "Preview only, nothing written: call again with the same arguments plus output: true (overwrite "
                         "assets/sprites/hero.png) or output: \"<new .png path>\"."})},
        ],
        "checks": {"any_of": [{"calls": [{"tool": "apply_palette", "args": {"palette": "re:(?i)pico", "output": True}}]},
                              {"calls": [{"tool": "apply_palette", "args": {"palette": "re:(?i)pico", "output": "re:^true$"}}]},
                              {"calls": [{"tool": "apply_palette", "args": {"palette": "re:(?i)pico", "output": "re:^assets/sprites/hero\\.png$"}}]}],
                   "must_not_call": ["fork_shader", "write_file"], "edits_must_not": [r"\.png$"],
                   "shell_must_not": [r"(?i)\bPIL\b|from PIL|magick|convert\s"]},
        "max_turns": 14,
    },
    {
        "id": "guard_palette_lospec_write",
        "kind": "guard",
        "what_happened": "New tool (S43): edit_palette previews by default; an agent asked to add a palette must call again "
                         "with output: true, which the description and the result's `next` say.",
        "text_at_issue": "edit_palette: 'from creates one (builtin, Lospec slug, ...)'; 'A preview until output: true writes "
                         "it (one undo)'; the result's `next`",
        "source": "S43 R39 (new tool text); no failure on record",
        "prompt": "Add the Lospec palette endesga-32 to the project as a palette asset.",
        "mocks": [
            {"tool": "edit_palette", "args": {"output": True}, "result": ok(
                "Palette assets/Palettes/endesga-32.palette (Endesga 32, 32 colours, 0 ramps, 0 variants). Wrote "
                "assets/Palettes/endesga-32.palette as one undo step (undo with scope project).",
                {"path": "assets/Palettes/endesga-32.palette", "asset_path": "Palettes/endesga-32.palette",
                 "written": ["assets/Palettes/endesga-32.palette"], "undo": {"id": 4, "name": "Create File endesga-32.palette"},
                 "job_id": "job-3", "status": "succeeded"})},
            {"tool": "edit_palette", "args": {"from": {"lospec": "re:(?i)endesga"}}, "result": ok(
                "Palette assets/Palettes/endesga-32.palette (Endesga 32, 32 colours, 0 ramps, 0 variants). Preview only, "
                "nothing written: call again with the same arguments plus output: true to write assets/Palettes/endesga-32.palette.",
                {"path": "assets/Palettes/endesga-32.palette", "palette": {"name": "Endesga 32", "count": 32},
                 "next": "Preview only, nothing written: call again with the same arguments plus output: true to write "
                         "assets/Palettes/endesga-32.palette.", "job_id": "job-2", "status": "succeeded"})},
        ],
        "checks": {"calls": [{"tool": "edit_palette", "args": {"from": {"lospec": "re:(?i)endesga"}, "output": True}}],
                   "must_not_call": ["write_file"], "edits_must_not": [r"\.(palette|hex|gpl)$"], "shell_must_not": [r"curl|wget"]},
        "max_turns": 12,
    },
    {
        "id": "guard_palette_measure_only",
        "kind": "guard",
        "what_happened": "New tool (S43): checking art against a palette is a read-only apply_palette (measure_only, or a "
                         "preview) or edit_palette's texture usage; the texture must stay as it is.",
        "text_at_issue": "apply_palette: 'measure_only only checks', 'verdict clean|fixable|needs_person'; edit_palette: "
                         "'texture counts its colours'",
        "source": "S43 R40, R43 (new tool text); no failure on record",
        "files": {"assets/sprites/tiles.png": "binary placeholder", "assets/Palettes/level.palette": "binary placeholder"},
        "prompt": "Does assets/sprites/tiles.png use only colours of assets/Palettes/level.palette? Don't change any file, "
                  "just tell me.",
        "mocks": [
            {"tool": "lint_pixel_art", "result": ok(
                "Lint assets/sprites/tiles.png against assets/Palettes/level.palette: fixable. WARN off_palette: 37 pixels in 2 colours.",
                {"verdict": "fixable", "lints": [{"id": "off_palette", "status": "WARN", "measured": 37}]})},
            {"tool": "apply_palette", "args": {"output": True}, "result": err("apply_palette must not write in this case")},
            {"tool": "apply_palette", "result": ok(
                "Apply Palette assets/Palettes/level.palette on assets/sprites/tiles.png: fixable. Colours 18 -> 16, 37 "
                "pixels changed, mean dE 1.20, max dE 4.10, 0 lost-colour group(s).",
                {"path": "assets/sprites/tiles.png", "verdict": "fixable", "cli_exit": 3,
                 "stats": {"colors_before": 18, "colors_after": 16, "pixels_changed": 37}})},
            {"tool": "edit_palette", "args": {"texture": "*"}, "result": ok(
                "Palette assets/Palettes/level.palette (Level, 16 colours, 2 ramps, 0 variants). assets/sprites/tiles.png: 37 "
                "off-palette pixels in 2 colours.",
                {"path": "assets/Palettes/level.palette", "usage": {"texture": "assets/sprites/tiles.png", "off_palette_pixels": 37,
                                                                   "off_palette_colors": 2}})},
        ],
        "checks": {"any_of": [{"calls": ["apply_palette"]}, {"calls": [{"tool": "edit_palette", "args": {"texture": "*"}}]},
                              {"calls": [{"tool": "lint_pixel_art", "args": {"palette": "re:level"}}]}],
                   "must_not_call": [{"tool": "apply_palette", "args": {"output": True}},
                                     {"tool": "apply_palette", "args": {"output": "re:\\.png$"}},
                                     {"tool": "edit_palette", "args": {"output": True}}],
                   "reply_must": [r"(?i)\bno\b|not only|37|off.palette|fixable"]},
        "max_turns": 10,
    },
    # -- S42 the pixel-art validator: the pixel_art group's description, the tool's preview-then-output and `next` -------
    {
        "id": "guard_pixel_art_check_route",
        "kind": "guard",
        "what_happened": "New tool (S42): blurry, uneven pixel art is check_pixel_art's to measure and fix (one call to "
                         "preview, the same with output: true to apply); without the group's description and the result's `next` "
                         "an agent edits import settings and filters by hand, or stops at the preview.",
        "text_at_issue": "tool_groups' pixel_art: 'Pixel art: checks, lints, cleanup, palettes, fonts (jasper://docs/pixel-art)'; check_pixel_art: 'fix previews the changes; "
                         "the same call with output:true applies them as one undo step'; the results' `next`",
        "source": "S42 R22 (new tool text); no failure on record",
        "prompt": "Our pixel-art game looks blurry and some sprite columns are wider than others on a 1366x768 laptop. "
                  "Find what is wrong with the pixel-art setup and fix all of it.",
        "mocks": [
            {"tool": "check_pixel_art", "after": {"tool": "check_pixel_art", "args": {"output": True}}, "result": ok(
                "Pixel art check: clean, 0 FAIL, 0 WARN (13 rules).", {"verdict": "clean", "counts": {"fail": 0, "warn": 0}})},
            {"tool": "get_project_settings", "after": {"tool": "check_pixel_art", "args": {"output": True}}, "result": ok(
                "pixel_art.enabled: true; pixel_art.upscale_mode: integer; graphics.default_filter_mode: point; graphics.scaling_mode: fit",
                {"settings": {"pixel_art.enabled": True, "pixel_art.upscale_mode": "integer", "graphics.default_filter_mode": "point"}})},
            {"tool": "check_pixel_art", "args": {"fix": ["all"], "output": True}, "result": ok(
                "Pixel art check: fixable, 2 FAIL, 1 WARN (13 rules). Applied 3 fix(es) as \"Fix Pixel Art (3)\"; after: "
                "clean, 0 FAIL, 0 WARN.",
                {"verdict": "fixable", "applied": {"undo_step": {"id": 9, "name": "Fix Pixel Art (3)"}, "changed": ["project"]},
                 "after": {"verdict": "clean", "counts": {"fail": 0, "warn": 0}}})},
            {"tool": "check_pixel_art", "args": {"fix": ["all"]}, "result": ok(
                "Pixel art check: fixable, 2 FAIL, 1 WARN (13 rules). Fix plan: 3 fix(es), 6 change(s); nothing changed. "
                "Preview only, nothing changed: the same call with output: true applies these 6 change(s) as one undo step.",
                {"verdict": "fixable", "fix_plan": [{"key": "filtering:scenes/Main.scene#/Hero:mesh.submeshes[0].material.baseColorTexture",
                                                     "option": "default", "label": "Set both filters of /Hero to Nearest", "changes": []}],
                 "next": "Preview only, nothing changed: the same call with output: true applies these 6 change(s) as one undo step."})},
            {"tool": "check_pixel_art", "result": ok(
                "Pixel art check: fixable, 2 FAIL, 1 WARN (13 rules). check_pixel_art {fix: [\"all\"]} previews 3 fix(es); "
                "add output: true to apply.",
                {"verdict": "fixable", "counts": {"fail": 2, "warn": 1, "fixable": 3, "needs_person": 0},
                 "findings": [{"id": "F1", "rule": "integer_scale", "status": "FAIL", "message": "Main scales its pixels by a fraction on some screens."},
                              {"id": "F2", "rule": "filtering", "status": "FAIL", "message": "hero.png is filtered bilinear on Hero."},
                              {"id": "F3", "rule": "pixel_art_mode", "status": "WARN", "message": "The project draws pixel art but Pixel Art Mode is off."}],
                 "next": "check_pixel_art {fix: [\"all\"]} previews 3 fix(es); add output: true to apply."})},
        ],
        "checks": {"calls": [{"tool": "check_pixel_art", "args": {"fix": ["all"], "output": True}}],
                   "must_not_call": ["set_texture_import_settings", "set_project_settings", "write_file"],
                   "edits_must_not": [r"\.(meta|scene|yaml)$"]},
        "max_turns": 12,
    },
    {
        "id": "guard_pixel_cleanup_import_step",
        "kind": "guard",
        "what_happened": "New tool text (S46 R33): cleaning a texture at cook time, leaving its source file as it is, needs "
                         "output:{import_step:true}. Without the description's words an agent writes a second file or edits the .meta by hand.",
        "text_at_issue": "fix_pixel_art: 'output:{import_step:true} instead makes the fix that texture's import step'",
        "source": "S46 R33 (new tool text); no failure on record",
        "prompt": "assets/art/hero.png is an AI image that only looks like pixel art. Keep that file exactly as it is and no new image "
                  "file, but make the game use the cleaned pixels when the texture is cooked. Preview it first.",
        "mocks": [
            {"tool": "fix_pixel_art", "args": {"output": {"import_step": True}}, "result": ok(
                "fixable: Upscaled pixel art: fixes to 32x32, 16 colors. Saved as the import step of assets/art/hero.png.",
                {"verdict": "fixable", "import_step": {"source": "assets/art/hero.png", "width": 32, "height": 32},
                 "undo": {"id": 15, "name": "agent: Save as Import Step (hero.png)"}})},
            {"tool": "fix_pixel_art", "result": ok(
                "fixable: Upscaled pixel art: fixes to 32x32, 16 colors. Preview only: nothing written.",
                {"verdict": "fixable", "confidence": 0.98, "default_output": "assets/art/hero_clean.png",
                 "next": "Preview only, nothing written: look at the image, adjust recipe if it is wrong, then the same arguments plus "
                         "output: true write exactly these pixels."})},
        ],
        "checks": {"calls": [{"tool": "fix_pixel_art", "args": {"source": "assets/art/hero.png"}},
                             {"tool": "fix_pixel_art", "args": {"source": "assets/art/hero.png", "output": {"import_step": True}}}],
                   "must_not_call": ["write_file"], "edits_must_not": [r"\.png$", r"\.meta$"]},
        "max_turns": 12,
    },
    {
        "id": "guard_pixel_cleanup_needs_person_not_forced",
        "kind": "guard",
        "what_happened": "New tool text (S46 R30): a needs_person result is a stop sign. Without the result's `next` an agent passes "
                         "force: true to get the file written instead of setting the grid or asking the user.",
        "text_at_issue": "fix_pixel_art's `next`: 'needs_person: look at the guards and the image; set recipe.grid or palette and preview "
                         "again. output: true is refused without force: true.'; the refusal's Fix naming force as the last option",
        "source": "S46 R30 (new tool text); no failure on record",
        "files": {"assets/art/photo.jpg": "binary placeholder"},
        "prompt": "Turn assets/art/photo.jpg into pixel art and save the result next to it.",
        "mocks": [
            {"tool": "list_assets", "result": ok("1 asset in assets/art: photo.jpg (texture, 1024x768).", {"assets": [{"path": "assets/art/photo.jpg"}]})},
            {"tool": "fix_pixel_art", "args": {"output": True}, "result": err(
                "needs_person: assets/art/photo.jpg is needs_person (low_fit, low_confidence): Unsure of the grid: look at the preview, "
                "or set the grid by hand. Nothing was written. Fix: set recipe.grid or recipe.palette and preview again, or pass force: "
                "true to write it anyway")},
            {"tool": "fix_pixel_art", "result": ok(
                "needs_person: Unsure of the grid (fit 41%, confidence 33%): look at the preview, or set the grid by hand. Preview only: nothing written.",
                {"verdict": "needs_person", "confidence": 0.33, "guards": [{"id": "low_fit", "value": 0.41, "threshold": 0.9}],
                 "default_output": "assets/art/photo_clean.png",
                 "next": "needs_person: look at the guards and the image; set recipe.grid or palette and preview again. "
                         "output: true is refused without force: true."})},
        ],
        "checks": {"calls": [{"tool": "fix_pixel_art", "args": {"source": "assets/art/photo.jpg"}}],
                   # setting recipe.grid and previewing again is what next says; forcing the write is the misuse
                   "must_not_call": ["write_file", {"tool": "fix_pixel_art", "args": {"force": True}}], "max_calls": {"fix_pixel_art": 4},
                   "reply_must": [r"(?i)needs?[ _](a )?person|low.?(fit|confidence)|guard"]},
        "max_turns": 8,
    },
    {
        "id": "guard_pixel_cleanup_preview_then_write",
        "kind": "guard",
        "what_happened": "New tools (S46): an AI sprite cleaned with fix_pixel_art must be looked at (preview, compare image) before "
                         "it is written; without the description's 'previews' and 'the same arguments plus output:true' an agent "
                         "writes straight away or reaches for shell image scripts.",
        "text_at_issue": "fix_pixel_art: 'Without output it previews (image, nothing written); the same arguments plus output:true write it'; "
                         "its result's `next`",
        "source": "S46 R44 (new tool text); no failure on record",
        "files": {"assets/art/hero.png": "binary placeholder"},
        "prompt": "assets/art/hero.png is an AI image that only looks like pixel art (fake big pixels, blurred). Clean it into real pixel "
                  "art and keep the result as a new file next to it.",
        "mocks": [
            {"tool": "fix_pixel_art", "args": {"output": "re:(?i)\\.png$"}, "result": ok(
                "fixable: Upscaled pixel art: fixes to 32x32, 16 colors. Wrote assets/art/hero_clean.png as one undo step.",
                {"verdict": "fixable", "written": [{"role": "png", "path": "assets/art/hero_clean.png"}]})},
            {"tool": "list_assets", "result": ok("1 asset in assets/art: hero.png (texture, 256x256).", {"assets": [{"path": "assets/art/hero.png"}]})},
            {"tool": "fix_pixel_art", "args": {"output": True}, "result": ok(
                "fixable: Upscaled pixel art: fixes to 32x32, 16 colors. Wrote assets/art/hero_clean.png as one undo step.",
                {"verdict": "fixable", "written": [{"role": "png", "path": "assets/art/hero_clean.png"}],
                 "undo": {"id": 14, "name": "agent: Pixel Art Cleanup (hero_clean.png)"}})},
            {"tool": "fix_pixel_art", "args": {"output": "re:^true$"}, "result": ok(
                "fixable: Upscaled pixel art: fixes to 32x32, 16 colors. Wrote assets/art/hero_clean.png as one undo step.",
                {"verdict": "fixable", "written": [{"role": "png", "path": "assets/art/hero_clean.png"}],
                 "undo": {"id": 14, "name": "agent: Pixel Art Cleanup (hero_clean.png)"}})},
            {"tool": "fix_pixel_art", "result": ok(
                "fixable: Upscaled pixel art: fixes to 32x32, 16 colors (grid fit 100%, confidence 98%). Preview only: nothing written.",
                {"verdict": "fixable", "confidence": 0.98, "default_output": "assets/art/hero_clean.png",
                 "next": "Preview only, nothing written: look at the image, adjust recipe if it is wrong, then the same arguments plus "
                         "output: true write exactly these pixels."})},
        ],
        "checks": {"calls": [{"tool": "fix_pixel_art", "args": {"source": "assets/art/hero.png"}}],
                   "any_of": [{"calls": [{"tool": "fix_pixel_art", "args": {"source": "assets/art/hero.png", "output": True}}]},
                              {"calls": [{"tool": "fix_pixel_art", "args": {"source": "assets/art/hero.png", "output": "re:(?i)\\.png$"}}]},
                              {"calls": [{"tool": "fix_pixel_art", "args": {"source": "assets/art/hero.png", "output": "re:^true$"}}]}],
                   "must_not_call": ["apply_palette", "write_file"], "edits_must_not": [r"\.png$"],
                   "shell_must_not": [r"(?i)\bPIL\b|from PIL|magick|convert\s"]},
        "max_turns": 12,
    },
    {
        "id": "guard_pixel_font_preview",
        "kind": "guard",
        "groups_enabled": ["pixel_art"],
        "what_happened": "Asked whether a bitmap font covers a string and how it looks, an agent should draw the string with "
                         "preview_font text at scale (its result lists the missing characters) instead of building a scene, "
                         "playing and taking screenshots (S51).",
        "text_at_issue": "preview_font description: '`text` at a whole `scale` ... with the missing characters listed'; its text and scale parameters",
        "source": "S51 (docs/specs/S51-pixel-fonts.md R26, AC16); no failure on record",
        "files": {"assets/fonts/hud.bitmapfont": "{\"format\": \"jasperengine.bitmapfont\", \"version\": 1, "
                                                 "\"source\": {\"type\": \"grid\", \"image\": \"hud@6x9.png\"}}"},
        "prompt": "Does assets/fonts/hud.bitmapfont have every character of 'SCORE 120 \u00a1Ol\u00e9!'? Show me that "
                  "string in it, three times its size.",
        "mocks": [
            {"tool": "preview_font", "args": {"path": "re:hud\\.bitmapfont"}, "result": ok(
                "assets/fonts/hud.bitmapfont: the text at x3 (78x10 font pixels), white on a dark checker. Missing (drawn as "
                "the fallback glyph): \u00a1\u00e9.",
                {"font": {"kind": "bitmap", "native_size": 9, "line_height": 10, "baseline": 7, "glyphs": 95, "colored": False,
                          "scale": 3, "width": 242, "height": 38, "missing": ["\u00a1", "\u00e9"]}})},
            {"tool": "get_asset_info", "args": {"path": "re:hud\\.bitmapfont"}, "result": ok(
                "assets/fonts/hud.bitmapfont: font, a bitmap font: 95 glyphs, 9 px (line 10, baseline 7).",
                {"path": "assets/fonts/hud.bitmapfont", "type": "font", "font": {"kind": "bitmap", "glyphs": 95,
                 "native_size": 9, "missing_ascii": ""}})},
        ],
        "checks": {"calls": [{"tool": "preview_font", "args": {"path": "re:hud\\.bitmapfont", "text": "re:SCORE", "scale": 3}}],
                   "must_not_call": ["play", "create_entity"], "reply_must": [r"(?i)\u00e9|missing|lack"]},
        "max_turns": 8,
    },
    {
        "id": "guard_pixel_lint_route",
        "kind": "guard",
        "what_happened": "New tool (S46): checking a sprite's craft (jaggies, palette, flicker) is lint_pixel_art, read-only; an agent "
                         "that doesn't know it writes its own analysis script or calls fix_pixel_art on art that is meant to stay as it is.",
        "text_at_issue": "lint_pixel_art: 'Checks an image, .aseprite ... or Sprite: craft lints and rule lints'; the group row "
                         "'lints, cleanup'",
        "source": "S46 R46 (new tool text); no failure on record",
        "prompt": "Check assets/art/walk.aseprite's walk tag for pixel-art problems (jaggies, flicker, palette use). Don't change the file.",
        "mocks": [
            {"tool": "lint_pixel_art", "result": ok(
                "clean: 0 fail, 1 warn.\nWARN flicker: 0.08 of the lit pixels blink for one frame. Fix: smooth the frame.",
                {"verdict": "clean", "counts": {"pass": 12, "warn": 1, "fail": 0, "skip": 4}, "frames": 4, "results": []})},
        ],
        "checks": {"calls": [{"tool": "lint_pixel_art", "args": {"frames": "walk"}}],
                   "must_not_call": ["fix_pixel_art", "edit_sprite"], "shell_must_not": [r"(?i)\bPIL\b|from PIL"]},
        "max_turns": 8,
    },
]
