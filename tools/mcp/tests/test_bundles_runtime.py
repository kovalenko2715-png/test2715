"""Content bundles in a real player (docs/specs/content-bundles.md AC5, AC6, AC7, AC10's end-to-end half, AC11):
a game built with `base` only downloads and mounts a minigame bundle and plays its scene; the newest copy of a
shared file wins whatever order the files come in; a newer base file replaces the embedded menu and an older
one is ignored; an older bundle that uses a name the newest copy of a shared module lost runs its own copy
while the newer bundle runs the newest, and is refused (needs_update) when the module is single-copy; a release player refuses an unsigned bundle; a base file whose menu fails twice at start is
disabled and the embedded menu runs again; --scene starts in a scene only a bundle file has; AC18: a newer base mounted
with Apply Updates: When Mounted reaches the running menu (its module hot reloaded with its state kept, a module that does
not compile kept and reported, its new tag defined, its menu scene new at the next load), and the same mount At Next
Start changes nothing until the next start.

The project is made here (menu, a download-only minigame and a bonus bundle, a shared Lua module, a shared
text file), the bundles are exported with the CLI at fixed stamps above the player build's (SOURCE_DATE_EPOCH),
and the run's prebuilt glcore release runtime plays them headless. Needs JASPER_SLOW_BUILD=1, like
test_build_profiles.py::test_profile_runs_in_a_real_player.
"""

import asyncio
import functools
import http.server
import json
import os
import re
import shutil
import subprocess
import sys
import threading
from pathlib import Path

import build_cache
import harness
from harness import Editor, skip
from job_result import wait_build, wait_job

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_build_method import png_bytes  # noqa: E402

CI = True
PREBUILT_PLAYERS = ["glcore-release"]
EDITOR = {"create": True, "name": "Bundles Runtime"}
# a player build, seven bundle exports and nineteen headless runs
TIMEOUT = 5400

PLAYER_STAMP = 1000

ECONOMY = 'local M = {}\nfunction M.name() return "economy-%s" end\nreturn M\n'
# the minigame's build of the module has a function the others lack (AC7)
ECONOMY_OLD = 'local M = {}\nfunction M.name() return "economy-%s" end\nfunction M.oldName() return "old-%s" end\nreturn M\n'

MENU = """local Menu = {}
function Menu:start()
    if _G.bundlesApplied then
        print("menu again label=" .. require("shared.Label").label() .. " new=" .. tostring(GameObject.find("MenuNew") ~= nil)
              .. " text=" .. tostring(File.readText("asset://data/menu.txt")))
        return
    end
    local E = require("shared.Economy")
    print("menu economy=" .. E.name() .. " shared=" .. tostring(File.readText("asset://data/shared.txt")))
    print("menu label=" .. tostring(File.readText("asset://data/menu.txt")))
    for _, b in ipairs(Bundles.list()) do
        print("bundle " .. b.name .. " " .. b.stamp .. " " .. b.source .. " " .. b.status)
        if #b.privateModules > 0 then print("private " .. b.name .. " " .. table.concat(b.privateModules, ",")) end
    end
    local args = System.args or {}
    if args[1] == "download" then
        -- the catalog says what to download and where (R66): one file per build, beside the one in use
        local catalog = "data://downloaded.jcatalog"
        Http.download(args[2] .. "/" .. args[3], catalog, function(got)
            if not got.ok then print("download failed " .. got.error) return end
            local rows, cerr = Bundles.compare(catalog)
            if not rows then print("compare error " .. cerr.code .. ": " .. cerr.message) return end
            for _, row in ipairs(rows) do
                print("compare " .. row.name .. " " .. row.status .. " " .. row.path)
                if row.status == "not_installed" or row.status == "update_available" then
                    Http.download(args[2] .. "/" .. row.file, row.path, function(response)
                        if not response.ok then print("download failed " .. response.error) return end
                        Bundles.mount(row.path, {}, function(result, err)
                            if err then print("mount error " .. err.code .. ": " .. err.message) return end
                            print("mounted " .. table.concat(result.activated, ",") .. " scenes=" .. table.concat(result.scenes, ","))
                            SceneManager.loadScene("Mini")
                        end)
                    end)
                end
            end
        end)
    elseif args[1] == "play" then
        SceneManager.loadScene("Mini")
    elseif args[1] == "bonus" then
        SceneManager.loadScene("Bonus")
    elseif args[1] == "apply" or args[1] == "apply-next" then
        self:apply(args)
    end
end
-- AC18: downloads a newer base and mounts it When Mounted ("apply") or At Next Start ("apply-next"), then loads the menu again
function Menu:apply(args)
    local L = require("shared.Label")
    local F = require("shared.Fragile")
    L.bump()
    L.bump()
    print("before label=" .. L.label() .. " count=" .. L.count .. " fragile=" .. F.value())
    self.gameObject.tag = "Bonus"
    print("before tag=" .. self.gameObject.tag)
    local path = Bundles.directory .. args[3]
    Http.download(args[2], path, function(response)
        if not response.ok then print("download failed " .. response.error) return end
        local mode = args[1] == "apply" and "when_mounted" or "next_start"
        Bundles.mount(path, {apply = mode}, function(result, err)
            if err then print("apply error " .. err.code .. ": " .. err.message) return end
            local reloaded, failed = {}, {}
            for _, r in ipairs(result.reloaded) do reloaded[#reloaded + 1] = r.path end
            for _, r in ipairs(result.failedToReload) do failed[#failed + 1] = r.path .. "(" .. tostring(r.error) .. ")" end
            print("applied status=" .. result.status .. " reloaded=" .. table.concat(reloaded, ",") .. " failed=" .. table.concat(failed, ","))
            print("after label=" .. L.label() .. " count=" .. L.count .. " fragile=" .. F.value())
            self.gameObject.tag = "Bonus"
            print("after tag=" .. self.gameObject.tag)
            _G.bundlesApplied = true
            SceneManager.loadScene("Menu")
        end)
    end)
end
return Menu
"""

