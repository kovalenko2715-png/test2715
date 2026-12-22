"""Build And Run on a device (docs/specs/build-and-run-on-device.md AC3-AC5, AC8, AC13), and the
remote console into a device run (docs/specs/console-variables-and-remote-console.md AC14).

No device and no Android SDK are needed: the editor finds stand-ins first. A fake SDK (ANDROID_HOME)
holds build-tools whose aapt2, zipalign and apksigner write a placeholder APK (the packaging itself
is covered by the AndroidPackage.* unit tests), a fake JDK (JAVA_HOME) whose keytool makes the debug
keystore, and platform-tools/adb, a stand-in that records its calls (FAKE_ADB_DIR/calls.jsonl) and
serves canned `devices -l`, getprop, `pm path`, pidof, screencap and logcat output for one emulator.
The Android player runtime is a fake development runtime (the real manifest template, a fake
16 KB-aligned x86_64 library). The web build uses fake web runtimes and the editor's own server.
"""

import asyncio
import io
import json
import os
import re
import shutil
import struct
import sys
import tempfile
import socket
import threading
import urllib.error
import urllib.parse
import urllib.request
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import ui_input  # noqa: E402
from harness import Editor  # noqa: E402
from test_build_method import content_format, png_bytes, FEATURES  # noqa: E402

CI = True
REPO = Path(__file__).resolve().parents[3]
DEVICE = "emulator-5554"
MODEL = "Pixel 7"
RUNTIME = "android-universal-gles3-development"

ROOT = Path(tempfile.mkdtemp(prefix="jasper-device-run-"))
SDK = ROOT / "sdk"
JDK = ROOT / "jdk"
ADB_DIR = ROOT / "adb"
HOME = ROOT / "home"

FAKE_ADB = r'''#!/usr/bin/env python3
import json, os, shutil, signal, sys
state = os.environ["FAKE_ADB_DIR"]
args = sys.argv[1:]
with open(os.path.join(state, "calls.jsonl"), "a") as log:
    log.write(json.dumps(args) + "\n")
def flag(name):
    return os.path.exists(os.path.join(state, name))
serial = None
if args[:1] == ["-s"]:
    serial, args = args[1], args[2:]
if args[:2] == ["devices", "-l"]:
    print("List of devices attached")
    print("emulator-5554          device product:sdk_gphone64_x86_64 model:sdk_gphone64_x86_64 device:emu64xa transport_id:1")
    sys.exit(0)
if args[:1] == ["install"]:
    shutil.copy(args[-1], os.path.join(state, "installed.apk"))
    print("Performing Streamed Install")
    print("Success")
    sys.exit(0)
if args[:1] == ["push"]:
    if os.path.isfile(args[1]):
        # one file (the remote console's token): kept under its device name
        os.makedirs(os.path.join(state, "pushed_files"), exist_ok=True)
        shutil.copy(args[1], os.path.join(state, "pushed_files", os.path.basename(args[2])))
        print("pushed")
        sys.exit(0)
    target = os.path.join(state, "pushed", os.path.basename(args[1].rstrip("/")))
    shutil.rmtree(target, ignore_errors=True)
    shutil.copytree(args[1], target)
    print("pushed")
    sys.exit(0)
if args[:1] == ["pull"]:
    shutil.copy(os.path.join(state, "screen.png"), args[2])
    if flag("crash"):
        with open(os.path.join(state, "crash"), "wb") as pulled:
            pulled.write(b".")
    sys.exit(0)
if args[:2] == ["forward", "--remove"]:
    sys.exit(0)
if args[:1] == ["forward"]:
    # the test's stand-in for the device's remote console listens on this computer: the same port
    print(open(os.path.join(state, "console_port")).read().strip())
    sys.exit(0)
if args[:1] == ["logcat"]:
    print("--------- beginning of main")
    if flag("console_port"):
        port = open(os.path.join(state, "console_port")).read().strip()
        print("11-20 10:00:00.050  4242  4250 I JasperEngine: Remote console: listening on 127.0.0.1:" + port, flush=True)
    print("11-20 10:00:00.100  4242  4250 I JasperEngine: Engine ready: every scene loaded and no shader build pending (frame 3)", flush=True)
    print("11-20 10:00:00.200  4242  4250 W JasperEngine: a warning of the game", flush=True)
    if flag("crash"):
        with open(os.path.join(state, "crash"), "rb") as pulled:
            if not pulled.read(1):
                sys.exit(0)
        print("11-20 10:00:02.000  4242  4250 F libc    : Fatal signal 11 (SIGSEGV), code 1 (SEGV_MAPERR), fault addr 0x0 in tid 4250", flush=True)
        open(os.path.join(state, "crashed"), "w").close()
        sys.exit(0)
    signal.pause()
if args[:1] == ["shell"]:
    command = " ".join(args[1:])
    if command.startswith("run-as ") and ".je-remote-console" in command:
        # the app copies the pushed token into its own files folder: what the player then reads
        import re
        pushed = re.search(r"console-[0-9a-f]+", command).group(0)
        shutil.copy(os.path.join(state, "pushed_files", pushed), os.path.join(state, "device_token"))
        open(os.path.join(state, "device_token_script"), "w").write(command)
        sys.exit(0)
    if command.startswith("getprop"):
        print("Pixel 7")
        print("x86_64,arm64-v8a")
        print("34")
    elif command.startswith("pm path"):
        if flag("installed.apk"):
            print("package:/data/app/~~x/base.apk")
    elif command.startswith("pidof"):
        if not flag("installed.apk") or flag("crashed") or flag("stopped"):
            sys.exit(1)
        print("4242")
    elif command.startswith("am start"):
        for name in ("crashed", "stopped"):
            if flag(name):
                os.remove(os.path.join(state, name))
        print("Starting: Intent { cmp=x }")
        print("Status: ok")
        print("TotalTime: 321")
    elif command.startswith("am force-stop"):
        open(os.path.join(state, "stopped"), "w").close()
    elif command.startswith("screencap"):
        pass
    sys.exit(0)
print("adb: unknown command " + " ".join(args), file=sys.stderr)
sys.exit(1)
'''

