"""A value set on one field of a submesh linked to a .material file survives the scene's reopening.

A linked submesh takes every field of its .material file when its scene opens (and follows the
file's edits), so a tint set on it alone (set_properties submeshes[N].material.baseColorFactor)
used to be saved, then replaced by the file's colour on the next open: lost, on origin/main as
well (tools/ci/upgrade_from_main found it). As an inline edit of the whole material and a material
preset already did, an edit of one of its fields makes it the GameObject's own material: unlinked,
the file untouched, the other submeshes linked to the file still following it. Round trips: a plain
GameObject and a prefab instance (an instance override), saved, closed and opened again.

#978: sprites of different textures share one .material: each keeps its own texture through the
link, a texture change (set_sprite_frames), fork_shader --target material (which writes the fork
into the file, so every sprite linked to it follows) and a reopen; a material made from a sprite
(create_material) is shared the same way.
"""

from __future__ import annotations

import struct
import zlib

import yaml

from harness import Editor, find_key

CI = True
EDITOR = {"create": True, "name": "Material Link Tint"}

MATERIAL = "assets/materials/Blue.material"
BLUE = [0.1, 0.3, 0.9, 1.0]
RED = [0.9, 0.1, 0.1, 1.0]
COLOR = "submeshes[0].material.baseColorFactor"
LINK = "submeshes[0].material"


async def make_cube(ed: Editor, scene: str, name: str, position: list[float]):
    made = await ed.call("create_entity", scene=scene, name=name, type="cube", position=position)
    eid = find_key(made, "entity_id", "id")
    ed.check(eid is not None, f"create_entity returned no id: {made!r}")
    return eid


async def color(ed: Editor, scene: str, entity) -> list[float]:
    got = await ed.call("get_entity", scene=scene, entity=entity, components=["mesh"], properties=[COLOR], detail="values")
    return [round(v, 4) for v in got["components"]["mesh"][COLOR]]


async def linked_file(ed: Editor, scene: str, entity):
    got = await ed.call("get_entity", scene=scene, entity=entity, components=["mesh"], properties=[LINK], detail="values")
    return find_key(got["components"]["mesh"][LINK], "file")


async def reopen(ed: Editor, scene: str) -> None:
    await ed.call("save_scene", scene=scene)
    # the last open scene cannot close: another one holds the editor meanwhile
    await ed.call("create_scene", name="Holder", type="3D", unsaved="discard")
    await ed.call("close_scene", scene=scene, unsaved="cancel")
    await ed.call("open_scene", scene=scene)


async def test_tint_survives_reopen(ed: Editor):
    scene = "scenes/Tint.scene"
    await ed.call("create_scene", path=scene, name="Tint", type="3D")
    await ed.call("create_material", path=MATERIAL, values={"baseColorFactor": BLUE})
    plain = await make_cube(ed, scene, "Plain", [0, 0, 0])
    shared = await make_cube(ed, scene, "Shared", [2, 0, 0])
    for entity in (plain, shared):
        await ed.call("link_material", scene=scene, entity=entity, material=MATERIAL)

    await ed.call("set_properties", scene=scene, entity=plain, values={"mesh": {COLOR: RED}})
    ed.check_eq(await color(ed, scene, plain), RED, "the tint is set")
    ed.check(not await linked_file(ed, scene, plain), "a field edit makes the submesh its own material (unlinked)")
    ed.check_eq(await linked_file(ed, scene, shared), MATERIAL, "the other submesh stays linked")

    await reopen(ed, scene)
    ed.check_eq(await color(ed, scene, "Plain"), RED, "the tint survives the scene's reopening")
    ed.check_eq(await color(ed, scene, "Shared"), BLUE, "the linked submesh keeps the file's colour")
    # the file is untouched, and its edits still reach what is linked to it
    await ed.call("update_material", path=MATERIAL, values={"baseColorFactor": [0.2, 0.8, 0.2, 1.0]})
    await ed.call("wait", frames=1)
    ed.check_eq(await color(ed, scene, "Shared"), [0.2, 0.8, 0.2, 1.0], "the linked submesh follows the file")
    ed.check_eq(await color(ed, scene, "Plain"), RED, "the unlinked one does not")


async def test_instance_tint_survives_reopen(ed: Editor):
    scene = "scenes/TintPrefab.scene"
    await ed.call("create_scene", path=scene, name="TintPrefab", type="3D")
    await ed.call("create_material", path=MATERIAL, values={"baseColorFactor": BLUE}, overwrite=True)
    gem = await make_cube(ed, scene, "Gem", [0, 0, 0])
    await ed.call("link_material", scene=scene, entity=gem, material=MATERIAL)
    await ed.call("create_prefab", scene=scene, entity=gem, path="prefabs/Gem.prefab")
    await ed.call("instantiate_prefab", scene=scene, prefab="prefabs/Gem.prefab", name="Gem B", position=[3, 0, 0])

    # an instance override of the tint: Gem B red, the prefab and Gem blue
    await ed.call("set_properties", scene=scene, entity="Gem B", values={"mesh": {COLOR: RED}})
    await reopen(ed, scene)
    ed.check_eq(await color(ed, scene, "Gem B"), RED, "the instance's tint survives the reopening")
    ed.check_eq(await color(ed, scene, "Gem"), BLUE, "the other instance keeps the prefab's linked material")
    info = await ed.call("get_prefab_info", scene=scene, entity="Gem B")
    ed.check("material" in str(find_key(info, "overrides")), f"the tint is an override of the instance: {info}")


