"""Build Settings > Windows > Code Signing end to end on Linux (docs/shipping.md "Signing Windows builds"):
a prebuilt Windows build of a new project, signed by the real osslsigncode with a throwaway self-signed
code-signing certificate the test makes with openssl, each signed file verified by osslsigncode again here;
the same build with signing off ships the runtime's executables byte for byte; a signature whose chain the
build cannot verify fails it; a password the environment does not hold fails the build naming its variable.
Configured through set_project_settings (windows.signing.*), the password only in the editor's environment,
the test certificate trusted through JASPER_SIGN_VERIFY_CAFILE.

The Windows player runtime is one the test installs: its executable and its DLL are minimal x64 PE files
(signable, never run). Red before Code Signing: set_project_settings refused windows.signing.*, and the
build shipped the files unsigned.

Needs osslsigncode and openssl, which the Linux image lacks (docker/linux.Dockerfile would need
`osslsigncode openssl`): an image with them (JASPER_DOCKER_IMAGE) runs it.
"""

import hashlib
import json
import re
import shutil
import struct
import subprocess
import tempfile
import zipfile
from pathlib import Path

from harness import Editor, skip

CI_EXCLUDED = ("needs osslsigncode and openssl, which the Linux image lacks (docker/linux.Dockerfile would add them); "
               "runs with JASPER_DOCKER_IMAGE set to the image plus `apt-get install osslsigncode openssl`")
PASSWORD = "test-only-pfx-password"
RUNTIME = "windows-x64-glcore-release"
REPO = Path(__file__).resolve().parents[3]


def content_format() -> str:
    text = (REPO / "engine/core/serialization/CookedScene.h").read_text(encoding="utf-8")
    major = re.search(r"FORMAT_MAJOR = (\d+)", text).group(1)
    minor = re.search(r"CONTENT_MINOR = (\d+)", text).group(1)
    return f"{major}.{minor}"


def minimal_pe(dll: bool) -> bytes:
    """The smallest x64 PE osslsigncode signs: headers and one .text section that returns 0."""
    dos = bytearray(64)
    dos[0:2] = b"MZ"
    struct.pack_into("<I", dos, 0x3C, 0x40)
    coff = struct.pack("<HHIIIHH", 0x8664, 1, 0, 0, 0, 240, 0x0022 | (0x2000 if dll else 0))
    opt = struct.pack("<HBBIIIII", 0x20B, 14, 0, 0x200, 0, 0, 0x1000, 0x1000)
    opt += struct.pack("<QII", 0x140000000, 0x1000, 0x200) + struct.pack("<HHHHHH", 6, 0, 0, 0, 6, 0)
    opt += struct.pack("<IIII", 0, 0x2000, 0x200, 0) + struct.pack("<HH", 3, 0x8160)
    opt += struct.pack("<QQQQ", 0x100000, 0x1000, 0x100000, 0x1000) + struct.pack("<II", 0, 16) + bytes(128)
    section = b".text\0\0\0" + struct.pack("<IIIIIIHHI", 0x10, 0x1000, 0x200, 0x200, 0, 0, 0, 0, 0x60000020)
    head = bytes(dos) + b"PE\0\0" + coff + opt + section
    return head.ljust(0x200, b"\0") + b"\x31\xc0\xc3".ljust(0x200, b"\0")


EXE, DLL = minimal_pe(False), minimal_pe(True)