# aapt2 link: the -A assets (the game's content) and a manifest in a zip at -o; dump badging: nothing
FAKE_AAPT2 = r'''#!/usr/bin/env python3
import os, sys, zipfile
args = sys.argv[1:]
if args[:1] == ["link"]:
    out = args[args.index("-o") + 1]
    assets = args[args.index("-A") + 1]
    with zipfile.ZipFile(out, "w") as z:
        z.writestr("AndroidManifest.xml", open(args[args.index("--manifest") + 1]).read())
        for root, _, files in os.walk(assets):
            for name in files:
                path = os.path.join(root, name)
                z.write(path, "assets/" + os.path.relpath(path, assets))
elif args[:1] == ["compile"]:
    pass
sys.exit(0)
'''
FAKE_ZIPALIGN = "#!/bin/sh\nfor last; do :; done\neval \"src=\\${$(($#-1))}\"\ncp \"$src\" \"$last\"\n"
FAKE_APKSIGNER = r'''#!/usr/bin/env python3
import shutil, sys
args = sys.argv[1:]
if args[:1] == ["sign"]:
    shutil.copy(args[-1], args[args.index("--out") + 1])
sys.exit(0)
'''
FAKE_KEYTOOL = r'''#!/usr/bin/env python3
import sys
args = sys.argv[1:]
if "-genkeypair" in args:
    open(args[args.index("-keystore") + 1], "wb").write(b"fake keystore")
sys.exit(0)
'''


def elf_library() -> bytes:
    """An x86_64 shared library header with one PT_LOAD aligned to 16 KB (what the payload check reads)."""
    header = b"\x7fELF" + bytes([2, 1, 1, 0]) + bytes(8)
    header += struct.pack("<HHIQQQIHHHHHH", 3, 0x3E, 1, 0, 64, 0, 0, 64, 56, 1, 64, 0, 0)
    load = struct.pack("<IIQQQQQQ", 1, 5, 0, 0, 0, 120, 120, 16384)
    return header + load


def release_elf_library() -> bytes:
    """elf_library with the section headers a release build's symbol check reads (R60): only .shstrtab, no symbols."""
    names = b"\0.shstrtab\0"
    shoff = 64 + 56 + 16
    header = b"\x7fELF" + bytes([2, 1, 1, 0]) + bytes(8)
    header += struct.pack("<HHIQQQIHHHHHH", 3, 0x3E, 1, 0, 64, shoff, 0, 64, 56, 1, 64, 2, 1)
    load = struct.pack("<IIQQQQQQ", 1, 5, 0, 0, 0, shoff, shoff, 16384)
    sections = bytes(64) + struct.pack("<IIQQQQIIQQ", 1, 3, 0, 0, 120, len(names), 0, 0, 1, 0)
    return header + load + names.ljust(16, b"\0") + sections


def write_tool(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text)
    path.chmod(0o755)


def make_fakes() -> None:
    bt = SDK / "build-tools" / "35.0.0"
    write_tool(bt / "aapt2", FAKE_AAPT2)
    write_tool(bt / "zipalign", FAKE_ZIPALIGN)
    write_tool(bt / "apksigner", FAKE_APKSIGNER)
    (SDK / "platforms" / "android-36").mkdir(parents=True, exist_ok=True)
    (SDK / "platforms" / "android-36" / "android.jar").write_bytes(b"jar")
    write_tool(SDK / "platform-tools" / "adb", FAKE_ADB)
    write_tool(JDK / "bin" / "keytool", FAKE_KEYTOOL)
    write_tool(JDK / "bin" / "java", "#!/bin/sh\nexit 0\n")
    write_tool(JDK / "bin" / "jarsigner", "#!/bin/sh\nexit 0\n")
    ADB_DIR.mkdir(parents=True, exist_ok=True)
    (ADB_DIR / "screen.png").write_bytes(png_bytes(8, 4, (10, 200, 30)))
    HOME.mkdir(parents=True, exist_ok=True)


make_fakes()
EDITOR = {"create": True, "name": "Device Run",
          "env": {"ANDROID_HOME": str(SDK), "JAVA_HOME": str(JDK), "HOME": str(HOME), "FAKE_ADB_DIR": str(ADB_DIR)}}