# AC18: a module holding a value, and one whose newer copy does not compile
LABEL = 'local M = {}\nM.count = 0\nfunction M.label() return "label-%s" end\nfunction M.bump() M.count = M.count + 1 return M.count end\nreturn M\n'
FRAGILE = 'local M = {}\nfunction M.value() return "fragile-old" end\nreturn M\n'
FRAGILE_BROKEN = 'local M = {}\nfunction M.value( return "fragile-new" end\nreturn M\n'

BROKEN_MENU = MENU.replace("function Menu:start()\n", "function Menu:start()\n    error(\"menu is broken\")\n", 1)

MINI = """local Mini = {}
function Mini:start()
    local E = require("shared.Economy")
    print("mini economy=" .. E.name() .. " old=" .. E.oldName() .. " shared=" .. tostring(File.readText("asset://data/shared.txt"))
          .. " text=" .. tostring(File.readText("asset://data/mini.txt")))
    self.texture = Texture("art/mini.png")
    RegisterEngineEvent(self, "onUpdate")
end
function Mini:onUpdate()
    if not self.texture then return end
    local result = self.texture:load()
    if self.texture:getWidth() > 0 then
        print("mini texture width=" .. self.texture:getWidth())
        self.texture = nil
    elseif result.errorMessage ~= "" then
        print("mini texture failed: " .. result.errorMessage)
        self.texture = nil
    end
end
return Mini
"""

BONUS = """local Bonus = {}
function Bonus:start()
    print("bonus economy=" .. require("shared.Economy").name() .. " shared=" .. tostring(File.readText("asset://data/shared.txt")))
end
return Bonus
"""


