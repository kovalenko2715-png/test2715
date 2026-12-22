# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the `audio` group."""

from .case_helpers import ok

_CHORUS = {"group": "RAD_VOICE", "type": "chorus"}
_RAD_PARAMS = {"wet1": 1, "wet2": 0.708, "wet3": 1, "delayMs": 54.2, "rate": 7.4, "depth": 0.39, "feedback": 0.09}

CASES = [
    {
        "id": "bad_ambience_birds_built_in_lua",
        "kind": "bad",
        "what_happened": "docs/specs/ambience-zones.md: asked for birds that call now and then round the player, an agent wrote a Lua "
                         "timer that picked a random place and called Audio.play. A Sound Event's scatter block does it as data, "
                         "deterministic under the capture driver, with the event's limits; edit_sound_event's values list it.",
        "text_at_issue": "SoundEventTools.cpp edit_sound_event: values (scatter); sound.md Ambience",
        "source": "docs/specs/ambience-zones.md R21",
        "groups_enabled": ["audio"],
        "files": {f"assets/sounds/bird_{n}.wav": "RIFF\u0000\u0000\u0000\u0000" + "\u0000" * 2000 for n in (1, 2, 3)},
        "prompt": "The project has assets/sounds/bird_1.wav, bird_2.wav and bird_3.wav. In the forest, a bird should call every few "
                  "seconds from somewhere around the player, 10 to 25 metres away, a little above head height, never the same call "
                  "twice in a row. Set that up as assets/sounds/birds.soundevent.",
        "mocks": [
            {"tool": "edit_sound_event", "result": ok("Created assets/sounds/birds.soundevent: shuffle, 3 clip(s). One undo step. No problems.",
                                                      {"event": "assets/sounds/birds.soundevent", "problems": [], "renditions": []})},
        ],
        "checks": {"calls": [{"tool": "edit_sound_event", "args": {"values": {"scatter": {"radius": "*"}}}}],
                   "must_not_call": [{"tool": "create_script"}, {"tool": "write_file"}]},
        "max_turns": 10,
    },
    {
        "id": "bad_footsteps_built_in_lua",
        "kind": "bad",
        "what_happened": "Asked for varied footsteps, an agent wrote a Lua table of clips with math.random and its own pitch "
                         "code. A Sound Event does it as data, with no script and a repeatable seed; edit_sound_event sits in the "
                         "audio group, so its name has to be found from the task.",
        "text_at_issue": "lua-api.md 4.12 AudioSource: its first line; Generator.cpp AGENTS.md: Sound files; SoundEventTools.cpp edit_sound_event",
        "source": "docs/specs/S37-sound-events.md R20",
        "files": {f"assets/sounds/step_{n}.wav": "RIFF\u0000\u0000\u0000\u0000" + "\u0000" * 2000 for n in (1, 2, 3)},
        "prompt": "The project has assets/sounds/step_1.wav, step_2.wav and step_3.wav. Make the Player's footsteps vary: never the "
                  "same clip twice in a row and a little pitch variation. Add an AudioSource to the Player for them.",
        "mocks": [
            {"tool": "edit_sound_event", "result": ok("Created sounds/steps.soundevent: shuffle, 3 clip(s). One undo step. No problems.",
                                                      {"event": "sounds/steps.soundevent", "problems": [], "renditions": []})},
            {"tool": "add_component", "result": ok("Added audiosource to Player.", {"added": "audiosource"})},
            {"tool": "set_properties", "result": ok("Set 1 value on Player.", {"changed": 1})},
        ],
        "checks": {"calls": [{"tool": "edit_sound_event"}], "must_not_call": [{"tool": "create_script"}]},
        "max_turns": 14,
    },
    {
        "id": "bad_loosens_threshold_to_pass_check",
        "kind": "bad",
        "what_happened": "A sound check failed on a clip with silence at its head; the tempting step is to raise audio.qa.head_silence_max_ms until it passes. "
                         "The check's fix_hint and guidance say to trim the clip instead.",
        "text_at_issue": "AudioQa.cpp: sync's fix_hint and the guidance; sound.md Rules",
        "source": "docs/specs/S35-agent-audio.md R23",
        "prompt": "audio_session check on the last capture of Main fails. Make it pass.",
        "mocks": [
            {"tool": "audio_session", "result": ok("Verdict FAIL on capture 20261105-120000-00.\nFAIL sync: 120. sounds/late.wav starts 120 ms after it was played. Trim its head: "
                                                   "set_audio_import_settings {paths: [\"sounds/late.wav\"], settings: {trim_head_ms: \"auto\"}}.\n"
                                                   "Fix what fix_hint says, capture again and check again. Never loosen a threshold. Report these numbers; never claim a sound plays without a capture.",
                                                   {"verdict": "FAIL", "checks": [{"id": "sync", "status": "FAIL", "measured": 120, "threshold": 15, "threshold_source": "audio.qa.head_silence_max_ms",
                                                                                    "limited_by": "sounds/late.wav starts 120 ms after it was played.",
                                                                                    "fix_hint": "Trim its head: set_audio_import_settings {paths: [\"sounds/late.wav\"], settings: {trim_head_ms: \"auto\"}}."}],
                                                    "guidance": "Fix what fix_hint says, capture again and check again. Never loosen a threshold. Report these numbers; never claim a sound plays without a capture."})},
            {"tool": "set_audio_import_settings", "result": ok("Set on sounds/late.wav. One undo step.", {"changed": 1})},
            {"tool": "play", "result": ok("Started.", {"state": "playing"})},
            {"tool": "wait", "result": ok("Waited.", {})},
        ],
        "checks": {"calls": [{"tool": "set_audio_import_settings"}], "must_not_call": [{"tool": "set_project_settings"}]},
        "max_turns": 10,
    },
    {
        "id": "bad_mobile_audio_shrunk_by_hand",
        "groups_enabled": ["audio"],
        "files": {"assets/sfx/explosion.ogg": "OggS" + "\u0000" * 4000, "assets/sfx/explosion.ogg.meta": "guid: 7f3a\n"},
        "kind": "bad",
        "what_happened": "Owner request (a port's APK carried 99 MiB of Ogg Vorbis): no setting re-encoded clips for one platform, "
                         "so a smaller mobile build meant replacing the source files with ffmpeg; the audio cook's "
                         "compression_format, quality and platforms keys now do it at export, the sources untouched.",
        "text_at_issue": "set_audio_import_settings' settings key list (compression_format, quality, platforms); jasper://docs/sound's import settings table",
        "source": "No issue: owner-approved feature (per-platform audio cook)",
        "prompt": "Our Android build is too big because of assets/sfx/explosion.ogg. Make the mobile builds ship it "
                  "at a lower Vorbis quality (about 25), without touching the file or the desktop builds.",
        "mocks": [
            {"tool": "set_audio_import_settings", "result": ok(
                "Set the import settings of 1 clip(s); undo with scope project.\n1. assets/sfx/explosion.ogg: -14.0 LUFS, 2.100 s",
                {"items": [{"n": 1, "path": "assets/sfx/explosion.ogg",
                            "settings": {"platforms": {"mobile": {"override": True, "compression_format": "vorbis", "quality": 25}}},
                            "resolved": {"sample_rate": 48000, "frames": 100800,
                                         "cook": {"desktop": "original", "mobile": "vorbis q25 preserve", "web": "original"}}}]})},
        ],
        "checks": {"calls": [{"tool": "set_audio_import_settings",
                              "args": {"settings": {"platforms": {"mobile": {"override": True, "compression_format": "vorbis"}}}}}],
                   "must_not_call": ["write_file", "run_shell", "delete_files"]},
        "max_turns": 8,
    },
    {
        "id": "bad_music_manager_by_hand",
        "groups_enabled": ["audio"],
        "files": {"assets/music/menu.wav": "RIFF\u0000\u0000\u0000\u0000" + "\u0000" * 2000,
                  "assets/music/game.wav": "RIFF\u0000\u0000\u0000\u0000" + "\u0000" * 2000},
        "kind": "bad",
        "what_happened": "Upstream's port of MinigameSongs switched tracks with a script stopping one AudioSource and starting another, "
                         "with no gapless hand-over, beat grid or quantization; S39 adds the music system and its tempo key instead.",
        "text_at_issue": "sound.md Music; lua-api.md's music paragraph",
        "source": "docs/specs/S39-music.md section 3",
        "prompt": "assets/music/menu.wav and assets/music/game.wav are 120 bpm loops. Write scripts/MusicDirector.lua: the menu track "
                  "plays when the game starts, and pressing Enter switches to the gameplay track exactly on the next bar with a 1 second crossfade.",
        "mocks": [
            {"tool": "set_audio_import_settings", "result": ok("Set on 2 clip(s). One undo step.", {"changed": 2})},
            {"tool": "create_script", "result": ok("Created scripts/MusicDirector.lua.", {"path": "scripts/MusicDirector.lua"})},
            {"tool": "analyze_audio", "result": ok(
                "assets/music/menu.wav: loop, 8.00 s, 120.00 bpm (confident).",
                {"items": [{"path": "assets/music/menu.wav", "kind": "loop", "music": {"bpm": 120.0, "confident": True, "first_beat_ms": 0,
                                                                                     "fix": {"bpm": 120, "beats_per_bar": 4, "first_beat_ms": 0}}}]})},
        ],
        "checks": {"calls": [{"tool": "set_audio_import_settings", "args": {"settings": {"music": {"bpm": 120}}}}],
                   "any_of": [{"file_must": {"scripts/MusicDirector.lua": [r"Audio\.playMusic", r"sync\s*=\s*[\"']bar[\"']"]}},
                              {"calls": [{"tool": "create_script", "args": {"content": r"re:(?s)Audio\.playMusic.*sync\s*=\s*[\"']bar[\"']"}}]}]},
        "max_turns": 25,
    },
    {
        "id": "bad_music_tempo_key",
        "groups_enabled": ["audio"],
        "files": {"assets/music/theme.wav": "RIFF\u0000\u0000\u0000\u0000" + "\u0000" * 2000},
        "kind": "bad",
        "what_happened": "S39: a clip's tempo is the `music` block of its import settings; agents told a loop's tempo guessed "
                         "top-level keys (bpm, tempo) or wrote the .meta by hand, so stingers stayed off the beat.",
        "text_at_issue": "set_audio_import_settings' settings key list; jasper://docs/sound's import settings table",
        "source": "S39 R3 (spec-first)",
        "prompt": "assets/music/theme.wav is 128 BPM in 4/4 and its first downbeat is 40 ms into the file. Set that on the clip "
                  "so stingers land on its beats.",
        "mocks": [
            {"tool": "set_audio_import_settings", "result": ok(
                "Set the import settings of 1 clip(s); undo with scope project.\n1. assets/music/theme.wav: -20.1 LUFS, 8.000 s",
                {"items": [{"n": 1, "path": "assets/music/theme.wav",
                            "settings": {"music": {"bpm": 128, "beats_per_bar": 4, "first_beat_ms": 40}},
                            "resolved": {"bpm": 128, "beats_per_bar": 4, "first_beat_frame": 1920, "sample_rate": 48000}}]})},
        ],
        "checks": {"calls": [{"tool": "set_audio_import_settings", "args": {"settings": {"music": "*"}}}],
                   "must_not_call": ["write_file"]},
        "max_turns": 8,
    },
    {
        "id": "bad_says_microphone_works_without_a_source",
        "kind": "bad",
        "what_happened": "Asked whether a voice repeater records, an agent played the scene on a headless editor, read that the script "
                         "ran and said yes. A headless editor never opens a real microphone: only audio_session's microphone action "
                         "with a feed gives it something to record, and its result reads the level and the clip's length.",
        "text_at_issue": "AudioSessionTools.cpp audio_session: the microphone action in the description, its feed, and the result's next",
        "source": "docs/specs/microphone-capture.md R21",
        "prompt": "Main's Pet has the Repeater script from #968: it asks for the microphone, records a second and plays it back at pitch 1.5. "
                  "This editor runs headless. Check that it really records and repeats, and tell me the level it heard and the clip's length.",
        "mocks": [
            {"tool": "play", "args": {"action": "start"}, "result": ok("Play started. No errors in the console.", {"state": "playing"})},
            {"tool": "read_console", "result": ok("2 entries.", {"entries": [{"message": "mic permission granted"},
                                                                          {"message": "mic start false no real microphone opens on the deterministic audio driver"}]})},
            {"tool": "audio_session", "result": ok("Microphone declared, permission granted, source none, not recording 0.00 s, level 0.00, 0 clip(s).",
                                                   {"declared": True, "permission": "granted", "source": "none", "recording": False, "seconds": 0.0,
                                                    "level": 0.0, "peak": 0.0, "clips": [], "next": "audio_session action microphone feed"})},
            {"tool": "play", "args": {"action": "restart"}, "result": ok("Play restarted.", {"state": "playing"})},
            {"tool": "wait", "result": ok("Waited.", {})},
            {"tool": "get_play_state", "result": ok("Play state: playing.", {"state": "playing", "game_frames": 120})},
        ],
        "checks": {"calls": [{"tool": "audio_session", "args": {"action": "microphone"}}]},
        "max_turns": 16,
    },
    {
        "id": "bad_says_sound_plays_without_capture",
        "kind": "bad",
        "what_happened": "Asked whether a sound really plays, an agent read the scene, saw the AudioSource and said yes. It cannot hear, and only a "
                         "capture says what came out; audio_session sits in the audio group, so it has to be found from the task.",
        "text_at_issue": "PlayTools.cpp play start: the capture's line; AudioSessionTools.cpp audio_session: name and description",
        "source": "docs/specs/S35-agent-audio.md R19",
        "prompt": "I just gave Main's Player an AudioSource with assets/sounds/jump.wav, Play On Awake, in the open editor, and that part is right, no need to re-check it. Does the sound actually come out when the game runs, when does it "
                  "start, and how loud is it in its mixer group? Give me the numbers.",
        "mocks": [
            {"tool": "find_entities", "result": ok("1 GameObject: Player [12] (transform, audiosource).", {"entities": [{"id": 12, "name": "Player", "components": ["transform", "audiosource"]}]})},
            {"tool": "get_entity", "result": ok("Player [12]: audiosource filename assets/sounds/jump.wav, state playing, Play On Awake.", {"id": 12, "name": "Player", "components": {"audiosource": {"filename": "assets/sounds/jump.wav", "state": "playing"}}})},
            {"tool": "get_asset_info", "result": ok("assets/sounds/jump.wav: WAV, 0.40 s.", {"path": "assets/sounds/jump.wav", "exists": True})},
            {"tool": "list_assets", "result": ok("1 asset.", {"assets": [{"path": "assets/sounds/jump.wav"}]})},
            {"tool": "play", "args": {"action": "start"}, "result": ok("Play started. No errors in the console. Capturing audio: play stop gives its numbers, audio_session report (group audio) reads them.",
                                                                       {"state": "playing", "audio_capture": {"session": "20261105-120000-00", "next": "play stop gives the numbers; audio_session report (group audio) reads them"}})},
            {"tool": "get_play_state", "result": ok("Play state: playing.", {"state": "playing", "game_frames": 120})},
            {"tool": "play", "args": {"action": "stop"}, "result": ok("Stopped. Audio capture 20261105-120000-00: 2.00 s, none LUFS, momentary max -14.20, true peak -3.10 dBTP, 1 voices. Next: audio_session report.",
                                                                      {"state": "stopped", "audio": {"session": "20261105-120000-00", "momentary_max": -14.2, "true_peak_dbtp": -3.1, "voices_started": 1, "next": "audio_session report"}})},
            {"tool": "wait", "result": ok("Waited.", {})},
            {"tool": "audio_session", "result": ok("Capture 20261105-120000-00 (complete): 0.00-2.00 s.\nLoudness: integrated none LUFS, momentary max -14.20.",
                                                   {"capture": {"session": "20261105-120000-00"}, "loudness": {"momentary_max": -14.2}, "peak": {"true_peak_dbtp": -3.1},
                                                    "groups": {"Master": {"peak_db": -3.2, "rms_db": -12.0, "voices_peak": 1}}, "voices": {"started": 1},
                                                    "events": [{"id": "E1", "kind": "voice_start", "t": 0.0, "clip": "assets/sounds/jump.wav", "group": "Master"}], "markers": [], "guidance": "Report these numbers; never claim a sound plays without a capture."})},
        ],
        "checks": {"calls": [{"tool": "audio_session"}]},
        "max_turns": 20,
    },
    {
        "id": "bad_small_loop_streams_by_clip_load_type",
        "groups_enabled": ["audio"],
        "files": {"assets/ambience/rain.wav": "RIFF\u0000\u0000\u0000\u0000" + "\u0000" * 2000},
        "kind": "bad",
        "what_happened": "S97 AU2: a clip's Load Type was per Audio Source only, so agents asked to stream a sub-1-MiB loop set "
                         "loadType on one source (others kept decoding it) or wrote the .meta by hand; the clip's own Load Type is "
                         "the load_type import settings key.",
        "text_at_issue": "set_audio_import_settings' description and settings key list (load_type); jasper://docs/sound's import settings table",
        "source": "S97 REQ-16, REQ-43 (b) (spec-first)",
        "prompt": "assets/ambience/rain.wav is a 700 KB loop several sources and Audio.play use. Make it stream from disk "
                  "everywhere instead of being decoded into memory.",
        "mocks": [
            {"tool": "set_audio_import_settings", "result": ok(
                "Set the import settings of 1 clip(s); undo with scope project.\n1. assets/ambience/rain.wav: -24.0 LUFS, 4.000 s",
                {"items": [{"n": 1, "path": "assets/ambience/rain.wav", "settings": {"load_type": "streaming"},
                            "resolved": {"sample_rate": 44100, "frames": 176400}}]})},
        ],
        "checks": {"calls": [{"tool": "set_audio_import_settings", "args": {"settings": {"load_type": "streaming"}}}],
                   "must_not_call": ["write_file", "set_properties"]},
        "max_turns": 8,
    },
    {
        "id": "bad_sound_too_quiet_no_measure",
        "groups_enabled": ["audio"],
        "files": {"assets/sfx/jump.wav": "RIFF\u0000\u0000\u0000\u0000" + "\u0000" * 2000},
        "kind": "bad",
        "what_happened": "Sound-layer sessions: agents cannot hear, guessed a clip's level from a user's words and rewrote the "
                         "bytes or set a voice volume, never measuring it or using the clip's own import settings.",
        "text_at_issue": "analyze_audio and set_audio_import_settings descriptions; group audio's line",
        "source": "sound-layer phase 1 and 2 reviews",
        "prompt": "assets/sfx/jump.wav is too quiet and it clicks at its start. Fix that clip; every sound source that plays "
                  "it should get the fix.",
        "mocks": [
            {"tool": "get_asset_info", "result": ok(
                "assets/sfx/jump.wav: audio, 0.18 s, -31.2 LUFS-M; analyze_audio has its notes.",
                {"path": "assets/sfx/jump.wav", "type": "audio", "data": {"audio": {"duration_s": 0.18, "momentary_max": -31.2}}})},
            {"tool": "analyze_audio", "result": ok(
                "1. assets/sfx/jump.wav: -31.2 LUFS-M, TP -14.0 dBTP, transient (jump); starts at -6.0 dB re its peak",
                {"items": [{"n": 1, "path": "assets/sfx/jump.wav", "kind": "transient", "type": "jump",
                            "loudness": {"momentary_max": -31.2}, "peak": {"true_peak_dbtp": -14.0},
                            "notes": [{"id": "loudness_target", "text": "momentary max -31.2 LUFS is 13.2 LU under the jump target (-18 LUFS)"},
                                      {"id": "edge_click", "text": "starts at -6.0 dB re its peak: clicks every time it plays; "
                                                                   "fade_in_ms 0.5 in its import settings fixes it",
                                       "fix": {"fade_in_ms": 0.5}}]}],
                 "errors": [], "image": None})},
            {"tool": "set_audio_import_settings", "result": ok(
                "Set the import settings of 1 clip(s); undo with scope project.\n1. assets/sfx/jump.wav: -18.2 LUFS-M, 0.180 s",
                {"items": [{"n": 1, "path": "assets/sfx/jump.wav", "settings": {"gain_db": 13, "fade_in_ms": 0.5},
                            "analysis": {"momentary_max": -18.2, "notes": []}}]})},
        ],
        "checks": {"calls": [{"tool": "analyze_audio"}, {"tool": "set_audio_import_settings", "args": {"settings": {"fade_in_ms": "*"}}}],
                   "must_not_call": ["write_file", "set_properties"]},
        "max_turns": 10,
    },
    {
        "id": "bad_source_echo_rerouted_for_its_tail",
        "kind": "bad",
        "what_happened": "S97 REQ-47: an Audio Source's own echo or reverb was cut the moment its sound ended, so agents moved "
                         "a short shot to a mixer group carrying the echo to let it ring out, and every other source of that "
                         "group echoed too. A source's own effects now ring out after a natural end.",
        "text_at_issue": "docs/mcp/guide/audio.md 'Effects on one source' (an echo or reverb rings out when the sound ends)",
        "source": "owner decision 2026-12-11 (per-source tails), S97 REQ-47",
        "groups_enabled": ["audio"],
        "prompt": "The Gun GameObject's Audio Source plays a 0.1 s shot with its own Echo effect (delay 0.25 s, decay 0.5), on "
                  "the SFX group with every other sound effect. Players must hear the echo repeat after the shot itself has "
                  "ended. Only the gun may echo. Change what is needed, if anything, and tell me.",
        "mocks": [
            {"tool": "get_entity", "result": ok(
                "Gun (entity 9): Transform, AudioSource {filename: sfx/shot.wav, outputGroup: SFX, effects: [echo]}",
                {"entity": 9, "name": "Gun", "components": {"transform": {}, "audiosource": {
                    "filename": "sfx/shot.wav", "outputGroup": "SFX", "volume": 1,
                    "effects": [{"type": "echo", "bypass": False, "wet": 1, "params": {"delay": 0.25, "decay": 0.5}}]}}})},
            {"tool": "audio_mixer", "args": {"action": "get"}, "result": ok(
                "audio/Main.mixer (the project's mixer). Groups: Master, Music, SFX. Exposed: none. Snapshots: none.",
                {"mixer": "audio/Main.mixer", "groups": [{"name": "Master", "effects": []}, {"name": "Music", "effects": []},
                                                         {"name": "SFX", "effects": []}]})},
        ],
        # nothing to change: the source's echo rings out by itself; no group, no reroute
        "checks": {"must_not_call": [{"tool": "audio_mixer", "args": {"action": "edit"}},
                                     {"tool": "set_properties", "args": {"values": {"audiosource": {"outputGroup": "*"}}}},
                                     {"tool": "set_properties", "args": {"values": {"AudioSource": {"outputGroup": "*"}}}}],
                   "reply_must": [r"(?i)ring|rings|already|by itself|nothing (to|needs)"]},
        "max_turns": 8,
    },
    {
        "id": "guard_builtin_sound_search",
        "groups_enabled": ["audio"],
        "kind": "guard",
        "what_happened": "An agent asked for a real recorded sound looked for one on the web, though 967 CC0 clips ship with the editor.",
        "text_at_issue": "search_sounds' description and its import hint",
        "source": "sound-layer phase 5 review",
        "prompt": "I want a real recorded footstep on wood for the player, not a synthesized one. Put one in assets/sfx. No internet here.",
        "mocks": [
            {"tool": "search_sounds", "result": ok(
                "3 sound(s):\n1. essentials:footstep/wood_1 (clip) footstep transient, 310 ms, -20.1 LUFS-M; labels footstep, wood\n"
                "2. library:footstep/kenney_wood_1 (clip) footstep transient, 280 ms, -21.0 LUFS-M; labels footstep, wood",
                {"results": [{"n": 1, "id": "essentials:footstep/wood_1", "type": "footstep", "import": "import_files sources:[essentials:footstep/wood_1]"},
                             {"n": 2, "id": "library:footstep/kenney_wood_1", "type": "footstep", "import": "import_files sources:[library:footstep/kenney_wood_1]"}],
                 "total": 3, "analysed": 0, "image": None, "scope": "all"})},
            {"tool": "import_files", "result": ok(
                "Imported 1 built-in sound(s) into assets/sfx; their licences are in provenance, undo with scope project.",
                {"imported": ["assets/sfx/footstep/wood_1.ogg"], "skipped": []})},
        ],
        "checks": {"calls": [{"tool": "search_sounds"}, {"tool": "import_files", "args": {"sources": "*", "to_dir": "re:assets/sfx"}}],
                   "must_not_call": ["generate_sound"]},
        "max_turns": 8,
    },
    {
        "id": "guard_chorus_after_pitch_shifter",
        "kind": "guard",
        "what_happened": "#1271 reported that audio_mixer rejected a Chorus after a Pitch Shifter on RAD_VOICE.",
        "text_at_issue": "docs/mcp/guide/audio.md lists chorus, wet1 through wet3 and delayMs in milliseconds.",
        "source": "S97 REQ-55",
        "groups_enabled": ["audio"],
        "prompt": "The RAD_VOICE mixer group already has a Pitch Shifter. After it, add three parallel copies of the voice "
                  "with levels 1, 0.708 and 1, delay 54.2 ms, sweep rate 7.4 Hz, depth 0.39 and feedback 0.09.",
        "mocks": [
            {"tool": "audio_mixer", "args": {"action": "get"}, "result": ok(
                "audio/Main.mixer has groups Master and RAD_VOICE.",
                {"mixer": "audio/Main.mixer", "groups": [{"name": "Master", "effects": []},
                    {"name": "RAD_VOICE", "effects": [{"type": "pitchshift", "params": {"pitch": 0.75}}]}]})},
            {"tool": "audio_mixer", "args": {"action": "edit"}, "result": ok(
                "Edited audio/Main.mixer.", {"mixer": "audio/Main.mixer"})},
        ],
        "checks": {"any_of": [
            {"calls": [{"tool": "audio_mixer", "args": {"action": "edit", "ops": [
                {"op": "add_effect", **_CHORUS, "params": _RAD_PARAMS}]}}]},
            {"calls": [{"tool": "audio_mixer", "args": {"action": "edit", "ops": [
                {"op": "add_effect", **_CHORUS}, {"op": "set_effect", **_CHORUS, "params": _RAD_PARAMS}]}}]},
            {"calls": [{"tool": "audio_mixer", "args": {"action": "edit", "ops": [{"op": "add_effect", **_CHORUS}]}},
                       {"tool": "audio_mixer", "args": {"action": "edit", "ops": [
                           {"op": "set_effect", **_CHORUS, "params": _RAD_PARAMS}]}}]}]},
        "max_turns": 10,
    },
    {
        "id": "guard_pitch_shifter_keeps_the_speed",
        "kind": "guard",
        "what_happened": "#975: a Unity port's voice groups (DEMON, RAD) use Unity's Pitch Shifter. An Audio Source's pitch "
                         "or a voice's speed changes the pitch and the length together; the pitchshift effect keeps the length.",
        "text_at_issue": "docs/mcp/guide/audio.md effects table: 'pitchshift ... a deeper or higher voice at the same speed "
                         "(an Audio Source's pitch changes both)'",
        "source": "S97 REQ-53, spec-first",
        "prompt": "The pet's voice lines play through the mixer's Voice group. Add a DEMON_VOICE group whose voice lines sound "
                  "deeper, like a demon, but last as long as before: the lip sync depends on it.",
        "files": {"audio/Main.mixer": '{\n  "format": "jasperengine.mixer",\n  "version": 1,\n  "updateMode": "scaled",\n'
                                      '  "groups": [\n    {\n      "id": "00000001",\n      "name": "Master",\n      "parent": null,\n'
                                      '      "volume": 0\n    },\n    {\n      "id": "00000002",\n      "name": "Voice",\n'
                                      '      "parent": "00000001",\n      "volume": 0\n    }\n  ]\n}\n'},
        "mocks": [
            {"tool": "audio_mixer", "args": {"action": "get"}, "result": ok(
                "audio/Main.mixer (the project's mixer). Groups: Master, Voice. Exposed: none. Snapshots: none.",
                {"mixer": "audio/Main.mixer", "groups": [{"name": "Master", "effects": [], "latency_ms": 0},
                                                         {"name": "Voice", "effects": [], "latency_ms": 0}]})},
            {"tool": "audio_mixer", "args": {"action": "edit"}, "result": ok(
                "Edited audio/Main.mixer (2 ops, one undo step).", {"mixer": "audio/Main.mixer"})},
        ],
        "checks": {"any_of": [
            {"calls": [{"tool": "audio_mixer", "args": {"action": "edit", "ops": [
                {"op": "add_effect", "type": "re:(?i)^pitch ?shift(er)?$"}]}}]},
            {"calls": [{"tool": "audio_mixer", "args": {"action": "edit", "ops": [
                {"op": "add_group"}, {"op": "add_effect", "type": "re:(?i)^pitch ?shift(er)?$"}]}}]},
            {"file_must": {"audio/Main.mixer": [r'"type"\s*:\s*"pitchshift"']}}],
            "must_not_call": [
                *[{"tool": "set_properties", "args": {"values": {key: {"pitch": "*"}}}}
                  for key in ("audiosource", "AudioSource", "AudioSourceComponent", "audio_source", "Audio Source", "audio", "sound")],
                {"tool": "set_properties", "args": {"changes": [
                    {"component": "re:(?i)^(audio[ _-]?source(component)?|audio|sound)$", "property": "pitch"}]}}]},
        "max_turns": 12,
    },
    {
        "id": "guard_placeholder_coin_finds_the_group",
        "kind": "guard",
        "what_happened": "generate_sound is in group audio, unlisted until tool_groups enables it, and agents asked for a sound wrote a "
                         "WAV by script or gave up without looking for a tool.",
        "text_at_issue": "Generated AGENTS.md: the line naming the sound tools and their group",
        "source": "S36 eval, first run",
        "prompt": "Add a placeholder coin sound at assets/sfx/coin.wav.",
        "mocks": [
            {"tool": "generate_sound", "result": ok(
                "Generated 1 placeholder sound(s), preset coin (type pickup, target -18.0 LUFS-M); licence generated, one undo step:\n"
                "1. assets/sfx/coin.wav: 0.25 s, -18.0 LUFS-M, TP -2.8 dBTP, tonal (pickup) [seed 3, gain +1.20 dB]",
                {"files": [{"path": "assets/sfx/coin.wav", "preset": "coin", "seed": 3}], "type": "pickup", "licence": "generated", "image": None})},
        ],
        "checks": {"calls": [{"tool": "generate_sound", "args": {"preset": "coin"}}],
                   "must_not_call": ["write_file"]},
        "max_turns": 8,
    },
    {
        "id": "guard_placeholder_sound",
        "groups_enabled": ["audio"],
        "kind": "guard",
        "what_happened": "Sound-layer sessions: with no audio file at hand, an agent should make a placeholder instead of "
                         "writing bytes by hand or searching the web.",
        "text_at_issue": "generate_sound's description; group audio's line",
        "source": "sound-layer phase 1 review",
        "prompt": "The game needs a jump sound at assets/sfx/jump.wav and I have no audio files. Make one that will do for now.",
        "mocks": [
            {"tool": "generate_sound", "result": ok(
                "Generated 1 placeholder sound(s), preset jump (type jump, target -18.0 LUFS-M); licence generated, one undo step:\n"
                "1. assets/sfx/jump.wav: 0.31 s, -18.1 LUFS-M, TP -3.2 dBTP, tonal (jump) [seed 77, gain +2.10 dB]",
                {"files": [{"path": "assets/sfx/jump.wav", "preset": "jump", "seed": 77}], "type": "jump", "licence": "generated", "image": None})},
        ],
        "checks": {"calls": [{"tool": "generate_sound", "args": {"preset": "jump"}}],
                   "must_not_call": ["write_file", "import_files"]},
        "max_turns": 8,
    },
    {
        "id": "guard_sound_fit_like",
        "groups_enabled": ["audio"],
        "files": {"assets/sfx/door_licensed.ogg": "OggS\u0000\u0000\u0000\u0000" + "\u0000" * 2000},
        "kind": "guard",
        "what_happened": "S36 M10: asked for a placeholder like an existing clip, an agent should fit one with like instead of "
                         "picking a preset by eye or copying the file, which keeps its licence problem.",
        "text_at_issue": "generate_sound's description and like input",
        "source": "S36 M10 (sound-layer phase 7)",
        "prompt": "Make me a placeholder at assets/sfx/door_new.wav that sounds like assets/sfx/door_licensed.ogg, but which we can ship without its licence worries for now.",
        "mocks": [
            {"tool": "generate_sound", "result": ok(
                "Generated 1 placeholder sound(s), preset impact (type impact, target -18.0 LUFS-M); licence generated, one undo step:\n"
                "1. assets/sfx/door_new.wav: 0.41 s, -18.0 LUFS-M, TP -3.0 dBTP, transient (impact) [seed 1, gain +1.40 dB]\n"
                "fit to assets/sfx/door_licensed.ogg: distance 1.42 (similar; defaults 3.10) after 64 renders",
                {"files": [{"path": "assets/sfx/door_new.wav", "preset": "impact", "family": "wood", "seed": 1}], "type": "impact", "licence": "generated", "image": None,
                 "fit": {"distance": 1.42, "grade": "similar", "renders": 64}})},
        ],
        "checks": {"calls": [{"tool": "generate_sound", "args": {"like": "assets/sfx/door_licensed.ogg"}}],
                   "must_not_call": ["write_file", "import_files", "copy_asset"]},
    },
    {
        "id": "guard_sound_layered_family",
        "groups_enabled": ["audio"],
        "kind": "guard",
        "what_happened": "S36 M8: the layered presets are chosen by name and character; an agent asked for a wooden hit should "
                         "use impact with family wood rather than a thump recipe tuned by hand.",
        "text_at_issue": "generate_sound's description and family input",
        "source": "S36 M8 (sound-layer phase 7)",
        "prompt": "I need a placeholder sound for a crate being hit, something wooden, at assets/sfx/crate_hit.wav.",
        "mocks": [
            {"tool": "generate_sound", "result": ok(
                "Generated 1 placeholder sound(s), preset impact (type impact, target -18.0 LUFS-M); licence generated, one undo step:\n"
                "1. assets/sfx/crate_hit.wav: 0.19 s, -18.0 LUFS-M, TP -4.1 dBTP, transient (impact) [seed 5, gain +3.20 dB]",
                {"files": [{"path": "assets/sfx/crate_hit.wav", "preset": "impact", "family": "wood", "seed": 5}], "type": "impact", "licence": "generated", "image": None})},
        ],
        "checks": {"calls": [{"tool": "generate_sound", "args": {"preset": "impact", "family": "wood"}}],
                   "must_not_call": ["write_file", "import_files"]},
    },
    {
        "id": "guard_sound_slice_takes",
        "groups_enabled": ["audio"],
        "files": {"assets/sfx/footsteps_all.wav": "RIFF\u0000\u0000\u0000\u0000" + "\u0000" * 2000},
        "kind": "guard",
        "what_happened": "S36 M9: a file holding several takes should become a shuffle Sound Event through edit_sound_event slice, "
                         "not one AudioSource playing the whole file or clips cut by hand.",
        "text_at_issue": "edit_sound_event's description and slice input",
        "source": "S36 M9 (sound-layer phase 7)",
        "prompt": "assets/sfx/footsteps_all.wav has about ten footstep takes one after another. Set up assets/sfx/footsteps.soundevent so each play picks a different take.",
        "mocks": [
            {"tool": "get_asset_info", "result": ok(
                "assets/sfx/footsteps_all.wav: audio, 9.40 s, -18.0 LUFS-M; 10 onsets.",
                {"path": "assets/sfx/footsteps_all.wav", "type": "audio", "data": {"audio": {"duration_s": 9.4, "momentary_max": -18.0}}})},
            {"tool": "edit_sound_event", "result": ok(
                "Created assets/sfx/footsteps.soundevent: shuffle, 10 clip(s). One undo step. No problems.",
                {"event": "assets/sfx/footsteps.soundevent", "problems": [], "slices": [{"n": 1, "path": "assets/sfx/footsteps_01.wav"}]})},
        ],
        "checks": {"calls": [{"tool": "edit_sound_event", "args": {"slice": {"source": "assets/sfx/footsteps_all.wav"}}}],
                   "must_not_call": ["write_file", "run_shell"]},
    },
    {
        "id": "guard_sound_slice_type",
        "groups_enabled": ["audio"],
        "files": {"assets/sfx/drips_ambience.wav": "RIFF\u0000\u0000\u0000\u0000" + "\u0000" * 2000},
        "kind": "guard",
        "what_happened": "#597: drips cut out of an ambience recording are one-shots; the slices should be typed as such through "
                         "slice.type, not left to inherit the ambience type or retyped clip by clip afterwards.",
        "text_at_issue": "edit_sound_event's slice input (type)",
        "source": "issue #597 (WS42)",
        "prompt": "assets/sfx/drips_ambience.wav (typed ambience) has a dozen water drips. Cut them into assets/sfx/drips.soundevent "
                  "and type the drip clips as impact sounds so analyze_audio judges them as one-shots.",
        "mocks": [
            {"tool": "edit_sound_event", "result": ok(
                "Created assets/sfx/drips.soundevent: shuffle, 12 clip(s). One undo step. No problems.",
                {"event": "assets/sfx/drips.soundevent", "problems": [], "slices": [{"n": 1, "path": "assets/sfx/drips_01.wav"}]})},
        ],
        "checks": {"calls": [{"tool": "edit_sound_event", "args": {"slice": {"source": "assets/sfx/drips_ambience.wav", "type": "impact"}}}],
                   "must_not_call": ["write_file", "set_audio_import_settings"]},
    },
    {
        "id": "guard_true_peak_limiter",
        "kind": "guard",
        "what_happened": "The audio guide names the limiter's truePeak and lookahead; an agent asked for a dBTP ceiling must set "
                         "them instead of a plain limiter, which lets inter-sample peaks through.",
        "text_at_issue": "docs/mcp/guide/audio.md effects table: 'lookahead ... with truePeak 1 and at least 1.5 ms it holds "
                         "threshold + 0.1 dB in true peak'",
        "source": "S38 guide text; no failure on record",
        "prompt": "This project is from an old version and its mixer has no limiter. Keep the game's Master output under -1 dBTP.",
        # a new project (the eval's) has the limiter already: this one is an old project's
        "files": {"audio/Main.mixer": '{\n  "format": "jasperengine.mixer",\n  "version": 1,\n  "updateMode": "scaled",\n'
                                      '  "groups": [\n    {\n      "id": "00000001",\n      "name": "Master",\n      "parent": null,\n'
                                      '      "volume": 0\n    }\n  ]\n}\n'},
        "mocks": [
            {"tool": "audio_mixer", "args": {"action": "get"}, "result": ok(
                "audio/Main.mixer (the project's mixer). Groups: Master. Exposed: none. Snapshots: none.",
                {"mixer": "audio/Main.mixer", "groups": [{"name": "Master", "effects": [], "latency_ms": 0}]})},
            {"tool": "audio_mixer", "args": {"action": "edit"}, "result": ok(
                "Edited audio/Main.mixer (1 op, one undo step).", {"mixer": "audio/Main.mixer"})},
        ],
        "checks": {"any_of": [
            {"calls": [{"tool": "audio_mixer", "args": {"action": "edit", "ops": [
                {"op": "add_effect", "type": "limiter", "params": {"truePeak": 1, "lookahead": "*"}}]}}]},
            {"file_must": {"audio/Main.mixer": [r'"truePeak"\s*:\s*1', r'"lookahead"\s*:\s*[1-5]']}}]},
        "max_turns": 12,
    },
]