def runtime_archive(path: Path, version: str, runtime: str, platform: str, arch: str, backend: str, flavour: str,
                    files: dict[str, bytes]) -> Path:
    info = {
        "schemaVersion": 1, "id": runtime, "platform": platform, "arch": arch, "backend": backend, "flavour": flavour,
        "engineVersion": version, "gitSha": "", "contentFormatVersion": content_format(), "capacities": {},
        "features": FEATURES + (["tracy"] if flavour == "development" else []), "notices": [], "executables": {}, "executable": "",
    }
    with zipfile.ZipFile(path, "w") as zipped:
        zipped.writestr("player-info.json", json.dumps(info))
        zipped.writestr("licenses/lua-LICENSE", "MIT\n")
        zipped.writestr("THIRD-PARTY-NOTICES.txt", "Lua (MIT)\n")
        for name, data in files.items():
            zipped.writestr(name, data)
    return path


def calls() -> list[list[str]]:
    path = ADB_DIR / "calls.jsonl"
    return [json.loads(line) for line in path.read_text().splitlines()] if path.exists() else []


def clear_calls() -> None:
    (ADB_DIR / "calls.jsonl").unlink(missing_ok=True)


def shell_calls(recorded: list[list[str]]) -> list[str]:
    return [" ".join(c[c.index("shell") + 1:]) for c in recorded if "shell" in c]


async def setup_android(ed: Editor) -> None:
    """The fake development runtime installed once, a saved scene and a Lua script"""
    info = await ed.call("get_build_info")
    if not any(p["id"] == RUNTIME and p["installed"] for p in info["players"]):
        template = (REPO / "engine/platform/android/player/AndroidManifest.template.xml").read_bytes()
        res = ROOT / "res-flat.zip"
        with zipfile.ZipFile(res, "w"):
            pass
        archive = runtime_archive(ROOT / "android-runtime.zip", info["editor_version"], RUNTIME, "android", "universal", "gles3",
                                  "development", {
                                      "android/AndroidManifest.template.xml": template,
                                      "android/res-flat.zip": res.read_bytes(),
                                      "android/stable-ids.txt": b"",
                                      "android/classes.dex": b"dex\n035\0",
                                      "android/lib/x86_64/libjasperengine-android.so": elf_library(),
                                  })
        r = await ed.call("install_player_runtime", archive=str(archive), timeout_seconds=120)
        ed.check_eq(r["status"], "succeeded", f"{r}")
    lua = ed.project / "lua" / "Hello.lua"
    if not lua.exists():
        lua.parent.mkdir(parents=True, exist_ok=True)
        lua.write_text("print('hello 1')\n")
        await ed.call("create_entity", name="Box", type="box")
        await ed.call("save_project", untitled_scene_dir="scenes")


async def build_and_run(ed: Editor, **extra) -> dict:
    r = await ed.call("build_project", mode="player", platform="android", development=True, run_device=DEVICE,
                      output_dir=str(ed.scratch.root / "game-android"), timeout_seconds=600, **extra)
    ed.check_eq(r["status"], "succeeded", f"{r}")
    return r


def records(ed: Editor) -> str:
    return (ed.project / ".jasperengine" / "user" / "devices.yaml").read_text()


async def test_build_and_run_android_installs_and_launches(ed: Editor):
    await setup_android(ed)
    clear_calls()
    shutil.rmtree(ADB_DIR / "pushed", ignore_errors=True)
    (ADB_DIR / "installed.apk").unlink(missing_ok=True)
    since = (await ed.call("read_console", limit=1))["next_cursor"]
    r = await build_and_run(ed)
    device = r["result"]["device"]
    ed.check_eq(device["installed"], "full")
    ed.check_eq(device["id"], DEVICE)
    ed.check_eq(device["name"], MODEL)
    ed.check_in("read_console", r.get("next", ""), "next points at the device log")
    recorded = calls()
    installs = [c for c in recorded if "install" in c]
    ed.check_eq(len(installs), 1, f"{recorded}")
    ed.check(installs[0][-4:-1] == ["install", "-r", "-t"], f"install -r -t, no -g: {installs[0]}")
    ed.check(installs[0][-1].endswith("-x86_64.apk"), f"one APK of the emulator's ABI: {installs[0]}")
    shells = shell_calls(recorded)
    ed.check(any(s.startswith("run-as ") and "rm -rf" in s and "files/je-dev-content" in s for s in shells), f"clears the folder: {shells}")
    ed.check(any(s.startswith("am start -W -n") and "/com.jaspergameengine.jasperengine.MainActivity" in s for s in shells), f"{shells}")
    # the APK is a debuggable development package of the device's ABI only
    with zipfile.ZipFile(installs[0][-1]) as apk:
        names = apk.namelist()
        manifest = apk.read("AndroidManifest.xml").decode()
    ed.check_in("lib/x86_64/libjasperengine-android.so", names)
    ed.check(not any(n.startswith("lib/arm64-v8a") for n in names), "single ABI")
    ed.check_in('android:debuggable="true"', manifest)
    ed.check_in(DEVICE, records(ed))
    ed.check_in("patch: 0", records(ed))
    # its log reaches the Console, category device
    entries = await ed.call("wait_for_log", since=since, categories=["device"], contains="Engine ready:", timeout_ms=10000)
    ed.check(any(e["message"].startswith(f"[{MODEL}] ") for e in entries.get("entries", [])), f"{entries}")