def runtime_archive(path: Path, version: str) -> Path:
    info = {
        "schemaVersion": 1, "id": RUNTIME, "platform": "windows", "arch": "x64", "backend": "glcore", "flavour": "release",
        "engineVersion": version, "gitSha": "", "contentFormatVersion": content_format(), "modelCookFormats": [1],
        "capacities": {}, "features": ["physics2d", "physics3d", "navigation", "runtimeshaders", "soundlayer"], "notices": ["lua"],
        "executables": {"files/jasperengine-player.exe": hashlib.sha256(EXE).hexdigest(),
                        "files/jasperengine-engine.dll": hashlib.sha256(DLL).hexdigest()},
        "executable": "jasperengine-player.exe",
    }
    with zipfile.ZipFile(path, "w") as zipped:
        zipped.writestr("player-info.json", json.dumps(info))
        zipped.writestr("files/jasperengine-player.exe", EXE)
        zipped.writestr("files/jasperengine-engine.dll", DLL)
        zipped.writestr("licenses/lua-LICENSE", "MIT\n")
        zipped.writestr("THIRD-PARTY-NOTICES.txt", "Lua (MIT)\n")
    return path


def make_certificate(folder: Path, name: str) -> tuple[Path, Path]:
    """A throwaway self-signed code-signing certificate: the .pfx (PASSWORD) and its PEM, outside the project."""
    folder.mkdir(parents=True, exist_ok=True)
    key, pem, pfx = folder / f"{name}.key", folder / f"{name}.pem", folder / f"{name}.pfx"
    subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", str(key), "-out", str(pem), "-days", "2",
                    "-subj", f"/CN=JasperEngine Test {name}", "-addext", "extendedKeyUsage=codeSigning",
                    "-addext", "keyUsage=critical,digitalSignature"], check=True, capture_output=True)
    subprocess.run(["openssl", "pkcs12", "-export", "-inkey", str(key), "-in", str(pem), "-out", str(pfx), "-passout", f"pass:{PASSWORD}"],
                   check=True, capture_output=True)
    key.unlink()
    return pfx, pem


async def build(ed: Editor, out: Path) -> dict:
    return await ed.call("build_project", mode="player", platform="windows", graphics_api="opengl", output_dir=str(out),
                         timeout_seconds=600)


async def test_signs_a_windows_build_with_osslsigncode():
    for tool in ("osslsigncode", "openssl"):
        if not shutil.which(tool):
            skip(f"{tool} is not on PATH (see CI_EXCLUDED)")
    with tempfile.TemporaryDirectory(prefix="jasper-signing-") as keys:
        pfx, pem = make_certificate(Path(keys), "signer")
        _, other = make_certificate(Path(keys), "other")
        # the roots osslsigncode verifies against: first another certificate's (so the chain fails), then the signer's
        trust = Path(keys) / "trust.pem"
        shutil.copy(other, trust)
        env = {"JASPER_SIGN_PFX_PASSWORD": PASSWORD, "JASPER_SIGN_VERIFY_CAFILE": str(trust)}
        async with Editor(create=True, name="Signed Game", label="windows-signing", env=env) as ed:
            await signed_builds(ed, pfx, pem, trust)


