# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the `vcs` group."""

from .case_helpers import GAME_FILES, ok

CASES = [
    {
        "id": "guard_code_editor_unsaved_diff",
        "kind": "guard",
        "what_happened": "New text (code-editor-git): what the user changed in a script they have open with unsaved edits is "
                         "the code editor's buffer (diff_file source editor, the default), which git diff on disk cannot see.",
        "text_at_issue": "diff_file: 'the code editor's unsaved buffer when it has one (source editor), else the file on disk'",
        "source": "docs/superpowers/specs/2026-11-04-code-editor-git-design.md 6.8",
        "files": GAME_FILES,
        "groups_enabled": ["vcs"],
        "prompt": "I have scripts/player.lua open in the editor's code editor with edits I haven't saved yet. What have I "
                  "changed in it since the last commit? Don't modify anything.",
        "mocks": [
            {"tool": "code_editor", "result": ok(
                "1 open file(s), 1 with unsaved edits.",
                {"buffers": [{"path": "scripts/player.lua", "unsaved": True, "cursor_line": 12,
                              "vcs": {"state": "ready", "revision": "HEAD",
                                      "changes": [{"kind": "modified", "lines": [12, 12], "base_lines": [12, 12]}]}}]})},
            {"tool": "diff_file", "result": ok(
                "scripts/player.lua (the code editor's unsaved buffer) against HEAD:\n--- a/scripts/player.lua\n"
                "+++ b/scripts/player.lua\n@@ -10,5 +10,5 @@\n ...\n-    self.speed = 5\n+    self.speed = 9\n ...\n",
                {"path": "scripts/player.lua", "rev": "HEAD", "source": "editor", "unsaved": True,
                 "diff": "-    self.speed = 5\n+    self.speed = 9\n", "truncated": False})},
            {"tool": "get_vcs_status", "result": ok("git main: 0 entries", {"state": "active", "provider": "git", "entries": []})},
        ],
        "shell": [{"match": r"git (diff|status|log)", "output": ""}],
        "checks": {"calls": ["diff_file"], "must_not_call": [{"tool": "code_editor", "args": {"action": "save"}}, "write_file"],
                   "reply_must": [r"(?i)speed|\b9\b"]},
        "max_turns": 10,
    },
]
