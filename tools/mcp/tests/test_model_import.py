"""The `meshes` group over MCP (docs/specs/S53-model-import-cook.md AC10):
inspect_models reads every model from its header and cook record; a dry run
writes nothing and predicts exactly what the applied settings cook; set_model_import_settings is one
undo step and a cook job (wait false returns a job id); bad settings name the valid keys and write
nothing; setting is refused while playing; check_render_budgets fails (isError, so `call` exits 1)
with the offenders when a budget is exceeded, passes within it, and refuses a desktop one without a budget; a
model that requires an extension the engine cannot read reports the loader's error (S53 R5);
generate_lightmap_uvs (docs/specs/S105-baked-dynamic-lighting.md R77) is one value for every platform, and the
fix get_lighting_info gives a model without lightmap UVs runs verbatim (MCP and the CLI) and gives it a second set.

The project is a copy of tools/fixtures/textures with a generated grid model added (a pure
function of this file).
"""

from __future__ import annotations

import json
import struct
import subprocess
from pathlib import Path

import yaml

import harness
from harness import Editor
from job_result import job_reply
from model_fixture import grid_glb

REPO = Path(__file__).resolve().parents[3]
FIXTURE = REPO / "tools" / "fixtures" / "textures"
EDITOR = {"project": FIXTURE}
TIMEOUT = 900
CI = True

TOOLS = ("inspect_models", "set_model_import_settings", "reimport_models", "check_render_budgets")
GRID = "assets/models/grid.glb"


def stored(ed: Editor, rel: str) -> dict | None:
    meta = ed.project / (rel + ".meta")
    if not meta.exists():
        return None
    data = yaml.safe_load(meta.read_text()) or {}
    return (data.get("import") or {}).get("modelImporter")


async def add_grid(ed: Editor):
    path = ed.project / GRID
    if not path.exists():
        path.write_bytes(grid_glb())
        await ed.call("sync_files", paths=[GRID])


async def cooked(ed: Editor, rel: str, platform: str = "desktop") -> dict:
    result = await ed.call("reimport_models", paths=[rel], platforms=[platform])
    model = result["models"][0]
    ed.check_eq(model["status"], "cooked", f"{rel} cooked: {model}")
    return model


async def test_inspect_reads_every_model(ed: Editor):
    ed.require_tools(*TOOLS)
    await add_grid(ed)
    model = await cooked(ed, GRID)
    ed.check_eq(model["triangles"], 48 * 48 * 2, "LOD 0 keeps every triangle")
    record = model["cook"]["record"]
    ed.check(record["cooked"]["vertices"] < record["source"]["vertices"], f"duplicates welded: {record['source']} -> {record['cooked']}")
    ed.check(record["download_bytes"] < record["source_bytes"], "the cook is smaller")
    ed.check_eq(record["visual_change"], "None", "lossless: the same values")
    ed.check(len(record["lods"]) >= 1, f"Automatic baked levels: {record['lods']}")
    everything = await ed.call("inspect_models", sort_by="triangles")
    paths = [m["path"] for m in everything["models"]]
    ed.check(GRID in paths and "assets/models/panel.gltf" in paths, f"every model: {paths}")
    ed.check_eq(paths[0], GRID, "sorted by triangles, the grid first")
    ed.check(everything["totals"]["triangles"] >= 48 * 48 * 2, "totals")
    # the scene scope: the open scene's models only
    scene = await ed.call("inspect_models", scene="Main")
    ed.check_eq([m["path"] for m in scene["models"]], ["assets/models/panel.gltf"], "the scene's models")


async def test_dry_run_predicts_the_applied_cook_and_undo_restores(ed: Editor):
    ed.require_tools(*TOOLS)
    await add_grid(ed)
    await cooked(ed, GRID)
    before_meta = stored(ed, GRID)
    dry = await ed.call("inspect_models", paths=[GRID], settings={"mesh_compression": "high", "generate_lods": "off"})
    ed.check(dry["dry_run"] and not dry["written"], "a dry run")
    predicted = dry["models"][0]["predicted"]
    ed.check_eq(stored(ed, GRID), before_meta, "the dry run wrote no sidecar")
    ed.check(predicted["download_bytes"] > 0 and predicted["visual_change"] != "None", f"a lossy prediction: {predicted}")
    applied = await ed.call("set_model_import_settings", paths=[GRID], settings={"mesh_compression": "high", "generate_lods": "off"})
    ed.check_eq(applied["updated"], [GRID])
    ed.check_eq(stored(ed, GRID).get("meshCompression"), "high", "the sidecar holds the setting")
    record = applied["models"][0]["cook"]["record"]
    ed.check_eq(record["download_bytes"], predicted["download_bytes"], "the dry run's numbers are the applied cook's")
    ed.check_eq(record["cooked"]["memory_bytes"], predicted["cooked"]["memory_bytes"], "and its memory")
    ed.check_eq(applied["models"][0]["cook"]["cache_hit"], True, "applying the dry run's settings is a cache hit")
    # the same call again changes nothing
    again = await ed.call("set_model_import_settings", paths=[GRID], settings={"mesh_compression": "high", "generate_lods": "off"})
    ed.check_eq(again["updated"], [], "idempotent")
    # one undo step back to no section at all
    await ed.call("undo", scope="project")
    ed.check_eq(stored(ed, GRID), before_meta, "undo restores the sidecar")
    restored = await cooked(ed, GRID)
    ed.check_eq(restored["cook"]["record"]["visual_change"], "None", "and the lossless cook")


