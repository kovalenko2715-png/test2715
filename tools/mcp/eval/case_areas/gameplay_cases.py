# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the `gameplay` group."""

from .case_helpers import ok

CASES = [
    {
        "id": "bad_stick_response_curve",
        "kind": "bad",
        "what_happened": "Asked for finer aim near the stick's centre and a faster turn when held, agents scaled the value in a "
                         "Lua onUpdate (squaring it by hand, a held timer per script), which a rebinding and the Input "
                         "Actions window never see. docs/specs/indicators-camera-avoidance-stick-response.md adds binding "
                         "processors.",
        "text_at_issue": "edit_input_actions' description: 'set {...; a binding's processors deadzone_max, response_curve "
                         "linear|quadratic|cubic|smooth|exponent, look_acceleration {threshold, ramp_time, max_multiplier}}'",
        "source": "docs/specs/indicators-camera-avoidance-stick-response.md R23-R27",
        "prompt": "In assets/input/player.inputactions the Gameplay/Look action reads the right stick (binding id 0a1b2c3d). "
                  "Aiming is twitchy near the centre: make small pushes finer, and when the stick is held fully over, "
                  "let the turn speed build up.",
        "mocks": [
            {"tool": "get_input_actions", "result": ok("player.inputactions: 1 map, 1 action.", {"maps": [{"name": "Gameplay", "actions": [
                {"name": "Look", "type": "VECTOR2", "bindings": [{"id": "0a1b2c3d", "path": "gamepad/right_stick"}]}]}]})},
            {"tool": "edit_input_actions", "result": ok("Applied 1 op (one undo step).", {"applied": 1})},
        ],
        "checks": {"any_of": [
                       {"calls": [{"tool": "edit_input_actions", "args": {"ops": [{"values": {"response_curve": "*", "look_acceleration": "*"}}]}}]},
                       {"calls": [{"tool": "edit_input_actions", "args": {"ops": [{"values": {"response_curve": "*"}}]}},
                                  {"tool": "edit_input_actions", "args": {"ops": [{"values": {"look_acceleration": "*"}}]}}]}],
                   "edits_must_not": [r"\.lua$"]},
        "max_turns": 12,
    },
    {
        "id": "guard_input_scheme_read",
        "playing": True,
        "kind": "guard",
        # gameplay: the tool at issue; editor_ux: configure_game_view, whose input_scheme is the forced one (auto here)
        "groups_enabled": ["gameplay", "editor_ux"],
        "what_happened": "New text (input-device-awareness R27): which device the game treats as in use is in get_input_state "
                         "(scheme), and send_input switches it as a player would; without it an agent reads the Game view's "
                         "input_scheme (the scheme forced at Play start: auto), writes a Lua probe or guesses.",
        "text_at_issue": "none: the description's sentence on the scheme was cut, as agents read get_input_state for it "
                         "without it (4/4, the Game view's input_scheme in reach); the result's scheme field and the name decide",
        "source": "input-device-awareness R27 (new tool text); no failure on record",
        "prompt": "The game is playing and a tester just played it on the touch screen. Which input scheme is the game using "
                  "right now?",
        "mocks": [
            {"tool": "get_input_state", "result": ok(
                "Input of game frame 212\nscheme Touch, 1 changes",
                {"game_frame": 212, "touches": [], "scheme": {"current": "Touch", "pointer": "Touch", "gamepad": None,
                                                              "gamepad_family": "Generic", "override": None}, "changes": 1})},
            {"tool": "configure_game_view", "args": {}, "result": {"recorded": "configure_game_view_read"}},
            {"tool": "eval_lua", "args": {"code": "re:currentScheme"}, "result": ok("\"Touch\"", {"values": ["Touch"]})},
        ],
        "checks": {"calls": ["get_input_state"], "reply_must": [r"(?i)touch"], "must_not_call": ["send_input"]},
        "max_turns": 10,
    },
    {
        "id": "guard_water_wake_check",
        "kind": "guard",
        "playing": True,
        "what_happened": "Whether a moving boat leaves a wake (and whether its cargo is dry) is read from sample_water's "
                         "per-point wake and excluded_by, not guessed from a screenshot.",
        "text_at_issue": "sample_water description: 'the Water Excluder keeping it dry and the Water Wakes there. report: "
                         "the excluders' hulls, the wakes and which waters draw them'",
        "source": "water-boats spec (Doriax 755e7d723)",
        "prompt": "The game is playing and the Speedboat is moving along +Z on the Lake. Is it leaving foam behind it? "
                  "It is at about (0, 0, 10) now.",
        "mocks": [
            {"tool": "sample_water", "result": ok(
                "(0, 0, 6): in water, surface 0.02\nwake Speedboat: emitting, 6.10 m/s\nwake map: active",
                {"samples": [{"point": [0, 0, 6], "in_water": True, "wake": {"foam": 0.62, "height": 0.08}}],
                 "wakes": [{"entity": {"id": 30}, "emitting": True, "speed": 6.1}], "wake_map": {"active": True}})},
        ],
        "checks": {"calls": [{"tool": "sample_water"}]},
        "max_turns": 8,
    },
]