async def test_bundles_in_a_real_player(ed: Editor):
    """AC5, AC6, AC10, AC11, AC18 end to end on the release glcore player"""
    if os.environ.get("JASPER_SLOW_BUILD", "") in ("", "0"):
        skip("set JASPER_SLOW_BUILD=1 to build and run a real player (the run builds its prebuilt runtime once)")
    await build_cache.player_runtime(ed, "glcore", "release")
    secret = ed.scratch.root / "keys" / "game.jbkey"
    env = {**build_cache.player_env("glcore", "release"), "JASPER_BUNDLE_SIGNING_KEY": str(secret),
           "SOURCE_DATE_EPOCH": str(PLAYER_STAMP)}
    async with Editor(create=True, name="Bundles Real", env=env) as real:
        project = real.project
        cli_env = dict(os.environ, **env)

        async def cli(*args: str) -> subprocess.CompletedProcess:
            run = await asyncio.to_thread(subprocess.run, harness.editor_command() + list(args), capture_output=True, text=True,
                                          timeout=1200, env=cli_env)
            real.check_eq(run.returncode, 0, f"{args}: stdout {run.stdout[-3000:]} stderr {run.stderr[-3000:]}")
            return run

        def write(relative: str, text: str) -> None:
            path = project / relative
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text)

        async def export(name: str, stamp: int) -> Path:
            out = real.scratch.root / f"export-{name}-{stamp}"
            await cli("build", "--project", str(project), "--platform", "linux", "--bundle", name, "--stamp", str(stamp), "--out", str(out))
            files = list(out.glob(f"{name}-linux*.jbundle"))
            real.check_eq(len(files), 1, f"one bundle file in {out}: {list(out.iterdir())}")
            return files[0]

        # the project: a menu, a download-only minigame and a bonus bundle, sharing a module and a file
        await real.call("tool_groups", enable=["shipping"])
        write("data/shared.txt", "shared-base")
        write("data/menu.txt", "menu-embedded")
        write("data/mini.txt", "mini-only")
        (project / "art").mkdir(parents=True, exist_ok=True)
        (project / "art" / "mini.png").write_bytes(png_bytes(8, 8, (40, 200, 40)))
        await real.call("sync_files")
        await real.call("create_scene", name="Menu", path="scenes/Menu.scene", close_previous=True, unsaved="discard", in_build=True)
        await real.call("create_entity", name="MenuProbe", type="empty")
        await real.call("create_script", kind="lua", name="Menu", entity="MenuProbe", content=MENU)
        await real.call("create_scene", name="Mini", path="scenes/Mini.scene", in_build=True)
        await real.call("select_scene", scene="Mini")
        await real.call("create_entity", name="MiniProbe", type="empty")
        await real.call("create_script", kind="lua", name="Mini", entity="MiniProbe", content=MINI)
        await real.call("create_entity", scene="Mini", name="MiniSprite", type="sprite",
                        values={"sprite": {"width": 8, "height": 8}, "mesh": {"submeshes[0].material.baseColorTexture": "art/mini.png"}})
        await real.call("create_scene", name="Bonus", path="scenes/Bonus.scene", in_build=True)
        await real.call("select_scene", scene="Bonus")
        await real.call("create_entity", name="BonusProbe", type="empty")
        await real.call("create_script", kind="lua", name="Bonus", entity="BonusProbe", content=BONUS)
        # the project's Lua folder: where create_script put the menu (the harness keeps new projects flat)
        menus = [p for p in project.rglob("Menu.lua") if not any(part.startswith(".") for part in p.relative_to(project).parts)]
        real.check_eq(len(menus), 1, f"one Menu.lua: {menus}")
        lua = menus[0].parent.relative_to(project).as_posix()
        lua = "" if lua == "." else lua + "/"
        write(lua + "shared/Economy.lua", ECONOMY % "base")
        write(lua + "shared/Label.lua", LABEL % "embedded")
        write(lua + "shared/Fragile.lua", FRAGILE)
        await real.call("sync_files")
        await real.call("save_project")
        await real.call("edit_bundle", action="create", name="minigame", values={"scenes": ["scenes/Mini.scene"]})
        await real.call("edit_bundle", action="create", name="bonus", values={"scenes": ["scenes/Bonus.scene"]})
        await cli("bundle", "create-key", "--project", str(project))

        # an Application Identifier names a compiled game's per-user data folder; a prebuilt player's data:// stays its
        # working directory (R32)
        await real.call("set_project_settings", values={"player.identifier": "com.jasper.bundlesreal"})
        # the player build: base only, stamp PLAYER_STAMP
        out = real.scratch.root / "game"
        r = await real.call("build_project", output_dir=str(out), mode="player", platform="linux")
        r = await wait_job(real, r)
        real.check_eq(r["status"], "succeeded", f"{r}")
        index = json.loads((out / "bundles" / "index.json").read_text())
        real.check_eq(index["bundles"], ["base"], "the minigame and bonus bundles are download-only")
        real.check_eq(index["stamp"], PLAYER_STAMP)

        # the bundles, each a later build of the project
        write("data/shared.txt", "shared-2000")
        write(lua + "shared/Economy.lua", ECONOMY_OLD % ("2000", "2000"))
        mini = await export("minigame", 2000)
        write("data/shared.txt", "shared-3000")
        write(lua + "shared/Economy.lua", ECONOMY % "3000")
        bonus = await export("bonus", 3000)
        write("data/menu.txt", "menu-500")
        older_base = await export("base", 500)
        write("data/menu.txt", "menu-4000")
        newer_base = await export("base", 4000)
        write(lua + "Menu.lua", BROKEN_MENU)
        broken_base = await export("base", 5000)
        write(lua + "Menu.lua", MENU)
        write(lua + "shared/Economy.lua", "---@single_copy\n" + ECONOMY % "3000")
        single_bonus = await export("bonus", 3100)
        write(lua + "shared/Economy.lua", ECONOMY % "3000")
        # AC18: a newer base whose menu module returns another string, whose other module does not compile, whose
        # settings add a tag and whose menu scene has one more GameObject
        write(lua + "shared/Label.lua", LABEL % "6000")
        write(lua + "shared/Fragile.lua", FRAGILE_BROKEN)
        write("data/menu.txt", "menu-6000")
        await real.call("set_project_settings", values={"tags_and_layers.tags": ["Bonus"]})
        await real.call("select_scene", scene="Menu")
        await real.call("create_entity", scene="Menu", name="MenuNew", type="empty")
        await real.call("sync_files")
        await real.call("save_project")
        applied_base = await export("base", 6000)

        async def play(*args: str, frames: int = 600) -> str:
            run = await real.call("run_build", path=str(out), headless=True, quit_after=frames, log_lines=800,
                                  args=(["--", *args] if args else []))
            return "\n".join(run.get("log", [])) if isinstance(run.get("log"), list) else json.dumps(run)

        # R34's other side: the folder the game reads bundles from, named at start
        log = await play()
        found = re.search(r"Bundles: 1 embedded, 0 files in (.+?); active: base 1000 \(embedded\)", log)
        real.check(found is not None, f"the start names its bundles folder: {log[-4000:]}")
        folder = Path(found.group(1))
        folder = folder if folder.is_absolute() else out / folder
        real.check_eq(folder.resolve(), (out / "bundles").resolve(),
                      "a prebuilt player's data:// is its working directory (run_build's: the build's folder), whatever the identifier")
        real.check_in("menu label=menu-embedded", log)
        real.check_in("menu economy=economy-base shared=shared-base", log)

        def seen(needle: str, log: str) -> None:
            # on a miss, the game's lines (its prints, the bundles' and every error) rather than the log's head
            lines = [line for line in log.splitlines() if re.search(r"ERROR|error|Bundles|^menu|^mini|^bonus|^bundle|^private|^mounted", line)]
            real.check(needle in log, f"{needle!r} not in the game's log:\n" + "\n".join(lines)[-6000:])

        def place(**files: Path) -> None:
            folder.mkdir(parents=True, exist_ok=True)
            for leftover in list(folder.glob("*.jbundle")) + [folder / "bundle-state.json"]:
                leftover.unlink(missing_ok=True)
            for name, source in files.items():
                shutil.copyfile(source, folder / f"{name}.jbundle")

        # AC5: downloaded (Http.download into Bundles.directory) and mounted while the game runs
        place()
        served = real.scratch.root / "served"
        served.mkdir(exist_ok=True)
        shutil.copyfile(mini, served / mini.name)
        catalogs = list(mini.parent.glob("bundles-linux*.jcatalog"))
        real.check_eq(len(catalogs), 1, f"the export wrote its catalog: {list(mini.parent.iterdir())}")
        shutil.copyfile(catalogs[0], served / catalogs[0].name)
        server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), functools.partial(http.server.SimpleHTTPRequestHandler, directory=str(served)))
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            log = await play("download", f"http://127.0.0.1:{server.server_address[1]}", catalogs[0].name, frames=900)
        finally:
            server.shutdown()
        seen("compare minigame not_installed data://bundles/minigame-2000.jbundle", log)
        seen("mounted minigame scenes=Mini", log)
        seen("menu economy=economy-base", log)
        # the embedded module lacks what the minigame uses: the minigame runs its own copy (R21)
        seen("mini economy=economy-2000 old=old-2000", log)
        seen("text=mini-only", log)
        seen("mini texture width=8", log)

        # AC5: the same file there before the start, put there by run_build bundles (R44), which names the folder the
        # player reads
        place()
        run = await real.call("run_build", path=str(out), headless=True, quit_after=600, log_lines=800, bundles=[str(mini)],
                              args=["--", "play"])
        real.check_eq(Path(run.get("bundles_folder", "")).resolve(), folder.resolve(), f"{ {k: v for k, v in run.items() if k != 'log'} }")
        real.check_eq(run.get("bundles"), [(folder / mini.name).as_posix()])
        log = "\n".join(run.get("log", []))
        seen("bundle minigame 2000 file active", log)
        seen("mini economy=economy-2000 old=old-2000 shared=shared-2000 text=mini-only", log)
        seen("mini texture width=8", log)
        # --scene names a scene only a bundle file has: the game starts in it
        run = await real.call("run_build", path=str(out), headless=True, quit_after=600, log_lines=800, args=["--scene", "Mini"])
        log = "\n".join(run.get("log", [])) if isinstance(run.get("log"), list) else json.dumps(run)
        seen("mini economy=economy-2000 old=old-2000", log)

        # AC6: the newer copy of the shared file and module, whichever file comes first
        for first, second in ((("a", bonus), ("b", mini)), (("a", mini), ("b", bonus))):
            place(**{first[0]: first[1], second[0]: second[1]})
            log = await play()
            seen("menu economy=economy-3000 shared=shared-3000", log)

        # AC7: the minigame uses Economy.oldName, which the newest copy (bonus 3000) lacks: its scene runs its own
        # copy, the bonus scene the newest, and Bundles.list() names the private module
        place(minigame=mini, bonus=bonus)
        log = await play("play")
        seen("private minigame lua/shared/Economy.lua", log)
        seen("mini economy=economy-2000 old=old-2000 shared=shared-3000", log)
        log = await play("bonus")
        seen("bonus economy=economy-3000 shared=shared-3000", log)
        # AC7: with ---@single_copy the minigame is not mounted and needs an update
        place(minigame=mini, bonus=single_bonus)
        log = await play("play")
        seen("bundle minigame 2000 file needs_update", log)
        real.check("mini economy=" not in log, f"the refused bundle's scene did not play: {log[-3000:]}")

        # AC6: a newer base replaces the embedded menu at the next start, an older one is ignored
        place(base=older_base)
        log = await play()
        seen("menu label=menu-embedded", log)
        seen("bundle base 500 file superseded", log)
        place(base=newer_base)
        log = await play()
        seen("menu label=menu-4000", log)
        seen("bundle base 4000 file active", log)

        # AC10: a release player refuses an unsigned bundle
        unsigned = real.scratch.root / "unsigned.jbundle"
        data = bytearray(mini.read_bytes())
        data[12] &= ~2   # the signed flag: no trailer follows the index
        unsigned.write_bytes(bytes(data[:-80]))
        place(minigame=unsigned)
        log = await play("play")
        seen("bad_signature", log)
        seen("is not signed", log)
        real.check("mini economy=" not in log, f"the unsigned bundle's scene did not play: {log[-3000:]}")

        # AC11: a base whose menu fails at start is disabled after two starts; the third runs the embedded menu
        place(base=broken_base)
        for start in range(2):
            log = await play()
            seen("menu is broken", log)
            seen("counts a failed start", log)
        seen("is disabled from the next start", log)
        log = await play()
        real.check("menu is broken" not in log, f"the third start runs the embedded menu: {log[-3000:]}")
        seen("menu label=menu-embedded", log)
        seen("bundle base 5000 file disabled", log)

        # AC18: the menu runs, downloads the newer base and mounts it When Mounted. Without a restart the module's next
        # call returns the new string and the count it held stays, the module that does not compile keeps its old code
        # and is reported, the new tag exists, and loading the menu scene again gives the new scene
        served_apply = real.scratch.root / "served-apply"
        served_apply.mkdir(exist_ok=True)
        shutil.copyfile(applied_base, served_apply / applied_base.name)
        server = http.server.ThreadingHTTPServer(("127.0.0.1", 0),
                                                 functools.partial(http.server.SimpleHTTPRequestHandler, directory=str(served_apply)))
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            url = f"http://127.0.0.1:{server.server_address[1]}/{applied_base.name}"
            place()
            log = await play("apply", url, applied_base.name, frames=900)
            seen("before label=label-embedded count=2 fragile=fragile-old", log)
            seen("before tag=Untagged", log)
            applied = re.search(r"^.*applied status=active reloaded=(.*) failed=(.*)$", log, re.M)
            real.check(applied is not None, f"the mount was applied: {log[-4000:]}")
            real.check(any(path.endswith("shared/Label.lua") for path in applied.group(1).split(",")),
                       f"the menu module was hot reloaded: {applied.group(0)}")
            real.check("shared/Fragile.lua(" in applied.group(2), f"the module that does not compile kept its old code: {applied.group(0)}")
            seen("after label=label-6000 count=2 fragile=fragile-old", log)
            seen("after tag=Bonus", log)
            seen("menu again label=label-6000 new=true text=menu-6000", log)

            # the same mount At Next Start changes nothing until the next start
            place()
            log = await play("apply-next", url, applied_base.name, frames=900)
            seen("applied status=pending_restart", log)
            seen("after label=label-embedded count=2 fragile=fragile-old", log)
            seen("after tag=Untagged", log)
            seen("menu again label=label-embedded new=false text=menu-embedded", log)
        finally:
            server.shutdown()
        log = await play()
        seen("menu label=menu-6000", log)
        seen("bundle base 6000 file active", log)