SHARED = "assets/materials/Hero.material"
TEXTURE = "submeshes[0].material.baseColorTexture"
SHADER = "submeshes[0].material.shader"
SPRITE_TEXTURES = {"Body": "assets/hero/body.png", "Arm": "assets/hero/arm.png", "Leg": "assets/hero/leg.png"}


def png_bytes(rgb, size: int = 8) -> bytes:
    """A solid RGBA PNG (stdlib only)."""
    raw = b"".join(b"\x00" + bytes(list(rgb) + [255]) * size for _ in range(size))

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(raw, 1)) + chunk(b"IEND", b""))


async def mesh_value(ed: Editor, scene: str, entity, prop: str):
    got = await ed.call("get_entity", scene=scene, entity=entity, components=["mesh"], properties=[prop], detail="values")
    return got["components"]["mesh"][prop]


async def check_textures(ed: Editor, scene: str, expected: dict, when: str) -> None:
    for name, texture in expected.items():
        shown = str(await mesh_value(ed, scene, name, TEXTURE))
        ed.check(texture in shown, f"{when}: {name} draws {texture}, not {shown}")


async def test_shared_material_keeps_sprite_textures(ed: Editor):
    scene = "scenes/Hero.scene"
    colors = {"Body": (255, 0, 0), "Arm": (0, 255, 0), "Leg": (0, 0, 255)}
    for name, path in SPRITE_TEXTURES.items():
        (ed.project / path).parent.mkdir(parents=True, exist_ok=True)
        (ed.project / path).write_bytes(png_bytes(colors[name]))
    await ed.call("sync_files", paths=list(SPRITE_TEXTURES.values()))
    await ed.call("create_scene", path=scene, name="Hero", type="2D")
    for name in ("Body", "Arm"):
        await ed.call("set_sprite_frames", scene=scene, create={"name": name}, texture=SPRITE_TEXTURES[name])
    own = {name: SPRITE_TEXTURES[name] for name in ("Body", "Arm")}
    await ed.call("create_material", path=SHARED, values={"shader": "library:sprite", "baseColorFactor": [1, 1, 1, 1]},
                  overwrite=True)

    # the reporter's sequence: link, then the frames tool
    for name in ("Body", "Arm"):
        await ed.call("link_material", scene=scene, entity=name, material=SHARED)
        ed.check_eq(await linked_file(ed, scene, name), SHARED, f"{name} is linked")
    await check_textures(ed, scene, own, "linked")
    await ed.call("set_sprite_frames", scene=scene, entity="Arm", texture=SPRITE_TEXTURES["Leg"])
    await check_textures(ed, scene, {"Arm": SPRITE_TEXTURES["Leg"], "Body": SPRITE_TEXTURES["Body"]}, "a new texture")
    ed.check_eq(await linked_file(ed, scene, "Arm"), SHARED, "a sprite's texture is its own: the link stays")
    await ed.call("set_sprite_frames", scene=scene, entity="Arm", texture=SPRITE_TEXTURES["Arm"])

    # fork_shader --target material on a linked sprite: the fork goes into the file, every linked sprite follows
    forked = await ed.call("fork_shader", scene=scene, entity="Body", target="material", source="library:sprite",
                           submesh=0, name="hero_sprite")
    base = find_key(forked, "custom_shader")
    await ed.call("wait", frames=1)
    ed.check(base, f"fork_shader names its fork: {forked!r}")
    ed.check_eq(find_key(forked, "material_files"), [SHARED], "the fork went into the linked file")
    ed.check(SHARED in str(find_key(forked, "next")), f"the result says where the fork went: {forked!r}")
    in_file = yaml.safe_load((ed.project / SHARED).read_text(encoding="utf-8"))
    ed.check_eq(in_file.get("shader"), base, "the .material names the fork")
    for name in ("Body", "Arm"):
        ed.check_eq(await mesh_value(ed, scene, name, SHADER), base, f"{name} draws with the fork")
        ed.check_eq(await linked_file(ed, scene, name), SHARED, f"{name} stays linked after the fork")
    await check_textures(ed, scene, own, "forked")

    await reopen(ed, scene)
    await check_textures(ed, scene, own, "reopened")
    for name in ("Body", "Arm"):
        ed.check_eq(await mesh_value(ed, scene, name, SHADER), base, f"{name} keeps the fork after the reopening")
        ed.check_eq(await linked_file(ed, scene, name), SHARED, f"{name} stays linked after the reopening")

    # a material made from a sprite, shared by another of another texture: no explicit main texture in it
    made = "assets/materials/FromBody.material"
    await ed.call("create_material", path=made, scene=scene, entity="Body", overwrite=True)
    ed.check_eq(await linked_file(ed, scene, "Body"), made, "create_material links the sprite it was made from")
    await ed.call("link_material", scene=scene, entity="Arm", material=made)
    await check_textures(ed, scene, own, "a material made from a sprite")
    text = yaml.safe_load((ed.project / made).read_text(encoding="utf-8"))
    ed.check(not text.get("shaderTextures"), f"the file names no shader texture of the sprite's: {text}")
