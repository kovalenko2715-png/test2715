"""An Audio Source's own effects (docs/specs/S97-audio-gaps.md REQ-1, REQ-5, REQ-41, REQ-42; AC7):
add_component "Audio Low Pass Filter" gives an empty GameObject an Audio Source holding one lowpass
and undo removes both in one step, a second filter alias goes on the same source, set_properties
refuses an effect type or parameter a source has not with the valid ones in the error, and in Play
the Lua AudioSourceEffect sets and moves a parameter the component then holds.
"""

import re

from audio_refs import write_tone
import harness
from harness import Editor

EDITOR = {"create": True, "name": "Audio Source Effects", "env": {"JASPERENGINE_AUDIO_BACKEND": "deterministic"}}
CI = True


def audio_of(entity: dict) -> dict | None:
    comps = entity["components"]
    key = next((k for k in comps if k.lower() in ("audiosource", "audiosourcecomponent")), None)
    return comps[key] if key else None


async def test_add_component_filter_aliases(ed: Editor):
    await ed.call("create_entity", name="Radio", type="empty")
    got = await ed.call("get_entity", entity="Radio")
    ed.check(audio_of(got) is None, "an empty GameObject")

    added = await ed.call("add_component", entity="Radio", component="Audio Low Pass Filter")
    ed.check_eq([a.get("effect") for a in added["added"]], ["lowpass"], f"{added}")
    audio = audio_of(await ed.call("get_entity", entity="Radio"))
    ed.check(audio is not None, "the Audio Source came first")
    ed.check_eq([e["type"] for e in audio["effects"]], ["lowpass"], f"{audio.get('effects')}")

    await ed.call("undo")
    ed.check(audio_of(await ed.call("get_entity", entity="Radio")) is None, "one undo removes the effect and the source")
    await ed.call("redo")
    await ed.call("add_component", entity="Radio", component=["AudioEchoFilter"])
    audio = audio_of(await ed.call("get_entity", entity="Radio"))
    ed.check_eq([e["type"] for e in audio["effects"]], ["lowpass", "echo"], "a second filter goes on the same source")


async def test_set_properties_refuses_what_a_source_cannot_hold(ed: Editor):
    error = await ed.call("set_properties", entity="Radio", expect_error=True,
                          values={"audiosource": {"effects": [{"type": "muffle"}]}})
    ed.check("lowpass" in error and "highpass" in error and "muffle" in error, f"the valid types: {error}")
    error = await ed.call("set_properties", entity="Radio", expect_error=True,
                          values={"audiosource": {"effects": [{"type": "limiter"}]}})
    ed.check("audio_mixer" in error, f"a group-only effect points at the mixer: {error}")
    error = await ed.call("set_properties", entity="Radio", expect_error=True,
                          values={"audiosource": {"effects": [{"type": "lowpass", "params": {"frequency": 500}}]}})
    ed.check("cutoff" in error and "resonance" in error, f"the valid parameters: {error}")
    error = await ed.call("set_properties", entity="Radio", expect_error=True,
                          values={"audiosource": {"effects": [{"type": "lowpass"}] * 5}})
    ed.check("4" in error, f"up to 4: {error}")
    # S97 REQ-49: a source can hold a Pitch Shifter (the voice repeater's case)
    error = await ed.call("set_properties", entity="Radio", expect_error=True,
                          values={"audiosource": {"effects": [{"type": "pitchshift", "params": {"semitones": -5}}]}})
    ed.check(re.search(r"\bpitch\b", error), f"the valid parameters: {error}")
    await ed.call("set_properties", entity="Radio",
                  values={"audiosource": {"effects": [{"type": "pitchshift", "params": {"pitch": 1.85}}]}})
    audio = audio_of(await ed.call("get_entity", entity="Radio"))
    ed.check_eq(audio["effects"][0]["type"], "pitchshift", f"{audio['effects']}")
    ed.check_eq(audio["effects"][0]["params"]["pitch"], 1.85, f"{audio['effects']}")

    await ed.call("set_properties", entity="Radio",
                  values={"audiosource": {"effects": [{"type": "lowpass", "params": {"cutoff": 500}}]}})
    audio = audio_of(await ed.call("get_entity", entity="Radio"))
    ed.check_eq(audio["effects"][0]["params"]["cutoff"], 500, f"{audio['effects']}")


async def test_lua_moves_a_parameter_in_play(ed: Editor):
    write_tone(ed.project / "sounds/tone.wav", seconds=2.0)
    await ed.call("sync_files")
    await ed.call("set_properties", entity="Radio",
                  values={"audiosource": {"filename": "sounds/tone.wav", "looping": True, "state": "playing"}})
    await ed.call("play", action="start", fixed_fps=20, auto_pause=True)
    try:
        await ed.call("wait", frames=4)
        got = (await ed.call("eval_lua", code="""
            local src = object('Radio', 'AudioSource')
            local lp = src:getEffect('lowpass')
            moved = lp:setParameter('cutoff', 2000, 0.3)
            return {lp.type, lp.index, src:getEffectCount(), lp:hasParameter('resonance'), lp:hasParameter('decay'), moved}""")
        )["values"][0]
        ed.check_eq(got, ["lowpass", 1, 1, True, False, True], "AudioSourceEffect")
        await ed.call("wait", frames=12)
        got = (await ed.call("eval_lua", code="""
            return object('Radio', 'AudioSource'):getEffect(1):getParameter('cutoff')"""))["values"][0]
        ed.check(abs(got - 2000) < 1, f"the timed change ended at 2000 Hz: {got}")
        runtime = await ed.call("get_runtime_entity", entity="Radio", include_script_state=False)
        # the list whole, or flattened into its elements' paths
        effects = harness.find_key(runtime, "effects")
        params = effects[0]["params"] if isinstance(effects, list) and effects else harness.find_key(runtime, "effects[0].params")
        cutoff = params.get("cutoff") if isinstance(params, dict) else harness.find_key(runtime, "effects[0].params.cutoff")
        ed.check(isinstance(cutoff, (int, float)) and abs(cutoff - 2000) < 1,
                 f"the component holds the value heard: {harness.find_key(runtime, 'components')}")
    finally:
        await ed.call("play", action="stop")