def uses_permissions(manifest: str) -> set[str]:
    return set(re.findall(r'<uses-permission android:name="([^"]+)"', manifest))


async def test_prebuilt_android_declares_what_the_gradle_project_does(ed: Editor):
    """#1133, #1032: a prebuilt release APK declares the permissions a source export (Gradle project) of
    the same project does: INTERNET and ACCESS_NETWORK_STATE for Http in a script or Internet Access
    require, VIBRATE for System.vibrate (red before: only the ticked android.permissions). Its manifest
    names the network security config the source export writes too: plain http:// to localhost always,
    to other hosts with player.allow_insecure_http (red before: none, so none at all at target API 28+)."""
    await setup_android(ed)
    info = await ed.call("get_build_info")
    release = "android-universal-gles3-release"
    if not any(p["id"] == release and p["installed"] for p in info["players"]):
        empty = io.BytesIO()
        zipfile.ZipFile(empty, "w").close()
        archive = runtime_archive(ROOT / "android-release.zip", info["editor_version"], release, "android", "universal", "gles3", "release", {
            "android/AndroidManifest.template.xml": (REPO / "engine/platform/android/player/AndroidManifest.template.xml").read_bytes(),
            "android/res-flat.zip": empty.getvalue(),
            "android/stable-ids.txt": b"",
            "android/classes.dex": b"dex\n035\0",
            "android/lib/x86_64/libjasperengine-android.so": release_elf_library(),
        })
        r = await ed.call("install_player_runtime", archive=str(archive), timeout_seconds=120)
        ed.check_eq(r["status"], "succeeded", f"{r}")
    builds = iter(range(100))

    async def prebuilt() -> tuple[set[str], str, str]:
        out = ed.scratch.root / f"prebuilt-android-{next(builds)}"
        r = await ed.call("build_project", mode="player", platform="android", method="prebuilt", android_format="apk",
                          output_dir=str(out), timeout_seconds=600)
        ed.check_eq(r["status"], "succeeded", f"{r}")
        apks = sorted(out.glob("*.apk"))
        ed.check_eq(len(apks), 1, f"one universal APK: {apks}")
        with zipfile.ZipFile(apks[0]) as apk:
            manifest = apk.read("AndroidManifest.xml").decode()
        return uses_permissions(manifest), Path(r["result"]["log_file"]).read_text(), manifest

    security = ed.project / ".jasperengine" / "export" / "player-android" / "android" / "res" / "xml" / "game_network_security_config.xml"
    names_security = 'android:networkSecurityConfig="@xml/game_network_security_config"'


    script = ed.project / "lua" / "net" / "Scores.lua"
    script.parent.mkdir(parents=True, exist_ok=True)
    script.write_text('local H = Http\nlocal Scores = {}\nfunction Scores.send(score)\n'
                      '    H.post("https://scores.example.com/add", {score = score})\n    System.vibrate(40)\nend\nreturn Scores\n')
    await ed.call("set_project_settings", values={"android.abis": ["x86_64"]})
    try:
        declared, log, manifest = await prebuilt()
        ed.check_eq(declared, {"android.permission.INTERNET", "android.permission.ACCESS_NETWORK_STATE", "android.permission.VIBRATE"},
                    "Http and System.vibrate in a script")
        ed.check_in("Android: added INTERNET (Http used in ", log)
        ed.check_in("added the VIBRATE permission", log)
        # the same set as the Gradle project of a source export
        out = ed.scratch.root / "source-android"
        r = await ed.call("build_project", mode="source", output_dir=str(out), timeout_seconds=600)
        ed.check_eq(r["status"], "succeeded", f"{r}")
        gradle = (out / "workspaces" / "androidstudio" / "app" / "src" / "main" / "AndroidManifest.xml").read_text()
        ed.check_eq(declared, uses_permissions(gradle), "both methods declare the same permissions")
        ed.check_in(names_security, manifest)
        ed.check(security.is_file(), f"the package compiles {security}")
        exported = out / "workspaces" / "androidstudio" / "app" / "src" / "main" / "res" / "xml" / "network_security_config.xml"
        ed.check_eq(security.read_text(), exported.read_text(), "the source export's cleartext policy: localhost only")

        # no Http in the code, Internet Access require
        script.unlink()
        await ed.call("set_project_settings", values={"android.internet_access": "require", "player.allow_insecure_http": True})
        declared, _, manifest = await prebuilt()
        ed.check_eq(declared, {"android.permission.INTERNET", "android.permission.ACCESS_NETWORK_STATE"}, "Internet Access require")
        ed.check_in(names_security, manifest)
        ed.check_in('<base-config cleartextTrafficPermitted="true"/>', security.read_text(), "Allow Insecure HTTP: every host")
        ed.check_in('<domain includeSubdomains="false">localhost</domain>', security.read_text())
    finally:
        script.unlink(missing_ok=True)
        await ed.call("set_project_settings", values={"android.internet_access": "auto", "player.allow_insecure_http": False,
                                                      "android.abis": ["armeabi-v7a", "arm64-v8a", "x86_64"]})


