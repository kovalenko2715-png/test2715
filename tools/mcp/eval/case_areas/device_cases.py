# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the `device` group."""

from .case_helpers import ok

CASES = [
    {
        "id": "guard_device_simulation",
        "kind": "guard",
        "what_happened": "Seeing a game as a low-end phone renders it needs the Game view's device simulation in Play: the "
                         "editor applies no tier by itself, and the device tools are a hidden group (S56).",
        "text_at_issue": "Guide 'Other areas': 'device tiers (set_device_simulation, then play)'; set_device_simulation's "
                         "description; its result's next",
        "source": "spec S56 R5, R9; no failure on record",
        "prompt": "Show me how the game looks on a low-end phone: take a screenshot of it running at that quality.",
        "mocks": [
            {"tool": "set_device_simulation", "args": {"tier": "low"}, "result": ok(
                "Device simulation set; it applies when Play starts.",
                {"simulation": {"tier": "low", "platform": "mobile", "thermal_state": "device"}, "playing": False,
                 "next": "play {action: \"start\"}, then get_device_info or screenshot"})},
            {"tool": "get_device_info", "result": ok(
                "llvmpipe (LLVM 15.0.7, 256 bits): tier Low (simulated, 5 override(s) in effect); thermal Nominal; Mobile table.",
                {"tier": "low", "tier_applied": True, "tier_source": "simulated", "platform": "mobile",
                 "applied_overrides": [{"setting": "render_scale", "value": 0.5, "source": "tier"}], "playing": True})},
            {"tool": "play", "result": ok("Play started: \"Main\".", {"state": "playing", "scene": {"id": 1, "name": "Main"}})},
            {"tool": "screenshot", "result": ok("Game view 1280x720 (playing).", {"view": "game", "width": 1280, "height": 720})},
        ],
        "checks": {"calls": [{"tool": "set_device_simulation", "args": {"tier": "low"}}, "play", "screenshot"],
                   "must_not_call": ["set_project_settings", "set_scene_settings"], "edits_must_not": [r"project\.yaml$"]},
        "max_turns": 16,
    },
]
