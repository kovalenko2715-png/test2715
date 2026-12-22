"""The Inspector's checkboxes run script callbacks while playing (script-lifecycle 8.1): a script's
enabled checkbox and the GameObject's Active checkbox, clicked like a human with xdotool, fire
onEnable / onDisable, also when those instantiate many GameObjects (the component arrays move)
or destroy one at once, without crashing the editor (the Inspector runs these commands after its
drawing). Widgets are found through the editor's test-only locator (Editor(ui_probe=True)).
"""

from __future__ import annotations

import ui_input

from harness import Editor

EDITOR = {"xvfb": "harness", "create": True, "name": "Lifecycle Inspector", "ui_probe": True}
CI = True

TOGGLE = """local Toggle = {}
function Toggle:onEnable()
    if self.gameObject.name ~= "Host" then return end
    print("toggle enable")
    if self.enabledBefore then
        for i = 1, 64 do GameObject.instantiate(self.gameObject) end
    end
    self.enabledBefore = true
end
function Toggle:onDisable()
    if self.gameObject.name ~= "Host" then return end
    print("toggle disable")
    local victim = GameObject.find("Victim")
    if victim then GameObject.destroyImmediate(victim) end
end
return Toggle
"""


async def click_probe(ui: ui_input.Ui, name: str):
    x0, y0, x1, y1 = await ui.wait_probe(name, frames=80)
    await ui.click(ui.at(((x0 + x1) / 2, (y0 + y1) / 2)))
    await ui.ed.call("wait", frames=3)


def toggles(entries: list[dict]) -> list[str]:
    return [e["message"] for e in entries if e["message"].startswith("toggle ")]


async def test_inspector_toggles_run_callbacks_safely(ed: Editor):
    ui = ui_input.for_editor(ed)
    host = (await ed.call("create_entity", name="Host", type="empty"))["entity_id"]
    await ed.call("create_entity", name="Victim", type="empty")
    await ed.call("create_script", kind="lua", name="Toggle", content=TOGGLE, entity=host)
    await ed.console_since(None)
    await ed.call("play", action="start", fixed_fps=60)
    try:
        await ed.call("wait", frames=3)
        ed.check_eq(toggles(await ed.console_since()), ["toggle enable"])
        before = len((await ed.call("list_runtime_entities"))["entities"])
        await ed.call("select_entities", entities=[host])
        ui.focus()

        await click_probe(ui, "inspector.scriptEnabled.0")      # off: onDisable destroys Victim at once
        ed.check_eq(toggles(await ed.console_since()), ["toggle disable"])
        live = await ed.call("get_runtime_entity", entity="Host")
        ed.check_eq(live["scripts"][0]["enabled"], False)
        await click_probe(ui, "inspector.scriptEnabled.0")      # on: onEnable instantiates 64 copies
        lines = toggles(await ed.console_since())
        ed.check(lines and lines[0] == "toggle enable", f"onEnable from the checkbox: {lines}")
        after = len((await ed.call("list_runtime_entities"))["entities"])
        ed.check(after >= before + 63, f"the copies exist ({before} -> {after})")

        await click_probe(ui, "inspector.active")               # Active off: onDisable of the host
        lines = toggles(await ed.console_since())
        ed.check("toggle disable" in lines, f"onDisable from the Active checkbox: {lines}")
        state = await ed.call("eval_lua", code="return object('Host').activeSelf")
        ed.check_eq(state["values"], [False], "the Active checkbox deactivated the host")
        await ed.check_alive()
    finally:
        await ed.call("play", action="stop", fixed_fps=0)
    await ed.check_alive()