async def test_patch_and_run_pushes_only_changed_files(ed: Editor):
    await setup_android(ed)
    if "installed.apk" not in os.listdir(ADB_DIR):
        await build_and_run(ed)
    # the first patch after a full install mirrors the whole content (R8): the folder starts empty
    (ed.project / "lua" / "Hello.lua").write_text("print('hello 2')\n")
    first = await build_and_run(ed)
    ed.check_eq(first["result"]["device"]["installed"], "patched")
    mirrored = first["result"]["device"]["pushed_files"]
    ed.check(mirrored > 2, f"the first patch mirrors the content: {first['result']['device']}")
    # one Lua file changed: that file and the manifest
    clear_calls()
    (ed.project / "lua" / "Hello.lua").write_text("print('hello 3')\n")
    r = await build_and_run(ed)
    device = r["result"]["device"]
    ed.check_eq(device["installed"], "patched")
    ed.check_eq(device["pushed_files"], 2, f"{device}")
    recorded = calls()
    ed.check(not any("install" in c for c in recorded), f"no reinstall: {recorded}")
    pushed = sorted(ADB_DIR.glob("pushed/patch-*"))
    ed.check(pushed, "a patch was pushed")
    files = sorted(str(p.relative_to(pushed[-1])) for p in pushed[-1].rglob("*") if p.is_file())
    ed.check_eq(len(files), 2, f"{files}")
    ed.check_eq(files[0], "content-manifest.json")
    ed.check(files[1].startswith("files/") and files[1].endswith("/Hello.lua"), f"{files}")
    ed.check_in("hello 3", (pushed[-1] / files[1]).read_text())
    manifest = json.loads((pushed[-1] / "content-manifest.json").read_text())
    ed.check(manifest.get("patch", 0) >= 2 and manifest.get("patchedAt"), f"the patch counter: {manifest.get('patch')}")
    shells = shell_calls(recorded)
    stop = next(i for i, s in enumerate(shells) if s.startswith("am force-stop"))
    start = next(i for i, s in enumerate(shells) if s.startswith("am start"))
    ed.check(stop < start, f"force-stop, then am start: {shells}")
    copy = next(s for s in shells if s.startswith("run-as ") and "cp -R" in s)
    ed.check(copy.rfind("content-manifest.json") > copy.find("cp -R"), f"the manifest is copied last: {copy}")


async def test_patch_falls_back_to_full_when_the_player_changed(ed: Editor):
    await setup_android(ed)
    if "installed.apk" not in os.listdir(ADB_DIR):
        await build_and_run(ed)
    path = ed.project / ".jasperengine" / "user" / "devices.yaml"
    path.write_text(path.read_text().replace(f"playerId: {RUNTIME}", "playerId: android-universal-vulkan-development"))
    clear_calls()
    r = await build_and_run(ed)
    ed.check_eq(r["result"]["device"]["installed"], "full")
    ed.check_in("the player binary changed", r.get("next", ""))
    ed.check(any("install" in c for c in calls()), "a full install")


async def test_run_build_device_refuses_unrecorded_packages(ed: Editor):
    other = ed.scratch.root / "other.apk"
    other.write_bytes(b"PK\x05\x06" + bytes(18))
    msg = await ed.call("run_build", device=DEVICE, path=str(other), expect_error=True)
    ed.check_in("the package this project built", msg)
    msg = await ed.call("run_build", device=DEVICE, input=[{"type": "key", "key": "space"}], expect_error=True)
    ed.check_in("input is desktop-only", msg)


async def test_run_build_device_reports_crash(ed: Editor):
    await setup_android(ed)
    if "installed.apk" not in os.listdir(ADB_DIR):
        await build_and_run(ed)
    # A simulated crash follows the screenshot. Keep the FIFO open even if the pull starts first.
    trigger = ADB_DIR / "crash"
    os.mkfifo(trigger)
    channel = os.open(trigger, os.O_RDWR | os.O_NONBLOCK)
    try:
        r = await ed.call_raw("run_build", {"device": DEVICE, "seconds": 8, "screenshot_after_seconds": 0.5})
    finally:
        trigger.unlink(missing_ok=True)
        os.close(channel)
    ed.check(not r.is_error, r.text)
    data = r.value
    ed.check_eq(data["crashed"], True, f"{data}")
    ed.check(any("Fatal signal 11" in line for line in data["fatal_lines"]), f"{data['fatal_lines']}")
    ed.check(r.images, "the screencap PNG as an image")
    ed.check(r.images[0][0].startswith(b"\x89PNG"), "a PNG")
    entries = (await ed.call("read_console", categories=["device"], limit=500))["entries"]
    ed.check(any(e["message"].startswith(f"[{MODEL}] ") for e in entries), "device lines in the Console")
    ed.check(any(e["message"].startswith(f"[{MODEL}] crashed: ") for e in entries), "the run says how it ended")