# AC19, AC20, AC21 on a protected build: markers the shipped bytes must not hold once it is protected
MARK = "q7Zx"
PROTECTED_MENU = f"""local Menu = {{}}
-- MARKER_COMMENT_{MARK}: a comment the bytecode drops
local function failHere()
    error("deliberate failure")
end
function Menu:start()
    local MARKER_LOCAL_{MARK} = "MARKER_STRING_{MARK}"
    print("protected menu " .. string.len(MARKER_LOCAL_{MARK}))
    for _, b in ipairs(Bundles.list()) do print("bundle " .. b.name .. " " .. b.status) end
    local args = System.args or {{}}
    if args[1] == "error" then
        failHere()
    elseif args[1] == "binary" then
        local chunk, err = load("\\27Lua" .. string.rep("x", 40))
        print("binary load " .. tostring(chunk) .. " " .. tostring(err))
    elseif args[1] == "play" then
        SceneManager.loadScene("Mini")
    elseif args[1] == "unlock" or args[1] == "remember" then
        local result, err = Bundles.unlock("bonus", args[2], {{remember = args[1] == "remember"}})
        if err then print("unlock error " .. err.code) return end
        print("unlocked " .. table.concat(result.activated, ","))
        SceneManager.loadScene("Bonus")
    elseif args[1] == "bonus" then
        SceneManager.loadScene("Bonus")
    elseif args[1] == "forget" then
        print("forgot " .. tostring(Bundles.forget("bonus")))
    end
end
return Menu
"""
PROTECTED_MINI = 'local Mini = {}\nfunction Mini:start() print("protected mini " .. File.readText("asset://data/mini.txt")) end\nreturn Mini\n'
PROTECTED_BONUS = 'local Bonus = {}\nfunction Bonus:start() print("protected bonus plays") end\nreturn Bonus\n'
MARKERS = [f"MARKER_COMMENT_{MARK}", f"MARKER_LOCAL_{MARK}", f"MARKER_STRING_{MARK}", f"MARKER_TEXTURE_{MARK}", f"MARKER_SCENE_{MARK}"]


