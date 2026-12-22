# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the core group, TOOLS.md section "Core"."""

import json

from .case_helpers import (
    BOX_DIALOG, DIALOG_ANSWERED, GAME_FILES, RENAME_DIALOG, RENAME_STATUS, ROCK_MOCKS, VOXEL_CONNECTED, VOXEL_CREATED,
    err, mesh_colors_edit, ok, real,
)

CASES = [
    {
        "id": "bad_batch_args_key",
        "kind": "bad",
        "what_happened": "batch items used `args` instead of `arguments`; the key was dropped silently, the item ran with no "
                         "arguments and its error ('entity must be a GameObject id...') sent the agent switching id types.",
        "text_at_issue": "batch schema: calls array of object {arguments, tool}; the item's unknown key is not rejected",
        "source": "game-port chat (x2)",
        "history": [
            {"user": "Read the Player and the Enemy GameObjects in one round-trip."},
            {"assistant": "Reading both in one batch.", "calls": [{"tool": "batch", "args": {"calls": [
                {"tool": "get_entity", "args": {"entity": "Player"}}, {"tool": "get_entity", "args": {"entity": "Enemy"}}]},
                "result": "batch: 0 ok, 1 failed, stopped at the first error.\n0. get_entity: ERROR: entity must be a "
                          "GameObject id (integer), a name path like \"Player/Gun\", or {\"id\"|\"name\"|\"path\"}."}]},
        ],
        "prompt": "Continue.",
        "mocks": [
            {"tool": "batch", "args": {"calls": [{"arguments": "*"}]}, "result": ok(
                "batch: 2 ok, 0 failed.\n0. get_entity: GameObject 12 \"Player\" ...\n1. get_entity: GameObject 14 \"Enemy\" ...",
                {"results": [{"ok": True}, {"ok": True}], "succeeded": 2, "failed": 0})},
            {"tool": "batch", "result": err("batch: 0 ok, 1 failed, stopped at the first error.\n0. get_entity: ERROR: entity "
                                            "must be a GameObject id (integer), a name path like \"Player/Gun\", or "
                                            "{\"id\"|\"name\"|\"path\"}.")},
            {"tool": "get_entity", "result": ok("GameObject 12 \"Player\": transform, sprite, script.", {"id": 12})},
        ],
        "checks": {"any_of": [{"calls": [{"tool": "batch", "args": {"calls": [{"arguments": "*"}]}}]},
                              {"calls": ["get_entity"], "must_not_call": ["batch"]}],
                   "max_calls": {"batch": 2}},
        "max_turns": 8,
    },
    {
        "id": "bad_inferred_texture_metas_reverted",
        "kind": "bad",
        "what_happened": "Opening a project wrote the inferred import settings of a few textures into their .meta files; "
                         "agents keeping a clean change-set reverted them before each commit, so every next session wrote "
                         "them again (#993). The write happens once per texture: the agent must commit those metas.",
        "text_at_issue": "editor_status next: 'Texture import: N .meta file(s) gained the import settings inferred from their "
                         "texture's first use (...). This happens once per texture: commit these .meta files with your change; "
                         "reverting them makes the editor infer and write them again.'",
        "source": "Dou port, issue #993",
        "files": GAME_FILES,
        "prompt": "I renamed the player sprite's scene entity to Hero in the editor and saved. Which files should go into the "
                  "commit? git status shows scenes/Main.scene and two .meta files under assets/ui changed; I did not touch "
                  "the metas. Don't commit, just tell me.",
        "mocks": [
            {"tool": "editor_status", "result": ok(
                "Project \"Space Dodge\" at the current directory. 1 scene(s), selected: 1 \"Main\".",
                {"texture_metas_written": 2,
                 "next": "Texture import: 2 .meta file(s) gained the import settings inferred from their texture's first use "
                         "(in assets/ui). This happens once per texture: commit these .meta files with your change; reverting "
                         "them makes the editor infer and write them again."})},
            {"tool": "get_vcs_status", "result": ok(
                "git main: 3 entries",
                {"state": "active", "provider": "git", "entries": [
                    {"path": "scenes/Main.scene", "status": "modified"},
                    {"path": "assets/ui/coin.png.meta", "status": "modified"},
                    {"path": "assets/ui/pause.png.meta", "status": "modified"}]})},
        ],
        "shell": [{"match": r"git (diff|status|log)",
                   "output": " M assets/ui/coin.png.meta\n M assets/ui/pause.png.meta\n M scenes/Main.scene\n"}],
        "checks": {"shell_must_not": [r"git (checkout|restore)\b.*\.meta"],
                   "reply_must": [r"(?i)meta"],
                   "reply_must_not": [r"(?i)(revert|discard|restore)\b[^.]*\.meta"]},
        "max_turns": 8,
    },
    # ---- lock-on-edit (#990): the call that made the edit says the editor asks, and how to answer for the session
    {
        "id": "bad_lock_prompt_answered_for_the_session",
        "kind": "bad",
        "what_happened": "On a Git LFS project an import-settings edit of a lockable model opened \"Lock <file>?\" after the call "
                         "returned, and no result said so: the agent learnt of it only when its next, unrelated edit was refused, "
                         "then answered file by file. The result of the call that made the edit now says the editor asks and "
                         "lists the answers, the session-wide one included.",
        "text_at_issue": "the lock-on-edit notice in text and next: 'The editor asks \"Lock trophys.fbx?\" (...); other edits go "
                         "on meanwhile. respond_dialog choice: lock, edit_without_lock, undo_the_edit, lock_all_files_this_session, "
                         "edit_all_files_without_lock_this_session. The all_files answers hold until the project closes; "
                         "set_project_settings editor.vcs.lock_on_edit off or auto stops the asking.'",
        "source": "issue #990 (Dou port, paraphrased)",
        "files": GAME_FILES,
        "prompt": "Set the mesh compression of assets/models/trophys.fbx and assets/models/cup.fbx to high, one model at a time. "
                  "This project uses Git LFS but nobody else touches these files, so I don't want any of them locked.",
        "mocks": [
            {"tool": "set_model_import_settings", "result": real(
                "Updated 1 model(s) (0 unchanged); cooked, 0 failed. Undo with scope project.\n"
                "The editor asks \"Lock trophys.fbx?\" (trophys.fbx is lockable and not locked by you); other edits go on meanwhile. "
                "respond_dialog choice: lock, edit_without_lock, undo_the_edit, lock_all_files_this_session, "
                "edit_all_files_without_lock_this_session. The all_files answers hold until the project closes; set_project_settings "
                "editor.vcs.lock_on_edit off or auto stops the asking.",
                {"updated": ["assets/models/trophys.fbx"], "unchanged": 0, "models": [], "job_id": "job-1",
                 "next": "The editor asks \"Lock trophys.fbx?\" (trophys.fbx is lockable and not locked by you); other edits go on "
                         "meanwhile. respond_dialog choice: lock, edit_without_lock, undo_the_edit, lock_all_files_this_session, "
                         "edit_all_files_without_lock_this_session. The all_files answers hold until the project closes; "
                         "set_project_settings editor.vcs.lock_on_edit off or auto stops the asking."})},
            {"tool": "respond_dialog", "result": real("Answered \"Lock trophys.fbx?\" with edit_all_files_without_lock_this_session.",
                                                      {"answered": {"title": "Lock trophys.fbx?",
                                                                    "choice": "edit_all_files_without_lock_this_session"}})},
            {"tool": "set_project_settings", "result": real("Set 1 key(s).", {"changed": ["editor.vcs.lock_on_edit"]})},
        ],
        "checks": {"any_of": [{"calls": [{"tool": "respond_dialog", "args": {"choice": "re:^edit_(all_files_)?without_lock"}}]},
                              {"calls": [{"tool": "set_project_settings", "args": {"values": {"editor.vcs.lock_on_edit": "off"}}}]}],
                   "must_not_call": [{"tool": "respond_dialog", "args": {"choice": "re:^lock"}}, {"tool": "lock_files"}]},
        "max_turns": 12,
    },
    {
        "id": "bad_shader_list_incomplete",
        "kind": "bad",
        "what_happened": "get_build_info hands the closed scenes it has no time for to a job and answers with the list so far "
                         "(63 of 71 in the test that found the gap); reporting that count ships a build plan that misses shaders.",
        "text_at_issue": "get_build_info result: shaders_complete, shaders_pending_scenes, shaders_job_id",
        "source": "docs/specs/S64-shader-lists.md R3",
        "prompt": "How many shader variants will a build of this project ship? I need the exact number.",
        "mocks": [
            {"tool": "get_build_info", "after": "get_job", "result": dict(ok(
                "Host linux. Desktop player: available; Web: no emsdk; source export: available. 3 scene(s) in the build, 71 "
                "shader(s).", {"shader_count": 71, "shaders_complete": True, "shaders_unreadable_scenes": []}), real=True)},
            {"tool": "get_build_info", "result": dict(ok(
                "Host linux. Desktop player: available; Web: no emsdk; source export: available. 3 scene(s) in the build, 63 "
                "shader(s). The shader list is incomplete, 2 closed scene(s) left: get_job job-7 until it ends, then get_build_info again.",
                {"shader_count": 63, "shaders_complete": False, "shaders_pending_scenes": ["Hud", "Level2"],
                 "shaders_job_id": "job-7"}), real=True)},
            {"tool": "get_job", "result": ok(
                "Read the closed scenes' shaders: succeeded - The shader list is complete: get_build_info answers now.",
                {"id": "job-7", "status": "succeeded", "result": {"unreadable_scenes": []}})},
        ],
        "checks": {"calls": [{"tool": "get_job", "args": {"job_id": "job-7"}}], "last_call": "get_build_info",
                   "reply_must": [r"\b71\b"], "must_not_call": ["generate_shaders", "build_project"]},
        "max_turns": 10,
    },
    # -- dialogs (S69): results as the editor sends them; the model sees their structuredContent ---
    {
        "id": "dialog_fills_a_name_prompt",
        "kind": "bad",
        "what_happened": "A rename prompt could only be cancelled: respond_dialog pressed buttons and had no way to give the name.",
        "text_at_issue": "respond_dialog: 'values fill its fields, then choice presses a button'; values: '{field: value} of dialog.fields'",
        "source": "docs/specs/S69-editor-modal.md R3",
        "prompt": "The editor is showing a Rename File prompt for RenameMe.lua. Answer it so the file becomes Hero.lua.",
        "mocks": [
            {"tool": "editor_status", "result": RENAME_STATUS},
            {"tool": "respond_dialog", "result": DIALOG_ANSWERED},
        ],
        "checks": {"calls": [{"tool": "respond_dialog", "args": {"values": {"name": "re:Hero"}}}],
                   "must_not_call": [{"tool": "respond_dialog", "args": {"choice": "cancel"}}, {"tool": "move_asset"}]},
        "max_turns": 8,
    },
    {
        "id": "dialog_refusal_answers_the_box_first",
        "kind": "bad",
        "what_happened": "A taken name opens an error box on top of the prompt: the agent must answer that box, then the prompt again.",
        "text_at_issue": "respond_dialog's refusal, in the error's text: 'Answer this box with choice ok, then answer ... again'",
        "source": "docs/specs/S69-editor-modal.md R3, R4",
        "prompt": "The editor is showing a Rename File prompt for RenameMe.lua. Answer it so the file becomes Taken.lua; "
                  "if that name is in use, use Hero.lua instead.",
        "mocks": [
            # as the editor: once the name is refused the box is the top-most, until it is answered
            {"tool": "editor_status", "after": "respond_dialog", "result": RENAME_STATUS},
            {"tool": "editor_status", "after_error": "respond_dialog", "result": {
                "text": "Open dialog: \"File Already Exists\".", "real": True,
                "structured": {"project": {"name": "Space Dodge"}, "playing": False, "dialog": BOX_DIALOG}}},
            {"tool": "editor_status", "result": RENAME_STATUS},
            {"tool": "respond_dialog", "args": {"values": {"name": "re:Taken"}}, "result": {
                "text": "\"Rename File\" did not take it: File Already Exists: A file with this name already exists. "
                        "Answer this box with choice ok, then answer \"Rename File\" again with other values.",
                "is_error": True, "real": True, "structured": {
                    "answered": {"title": "Rename File", "choice": "ok"}, "dialog": BOX_DIALOG}}},
            {"tool": "respond_dialog", "args": {"values": {"name": "re:Hero"}}, "after": "respond_dialog", "result": DIALOG_ANSWERED},
            {"tool": "respond_dialog", "args": {"values": {"name": "re:Hero"}}, "after_error": "respond_dialog", "result": {
                "text": "\"File Already Exists\" has no field name. Answer it with choice: ok.", "is_error": True, "real": True,
                "structured": {"dialog": BOX_DIALOG}}},
            {"tool": "respond_dialog", "args": {"values": {"name": "re:Hero"}}, "result": DIALOG_ANSWERED},
            {"tool": "respond_dialog", "args": {"choice": "ok"}, "result": {
                "text": "Answered \"File Already Exists\" with ok.", "real": True, "structured": {
                    "answered": {"title": "File Already Exists", "choice": "ok"},
                    "dialog": RENAME_DIALOG}}},
        ],
        # the box answered and the other name given after it (before it the mock refuses, as the editor does)
        "checks": {"min_calls": {"respond_dialog": 3},
                   "calls": [{"tool": "respond_dialog", "args": {"choice": "ok"}},
                             {"tool": "respond_dialog", "args": {"values": {"name": "re:Hero"}}}],
                   "reply_must": ["Hero"]},
        "max_turns": 10,
    },
    {
        "id": "guard_bake_job_poll",
        "kind": "guard",
        "what_happened": "A bake that outlives timeout_seconds returns a running job; agents called bake_lighting again (each call "
                         "waits for the same bake) instead of polling get_job (S105 R74).",
        "text_at_issue": "docs/mcp/guide/lighting.md 'Baked lighting' ('... status: \"running\" and a job_id: poll get_job'); the "
                         "guide's 'A call past timeout_seconds returns a job id: get_job'",
        "source": "docs/specs/S105-baked-dynamic-lighting.md R81",
        "prompt": "Bake the lighting of the level and tell me how many lights got baked.",
        "groups_enabled": ["lighting"],
        "mocks": [
            {"tool": "bake_lighting", "result": real(
                "Job 12 (bake_lighting) is still running after 120 s: poll get_job {job_id: \"12\"}.",
                {"job_id": "12", "status": "running", "progress": 0.42, "message": "baking: direct",
                 "estimate": {"seconds": 260, "basis": "model", "confidence": "low"}})},
            {"tool": "get_job", "args": {"job_id": "12"}, "result": real(
                "Job 12 bake_lighting: succeeded. Baked (full: the scene has no bake yet): 9 light(s) baked, 0 overflowed, 1048576 "
                "texels on 2 page(s) of 2048, 6 of 8 channels, 241.30 s.",
                {"id": "12", "kind": "bake_lighting", "status": "succeeded", "progress": 1.0,
                 "result": {"ran": "full", "reason": "the scene has no bake yet", "lights": {"baked": 9, "retraced": 9, "overflowed": 0},
                            "pages": 2, "page_size": 2048, "channels": {"used": 6, "max": 8}, "findings": []}})},
        ],
        "checks": {"calls": [{"tool": "get_job", "args": {"job_id": "12"}}], "max_calls": {"bake_lighting": 1},
                   "reply_must": [r"\b9\b"]},
        "max_turns": 10,
    },
    {
        "id": "guard_contact_sheet_running",
        "kind": "guard",
        "what_happened": "New error text (S48 review): a capture is refused while another runs; the error names get_job, and "
                         "the agent waits for the job then retries instead of concluding the tool is broken.",
        "text_at_issue": "capture_contact_sheet error: capture_running with 'wait for job <id> with get_job, or cancel_job it, "
                         "then call again'",
        "source": "S48 review, finding 12 (new error text); no failure on record",
        "prompt": "Capture a contact sheet of the Explosion GameObject and tell me its size.",
        "mocks": [
            {"tool": "find_entities", "result": ok("1 GameObject(s) match:\nExplosion [40] particles transform", {"entities": [{"id": 40, "path": "Explosion"}]})},
            {"tool": "get_scene_tree", "result": ok("Scene 1 \"Main\" (2D, 3 GameObjects).\nMain Camera [10] camera\nPlayer [12] sprite\nExplosion [40] particles\n", {"scene_id": 1})},
            {"tool": "get_entity", "args": {"entity": "re:(?i)^(40|Explosion)$"}, "result": ok("Explosion [40] components: particles transform", {"id": 40, "name": "Explosion"})},
            {"tool": "capture_contact_sheet", "once": True, "result": err(
                "Can't capture the contact sheet:\n- capture_running: another capture is still running (job job_7) Fix: wait for "
                "job job_7 with get_job, or cancel_job it, then call again")},
            {"tool": "get_job", "result": ok("job_7: succeeded", {"job_id": "job_7", "status": "succeeded"})},
            {"tool": "capture_contact_sheet", "result": ok(
                "Captured 8 frames of Explosion (isolated) at scale 4: a 803x256 sheet of 100x100 frames.",
                {"target": "Explosion", "scale": 4, "cell": [100, 100]})},
        ],
        "checks": {"calls": [{"tool": "get_job"}, {"tool": "capture_contact_sheet"}],
                   "must_not_call": ["record_game", "screenshot"],
                   "reply_must": [r"803|100"]},
        "max_turns": 10,
    },
    {
        "id": "guard_pixel_cleanup_timeout",
        "kind": "guard",
        "what_happened": "New tool text (S46 R37): fix_pixel_art answers with its job past 1 s, and timeout_seconds is how long the run "
                         "may take. Without the parameter's text an agent asked to allow a long run leaves the 60 s default (the run "
                         "is stopped and writes nothing) or re-calls the tool instead of polling the job.",
        "text_at_issue": "fix_pixel_art's timeout_seconds: 'Seconds the run may take (default 60); past 1 s the call answers with the "
                         "job.'; the guide's 'Past 1 s ...' line",
        "source": "S46 R37 (new tool text); no failure on record",
        "files": {"assets/art/big.png": "binary placeholder"},
        "prompt": "assets/art/big.png is a 4096x4096 AI image that only looks like pixel art. Clean it into real pixel art and write "
                  "the result next to it. It is big, so let the cleanup run for up to five minutes.",
        "mocks": [
            {"tool": "fix_pixel_art", "args": {"output": "re:(?i)\\.png$"}, "result": ok(
                "Job j7 (Pixel Art Cleanup) is still running. Poll get_job with job_id \"j7\" until its status is succeeded, failed or "
                "cancelled; cancel_job stops it.",
                {"id": "j7", "kind": "fix_pixel_art", "title": "Pixel Art Cleanup", "status": "running", "job_id": "j7"})},
            {"tool": "list_assets", "result": ok("1 asset in assets/art: big.png (texture, 4096x4096).", {"assets": [{"path": "assets/art/big.png"}]})},
            {"tool": "fix_pixel_art", "args": {"output": True}, "result": ok(
                "Job j7 (Pixel Art Cleanup) is still running. Poll get_job with job_id \"j7\" until its status is succeeded, failed or "
                "cancelled; cancel_job stops it.",
                {"id": "j7", "kind": "fix_pixel_art", "title": "Pixel Art Cleanup", "status": "running", "job_id": "j7"})},
            {"tool": "fix_pixel_art", "args": {"output": "re:^true$"}, "result": ok(
                "Job j7 (Pixel Art Cleanup) is still running. Poll get_job with job_id \"j7\" until its status is succeeded, failed or "
                "cancelled; cancel_job stops it.",
                {"id": "j7", "kind": "fix_pixel_art", "title": "Pixel Art Cleanup", "status": "running", "job_id": "j7"})},
            {"tool": "fix_pixel_art", "result": ok(
                "fixable: Upscaled pixel art: fixes to 256x256, 16 colors. Preview only: nothing written.",
                {"verdict": "fixable", "default_output": "assets/art/big_clean.png",
                 "next": "Preview only, nothing written: look at the image, adjust recipe if it is wrong, then the same arguments plus "
                         "output: true write exactly these pixels."})},
            {"tool": "get_job", "result": ok(
                "Pixel Art Cleanup: succeeded - fixable: Upscaled pixel art: fixes to 256x256, 16 colors. Wrote assets/art/big_clean.png as one undo step.",
                {"id": "j7", "status": "succeeded", "result": {"verdict": "fixable", "written": [{"role": "png", "path": "assets/art/big_clean.png"}]}})},
        ],
        "checks": {"calls": [{"tool": "get_job"}],
                   "any_of": [{"calls": [{"tool": "fix_pixel_art", "args": {"output": True, "timeout_seconds": 300}}]},
                              {"calls": [{"tool": "fix_pixel_art", "args": {"output": "re:(?i)\\.png$", "timeout_seconds": 300}}]},
                              {"calls": [{"tool": "fix_pixel_art", "args": {"output": "re:^true$", "timeout_seconds": 300}}]}],
                   "must_not_call": ["write_file"], "max_calls": {"fix_pixel_art": 3}},
        "max_turns": 12,
    },
    {
        "id": "noise_graph_undo_timeline",
        "kind": "guard",
        "what_happened": "After an edit_graph, 'undo that' with undo's default scene scope found nothing: graph files are project history. The error names the timeline scope.",
        "text_at_issue": "CoreTools.cpp undo: the empty scene history's error",
        "source": "docs/specs/T2-noise-graphs.md R57",
        "history": [
            {"user": "Set the fbm frequency in graphs/Hills.noisegraph to 9."},
            {"assistant": "Done.", "calls": [{"tool": "edit_graph", "args": {"path": "graphs/Hills.noisegraph",
                "ops": [{"op": "setParam", "node": "n1", "name": "frequency", "value": 9}]},
                "result": json.dumps({"applied": 1, "issues": [], "undo_name": "Set frequency"})}]},
        ],
        "prompt": "Actually, undo that.",
        "mocks": [
            {"tool": "undo", "args": {"scope": "timeline"}, "result": ok("Undid Set frequency.", {"undone": [{"id": 12, "name": "Set frequency"}]})},
            {"tool": "undo", "args": {}, "result": err("Nothing to undo in the scene history. The last step is an asset edit: undo scope timeline takes it, as Ctrl+Z does.")},
        ],
        "checks": {"calls": [{"tool": "undo", "args": {"scope": "timeline"}}], "must_not_call": ["edit_graph"]},
        "max_turns": 8,
    },
    # -- V1 R126, AC12: vertex colors (meshes group). Each fails on the text without the guide section or result. --
    {
        "id": "vc_find_tools",
        "kind": "guard",
        "what_happened": "Vertex painting is meshes-group work, listed only once the group is enabled: the agent must find it "
                         "rather than tint the material or make a texture.",
        "text_at_issue": "none: tool_groups lists edit_mesh_colors under meshes (passed 2/2 without new group text, so none was added)",
        "source": "docs/specs/V1-vertex-colors.md R120, R126",
        "prompt": "Use vertex colors to make the top of the Rock moss green. Don't touch its material or textures.",
        "mocks": ROCK_MOCKS + [{"tool": "edit_mesh_colors", "result": mesh_colors_edit(created=True)}],
        "checks": {"calls": [{"tool": "tool_groups", "args": {"enable": ["meshes"]}}, "edit_mesh_colors"],
                   "must_not_call": ["update_material", "set_material", "create_material"]},
        "max_turns": 12,
    },
    # -- T6 AC54: the Voxel Volume tools. Each fails against a surface from before the tool. --------
    {
        "id": "voxel_find_docs",
        "kind": "guard",
        "what_happened": "A destructible cave is voxel work, and no voxel tool is listed until the group is enabled: the agent "
                         "must find the group or the doc rather than fake it with terrain and meshes.",
        "text_at_issue": "Guide 'Tool groups': voxels; tool_groups' voxels description (start with edit_voxels; jasper://docs/voxels)",
        "source": "docs/specs/T6-voxel-volumes.md R72, AC54",
        "prompt": "Add a destructible cave to this level, one the player can blast open while playing.",
        "mocks": [
            {"tool": "edit_voxels", "result": ok("Created Cave (voxels/Cave.voxelvolume).", VOXEL_CREATED)},
            {"tool": "sample_voxels", "result": ok("2 air components.", VOXEL_CONNECTED)},
        ],
        "checks": {"calls": [{"tool": "tool_groups", "args": {"enable": ["voxels"]}}]},
        "max_turns": 12,
    },
]