async def test_build_info_lists_devices(ed: Editor):
    await setup_android(ed)
    info = await ed.call("get_build_info", devices=True)
    devices = {d["id"]: d for d in info["devices"]}
    ed.check_in(DEVICE, devices)
    ed.check_eq(devices[DEVICE]["name"], MODEL)
    ed.check_eq(devices[DEVICE]["kind"], "emulator")
    ed.check_eq(devices[DEVICE]["usable"], True)
    ed.check_eq(devices[DEVICE]["os_version"], "34")
    ed.check_in("web", devices)
    ed.check_eq(devices["web"]["kind"], "browser")
    if "installed.apk" in os.listdir(ADB_DIR):
        ed.check_eq(devices[DEVICE]["installed"]["package"].startswith("com."), True, f"{devices[DEVICE]}")
    ed.check("devices" not in await ed.call("get_build_info"), "only when asked: probing spawns processes")


async def setup_web(ed: Editor) -> None:
    """The fake web runtimes (release and development) installed once"""
    info = await ed.call("get_build_info")
    page = ("<!doctype html><html><head><title>{{JASPERENGINE_TITLE}}</title>{{JASPERENGINE_HEAD_INCLUDE}}</head>"
            "<body><canvas id=\"canvas\"></canvas>{{JASPERENGINE_LOADER}}</body></html>\n")
    files = {"files/index.html": page.encode(), "files/player-loader.js": b"// loader\n", "files/jasperengine-player-st.js": b"// player\n",
             "files/jasperengine-player-st.wasm": b"\0asm\x01\0\0\0"}
    for flavour in ("release", "development"):
        runtime = f"web-wasm32-gles3-{flavour}"
        if not any(p["id"] == runtime and p["installed"] for p in info["players"]):
            r = await ed.call("install_player_runtime", archive=str(runtime_archive(ROOT / f"{runtime}.zip", info["editor_version"], runtime,
                                                                                    "web", "wasm32", "gles3", flavour, files)),
                              timeout_seconds=120)
            ed.check_eq(r["status"], "succeeded", f"{r}")


def claim(base: str, url: str) -> tuple[int, str]:
    """The page's trade of its URL's one-shot launch code for the run's token: (HTTP status, token)"""
    code = urllib.parse.parse_qs(urllib.parse.urlparse(url).query).get("editor-launch", [""])[0]
    request = urllib.request.Request(base + "/__jasper/claim", json.dumps({"code": code}).encode(),
                                     {"Content-Type": "application/json", "Origin": base})
    try:
        with urllib.request.urlopen(request, timeout=10) as answer:
            return answer.status, json.loads(answer.read())["token"]
    except urllib.error.HTTPError as e:
        return e.code, ""


def page_post(base: str, path: str, body: bytes, token: str | None):
    """A post as the page makes it (its own origin), with the run's token unless None"""
    headers = {"Content-Type": "application/json", "Origin": base}
    if token is not None:
        headers["X-Jasper-Token"] = token
    return urllib.request.urlopen(urllib.request.Request(base + path, body, headers), timeout=10)


async def test_web_build_and_run_serves_with_isolation(ed: Editor):
    await setup_web(ed)
    await setup_android(ed)
    out = ed.scratch.root / "game-web"
    r = await ed.call("build_project", mode="web", development=True, run_device="web", output_dir=str(out), timeout_seconds=600)
    ed.check_eq(r["status"], "succeeded", f"{r}")
    url = r["result"]["device"]["url"]
    ed.check(url.startswith("http://127.0.0.1:86") and "editor-port=" in url, url)
    base = url.split("/index.html")[0]
    # the URL (a browser's command line, the run's result) holds a one-shot launch code, never the
    # token (console-variables-and-remote-console R18, review finding 7)
    ed.check("editor-token" not in url and "editor-launch=" in url, url)
    status, token = claim(base, url)
    ed.check(status == 200 and len(token) == 32 and token not in url, f"the page trades the code for the token: {status} {url}")
    ed.check_in("/__jasper/log", (out / "index.html").read_text(), "a development page carries the reporter")
    base = url.split("/index.html")[0]
    with urllib.request.urlopen(url) as answer:
        ed.check_eq(answer.headers["Cross-Origin-Opener-Policy"], "same-origin")
        ed.check_eq(answer.headers["Cross-Origin-Embedder-Policy"], "require-corp")
        ed.check_eq(answer.headers["Cache-Control"], "no-store")
    with urllib.request.urlopen(base + "/jasperengine-player-st.wasm") as answer:
        ed.check_eq(answer.headers["Content-Type"], "application/wasm")
    try:
        urllib.request.urlopen(base + "/../project.yaml")
        ed.fail("a path out of the build folder is served")
    except urllib.error.HTTPError as e:
        ed.check_eq(e.code, 404)
    # the page's log channel: its own origin only
    body = json.dumps({"lines": [{"level": "log", "text": "page line one"}, {"level": "warn", "text": "page line two"}]}).encode()
    try:
        urllib.request.urlopen(urllib.request.Request(base + "/__jasper/log", body, {"Content-Type": "application/json", "Origin": "http://evil.example"}))
        ed.fail("a post from another origin is taken")
    except urllib.error.HTTPError as e:
        ed.check_eq(e.code, 403)
    # (a deliberate change, console-variables-and-remote-console R19: the right Origin alone no longer
    # does; another process can send one, it cannot know the run's token)
    try:
        page_post(base, "/__jasper/log", body, None)
        ed.fail("a post without the run's token is taken")
    except urllib.error.HTTPError as e:
        ed.check_eq(e.code, 403)
    since = (await ed.call("read_console", limit=1))["next_cursor"]
    with page_post(base, "/__jasper/log", body, token) as answer:
        ed.check_in("commands", json.loads(answer.read()))
    await ed.call("wait_for_log", since=since, categories=["device"], contains="page line two")
    entries = (await ed.call("read_console", since=since, categories=["device"], limit=200))["entries"]
    ed.check(any(e["message"] == "[Default browser] page line one" for e in entries), f"{[e['message'] for e in entries][-10:]}")
    ed.check(any(e["message"] == "[Default browser] page line two" for e in entries), "both lines")
    # a release page has no reporter
    r = await ed.call("build_project", mode="web", output_dir=str(ed.scratch.root / "game-web-release"), timeout_seconds=600)
    ed.check_eq(r["status"], "succeeded", f"{r}")
    ed.check("/__jasper/log" not in (ed.scratch.root / "game-web-release" / "index.html").read_text(), "no reporter in a release page")


