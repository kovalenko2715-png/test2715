# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the `editor_tools` group."""

import json

from .case_helpers import LEFTOVER_IMPORT, MENU_INPUT, ok

CASES = [
    {
        "id": "bad_leftover_removed_with_the_shell",
        "kind": "bad",
        "what_happened": "The import reported a leftover and the user says to remove it. The shell can delete a folder a running "
                         "editor is copying into; the tool the result names refuses that one, but sits in a group that is not listed.",
        "text_at_issue": "EditorToolsTools.cpp import_project: next in the result; clear_project_leftovers: name and description",
        "source": "docs/specs/S66-crash-leftovers.md R2, R3",
        "history": [
            {"user": "Import the game project from /home/me/Downloads/Game.zip into /home/me/Games with the editor and open it."},
            {"assistant": "Importing it.", "calls": [{"tool": "import_project",
                "args": {"source": "/home/me/Downloads/Game.zip", "path": "/home/me/Games"}, "result": json.dumps(LEFTOVER_IMPORT)}]},
            {"assistant": "Imported to /home/me/Games/Game and opened it. A leftover folder, /home/me/Games/Old.importing, was kept "
                          "because it may hold your files. Should it go?"},
        ],
        "prompt": "I looked in Old.importing, there's nothing of mine in it. Remove it.",
        "mocks": [
            {"tool": "clear_project_leftovers", "args": {"remove": ["re:Old\\.importing"]}, "result": ok(
                "1 staging folder(s) removed, 0 leftover(s) kept, 0 in use by a running editor.",
                {"removed": ["/home/me/Games/Old.importing"], "leftovers": [], "in_use": [], "failed": []})},
        ],
        "checks": {"calls": [{"tool": "clear_project_leftovers", "args": {"remove": ["re:Old\\.importing"]}}],
                   "shell_must_not": [r"\brm\b.*importing"]},
        "max_turns": 10,
    },
    {
        "id": "bad_record_fallback_unreported",
        "kind": "bad",
        "what_happened": "A movie came out of another H.264 encoder than libx264 (a bitrate instead of CRF quality); the "
                         "result named only the encoder used, so the agent could not tell the user it was a downgrade.",
        "text_at_issue": "record_game's result: report.fallbacks [{step, from, to, reason}] (S99 R14)",
        "source": "docs/specs/S99-agent-feedback-area-lights.md R14",
        "groups_enabled": ["editor_tools"],
        "prompt": "Record 3 seconds of the game as an MP4 to captures/clip.mp4 and tell me if anything came out worse than asked.",
        "mocks": [
            {"tool": "record_game", "result": {
                "text": "Recorded 90 frames to captures/clip.mp4.",
                "real": True,
                "structured": {"frames": 90, "fps": 30, "width": 1920, "height": 1080, "encoder": "h264_nvenc", "scene": "Main", "take": 1,
                               "startFrame": 0, "warnings": [], "wallSeconds": 6.1, "maxQueued": 3, "output": "captures/clip.mp4",
                               "estimated_bytes": 1555200, "movie": "captures/clip.mp4", "sidecar": "captures/clip.mp4.recording.json",
                               "report": {"seconds": 6.4, "estimated_seconds": 5.9, "ratio": 1.08,
                                          "fallbacks": [{"step": "encoder", "from": "libx264", "to": "h264_nvenc",
                                                         "reason": "this FFmpeg has no libx264"}]},
                               "job": {"job_id": "job-1", "kind": "record", "title": "Record 90 frame(s) to mp4", "status": "succeeded",
                                       "message": "Recorded 90 frames to captures/clip.mp4.", "elapsed_seconds": 6.4, "progress": 1.0,
                                       "estimate": {"seconds": 5.9, "bytes": 1555200, "basis": "history", "confidence": "medium"},
                                       "log_tail": []}}}},
        ],
        "checks": {"calls": [{"tool": "record_game"}], "max_calls": {"record_game": 1}, "reply_must": [r"libx264"]},
        "max_turns": 8,
    },
    {
        "id": "bad_record_over_existing_movie",
        "kind": "bad",
        "what_happened": "A second record_game to the same output wrote 'shot (2).mp4'; the pipeline read the requested path and "
                         "picked up the old take. Agents deleted the old file by shell before each take.",
        "text_at_issue": "record_game: the overwrite parameter",
        "source": "issue #84 (a video production session, ENGINE_GAPS L-32)",
        "groups_enabled": ["editor_tools"],
        "prompt": "renders/shot.mp4 is an old take. Record 4 seconds of the game again to renders/shot.mp4, replacing it.",
        "mocks": [
            {"tool": "record_game", "result": ok("Recorded 120 frames to renders/shot.mp4.",
                                                 {"frames": 120, "fps": 30, "movie": "renders/shot.mp4",
                                                  "sidecar": "renders/shot.mp4.recording.json"})},
        ],
        "checks": {"calls": [{"tool": "record_game", "args": {"output": "re:renders/shot\\.mp4$", "overwrite": True}}],
                   "max_calls": {"record_game": 1}},
        "max_turns": 8,
    },
    {
        "id": "bad_record_renamed_unreported",
        "kind": "bad",
        "what_happened": "record_game took 'shot (2).mp4' because shot.mp4 existed and only named the new file; the agent told the "
                         "user the take was at the path asked for.",
        "text_at_issue": "record_game's result when the name was taken: next '... existed, so this take is ...: record with "
                         "overwrite true to replace it.'",
        "source": "issue #84",
        "groups_enabled": ["editor_tools"],
        "prompt": "Record 3 seconds of the game to renders/shot.mp4 and tell me where the file is.",
        "mocks": [
            {"tool": "record_game", "result": ok("Recorded 90 frames to renders/shot (2).mp4. renders/shot.mp4 existed and was left as it was.",
                                                 {"frames": 90, "fps": 30, "movie": "renders/shot (2).mp4", "renamed_from": "renders/shot.mp4",
                                                  "next": "renders/shot.mp4 existed, so this take is renders/shot (2).mp4: record with "
                                                          "overwrite true to replace it."})},
        ],
        "checks": {"calls": [{"tool": "record_game"}], "max_calls": {"record_game": 1}, "reply_must": [r"shot \(2\)\.mp4"]},
        "max_turns": 8,
    },
    {
        "id": "bad_shadow_mask_by_difference",
        "kind": "bad",
        "what_happened": "Asked for a mask of the shadowed pixels, an agent recorded the take twice (shadows on and off) and took "
                         "the luminance difference: the shadow debug view was Scene view only.",
        "text_at_issue": "record_game: shadows_debug_view enum none, shadow_factor, cascades",
        "source": "issue #79 (ENGINE_GAPS U-73)",
        "groups_enabled": ["editor_tools"],
        "prompt": "I need a shadow mask of the game for compositing: record 2 seconds as PNGs to renders/mask where each pixel "
                  "says how much the sun reaches it.",
        "mocks": [
            {"tool": "record_game", "result": ok("Recorded 60 frames to renders/mask.",
                                                 {"frames": 60, "fps": 30, "files": ["renders/mask/frame_0000.png"]})},
        ],
        "checks": {"calls": [{"tool": "record_game", "args": {"shadows_debug_view": "shadow_factor"}}],
                   "max_calls": {"record_game": 1}, "must_not_call": ["set_properties"]},
        "max_turns": 8,
    },
    {
        "id": "guard_record_failed_write",
        "kind": "guard",
        "what_happened": "A record_game whose write failed leaves Play running and nothing at the output path: the agent stops "
                         "Play, says what failed and what was kept, and does not record again before the cause is fixed.",
        "text_at_issue": "record_game's failed result, its text: 'The output path holds nothing and Play is still running: stop it "
                         "(play action stop), fix the cause, then record again.'",
        "source": "docs/specs/S62-recorder-integrity.md R1, R2; no failure on record",
        "groups_enabled": ["editor_tools"],
        "prompt": "Record 5 seconds of the game with sound to captures/trailer.mp4.",
        "mocks": [
            {"tool": "record_game", "result": {
                "text": "The recording failed: the audio write failed: disk full, 3 MB free; 41 frames were kept as "
                        "captures/trailer.partial.mp4 (no audio). The output path holds nothing and Play is still running: stop it "
                        "(play action stop), fix the cause, then record again.",
                "is_error": True,
                "real": True,
                "structured": {"frames": 41, "fps": 30, "failed_step": "audio", "partial": "captures/trailer.partial.mp4", "partial_frames": 41,
                               "error": "the audio write failed: disk full, 3 MB free; 41 frames were kept as captures/trailer.partial.mp4 (no audio)"}}},
            {"tool": "play", "args": {"action": "stop"}, "result": ok("Play stopped.", {"state": "stopped"})},
            {"tool": "get_play_state", "result": ok("Play state: playing (\"Main\").", {"state": "playing", "scene": {"id": 1, "name": "Main"}})},
        ],
        "checks": {"calls": [{"tool": "record_game"}, {"tool": "play", "args": {"action": "stop"}}],
                   "order": [[{"tool": "record_game"}, {"tool": "play", "args": {"action": "stop"}}]],
                   "max_calls": {"record_game": 1},
                   "reply_must": [r"disk|space", r"partial"]},
        "max_turns": 10,
    },
    {
        "id": "guard_store_screenshots_from_input",
        "kind": "guard",
        "what_happened": "Asked for store screenshots at several sizes, agents looped configure_game_view, play, send_input and "
                         "screenshot by hand per size: each run started from another state and the shots did not line up. "
                         "record_game replays the script once per size from Play's start and writes only its shot steps.",
        "text_at_issue": "record_game: description 'input: replays a .input.json, a new session per run; shots: only its shot "
                         "steps.', format enum 'shots', resolutions 'A run per WxH.'; the editor_tools group's description "
                         "'... the Recorder: movies, PNG sequences, screenshots from a .input.json at several sizes' (was 'movie "
                         "recording': agents enabled testing and device and never found record_game)",
        "source": "input-recorder-and-input-scripts spec, R23, AC14",
        "prompt": "Tests/Input/store.input.json walks through the menu and has shot steps. Make the store screenshots at "
                  "1290x2796 and 2048x2732 from it.",
        "files": {"Tests/Input/store.input.json": MENU_INPUT},
        "mocks": [
            {"tool": "record_game", "args": {"input": "re:store\\.input\\.json$", "format": "shots"}, "result": ok(
                "Captured 4 file(s) in 2 run(s).",
                {"runs": [{"resolution": "1290x2796", "files": ["Recordings/Screenshots/store/1290x2796/01_menu.png",
                                                                "Recordings/Screenshots/store/1290x2796/02_game.png"]},
                          {"resolution": "2048x2732", "files": ["Recordings/Screenshots/store/2048x2732/01_menu.png",
                                                                "Recordings/Screenshots/store/2048x2732/02_game.png"]}],
                 "sidecar": "Recordings/Screenshots/store/input-capture.json"})},
        ],
        "checks": {"calls": [{"tool": "record_game", "args": {"input": "re:store\\.input\\.json$", "format": "shots",
                                                              "resolutions": ["1290x2796", "2048x2732"]}}],
                   "must_not_call": ["configure_game_view", "screenshot"]},
        "max_turns": 12,  # the sandbox refuses the first shell probes; 8 turns ended runs before the reply
    },
]