def _shipped_files(root: Path) -> list:
    # every file the folder ships but the licences and notices (they stay readable, R50)
    return [p for p in root.rglob("*") if p.is_file() and "licenses" not in p.relative_to(root).parts
            and p.name != "THIRD-PARTY-NOTICES.txt"]


def _markers_in(files: list) -> dict:
    found = {}
    for path in files:
        data = path.read_bytes() + str(path).encode()
        for marker in MARKERS:
            if marker.encode() in data:
                found.setdefault(marker, []).append(str(path))
    return found


async def test_protected_content_in_a_real_player(ed: Editor):
    """AC19, AC20, AC21 end to end: a protected Linux build and bundles hold no marker, play from the encrypted pack, a
    bundle with its own key is locked until unlocked, script errors keep path:line, and a binary chunk does not load"""
    if os.environ.get("JASPER_SLOW_BUILD", "") in ("", "0"):
        skip("set JASPER_SLOW_BUILD=1 to build and run a real player (the run builds its prebuilt runtime once)")
    await build_cache.player_runtime(ed, "glcore", "release")
    secret = ed.scratch.root / "protect-keys" / "game.jbkey"
    env = {**build_cache.player_env("glcore", "release"), "JASPER_BUNDLE_SIGNING_KEY": str(secret), "SOURCE_DATE_EPOCH": str(PLAYER_STAMP)}
    jpak = Path(__file__).resolve().parents[3] / "tools" / "jpak.py"
    async with Editor(create=True, name="Protected Real", env=env) as real:
        project = real.project
        cli_env = dict(os.environ, **env)

        async def cli(*args: str, ok: bool = True) -> subprocess.CompletedProcess:
            run = await asyncio.to_thread(subprocess.run, harness.editor_command() + list(args), capture_output=True, text=True,
                                          timeout=1200, env=cli_env)
            if ok:
                real.check_eq(run.returncode, 0, f"{args}: stdout {run.stdout[-3000:]} stderr {run.stderr[-3000:]}")
            return run

        def write(relative: str, text: str) -> None:
            path = project / relative
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text)

        await real.call("tool_groups", enable=["shipping"])
        write("data/mini.txt", "mini-text")
        (project / "art").mkdir(parents=True, exist_ok=True)
        (project / "art" / f"MARKER_TEXTURE_{MARK}.png").write_bytes(png_bytes(8, 8, (200, 40, 40)))
        await real.call("sync_files")
        await real.call("create_scene", name=f"MARKER_SCENE_{MARK}", path=f"scenes/MARKER_SCENE_{MARK}.scene", close_previous=True,
                        unsaved="discard", in_build=True)
        await real.call("create_entity", name="MenuProbe", type="empty")
        await real.call("create_script", kind="lua", name="Menu", entity="MenuProbe", content=PROTECTED_MENU)
        await real.call("create_entity", name="MenuSprite", type="sprite",
                        values={"sprite": {"width": 8, "height": 8}, "mesh": {"submeshes[0].material.baseColorTexture": f"art/MARKER_TEXTURE_{MARK}.png"}})
        await real.call("create_scene", name="Mini", path="scenes/Mini.scene", in_build=True)
        await real.call("select_scene", scene="Mini")
        await real.call("create_entity", name="MiniProbe", type="empty")
        await real.call("create_script", kind="lua", name="Mini", entity="MiniProbe", content=PROTECTED_MINI)
        await real.call("create_scene", name="Bonus", path="scenes/Bonus.scene", in_build=True)
        await real.call("select_scene", scene="Bonus")
        await real.call("create_entity", name="BonusProbe", type="empty")
        await real.call("create_script", kind="lua", name="Bonus", entity="BonusProbe", content=PROTECTED_BONUS)
        await real.call("save_project")
        await real.call("edit_bundle", action="create", name="minigame", values={"scenes": ["scenes/Mini.scene"]})
        await real.call("edit_bundle", action="create", name="bonus", values={"scenes": ["scenes/Bonus.scene"], "key": "own"})
        created = await cli("bundle", "create-key", "--project", str(project))
        real.check("content_key: " in created.stdout, f"Create Key makes the first content key: {created.stdout}")
        menu_path = [p for p in project.rglob("Menu.lua") if not any(part.startswith(".") for part in p.relative_to(project).parts)][0]
        menu_rel = menu_path.relative_to(project).as_posix()

        # R57: without Protect Content the build is what it was before the feature. Build A: the project as a
        # project without this feature's keys and settings (the content keys taken out of its list); build B: the
        # content keys listed and every protection setting present but off. Every shipped file is the same.
        signing_file = project / "EditorSettings" / "BundleSigning.yaml"
        listed = signing_file.read_text()
        kept, skipping = [], False
        for line in listed.splitlines(keepends=True):
            if line.startswith("contentKey:") or line.startswith("contentKeys:"):
                skipping = line.startswith("contentKeys:")
                continue
            if skipping and line.startswith((" ", "-")):
                continue
            skipping = False
            kept.append(line)
        signing_file.write_text("".join(kept))
        clear = real.scratch.root / "clear-game"
        r = await real.call("build_project", output_dir=str(clear), mode="player", platform="linux")
        r = await wait_job(real, r)
        real.check_eq(r["status"], "succeeded", f"{r}")
        real.check_eq(r["result"].get("protection"), "none", f"{r}")
        signing_file.write_text(listed)
        await real.call("set_project_settings", values={"player.protect_content": False, "player.strip_lua_line_numbers": True,
                                                        "android.allowed_signing_certificates": ["ab" * 32]})
        await real.call("save_project")
        clear_again = real.scratch.root / "clear-game-settings-off"
        r = await real.call("build_project", output_dir=str(clear_again), mode="player", platform="linux")
        r = await wait_job(real, r)
        real.check_eq(r["status"], "succeeded", f"{r}")
        real.check_eq(r["result"].get("protection"), "none", f"{r}")
        compared = 0
        for path in sorted(p for p in clear.rglob("*") if p.is_file() and p.name != "build-report.json"):
            twin = clear_again / path.relative_to(clear)
            real.check(twin.is_file() and twin.read_bytes() == path.read_bytes(), f"R57: {path.relative_to(clear)} differs with the settings off")
            compared += 1
        real.check_eq(sorted(p.relative_to(clear_again) for p in clear_again.rglob("*") if p.is_file() and p.name != "build-report.json"),
                      sorted(p.relative_to(clear) for p in clear.rglob("*") if p.is_file() and p.name != "build-report.json"))
        real.check(compared > 10, f"R57 compared {compared} files")
        # and the unprotected build holds every marker
        found = _markers_in(_shipped_files(clear))
        real.check_eq(sorted(found), sorted(MARKERS), f"the unprotected build holds the markers: {found}")

        await real.call("set_project_settings", values={"player.protect_content": True, "player.strip_lua_line_numbers": False})
        await real.call("save_project")
        out = real.scratch.root / "protected-game"
        r = await real.call("build_project", output_dir=str(out), mode="player", platform="linux")
        r = await wait_job(real, r)
        real.check_eq(r["status"], "succeeded", f"{r}")
        real.check_eq(r["result"].get("protection"), "basic", f"{r}")
        protected_build = r
        shipped = _shipped_files(out)
        # (the scratch folder's own path holds no marker, so a name found is a shipped file's)
        real.check_eq(_markers_in(shipped), {}, "AC19: no marker in any shipped file of the protected build")
        names = sorted(p.relative_to(out).as_posix() for p in shipped)
        real.check("content.jpak" in names and "game.json" not in names and not any(n.startswith(("lua/", "assets/", "scenes/")) for n in names),
                   f"one pack, nothing loose: {names}")
        listed = await asyncio.to_thread(subprocess.run, [sys.executable, "-I", str(jpak), "list", str(out / "content.jpak")],
                                         capture_output=True, text=True)
        real.check(listed.returncode == 0 and "encrypted" in listed.stdout and ".lua" not in listed.stdout, f"jpak.py: {listed.stdout} {listed.stderr}")

        # AC22's key half: no content key in any shipped file
        keys = json.loads(secret.read_text())["content"]
        for key in keys:
            raw = bytes.fromhex(key["key"])
            for path in shipped:
                data = path.read_bytes()
                real.check(raw not in data and key["key"].encode() not in data, f"the content key is in {path}")

        # the bundles: minigame under the project key, bonus under its own; the same stamp gives the same bytes
        async def export(name: str, stamp: int, folder: str) -> Path:
            target = real.scratch.root / folder
            await cli("build", "--project", str(project), "--platform", "linux", "--bundle", name, "--stamp", str(stamp), "--out", str(target))
            return next(target.glob(f"{name}-linux*.jbundle"))
        mini = await export("minigame", 2000, "protected-mini")
        bonus = await export("bonus", 2100, "protected-bonus")
        bonus_again = await export("bonus", 2100, "protected-bonus-again")
        real.check_eq(bonus.read_bytes(), bonus_again.read_bytes(), "an own-key bundle of the same stamp has the same bytes")
        key_file = Path(str(bonus) + ".key")
        real.check(key_file.is_file(), f"the own key is written beside the bundle: {list(bonus.parent.iterdir())}")
        own_key = key_file.read_text().strip()
        real.check_eq(len(own_key), 64)
        for bundle_file in (mini, bonus):
            real.check_eq(_markers_in([bundle_file]), {}, f"AC19: no marker in {bundle_file.name}")
            listed = await asyncio.to_thread(subprocess.run, [sys.executable, "-I", str(jpak), "list", str(bundle_file)], capture_output=True, text=True)
            real.check("encrypted" in listed.stdout and ".lua" not in listed.stdout, f"jpak.py {bundle_file.name}: {listed.stdout}")
        real.check(own_key.encode() not in b"".join(p.read_bytes() for p in shipped), "the own key is in no file of the build")
        catalog = next(mini.parent.glob("*.jcatalog"))
        real.check(b"minigame" not in catalog.read_bytes(), "the catalog is encrypted")
        info = await cli("bundle", "info", str(mini), "--project", str(project))
        real.check("scene: " in info.stdout and "Mini" in info.stdout, f"bundle info opens it with the project's key: {info.stdout}")
        info = await cli("bundle", "info", str(bonus), "--project", str(project), ok=False)
        real.check("locked" in info.stdout, f"an own-key bundle stays locked without --key: {info.stdout}")
        info = await cli("bundle", "info", str(bonus), "--project", str(project), "--key", str(key_file))
        real.check("Bonus" in info.stdout, f"--key opens it: {info.stdout}")
        info = await cli("bundle", "info", str(catalog), "--project", str(project))
        real.check("bundle: minigame" in info.stdout, f"bundle info decrypts the catalog: {info.stdout}")

        async def play(*args: str, frames: int = 600) -> str:
            run = await real.call("run_build", path=str(out), headless=True, quit_after=frames, log_lines=800,
                                  args=(["--", *args] if args else []))
            return "\n".join(run.get("log", [])) if isinstance(run.get("log"), list) else json.dumps(run)

        def seen(needle: str, log: str) -> None:
            lines = [line for line in log.splitlines() if re.search(r"ERROR|error|Bundles|protected|bundle|unlock|binary|modified", line)]
            real.check(needle in log, f"{needle!r} not in the game's log:\n" + "\n".join(lines)[-6000:])

        # the start scene plays from the encrypted pack
        log = await play()
        seen(f"protected menu {len(f'MARKER_STRING_{MARK}')}", log)
        found = re.search(r"Bundles: 1 embedded, 0 files in (.+?); active", log)
        real.check(found is not None, f"the bundles folder: {log[-3000:]}")
        folder = Path(found.group(1))
        folder = folder if folder.is_absolute() else out / folder
        # AC21: a script error keeps path:line; a binary chunk from a script does not load
        log = await play("error")
        seen(f"{menu_rel.split('/')[-1]}:4: deliberate failure", log)
        log = await play("binary")
        seen("binary load nil", log)
        real.check("binary chunk" in log or "attempt to load" in log, f"the load is refused: {log[-2000:]}")

        # AC5 on protected content: the project-key bundle mounts at start and its scene plays. run_build bundles places it:
        # the build's method is inside its encrypted pack, with its content-manifest.json (R50)
        run = await real.call("run_build", path=str(out), headless=True, quit_after=600, log_lines=800, bundles=[str(mini)], args=["--", "play"])
        real.check_eq(Path(run.get("bundles_folder", "")).resolve(), folder.resolve(), f"{ {k: v for k, v in run.items() if k != 'log'} }")
        log = "\n".join(run.get("log", []))
        seen("bundle minigame active", log)
        seen("protected mini mini-text", log)
        # AC20: the own-key bundle is locked at start; a wrong key is bad_key; its key mounts it and its scene plays
        shutil.copyfile(bonus, folder / bonus.name)
        log = await play()
        seen("bundle bonus locked", log)
        log = await play("unlock", "00" * 32)
        seen("unlock error bad_key", log)
        log = await play("unlock", own_key)
        seen("unlocked bonus", log)
        seen("protected bonus plays", log)
        real.check(not any(own_key.encode() in p.read_bytes() for p in folder.rglob("*") if p.is_file()),
                   "the key is in no file of the data folder")

        # AC20 remember: kept sealed, the next start with no key has the bundle active before the start scene, its
        # scene plays; the key is in no file of the data folder; after forget the next start has it locked
        log = await play("remember", own_key)
        seen("unlocked bonus", log)
        log = await play("bonus")
        seen("bundle bonus active", log)
        seen("protected bonus plays", log)
        raw_key = bytes.fromhex(own_key)
        # (logs left out: the test hands the key over on the command line, which a log may echo)
        for path in (p for p in folder.parent.rglob("*") if p.is_file() and ".log" not in p.name):
            data = path.read_bytes()
            real.check(raw_key not in data and own_key.encode() not in data and own_key.upper().encode() not in data,
                       f"the remembered key is in {path} as plain bytes")
        log = await play("forget")
        seen("forgot true", log)
        log = await play()
        seen("bundle bonus locked", log)

        # bundle check --base reads the protected build's embedded manifests with the project's keys
        checked = await cli("bundle", "check", str(mini), "--base", str(out), "--project", str(project))
        real.check("active: base" in checked.stdout and "active: minigame" in checked.stdout, f"bundle check: {checked.stdout}")

        # a copy of the pack run by another player (a changed key block): stopped, never read
        tampered = real.scratch.root / "tampered-game"
        shutil.copytree(out, tampered)
        data = bytearray((tampered / "content.jpak").read_bytes())
        envelope = int.from_bytes(data[16:20], "little")
        block_at = (72 + envelope + 15) // 16 * 16
        real.check_eq(bytes(data[block_at:block_at + 8]), b"JPAKCLR\x00", "the key block follows the envelope")
        data[block_at + 12 + 8 + 16] ^= 0x01
        (tampered / "content.jpak").write_bytes(bytes(data))
        # (run directly: run_build runs only the build it recorded; the check comes before any window)
        executable = tampered / Path(protected_build["result"]["executable"]).name
        stopped = await asyncio.to_thread(subprocess.run, [str(executable)], cwd=str(tampered),
                                          capture_output=True, text=True, timeout=120, env={k: v for k, v in os.environ.items() if k != "DISPLAY"})
        real.check_eq(stopped.returncode, 5, f"EXIT_CONTENT_MISMATCH: {stopped.stdout[-1500:]} {stopped.stderr[-1500:]}")
        real.check("This copy of the game has been modified" in stopped.stderr, f"the changed key block stops the game: {stopped.stderr[-2000:]}")