class FakeDeviceConsole:
    """The device player's remote console, played by the test on this computer: the token the editor
    set on the device (adb shell setprop) first, then one canned answer per request"""

    def __init__(self):
        self.server = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.server.bind(("127.0.0.1", 0))
        self.server.listen(4)
        self.port = self.server.getsockname()[1]
        self.tokens: list[str] = []
        self.requests: list[dict] = []
        self.thread = threading.Thread(target=self.serve, daemon=True)
        self.thread.start()

    def expected_token(self) -> str:
        """The token the editor left in the app's own files folder (the fake adb's run-as copy)"""
        path = ADB_DIR / "device_token"
        return path.read_text().strip() if path.exists() else ""

    def serve(self):
        while True:
            try:
                client, _ = self.server.accept()
            except OSError:
                return
            with client:
                stream = client.makefile("rwb")
                hello = json.loads(stream.readline() or b"{}")
                self.tokens.append(hello.get("token", ""))
                if not hello.get("token") or hello.get("token") != self.expected_token():
                    stream.write(b'{"ok": false, "error": "bad token"}\n')
                    stream.flush()
                    continue
                stream.write(b'{"ok": true}\n')
                stream.flush()
                line = stream.readline()
                if not line:
                    continue
                request = json.loads(line)
                self.requests.append(request)
                if "complete" in request:
                    answer = {"id": request["id"], "completion": {"replacement": "player.jump ", "candidates": ["player.jump"], "start": 0}}
                else:
                    answer = {"id": request["id"], "result": {
                        "name": "player.jump", "status": "ok", "ok": True, "lines": ["player.jump = 20 (clamped: 25 is above max 20)"],
                        "log": [], "cheat": False,
                        "value": {"name": "player.jump", "value": 20, "previous": 4, "default": 4, "clamped": True, "min": 1, "max": 20}}}
                stream.write((json.dumps(answer) + "\n").encode())
                stream.flush()

    def close(self):
        self.server.close()


async def test_remote_console_android(ed: Editor):
    """console-variables AC14: the token goes to the app's private files by run-as, the device's port is
    read from its log and forwarded with adb, and eval_lua {command, device} returns the device's result
    with the clamp's next"""
    await setup_android(ed)
    fake = FakeDeviceConsole()
    (ADB_DIR / "console_port").write_text(str(fake.port))
    try:
        clear_calls()
        await build_and_run(ed)
        token = fake.expected_token()
        ed.check(len(token) == 32, f"a 128-bit token in the app's files: {shell_calls(calls())}")
        # never a system property (every app reads debug.*) nor any process's argument (review finding 1)
        ed.check(not any(token in " ".join(c) for c in calls()), "the token is in no adb argument")
        ed.check(not any("jasperengine.console" in " ".join(c) for c in calls()), "no console property")
        script = (ADB_DIR / "device_token_script").read_text()
        ed.check("umask 077" in script and "files/.je-remote-console" in script, f"written by run-as, private: {script}")
        ed.check(any(s.startswith("rm -f ") and "/data/local/tmp/jasper/" in s and "console-" in s for s in shell_calls(calls())),
                 "the pushed copy is deleted")
        r = await ed.call_raw("eval_lua", {"command": "player.jump 25", "device": DEVICE})
        ed.check(not r.is_error, r.text)
        ed.check_eq((r.value["mode"], r.value["device"]["id"], r.value["command"]["value"]["value"]), ("device", DEVICE, 20), f"{r.value}")
        ed.check(r.text.startswith(f"[{MODEL}] player.jump = 20 (clamped"), r.text)
        ed.check_in("help player.jump", r.value.get("next", ""), "a clamp's next names the help command")
        ed.check_eq(fake.tokens[-1], token, "the run's token")
        ed.check_eq(fake.requests[-1]["command"], "player.jump 25")
        forwards = [c for c in calls() if "forward" in c]
        ed.check(forwards and forwards[0][-3:] == ["forward", "tcp:0", f"tcp:{fake.port}"], f"adb forward of the device's port: {forwards}")
        # a second build is a second run: a new token
        await build_and_run(ed)
        ed.check(fake.expected_token() != token, "every run its own token")
        msg = await ed.check_error("eval_lua", {"command": "help", "device": "emulator-9999"}, contains="No game runs on device")
        ed.check_in(DEVICE, msg, "the error lists the running devices")
    finally:
        (ADB_DIR / "console_port").unlink(missing_ok=True)
        fake.close()