async def signed_builds(ed: Editor, pfx: Path, pem: Path, trust: Path):
    await ed.call("create_entity", name="Box", type="box")
    saved = await ed.call("save_project", untitled_scene_dir="scenes")
    await ed.call("edit_build_scenes", action="set_start", scene=saved["scenes_in_build"][0]["id"])
    info = await ed.call("get_build_info")
    r = await ed.call("install_player_runtime", archive=str(runtime_archive(ed.scratch.root / "runtime.zip", info["editor_version"])),
                      timeout_seconds=120)
    ed.check_eq(r["status"], "succeeded", f"{r}")

    # off (the default): the runtime's PE files ship as they are, and nothing says signed
    off = ed.scratch.root / "game-unsigned"
    r = await build(ed, off)
    ed.check_eq(r["status"], "succeeded", f"{r}")
    exe = Path(r["result"]["executable"])
    ed.check_eq(exe.read_bytes(), EXE, "unsigned: the executable is the runtime's, byte for byte")
    ed.check_eq((off / "jasperengine-engine.dll").read_bytes(), DLL, "unsigned: the DLL is the runtime's")
    ed.check("signed" not in r["result"], f"no signed list: {sorted(r['result'])}")
    ed.check("signed" not in json.loads((off / "build-report.json").read_text()), "no signed record in the report")

    await ed.call("set_project_settings", values={
        "windows.signing.enabled": True, "windows.signing.certificate": str(pfx), "windows.signing.timestamp_url": "none",
        "windows.signing.description": "Signed Game", "windows.signing.description_url": "https://example.com/signed-game"})
    settings = (await ed.call("get_project_settings", category="windows"))["settings"]
    ed.check_eq(settings["windows.signing.password_env"], "JASPER_SIGN_PFX_PASSWORD")
    ed.check(PASSWORD not in (ed.project / "project.yaml").read_text(), "no password in project.yaml")

    # a chain the build cannot verify: the build fails at the first file, saying so
    out = ed.scratch.root / "game-signed"
    msg = await ed.check_error("build_project", mode="player", platform="windows", graphics_api="opengl", output_dir=str(out),
                               timeout_seconds=600, contains="does not verify")
    ed.check(PASSWORD not in msg, msg)
    ed.check(not list(out.parent.glob(out.name + ".staging-*")), "a failed build leaves no staging folder")
    ed.check(not (out / exe.name).exists(), "nor a build")

    shutil.copy(pem, trust)
    r = await build(ed, out)
    ed.check_eq(r["status"], "succeeded", f"{r}")
    signed = r["result"].get("signed")
    ed.check_eq(signed, {"tool": "osslsigncode", "files": sorted([exe.name, "jasperengine-engine.dll"]), "kept": []}, f"{r['result']}")
    for name in signed["files"]:
        file = out / name
        ed.check(file.read_bytes() != (EXE if name.endswith(".exe") else DLL), f"{name} changed by its signature")
        # the signature's digest and structure, the self-signed certificate taken as its own root
        check = subprocess.run(["osslsigncode", "verify", "-in", str(file), "-CAfile", str(pem)], capture_output=True, text=True)
        ed.check(check.returncode == 0 and "Signature verification: ok" in check.stdout,
                 f"osslsigncode verify {name}: {check.returncode}\n{check.stdout}\n{check.stderr}")
        ed.check("Signed Game" in check.stdout, f"the description is in {name}'s signature")
    report = json.loads((out / "build-report.json").read_text())
    ed.check_eq(report.get("signed"), {"files": signed["files"], "kept": [], "method": "pfx", "timestamp": "", "tool": "osslsigncode"})
    # the content manifest holds the signed DLL's hash, as the file now is
    manifest = json.loads(Path(r["result"]["content_manifest"]).read_text())
    dll = manifest["files"]["jasperengine-engine.dll"]
    ed.check_eq(dll["sha256"], hashlib.sha256((out / "jasperengine-engine.dll").read_bytes()).hexdigest(), "the manifest's DLL hash")
    # the build log names where the password came from, never the password
    log = Path(r["result"]["log_file"]).read_text(errors="replace")
    ed.check(PASSWORD not in log, "no password in the build log")
    ed.check("osslsigncode sign -pkcs12" in log and "-readpass" in log, f"the signing command is logged: {log[-2000:]}")
    ed.check(not list((ed.project / ".jasperengine").rglob(".pfx-pass")), "the password file is gone")

    # a password variable the editor's environment does not have: refused before anything is built, naming it
    await ed.call("set_project_settings", values={"windows.signing.password_env": "JASPER_TEST_NO_SUCH_PASSWORD"})
    msg = await ed.check_error("build_project", mode="player", platform="windows", graphics_api="opengl",
                               output_dir=str(ed.scratch.root / "game-no-password"), timeout_seconds=600,
                               contains="set the environment variable JASPER_TEST_NO_SUCH_PASSWORD")
    ed.check(PASSWORD not in msg, msg)
    ed.check(not (ed.scratch.root / "game-no-password" / exe.name).exists(), "no build")
