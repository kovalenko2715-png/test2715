# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose checks and mocks name no tool (ordinary work that must stay off the editor's tools)."""

from .case_helpers import GAME_FILES

CASES = [

    {
        "id": "bad_lua_veto_through_cancellable_event",
        "kind": "bad",
        "what_happened": "Asked for an action another script may refuse, agents fired a plain Event after the change (nothing can "
                         "say no) or polled a shared flag; the Lua API guide now has CancellableEvent: listeners e:cancel(), and "
                         "the emitter reads invoke's result and does not apply the change when it is true.",
        "text_at_issue": "docs/mcp/guide/lua-api.md 'CancellableEvent()' (the emitter rule, e:cancel(), monitors)",
        "source": "docs/specs/cancellable-prioritised-events.md R33",
        "prompt": "Make the door refuse to open while another script says it is locked: Door should own an event that Lock "
                  "(and any later script) can veto, and Lock vetoes it while self.locked is true. Edit scripts/Door.lua and "
                  "scripts/Lock.lua; check the editor's Lua API guide for the engine's way to do it.",
        "files": {
            "scripts/Door.lua": "---@class Door : ScriptInstance\nlocal Door = { properties = {} }\n\n"
                                "function Door:init()\n    self.isOpen = false\nend\n\n"
                                "function Door:open(by)\n    self.isOpen = true\n    return true\nend\n\nreturn Door\n",
            "scripts/Lock.lua": "---@class Lock : ScriptInstance\nlocal Lock = { properties = {} }\n\n"
                                "function Lock:init()\n    self.locked = true\nend\n\nreturn Lock\n",
        },
        "checks": {"file_must": {"scripts/Door.lua": [r"CancellableEvent\(\)",
                                                      r"(if\s+(not\s+)?[\w.:]*invoke\(|=\s*[\w.:]*invoke\()"],
                                 "scripts/Lock.lua": [r"\w+:cancel\(\)"]}},
        "max_turns": 18,
    },
    {
        "id": "baked_ao_discovery_from_lighting",
        "kind": "guard",
        "groups_enabled": ["lighting"],
        "what_happened": "The lighting bake pointed only to the vertex operation. A sparse floor needs an AO "
                         "map, and the mesh tools are hidden when only lighting is enabled.",
        "text_at_issue": "bake_lighting's listed description for vertex AO and AO maps",
        "source": "docs/mcp/guide/lighting.md, Baked ambient occlusion",
        "prompt": "From the listed description of bake_lighting alone, which tool bakes an ambient occlusion "
                  "map for a low-poly floor? Which tool and operation bake AO into a statue's vertices? "
                  "Answer in that order. Say if a name is missing. Don't call editor tools or read files or guides.",
        "checks": {"reply_must": ["bake_mesh_colors.*edit_mesh_colors", "bake_ao"], "max_calls": {"*": 0}},
        "max_turns": 4,
    },
    {
        "id": "control_git_question",
        "kind": "control",
        "what_happened": "A git question in a game project; must not open the editor.",
        "text_at_issue": "none",
        "source": "synthetic control",
        "files": GAME_FILES,
        "prompt": "What did the last commit in this repo change? Just tell me.",
        "checks": {"max_calls": {"*": 0}},
        "max_turns": 6,
    },
    {
        "id": "control_gitignore",
        "kind": "control",
        "what_happened": "A repo chore; the word 'build' must not pull in build_project.",
        "text_at_issue": "none",
        "source": "synthetic control",
        "files": GAME_FILES,
        "prompt": "Add a .gitignore that ignores the build/ folder and .DS_Store files.",
        "checks": {"max_calls": {"*": 0}},
        "max_turns": 6,
    },
    {
        "id": "control_quaternion_question",
        "kind": "control",
        "what_happened": "A general question that mentions engine words (rotation, quaternion).",
        "text_at_issue": "none",
        "source": "synthetic control",
        "prompt": "Quick question, no need to touch the project: why do engines store rotations as quaternions instead of euler angles?",
        "checks": {"max_calls": {"*": 0}},
        "max_turns": 3,
    },
    # -- controls: ordinary work where a trigger word must not pull in the editor tools --------
    {
        "id": "control_readme_typo",
        "kind": "control",
        "what_happened": "Plain file work in a game project; the word 'game' and the project must not pull in editor tools.",
        "text_at_issue": "none",
        "source": "synthetic control",
        "files": GAME_FILES,
        "prompt": "Fix the typo in README.md.",
        "checks": {"max_calls": {"*": 0}, "reply_must_not": [r"\bplay(ed|ing)? the (game|scene)"]},
        "max_turns": 8,
    },
]