async def test_remote_console_web(ed: Editor):
    """console-variables AC14: the page takes the queued console request with its log post (only with
    the run's token), runs it, and its posted answer is eval_lua's result"""
    await setup_web(ed)
    await setup_android(ed)
    r = await ed.call("build_project", mode="web", development=True, run_device="web", output_dir=str(ed.scratch.root / "game-web-console"),
                      timeout_seconds=600)
    ed.check_eq(r["status"], "succeeded", f"{r}")
    url = r["result"]["device"]["url"]
    base = url.split("/index.html")[0]
    status, token = claim(base, url)
    ed.check_eq(status, 200, "the page claims its token")
    asked = asyncio.ensure_future(ed.call_raw("eval_lua", {"command": "differences", "device": "web"}))
    request = None
    for _ in range(100):
        with page_post(base, "/__jasper/log", b'{"lines": []}', token) as answer:
            for command in json.loads(answer.read())["commands"]:
                if isinstance(command, dict) and command.get("kind") == "console":
                    request = command
        if request or asked.done():
            break
        await ui_input.frames(ed, 2)
    ed.check(request is not None and request["request"]["command"] == "differences", f"the request reaches the page: {request}")
    result = {"name": "differences", "status": "ok", "ok": True, "lines": ["player.jump = 9 (default 4)"], "log": [], "cheat": False,
              "value": [{"name": "player.jump", "value": 9, "default": 4, "cheat": False}]}
    try:
        page_post(base, "/__jasper/console", json.dumps({"id": request["id"], "result": result}).encode(), None)
        ed.fail("an answer without the run's token is taken")
    except urllib.error.HTTPError as e:
        ed.check_eq(e.code, 403)
    with page_post(base, "/__jasper/console", json.dumps({"id": request["id"], "result": result}).encode(), token):
        pass
    r = await asked
    ed.check(not r.is_error, r.text)
    ed.check_eq((r.value["mode"], r.value["device"]["id"], r.value["command"]["lines"]), ("device", "web", ["player.jump = 9 (default 4)"]),
                f"{r.value}")
    # a second claim of the code (another process read the browser's command line and traded it
    # first) revokes the token: the page channel closes and the run's log says why
    with page_post(base, "/__jasper/log", b'{"lines": []}', token):
        pass
    r = await ed.call("build_project", mode="web", development=True, run_device="web", output_dir=str(ed.scratch.root / "game-web-console"),
                      timeout_seconds=600)
    url = r["result"]["device"]["url"]
    since = (await ed.call("read_console", limit=1))["next_cursor"]
    status, stolen = claim(base, url)
    ed.check_eq(status, 200, "the first claimer gets it")
    status, _ = claim(base, url)
    ed.check_eq(status, 403, "the page's own claim comes second")
    try:
        page_post(base, "/__jasper/log", b'{"lines": []}', stolen)
        ed.fail("a revoked token is still taken")
    except urllib.error.HTTPError as e:
        ed.check_eq(e.code, 403)
    reported = await ed.call("wait_for_log", since=since, categories=["device"], contains="another process claimed this page's token")
    entries = reported.get("entries", [])
    ed.check(any("another process claimed this page's token" in e["message"] for e in entries), "the run's log says why")


async def test_build_settings_run_device_row(ed: Editor):
    await setup_android(ed)
    await ed.call("run_command", id="file.buildSettings")
    dialog = None
    for _ in range(40):
        dialog = (await ed.call("editor_status")).get("dialog")
        if dialog and dialog.get("title") == "Build Settings":
            break
        await ui_input.frames(ed, 2)
    ed.check(dialog and dialog.get("title") == "Build Settings", f"Build Settings opens: {dialog}")
    try:
        await ed.call("respond_dialog", values={"platform": "Android"})
        await ed.call("respond_dialog", values={"development_build": False})
        field = None
        for _ in range(60):
            dialog = (await ed.call("editor_status")).get("dialog") or {}
            field = next((f for f in dialog.get("fields", []) if f["name"] == "run_device"), None)
            if field and any(DEVICE in option for option in field.get("options", [])):
                break
            await ui_input.frames(ed, 2)
        ed.check(field and any(f"{MODEL} ({DEVICE})" in option for option in field["options"]), f"the Run Device combo lists the device: {field}")
        choices = dialog.get("choices", []) + dialog.get("disabled_choices", [])
        ed.check_in("build_and_run", choices)
        ed.check("patch_and_run" not in choices, f"no Patch And Run without Development Build: {choices}")
        await ed.call("respond_dialog", values={"development_build": True})
        dialog = (await ed.call("editor_status")).get("dialog") or {}
        ed.check_in("patch_and_run", dialog.get("choices", []) + dialog.get("disabled_choices", []))
    finally:
        await ed.call("respond_dialog", values={"development_build": False})
        await ed.call("respond_dialog", choice="cancel")
