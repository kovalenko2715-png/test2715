#!/usr/bin/env python3
# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Writes tools/fixtures/vfx/smoke (docs/specs/VFX-visual-effects.md AC14), the smoke test's project
of a Visual Effect: an editor-made project (driven over MCP, tools/mcp/harness.py) whose scene
VfxSmoke has a GameObject with a Visual Effect playing the reference blast
(tools/fixtures/vfx/reference_blast.vfx, copied to assets/fx/), and a Lua script on it that logs
when the effect plays past half a second and when its `impact` marker fires. smoke-expect.txt lists
the lines the exported game must log (tools/smoke-test.sh), so the component, its effect and the
`vfx` module survive the export in a prebuilt and a compiled player:

    uv run --no-project --with-requirements tools/mcp/requirements.txt python tools/fixtures/make_vfx_smoke_fixture.py
    tools/smoke-test.sh tools/fixtures/vfx/smoke
    SMOKE_METHOD=compile tools/smoke-test.sh tools/fixtures/vfx/smoke
"""

from __future__ import annotations

import asyncio
import shutil
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / "tools" / "mcp"))

from harness import Editor  # noqa: E402

EFFECT = "assets/fx/reference_blast.vfx"

CHECKER = """---@class VfxSmokeCheck : ScriptInstance
-- On the Visual Effect: it plays its effect (the reference blast) and fires its impact marker
local VfxSmokeCheck = { properties = {} }

function VfxSmokeCheck:init()
    self.fx = VisualEffect(self.scene, self.entity)
    self.reported = false
    self.fx:onMarker("impact", function(name)
        Log.print("[gate] vfx marker " .. name)
    end)
    RegisterEngineEvent(self, "onUpdate")
end

function VfxSmokeCheck:onUpdate()
    if self.reported or not self.fx.isPlaying or self.fx.time < 0.5 then return end
    self.reported = true
    Log.print(string.format("[gate] vfx playing, duration %.1f", self.fx.duration))
end

return VfxSmokeCheck
"""

EXPECT = """# tools/smoke-test.sh: lines the exported game logs (tools/fixtures/make_vfx_smoke_fixture.py)
[gate] vfx marker impact
[gate] vfx playing, duration 2.2
"""


async def main() -> int:
    target = REPO / "tools" / "fixtures" / "vfx" / "smoke"
    blast = (REPO / "tools" / "fixtures" / "vfx" / "reference_blast.vfx").read_text()
    async with Editor(create=True, name="Visual Effect Smoke", label="fixture-vfx-smoke") as ed:
        await ed.call("write_file", path=EFFECT, content=blast)
        made = await ed.call("create_scene", name="VfxSmoke", type="3D", path="VfxSmoke", close_previous=True, unsaved="discard", in_build=True)
        sid = made["scene"]["id"]
        await ed.call("edit_build_scenes", action="set_start", scene=sid)
        host = (await ed.call("create_entity", scene=sid, name="Blast"))["entity_id"]
        await ed.call("add_component", entity=host, component="visualeffect", values={"visualeffect": {"effect": EFFECT}})
        await ed.call("create_script", kind="lua", name="VfxSmokeCheck", content=CHECKER, scene=sid, entity=host)
        await ed.call("save_project")
        if target.exists():
            shutil.rmtree(target)
        shutil.copytree(ed.project, target, ignore=shutil.ignore_patterns(".jasperengine", "build", ".clangd", ".vscode", ".luarc.json", "AGENTS.md",
                                                                  "CLAUDE.md", "CMakeLists.txt", ".gitignore", ".gitattributes"))
    (target / "smoke-expect.txt").write_text(EXPECT)
    print(f"[fixture] wrote {target}: {sorted(str(p.relative_to(target)) for p in target.rglob('*') if p.is_file())}")
    return 0


if __name__ == "__main__":
    sys.exit(asyncio.run(main()))