async def test_bad_settings_write_nothing(ed: Editor):
    ed.require_tools(*TOOLS)
    await add_grid(ed)
    message = await ed.call("set_model_import_settings", paths=[GRID], settings={"lod_count": 3},
                            reset=["lod_counts"], expect_error=True)
    ed.check("not a model import setting" in message, message)
    message = await ed.call("set_model_import_settings", paths=["assets/textures/ao.png"], settings={"weld_vertices": False}, expect_error=True)
    ed.check("is not a model" in message, message)
    message = await ed.call("inspect_models", settings={"mesh_compression": "low"}, expect_error=True)
    ed.check("needs paths" in message, message)
    ed.check(stored(ed, GRID) is None, "nothing written")


async def test_job_and_refused_while_playing(ed: Editor):
    ed.require_tools(*TOOLS)
    await add_grid(ed)
    started = await ed.call("set_model_import_settings", paths=[GRID], settings={"optimize_mesh": "vertex_order"}, wait=False)
    ed.check("job_id" in started, f"wait false returns a job: {started}")
    job = (await job_reply(ed, started["job_id"])).structured
    ed.check_eq(job["status"], "succeeded", f"the cook job: {job}")
    await ed.call("undo", scope="project")
    await ed.call("play", action="start", scene="Main")
    try:
        message = await ed.call("set_model_import_settings", paths=[GRID], settings={"lod_count": 2}, expect_error=True)
        ed.check("play" in message.lower(), message)
        # reading stays allowed
        await ed.call("inspect_models", paths=[GRID])
    finally:
        await ed.call("play", action="stop")


async def test_generate_lightmap_uvs(ed: Editor):
    """S105 R68, R77: generate_lightmap_uvs is a settings key of every platform at once, and cooks."""
    ed.require_tools(*TOOLS)
    await add_grid(ed)
    message = await ed.call("set_model_import_settings", paths=[GRID], platform="mobile",
                            settings={"generate_lightmap_uvs": True}, expect_error=True)
    ed.check("every platform" in message, message)
    ed.check(stored(ed, GRID) is None, "the refused call wrote nothing")
    applied = await ed.call("set_model_import_settings", paths=[GRID], settings={"generate_lightmap_uvs": True}, timeout=600)
    ed.check_eq(applied["updated"], [GRID])
    ed.check_eq(stored(ed, GRID).get("generateLightmapUvs"), True, "the sidecar holds the setting")
    model = applied["models"][0]
    ed.check_eq(model["cook"]["status"], "cooked", f"the cook with lightmap UVs: {model['cook']}")
    report = (await ed.call("inspect_models", paths=[GRID], platform="web"))["models"][0]
    ed.check_eq(report["settings"]["resolved"]["generate_lightmap_uvs"], True, "every platform resolves it")
    await ed.call("undo", scope="project")
    ed.check(stored(ed, GRID) is None, "undo removes it")


def cooked_attributes(ed: Editor, model: dict) -> list:
    """each primitive's attribute names in a model's cooked desktop file (the cache artifact)"""
    key = model["cook"]["key"]
    glb = (ed.project / ".jasperengine" / "cache" / "models" / "v1" / key[:2] / (key + ".glb")).read_bytes()
    length = struct.unpack("<I", glb[12:16])[0]
    gltf = json.loads(glb[20:20 + length])
    attributes = [sorted(p["attributes"]) for m in gltf["meshes"] for p in m["primitives"]]
    ed.check(attributes, "the cook contains a mesh primitive")
    return attributes


