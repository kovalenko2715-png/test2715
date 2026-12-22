"""A model's images reach its meshes whatever else loads the same file meanwhile (BF15).

The Project window makes a thumbnail of a model file that appears or changes (the file watcher's
event): a preview of the model at 256 px, loaded on the thumbnail strand and drawn and freed on
the main thread, while a scene may be loading the same file. The preview keyed the model's
embedded images as the scene's model does, so it shared the scene's pooled pixels (its own GPU
upload freed them), replaced the generator that makes them again with one bound to the preview's
model (gone with the preview), and its teardown let the GPU texture go. A mesh of the scene
that made its GPU texture after that found no pixels and no way to make them: it drew the
stand-in, white, for good, and nothing bound the image later. test_khronos_models met it in
about 2% of its runs under load: SpecularTest's label plates white, 5.25% of the pixels off the
golden.

JASPER_MESH_LOAD_HOLD_FILE holds the first load of the scene's meshes (of a model loaded in the
background) while that file exists, so the preview comes between the scene's model load and its
meshes' binding every time.
"""

from __future__ import annotations

import math
import shutil
import sys
import tempfile
import uuid
from pathlib import Path

import pngdiff
from harness import Editor

sys.path.insert(0, str(Path(__file__).parent))
from test_materials_pbr import (GOLDEN_DIR, GOLDEN_SIZE, all_ready, camera_at, model_meshes,  # noqa: E402
                                framing, model_file, new_scene, shot, studio_sky, sun)

CI = True
HOLD = Path(tempfile.gettempdir()) / f"jasper-mesh-hold-{uuid.uuid4().hex}"
EDITOR = {"create": True, "name": "Model Texture Bind", "env": {"JASPER_MESH_LOAD_HOLD_FILE": str(HOLD)}}
TIMEOUT = 1800
MODEL = "SpecularTest"
# another model, whose thumbnail runs the thumbnail strand's render queue again: the cleanups a
# preview queued there (the release of the pixels its GPU upload took) run with the next batch
OTHER = "MetalRoughSpheresNoTextures"


def thumbnails(ed: Editor) -> list:
    folder = ed.project / ".jasperengine" / "thumbs"
    return sorted(folder.glob("*.thumb.png")) if folder.is_dir() else []


async def make_thumbnail(ed: Editor, path: str) -> None:
    """The Project window's thumbnail of the model, made now: view_asset makes a missing one and
    answers with it once it is there (each call waits up to 15 s); its preview was loaded, drawn
    and freed (on the main thread, right after its draw) by then"""
    for _ in range(40):
        r = await ed.call_raw("view_asset", {"path": path}, timeout=300)
        if not r.is_error or "was not ready" not in r.text:
            break
    ed.check(not r.is_error and r.images, f"the thumbnail of {path} was made: {r.text[:300]}")


async def test_a_preview_of_the_model_leaves_the_scene_its_images(ed: Editor):
    ed.require_tools("create_scene", "create_entity", "view_asset", "screenshot", "get_material_variant")
    HOLD.unlink(missing_ok=True)
    source = model_file(MODEL)
    position, target = framing(source)
    await new_scene(ed, f"Khronos{MODEL}")
    await ed.console_since("last", limit=1000)  # (moves the cursor past what came before)
    await studio_sky(ed)
    await ed.call("set_properties", entity=await sun(ed), values={"light": {"direction": [-0.35, -0.45, -1], "intensity": 3.0}})

    # the model in the project, and the thumbnail its file event asks for made before the scene
    # loads it (only the preview below comes between the scene's load and its binding)
    shutil.copytree(source.parent, ed.project / "models" / MODEL, dirs_exist_ok=True)
    rel = f"models/{MODEL}/{source.name}"
    other = model_file(OTHER)
    shutil.copytree(other.parent, ed.project / "models" / OTHER, dirs_exist_ok=True)
    other_rel = f"models/{OTHER}/{other.name}"
    await ed.call("sync_files")
    await make_thumbnail(ed, rel)
    await make_thumbnail(ed, other_rel)

    HOLD.write_text("held")
    try:
        made = await ed.call("create_entity", name=MODEL, type="model", model=rel)
        distance = math.dist(position, target)
        await camera_at(ed, position, target, nearClip=distance * 0.01, farClip=distance * 20)
        # The model has loaded, but no part has bound its images yet.
        meshes = await model_meshes(ed, made["entity_id"])
        ed.check(len(meshes) >= 2, f"the model's meshes: {meshes}")
        states = {eid: (await ed.call("get_material_variant", entity=eid, submesh=0))["state"] for eid in meshes}
        ed.check(states and not any(s["loaded"] for s in states.values()),
                 f"the scene's meshes wait for the hold: {list(states.values())[:3]}")

        # a thumbnail of the same file now (the file watcher asks for one when the file changes),
        # then another one, which runs the cleanups the first queued (its upload's pixel release)
        for old in thumbnails(ed):
            old.unlink()
        await make_thumbnail(ed, rel)
        await make_thumbnail(ed, other_rel)
    finally:
        HOLD.unlink(missing_ok=True)

    await all_ready(ed, meshes)
    img = await shot(ed)
    small = pngdiff.downscale(img, *GOLDEN_SIZE)
    golden = GOLDEN_DIR / f"{MODEL}.png"
    ok, fraction, diff = pngdiff.compare(small, pngdiff.load(golden))
    if not ok:
        (ed.scratch.root / f"{MODEL}.actual.png").write_bytes(pngdiff.encode(small))
        (ed.scratch.root / f"{MODEL}.diff.png").write_bytes(diff or b"")
        ed.keep = True
    ed.check(ok, f"{MODEL} after a preview of its file: {fraction * 100:.2f}% of the pixels differ from {golden} "
                 f"(white label plates: the scene's mesh bound a stand-in for its base colour)")
    errors = [line for line in await ed.console_since("last", limit=1000) if line.get("level") == "error"]
    ed.check(not errors, f"errors: {errors[:3]}")


async def test_a_many_node_models_thumbnail_is_drawn_with_no_error(ed: Editor):
    """Off the main thread a model's nodes bake into one mesh, and these models' nodes are over what
    a build without the editor gives one mesh (ModelCapacityGpuTest). The editor's arrays grow: the
    thumbnail shows the model, and the Console has no error of it. With the Game view in front of the
    stopped scene too (a view of its own draws the frames then, which saved no thumbnail)."""
    await new_scene(ed, "ManyNodeThumbnails")
    await shot(ed, frames=2)  # (the Game view in front)
    await ed.console_since("last", limit=1000)  # (moves the cursor past what came before)
    for name in ("AnisotropyRotationTest", "AnisotropyStrengthTest"):
        source = model_file(name)
        shutil.copytree(source.parent, ed.project / "models" / name, dirs_exist_ok=True)
        await ed.call("sync_files")
        rel = f"models/{name}/{source.name}"
        await make_thumbnail(ed, rel)
        r = await ed.call_raw("view_asset", {"path": rel}, timeout=300)
        ed.check(not r.is_error and r.images, f"the thumbnail of {name}: {r.text[:300]}")
        ed.check(not pngdiff.flat(pngdiff.decode(r.images[0][0])), f"the thumbnail of {name} shows the model")
    errors = [line for line in await ed.console_since("last", limit=1000) if line.get("level") == "error"]
    ed.check(not errors, f"errors: {errors[:3]}")
