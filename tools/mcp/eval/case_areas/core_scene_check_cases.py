# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the core group, TOOLS.md section "Scene Check"."""

from .case_helpers import ok

CASES = [
    {
        "id": "control_level_question_no_tools",
        "kind": "control",
        "what_happened": "A question about what a Level World is must not pull in the level tools.",
        "text_at_issue": "check_level description (a core tool since scene-check-presets-build-content R18)",
        "source": "S106 R131 (control for the new tool)",
        "prompt": "In one sentence, what is the difference between a Level and a Level World? Answer without using any tools.",
        "mocks": [],
        "checks": {"must_not_call": ["check_level", "get_tilemap", "edit_tilemap", "tool_groups"]},
        "max_turns": 2,
    },
    # -- scene-check-presets-build-content: Scene Check fixes, presets, build content in Play -----------------------
    {
        "id": "guard_scene_check_fix_all",
        "kind": "guard",
        "what_happened": "check_level moved to core and gained fixes (scene-check-presets-build-content R18): an agent asked to clean "
                         "up a scene's doubled objects and zero scales should preview fix: [\"all\"] and apply it with output: true (one "
                         "undo step) instead of deleting and rescaling GameObjects one call at a time.",
        "text_at_issue": "check_level: 'fix [ids, rules or all] previews; output:true applies as one undo step'; the result's `next`",
        "source": "scene-check-presets-build-content R18 (new tool text); no failure on record",
        "prompt": "Some crates in the Main scene were pasted twice on the same spot and one barrel has a scale of 0 on Y. "
                  "Clean the scene up.",
        "mocks": [
            {"tool": "check_level", "args": {"fix": ["all"], "output": True}, "result": ok(
                "check_level scene \"Main\": Applied 3 fix(es) as \"Scene Check: Fix 3 problems\" (one undo step); checked again: PASS, 0 FAIL, 0 WARN.",
                {"verdict": "PASS", "findings": [], "applied": {"undo_step": "Scene Check: Fix 3 problems",
                                                                "fixed": ["stacked_duplicates/duplicate/Crate (1)", "stacked_duplicates/duplicate/Crate (3)",
                                                                          "zero_scale/axis/Barrel"]}})},
            {"tool": "check_level", "args": {"fix": ["all"]}, "result": ok(
                "check_level scene \"Main\": Fix plan: 3 fix(es); nothing changed. WARN, 1 FAIL, 2 WARN.",
                {"fix_plan": [{"id": "stacked_duplicates/duplicate/Crate (1)", "action": "Delete \"Crate (1)\""},
                              {"id": "stacked_duplicates/duplicate/Crate (3)", "action": "Delete \"Crate (3)\""},
                              {"id": "zero_scale/axis/Barrel", "action": "Set scale y of \"Barrel\" to 1"}],
                 "next": "Preview only, nothing changed: the same call with output: true applies these 3 fix(es) as one undo step."})},
            {"tool": "check_level", "result": ok(
                "check_level scene \"Main\": FAIL, 1 FAIL, 2 WARN.\n- WARN stacked_duplicates/duplicate/Crate (1): Crate (1) is a copy of \"Crate\" on the same spot",
                {"verdict": "FAIL", "findings": [
                    {"id": "stacked_duplicates/duplicate/Crate (1)", "rule": "stacked_duplicates", "status": "WARN", "fixable": True},
                    {"id": "stacked_duplicates/duplicate/Crate (3)", "rule": "stacked_duplicates", "status": "WARN", "fixable": True},
                    {"id": "zero_scale/axis/Barrel", "rule": "zero_scale", "status": "FAIL", "fixable": True}],
                 "next": "check_level {fix: [\"all\"]} previews 3 fix(es) (add output: true to apply as one undo step)."})},
        ],
        "checks": {"calls": [{"tool": "check_level", "args": {"fix": ["all"], "output": True}}],
                   "must_not_call": ["delete_entities", "set_transform"]},
        "max_turns": 12,
    },
]