async def test_lightmap_uv_finding_fix_works_verbatim(ed: Editor):
    """S105 R67, R77: the fix get_lighting_info gives a model receiver without lightmap UVs runs as it is, from
    MCP and through the CLI's schema check, and the recooked model has a second UV set"""
    ed.require_tools(*TOOLS)
    model = "assets/models/panel.gltf"
    # a scene of its own: the panel placed, contributing, under a Mixed light
    scene = (await ed.call("create_scene", name="Lightmapped", type="3D"))["scene"]["id"]
    await ed.call("select_scene", scene=scene)
    # On a fresh editor the model cook queue attaches after the first frame's MCP calls.
    before = await cooked(ed, model)
    ed.check(all("TEXCOORD_1" not in a for a in cooked_attributes(ed, before)), "the panel has no second UV set")
    made = await ed.call("set_model", scene=scene, create={"name": "Panel"}, path=model)
    node = (await ed.call("get_model_info", scene=scene, entity=made["model"]["id"]))["mesh_nodes"][0]
    ed.check(node["drawn_by"] is not None, f"the panel's mesh has a GameObject: {node}")
    await ed.call("set_properties", scene=scene, entity=node["drawn_by"]["id"], values={"mesh": {"contributeBakedLighting": True}})
    lamp = (await ed.call("create_entity", scene=scene, type="point_light", name="Lamp", position=[0, 2, 0]))["entity_id"]
    await ed.call("set_properties", scene=scene, entity=lamp, values={"light": {"bakeMode": "mixed", "range": 8}})
    await ed.screenshot("scene", max_width=64)
    info = await ed.call("get_lighting_info", scene=scene)
    missing = [f for f in info["findings"] if f["code"] == "mesh_missing_lightmap_uv"]
    expected = {"tool": "set_model_import_settings", "arguments": {"paths": [model], "settings": {"generate_lightmap_uvs": True}}}
    ed.check(missing, f"the panel needs lightmap UVs: {info['findings']}")
    fix = missing[0]["fix"]
    ed.check_eq({"tool": fix["tool"], "arguments": fix["arguments"]}, expected, "the finding's fix")
    # the call as the finding writes it passes the CLI's schema check (it validates nested keys before any editor)
    work = ed.project.parent / "cli-lightmap"
    work.mkdir(exist_ok=True)
    (work / "settings.yaml").write_text("")
    dry = subprocess.run(harness.editor_command() + ["call", "--dry-run", "set_model_import_settings", "--paths", json.dumps([model]),
                                                     "--settings", json.dumps({"generate_lightmap_uvs": True})],
                         cwd=str(work), capture_output=True, text=True, timeout=60)
    ed.check_eq(dry.returncode, 0, f"the CLI takes generate_lightmap_uvs: {dry.stdout} {dry.stderr}")
    applied = await ed.call(fix["tool"], fix["arguments"], timeout=600)
    ed.check_eq(applied["updated"], [model])
    after = applied["models"][0]
    ed.check_eq(after["cook"]["status"], "cooked", f"recooked: {after['cook']}")
    ed.check(all("TEXCOORD_1" in a for a in cooked_attributes(ed, after)), f"a second UV set: {cooked_attributes(ed, after)}")
    report = (await ed.call("inspect_models", paths=[model]))["models"][0]
    ed.check_eq(report["settings"]["resolved"]["generate_lightmap_uvs"], True, "inspect_models shows it")
    # The cook schedules a reload before the renderer can use the new mesh.
    for _ in range(600):
        if not (await ed.call("editor_status"))["file_watcher"]["reloading"]:
            break
    else:
        ed.fail("the panel did not finish reloading")
    await ed.screenshot("scene", max_width=64)
    panel = await ed.call("get_entity", scene=scene, entity=node["drawn_by"]["id"], components=["mesh"])
    ed.check(panel["components"]["mesh"]["contributeBakedLighting"], "the reloaded panel still contributes")
    info = await ed.call("get_lighting_info", scene=scene)
    left = [f for f in info["findings"] if f["code"] == "mesh_missing_lightmap_uv"]
    ed.check_eq(left, [], "lightmap UVs after applying the offered fix")
    await ed.call("undo", scope="project")


async def test_render_budgets(ed: Editor):
    ed.require_tools(*TOOLS)
    # desktop has no default budget; mobile and web have one (#593, test_render_stats.py)
    message = await ed.call("check_render_budgets", scene="Main", platform="desktop", expect_error=True)
    ed.check("No render budget for desktop" in message and "set_project_settings" in message, message)
    await ed.call("set_project_settings", values={"quality.render_budgets.mobile.triangles": 1, "quality.render_budgets.mobile.draw_calls": 1000})
    r = await ed.call_raw("check_render_budgets", {"scene": "Main", "platform": "mobile"})
    ed.check(r.is_error, f"over budget is an error: {r.text}")
    data = r.structured
    ed.check_eq(data["ok"], False)
    ed.check_eq([v["metric"] for v in data["violations"]], ["triangles"], "only the triangles are over")
    ed.check(data["offenders"] and data["offenders"][0]["model"] == "assets/models/panel.gltf", f"the offender: {data['offenders']}")
    ed.check(data["values"]["triangles"] >= 2, data["values"])
    await ed.call("set_project_settings", values={"quality.render_budgets.mobile.triangles": 1000000})
    ok = await ed.call("check_render_budgets", scene="Main", platform="mobile")
    ed.check_eq(ok["ok"], True, f"within the budget: {ok}")