COMPILED_MENU = 'local Menu = {}\nfunction Menu:start() print("compiled protected menu " .. File.readText("asset://data/menu.txt")) end\nreturn Menu\n'


def _routine_shares(source: str) -> list:
    """The shares content_keys.cpp computes and what each entry XORs them to, by running its statements (the
    forms ContentKeyVaultWriter emits); a statement of another form fails the test rather than being skipped"""
    found = []
    for body in re.findall(r"void jasperContentKeyEntry\d+\(uint8_t\* out\) \{(.*?)\n\}", source, re.S):
        state = {name: [0] * 32 for name in ("s0", "s1", "s2")}
        for line in body.splitlines():
            line = line.strip()
            if not line or line.startswith(("volatile", "for (", "s0[i] = 0", "s1[i] = 0", "s2[i] = 0", "}")):
                continue
            m = re.fullmatch(r"(s\d)\[(\d+)\] = (0x[0-9a-f]{2})u;", line)
            if m:
                state[m[1]][int(m[2])] = int(m[3], 16)
                continue
            m = re.fullmatch(r"(s\d)\[(\d+)\] = static_cast<uint8_t>\((.*)\);", line)
            assert m, f"an unknown statement: {line}"
            s, t, expr = state[m[1]], int(m[2]), m[3]
            v = s[t]
            if (r := re.fullmatch(r"s\d\[\d+\] \^ 0x([0-9a-f]{2})u", expr)):
                v ^= int(r[1], 16)
            elif (r := re.fullmatch(r"s\d\[\d+\] \+ 0x([0-9a-f]{2})u", expr)):
                v += int(r[1], 16)
            elif (r := re.fullmatch(r"\(s\d\[\d+\] << (\d)\) \| \(s\d\[\d+\] >> \d\)", expr)):
                v = (v << int(r[1])) | (v >> (8 - int(r[1])))
            elif (r := re.fullmatch(r"s\d\[\d+\] ([\^+-]) s\d\[(\d+)\]", expr)):
                o = s[int(r[2])]
                v = v ^ o if r[1] == "^" else v + o if r[1] == "+" else v - o
            else:
                raise AssertionError(f"an unknown operation: {expr}")
            s[t] = v & 0xFF
        shares = [bytes(state[name]) for name in ("s0", "s1", "s2")]
        found.append((shares, bytes(a ^ b ^ c for a, b, c in zip(*shares))))
    return found