async def test_listener_reverb_zone_and_occlusion(ed: Editor):
    # S104 (#613): the Audio Listener and Audio Reverb Zone components and a source's occlusion, driven and read over MCP
    r = await ed.call_raw("audio_mixer", {"action": "edit", "ops": [
        {"op": "add_group", "name": "SFX"}, {"op": "add_effect", "group": "SFX", "type": "reverb", "wet": 0}]})
    ed.check(not r.is_error, f"the mixer: {r.text[:300]}")
    await ed.call("create_entity", name="Player", type="empty")
    await ed.call("add_component", entity="Player", component="audiolistener")
    await ed.call("create_entity", name="Cave", type="empty")
    await ed.call("add_component", entity="Cave", component="Audio Reverb Zone")
    await ed.call("set_properties", entity="Cave", values={"audioreverbzone": {"minDistance": 50, "maxDistance": 60, "outputGroup": "SFX", "wet": 0.4}})
    await ed.call("set_properties", entity="Radio", values={"audiosource": {"occlusion": True, "occlusionVolume": 0.3, "spatialBlend": 1}})
    cave = await ed.call("get_entity", entity="Cave")
    zone = next(v for k, v in cave["components"].items() if k.lower().replace(" ", "").startswith("audioreverbzone"))
    ed.check_eq((zone["minDistance"], zone["maxDistance"], zone["outputGroup"]), (50, 60, "SFX"), f"{zone}")
    radio = audio_of(await ed.call("get_entity", entity="Radio"))
    ed.check_eq((radio["occlusion"], radio["occlusionVolume"]), (True, 0.3), f"{radio}")

    await ed.call("play", action="start", fixed_fps=20, auto_pause=True)
    try:
        await ed.call("wait", frames=6)
        audio = (await ed.call("get_play_state"))["audio"]
        ed.check_eq(audio["listener"]["by"], "audio_listener", f"{audio.get('listener')}")
        ed.check(audio["listener"]["entity"]["path"].endswith("Player"), f"{audio['listener']}")
        zone = audio.get("reverb_zone")
        ed.check(zone and zone["weight"] == 1 and zone["group"] == "SFX" and zone["has_reverb"], f"inside the zone: {zone}")
        got = (await ed.call("eval_lua", code="""
            local go = GameObject.find('Player')
            go:getAudioListener().enabled = false
            local zone = GameObject.find('Cave'):getAudioReverbZone()
            return {zone.wet, zone.outputGroup, object('Radio', 'AudioSource'):getAudioSourceComponent().occlusion}""")
        )["values"][0]
        ed.check(abs(got[0] - 0.4) < 1e-6 and got[1:] == ["SFX", True], f"the Lua fields: {got}")
        await ed.call("wait", frames=4)
        audio = (await ed.call("get_play_state"))["audio"]
        ed.check(audio.get("listener", {}).get("by") != "audio_listener", f"a disabled listener: the camera hears: {audio.get('listener')}")
    finally:
        await ed.call("play", action="stop")


async def test_audio_chorus_filter_alias(ed: Editor):
    scene = (await ed.call("create_scene", name="Chorus", type="3d"))["scene"]["id"]
    await ed.call("create_entity", scene=scene, name="Doubled", type="empty")
    added = await ed.call("add_component", scene=scene, entity="Doubled", component="Audio Chorus Filter")
    ed.check_eq([a.get("effect") for a in added["added"]], ["chorus"], "the filter adds a Chorus")
    await ed.call("undo", scene=scene)
    ed.check(audio_of(await ed.call("get_entity", scene=scene, entity="Doubled")) is None, "one undo removes the source and filter")
    await ed.call("redo", scene=scene)
    await ed.call("set_properties", scene=scene, entity="Doubled", values={"audiosource": {"effects": [
        {"type": "chorus", "params": {"delayMs": 54.2, "wet2": 0.708, "feedback": -0.5}}]}})
    await ed.call("save_scene", scene=scene, path="scenes/Chorus.scene")
    await ed.call("close_scene", scene=scene, unsaved="discard")
    scene = (await ed.call("open_scene", scene="scenes/Chorus.scene"))["scene"]["id"]
    audio = audio_of(await ed.call("get_entity", scene=scene, entity="Doubled"))
    fx = audio["effects"][0]
    ed.check_eq(fx["type"], "chorus", "source effect type")
    ed.check_eq(fx["params"]["feedback"], -0.5, "signed feedback")
    ed.check(abs(fx["params"]["delayMs"] - 54.2) < 1e-5, f"milliseconds {fx}")
    await ed.call("play", action="start", scene=scene, auto_pause=False)
    try:
        values = (await ed.call("eval_lua", code="""
            local fx = object('Doubled', 'AudioSource'):getEffect('chorus')
            assert(fx:setParameter('depth', 0.39))
            return fx:getParameter('wet2'), fx:getParameter('depth')"""))["values"]
        ed.check(abs(values[0] - 0.708) < 1e-5 and abs(values[1] - 0.39) < 1e-5, f"source controls {values}")
    finally:
        await ed.call("play", action="stop")