async def test_load_findings(ed: Editor):
    ed.require_tools(*TOOLS)
    rel = "assets/models/unread.gltf"
    unread = {"asset": {"version": "2.0"}, "extensionsUsed": ["VENDOR_required_test"],
              "extensionsRequired": ["VENDOR_required_test"], "meshes": []}
    (ed.project / rel).write_text(json.dumps(unread))
    await ed.call("sync_files", paths=[rel])
    # the cook fails (isError, as `call` exits 1), and says so everywhere
    r = await ed.call_raw("reimport_models", {"paths": [rel]})
    ed.check(r.is_error, f"a failed cook is an error: {r.text}")
    ed.check_eq(r.structured["models"][0]["status"], "failed", "reimport_models' record")
    model = (await ed.call("inspect_models", paths=[rel]))["models"][0]
    ed.check_eq(model["status"], "failed", "inspect_models' status")
    ed.check_eq(model["cook"]["status"], "failed", "its cook")
    ed.check("record" not in model["cook"], f"no measured cook of a failed one: {model['cook']}")
    errors = [issue["code"] for issue in model["issues"] if issue["severity"] == "error"]
    ed.check_eq(errors, ["gltf-required-extension"], f"the loader's error is one issue: {model['issues']}")
    found = model["load_diagnostics"]
    ed.check(any(d["severity"] == "error" and d["extension"] == "VENDOR_required_test" and not d["cook_fixes"] for d in found),
             f"load_diagnostics: {found}")


async def test_obj_models_get_the_open_surface_check(ed: Editor):
    """#585's gap: an OBJ is never cooked, so its open edges were never checked. inspect_models reads it
    from the file: a box without its top is a hole (a warning that says where), a card is open by
    design (information); an OBJ still has no settings to set or dry run."""
    ed.require_tools(*TOOLS)
    pillar, card = "assets/models/kit_pillar.obj", "assets/models/kit_card.obj"
    (ed.project / pillar).write_text(
        "o Pillar\nv 0 0 0\nv 1 0 0\nv 1 4 0\nv 0 4 0\nv 0 0 1\nv 1 0 1\nv 1 4 1\nv 0 4 1\n"
        "f 1 4 3 2\nf 5 6 7 8\nf 1 2 6 5\nf 2 3 7 6\nf 1 5 8 4\n")
    (ed.project / card).write_text(
        "o Card\nv -1 0 0\nv 1 0 0\nv 1 2 0\nv -1 2 0\nv 0 0 -1\nv 0 0 1\nv 0 2 1\nv 0 2 -1\nf 1 2 3 4\nf 5 6 7 8\n")
    await ed.call("sync_files", paths=[pillar, card])
    r = await ed.call("inspect_models", paths=[pillar, card])
    models = {m["path"]: m for m in r["models"]}
    ed.check_eq(models[pillar]["status"], "source", "an OBJ loads from its file")
    ed.check_eq(models[pillar]["triangles"], 10, "its triangles as the loader draws them")
    ed.check_eq([(i["code"], i["severity"]) for i in models[pillar]["issues"]], [("mesh-open-edges", "warning")],
                f"the hole and nothing about cooks: {models[pillar]['issues']}")
    ed.check_in("4 open edges in 1 loop, at its top (y 4)", models[pillar]["issues"][0]["message"])
    ed.check("settings" not in models[pillar], "no import settings")
    ed.check_eq([(i["code"], i["severity"]) for i in models[card]["issues"]], [("mesh-open-edges", "info")],
                f"a card is open by design: {models[card]['issues']}")
    ed.check(r["totals"]["warnings"] >= 1, f"the warning counts: {r['totals']}")
    everything = await ed.call("inspect_models", limit=500)
    ed.check({pillar, card} <= {m["path"] for m in everything["models"]}, "every model lists the OBJ files too")
    message = await ed.call("set_model_import_settings", paths=[pillar], settings={"weld_vertices": False}, expect_error=True)
    ed.check("is an OBJ model" in message, message)
    message = await ed.call("inspect_models", paths=[pillar], settings={"weld_vertices": False}, expect_error=True)
    ed.check("is an OBJ model" in message, message)