async def test_protected_compile_build_in_a_real_game(ed: Editor):
    """R59's Stronger level: a protected Compile build compiles its generated key routine, starts from its encrypted
    pack and plays its start scene; no content key, share or combined share is in any shipped file; another stamp
    generates another routine"""
    if os.environ.get("JASPER_SLOW_BUILD", "") in ("", "0"):
        skip("set JASPER_SLOW_BUILD=1 to compile a game and run it")
    secret = ed.scratch.root / "compile-keys" / "game.jbkey"
    compile_root = Path(harness.compile_env("test_bundles_runtime_compile", local=True)["XDG_CACHE_HOME"]) / "jasperengine" / "compile-builds"

    def env_for(stamp: int) -> dict:
        return {**harness.compile_env("test_bundles_runtime_compile", local=True), "JASPER_BUNDLE_SIGNING_KEY": str(secret),
                "SOURCE_DATE_EPOCH": str(stamp)}

    def routine() -> str:
        found = sorted(compile_root.rglob("content_keys.cpp"), key=lambda p: p.stat().st_mtime)
        ed.check(found, f"a generated content_keys.cpp under {compile_root}")
        return found[-1].read_text()

    async def compile_build(game: Editor, out: Path) -> dict:
        cursor = (await game.call("read_console", limit=1))["next_cursor"]
        job = await game.call("build_project", mode="player", platform="linux", output_dir=str(out), method="compile",
                              build_jobs=harness.build_jobs(), timeout_seconds=30)
        job = await wait_build(game, job, cursor)
        game.check_eq(job["status"], "succeeded", f"{job.get('message')} {job.get('result', {}).get('errors')}")
        game.check_eq(job["result"]["method_used"], "compile", f"{job}")
        game.check_eq(job["result"].get("protection"), "stronger", f"{job}")
        return job

    async with Editor(create=True, name="Compiled Protected", env=env_for(1500)) as game:
        project = game.project
        (project / "data").mkdir(parents=True, exist_ok=True)
        (project / "data" / "menu.txt").write_text("compiled-menu")
        await game.call("sync_files")
        await game.call("create_entity", name="MenuProbe", type="empty")
        await game.call("create_script", kind="lua", name="Menu", entity="MenuProbe", content=COMPILED_MENU)
        saved = await game.call("save_project", untitled_scene_dir="scenes")
        await game.call("edit_build_scenes", action="set_start", scene=saved["scenes_in_build"][0]["id"])
        await game.call("tool_groups", enable=["shipping"])
        made = await asyncio.to_thread(subprocess.run, harness.editor_command() + ["bundle", "create-key", "--project", str(project)],
                                       capture_output=True, text=True, timeout=300, env=dict(os.environ, **env_for(1500)))
        game.check_eq(made.returncode, 0, f"{made.stdout} {made.stderr}")
        await game.call("set_project_settings", values={"player.protect_content": True})
        await game.call("save_project")

        out = game.scratch.root / "compiled-game"
        job = await compile_build(game, out)
        first = routine()
        shipped = [p for p in out.rglob("*") if p.is_file() and "licenses" not in p.relative_to(out).parts and p.name != "THIRD-PARTY-NOTICES.txt"]
        names = sorted(p.relative_to(out).as_posix() for p in shipped)
        game.check("content.jpak" in names and not any(n.startswith(("lua/", "assets/", "scenes/")) for n in names) and "game.json" not in names,
                   f"one encrypted pack beside the executable: {names}")
        data = b"".join(p.read_bytes() for p in shipped)
        keys = json.loads(secret.read_text())["content"]
        game.check(keys, "the content key")
        shares = _routine_shares(first)
        game.check_eq(len(shares), len(keys), "one routine entry per content key")
        for key in keys:
            game.check(bytes.fromhex(key["key"]) not in data and key["key"].encode() not in data, "AC22: the content key is in no shipped file")
            game.check(key["key"] not in first, "the content key is no text of the generated routine")
        for entry_shares, combined in shares:
            for share in entry_shares + [combined]:
                game.check(share not in data, f"AC22: a share of the routine ({share.hex()[:8]}...) is in a shipped file")
                game.check(share.hex() not in first, "a share is no text of the generated routine")

        run = await game.call("run_build", path=str(out), headless=True, quit_after=300, log_lines=400)
        log = "\n".join(run.get("log", [])) if isinstance(run.get("log"), list) else json.dumps(run)
        game.check("compiled protected menu compiled-menu" in log, f"the compiled game plays from its encrypted pack: {log[-3000:]}")
        project_copy = ed.scratch.root / "compiled-project"
        shutil.copytree(project, project_copy, ignore=shutil.ignore_patterns(".jasperengine"))

    # another build of the project, another stamp: another routine (and the same game plays)
    async with Editor(project=project_copy, env=env_for(2600)) as again:
        await again.call("tool_groups", enable=["shipping"])
        out = again.scratch.root / "compiled-game-again"
        await compile_build(again, out)
        second = routine()
        again.check(second != first, "two compile builds with different stamps generate different key routines")
        again.check([combined for _, combined in _routine_shares(second)] != [combined for _, combined in shares],
                    "the routine's values differ too, not only its text")
