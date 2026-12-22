#!/usr/bin/env python3
# (c) JasperDev and contributors
# SPDX-License-Identifier: MIT
"""Writes the Tiled fixtures whose tile data is encoded or compressed, so their bytes are
reproducible (docs/specs/S50-grid-tilemap.md AC8):

  ortho_<csv|base64|zlib|gzip|zstd>.tmj / .tmx   one 4x3 orthogonal map, five encodings
  infinite_zlib.tmj, infinite_csv.tmx            chunked (infinite) layers
  <orientation>_*.tmj / .tmx                     every orientation; each cell holds its own tile

and the S106 level-design fixtures (docs/specs/S106-level-design.md AC16 to AC21):

  ldtk_levels.ldtk                               a Free world: depths, level fields and backgrounds,
                                                 values with groups and numbers past 254, stacked,
                                                 off-grid and translucent tiles, entities with every
                                                 field type and arrays, references across levels,
                                                 enums, parallax, an unknown layer type
  ldtk_gridvania.ldtk, ldtk_gridvania/*.ldtkl    a GridVania world of external levels
  ldtk_linear_h.ldtk, ldtk_linear_v.ldtk         the linear layouts (worldX, worldY -1)
  ldtk_multiworld.ldtk                           two worlds of different layouts
  ldtk_rules_exact.ldtk                          rules with no randomness of every deterministic
                                                 feature; their autoLayerTiles are computed here
                                                 by LDtk's algorithm (AC20)
  ldtk_rules_features.ldtk                       every other rule feature: chance, Perlin,
                                                 alternatives, jitter, biomes, rules that do not
                                                 convert (their tiles are not compared, so only the
                                                 deterministic rules' tiles are baked)
  objects.tmj, objects.tmx                       Tiled object layers (R79)

Run from anywhere; needs python3 and the zstd command line tool (for the zstd fixture). The
hand-written fixtures next to these (features, wang, external_*, collection, project.ldtk,
external.ldtk, ...) and every *.expected.json are not generated. LDtk's own samples are not used
(their licences are mixed): everything here is synthetic.
"""

import base64
import gzip
import io
import json
import struct
import subprocess
import zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent

H, V, D = 1 << 31, 1 << 30, 1 << 29
# firstgid 1; 0 empty; the same 4x3 map in every encoding
GIDS = [1, 2, 0, 3 | H,
        4 | V, 5 | D, 6 | H | V | D, 0,
        7, 0, 8, 9]


def gzip_bytes(data: bytes) -> bytes:
    # mtime fixed so the bytes do not depend on when this ran
    buf = io.BytesIO()
    with gzip.GzipFile(fileobj=buf, mode="wb", mtime=0) as f:
        f.write(data)
    return buf.getvalue()


def zstd_bytes(data: bytes) -> bytes:
    return subprocess.run(["zstd", "-q", "-c", "--no-check"], input=data, stdout=subprocess.PIPE, check=True).stdout


def encode(gids, encoding):
    raw = struct.pack("<%dI" % len(gids), *gids)
    if encoding == "csv":
        return None
    payload = {"base64": raw, "zlib": zlib.compress(raw), "gzip": gzip_bytes(raw), "zstd": zstd_bytes(raw)}[encoding]
    return base64.b64encode(payload).decode("ascii")


COMPRESSION = {"csv": None, "base64": None, "zlib": "zlib", "gzip": "gzip", "zstd": "zstd"}
TILESET_JSON = {"firstgid": 1, "name": "tiles", "tilewidth": 16, "tileheight": 16, "tilecount": 9, "columns": 3,
                "image": "images/tiles.png", "imagewidth": 48, "imageheight": 48}
TILESET_XML = '<tileset firstgid="1" name="tiles" tilewidth="16" tileheight="16" tilecount="9" columns="3">\n  <image source="images/tiles.png" width="48" height="48"/>\n </tileset>'


def tmj_map(extra, layers, tilesets=None, width=4, height=3, tw=16, th=16):
    doc = {"type": "map", "orientation": "orthogonal", "width": width, "height": height, "tilewidth": tw, "tileheight": th,
           "infinite": False, "tilesets": tilesets if tilesets is not None else [TILESET_JSON], "layers": layers}
    doc.update(extra)
    return doc


def write_json(name, doc):
    (HERE / name).write_text(json.dumps(doc, indent=1) + "\n", encoding="utf-8")


def tmx_header(extra="", width=4, height=3, tw=16, th=16, tilesets=TILESET_XML, orientation="orthogonal"):
    return ('<?xml version="1.0" encoding="UTF-8"?>\n'
            f'<map version="1.10" orientation="{orientation}" width="{width}" height="{height}" '
            f'tilewidth="{tw}" tileheight="{th}"{extra}>\n {tilesets}\n')


def csv_lines(gids, width):
    rows = [",".join(str(g) for g in gids[i:i + width]) for i in range(0, len(gids), width)]
    return "\n" + ",\n".join(rows) + "\n"


def main():
    # the same map in every encoding, both formats
    for encoding in ("csv", "base64", "zlib", "gzip", "zstd"):
        layer = {"type": "tilelayer", "name": "Ground", "width": 4, "height": 3}
        if encoding == "csv":
            layer["data"] = GIDS
        else:
            layer["data"] = encode(GIDS, encoding)
            layer["encoding"] = "base64"
            if COMPRESSION[encoding]:
                layer["compression"] = COMPRESSION[encoding]
        write_json(f"ortho_{encoding}.tmj", tmj_map({}, [layer]))

        attr = 'encoding="csv"' if encoding == "csv" else 'encoding="base64"' + (f' compression="{COMPRESSION[encoding]}"' if COMPRESSION[encoding] else "")
        text = csv_lines(GIDS, 4) if encoding == "csv" else "\n" + encode(GIDS, encoding) + "\n"
        (HERE / f"ortho_{encoding}.tmx").write_text(tmx_header() + f' <layer id="1" name="Ground" width="4" height="3">\n  <data {attr}>{text}</data>\n </layer>\n</map>\n', encoding="utf-8")

    # infinite maps: two chunks at the map's negative and positive coordinates (Tiled's chunk
    # size is 16; 4x2 chunks keep the fixture small)
    chunk_a = [0, 1, 0, 2,
               3, 0, 4 | H, 0]
    chunk_b = [5, 0, 0, 6]
    chunks = [{"x": -4, "y": -2, "width": 4, "height": 2, "data": encode(chunk_a, "zlib")},
              {"x": 8, "y": 3, "width": 2, "height": 2, "data": encode(chunk_b, "zlib")}]
    write_json("infinite_zlib.tmj", tmj_map({"infinite": True, "width": 16, "height": 16}, [
        {"type": "tilelayer", "name": "Ground", "width": 4, "height": 2, "startx": -4, "starty": -2, "x": 0, "y": 0,
         "encoding": "base64", "compression": "zlib", "chunks": chunks}]))
    (HERE / "infinite_csv.tmx").write_text(
        tmx_header(' infinite="1"') +
        f' <layer id="1" name="Ground" width="4" height="2">\n  <data encoding="csv">\n'
        f'   <chunk x="-4" y="-2" width="4" height="2">{csv_lines(chunk_a, 4)}</chunk>\n'
        f'   <chunk x="8" y="3" width="2" height="2">{csv_lines(chunk_b, 2)}</chunk>\n'
        f'  </data>\n </layer>\n</map>\n', encoding="utf-8")

    # every orientation: gid = 1 + x + y * W, so the importer test can read back Tiled's (x, y)
    # from the tile id and check the pixel positions
    orientations = [
        ("iso_w4h3", "isometric", {}, 4, 3, 32, 16),
        ("iso_w3h4", "isometric", {}, 3, 4, 32, 16),
        ("staggered_y_odd_h3", "staggered", {"staggeraxis": "y", "staggerindex": "odd"}, 4, 3, 32, 16),
        ("staggered_y_odd_h4", "staggered", {"staggeraxis": "y", "staggerindex": "odd"}, 3, 4, 32, 16),
        ("staggered_y_even_h3", "staggered", {"staggeraxis": "y", "staggerindex": "even"}, 4, 3, 32, 16),
        ("staggered_y_even_h4", "staggered", {"staggeraxis": "y", "staggerindex": "even"}, 3, 4, 32, 16),
        ("staggered_x_odd", "staggered", {"staggeraxis": "x", "staggerindex": "odd"}, 4, 3, 32, 16),
        ("staggered_x_even", "staggered", {"staggeraxis": "x", "staggerindex": "even"}, 3, 4, 32, 16),
        ("hex_y_odd_h3", "hexagonal", {"staggeraxis": "y", "staggerindex": "odd", "hexsidelength": 14}, 4, 3, 32, 28),
        ("hex_y_odd_h4", "hexagonal", {"staggeraxis": "y", "staggerindex": "odd", "hexsidelength": 14}, 3, 4, 32, 28),
        ("hex_y_even_h3", "hexagonal", {"staggeraxis": "y", "staggerindex": "even", "hexsidelength": 14}, 4, 3, 32, 28),
        ("hex_y_even_h4", "hexagonal", {"staggeraxis": "y", "staggerindex": "even", "hexsidelength": 14}, 3, 4, 32, 28),
        ("hex_x_odd", "hexagonal", {"staggeraxis": "x", "staggerindex": "odd", "hexsidelength": 14}, 4, 3, 28, 32),
        ("hex_x_even", "hexagonal", {"staggeraxis": "x", "staggerindex": "even", "hexsidelength": 14}, 3, 4, 28, 32),
    ]
    for name, orientation, extra, width, height, tw, th in orientations:
        count = width * height
        gids = [1 + i for i in range(count)]
        tileset = {"firstgid": 1, "name": "cells", "tilewidth": tw, "tileheight": th, "tilecount": count, "columns": width,
                   "image": "images/cells.png", "imagewidth": width * tw, "imageheight": height * th}
        layer = {"type": "tilelayer", "name": "Cells", "width": width, "height": height, "data": gids}
        write_json(f"{name}.tmj", tmj_map(dict(orientation=orientation, **extra), [layer], [tileset], width, height, tw, th))
        attrs = "".join(f' {k}="{v}"' for k, v in extra.items())
        tileset_xml = (f'<tileset firstgid="1" name="cells" tilewidth="{tw}" tileheight="{th}" tilecount="{count}" columns="{width}">\n'
                       f'  <image source="images/cells.png" width="{width * tw}" height="{height * th}"/>\n </tileset>')
        (HERE / f"{name}.tmx").write_text(
            tmx_header(attrs, width, height, tw, th, tileset_xml, orientation) +
            f' <layer id="1" name="Cells" width="{width}" height="{height}">\n  <data encoding="csv">{csv_lines(gids, width)}</data>\n </layer>\n</map>\n',
            encoding="utf-8")

    # the hex map's bit 28 and bit 29 (rotation): reported, imported unrotated
    gids = [1 | (1 << 28), 2 | D, 3, 4]
    write_json("hex_rotation.tmj", tmj_map({"orientation": "hexagonal", "staggeraxis": "y", "staggerindex": "odd", "hexsidelength": 14},
                                           [{"type": "tilelayer", "name": "Hex", "width": 2, "height": 2, "data": gids}],
                                           [{"firstgid": 1, "name": "cells", "tilewidth": 32, "tileheight": 28, "tilecount": 4, "columns": 2,
                                             "image": "images/cells.png", "imagewidth": 64, "imageheight": 56}], 2, 2, 32, 28))

    write_levels()
    write_worlds()
    write_rules_exact()
    write_rules_features()
    write_tiled_objects()


# ---- LDtk (S106)

LDTK_GRID = 16
LDTK_COLUMNS = 8             # the tileset is 8 x 8 tiles of 16 px
LDTK_OPAQUE = {10, 30}       # LDtk's cachedPixelData: the fully opaque tiles
ANY = 1000001                # LDtk's pattern codes: any, and -ANY empty


def ldtk_tileset(uid, identifier, rel_path, opaque=()):
    flags = "".join("1" if i in opaque else "0" for i in range(LDTK_COLUMNS * LDTK_COLUMNS))
    return {"__cWid": LDTK_COLUMNS, "__cHei": LDTK_COLUMNS, "identifier": identifier, "uid": uid, "relPath": rel_path,
            "embedAtlas": None, "pxWid": LDTK_COLUMNS * LDTK_GRID, "pxHei": LDTK_COLUMNS * LDTK_GRID, "tileGridSize": LDTK_GRID,
            "spacing": 0, "padding": 0, "tags": [], "tagsSourceEnumUid": None, "enumTags": [], "customData": [], "savedSelections": [],
            "cachedPixelData": {"opaqueTiles": flags, "averageColors": "f000" * (LDTK_COLUMNS * LDTK_COLUMNS)}}


def ldtk_tile(px, py, tid, f=0, a=1, d=None):
    return {"px": [px, py], "src": [(tid % LDTK_COLUMNS) * LDTK_GRID, (tid // LDTK_COLUMNS) * LDTK_GRID], "f": f, "t": tid,
            "d": d if d is not None else [px // LDTK_GRID + (py // LDTK_GRID) * 64], "a": a}


def ldtk_layer_def(uid, identifier, kind, tileset=None, values=None, groups=None, rules=None, source=None, parallax=0.0, killed=None):
    return {"__type": kind, "identifier": identifier, "type": kind, "uid": uid, "gridSize": LDTK_GRID, "displayOpacity": 1,
            "pxOffsetX": 0, "pxOffsetY": 0, "parallaxFactorX": parallax, "parallaxFactorY": 0, "parallaxScaling": True,
            "intGridValues": values or [], "intGridValuesGroups": groups or [], "autoRuleGroups": rules or [],
            "autoSourceLayerDefUid": source, "tilesetDefUid": tileset, "tilePivotX": 0, "tilePivotY": 0,
            "autoTilesKilledByOtherLayerUid": killed, "biomeFieldUid": None}


def ldtk_value(value, identifier, color, group=0):
    return {"value": value, "identifier": identifier, "color": color, "tile": None, "groupUid": group}


def ldtk_layer(identifier, kind, def_uid, iid, cwid, chei, tileset=None, grid_tiles=(), auto_tiles=(), csv=(), entities=(),
               optional=(), seed=0, offset=(0, 0), visible=True, opacity=1):
    return {"__identifier": identifier, "__type": kind, "__cWid": cwid, "__cHei": chei, "__gridSize": LDTK_GRID, "__opacity": opacity,
            "__pxTotalOffsetX": offset[0], "__pxTotalOffsetY": offset[1], "__tilesetDefUid": tileset,
            "__tilesetRelPath": "art/terrain.png" if tileset == 1 else None, "iid": iid, "levelId": 0, "layerDefUid": def_uid,
            "pxOffsetX": offset[0], "pxOffsetY": offset[1], "visible": visible, "optionalRules": list(optional),
            "intGridCsv": list(csv), "autoLayerTiles": list(auto_tiles), "seed": seed, "overrideTilesetUid": None,
            "gridTiles": list(grid_tiles), "entityInstances": list(entities)}


def ldtk_level(identifier, iid, uid, x, y, w, h, layers, depth=0, fields=(), bg=None, external=None):
    level = {"identifier": identifier, "iid": iid, "uid": uid, "worldX": x, "worldY": y, "worldDepth": depth, "pxWid": w, "pxHei": h,
             "__bgColor": "#40465B", "bgColor": None, "useAutoIdentifier": False, "bgRelPath": None, "bgPos": None,
             "bgPivotX": 0.5, "bgPivotY": 0.5, "__smartColor": "#ADADB5", "__bgPos": None, "externalRelPath": external,
             "fieldInstances": list(fields), "layerInstances": layers, "__neighbours": []}
    if bg:
        level.update(bg)
    return level


def ldtk_field(identifier, kind, value, def_uid=0):
    return {"__identifier": identifier, "__type": kind, "__value": value, "__tile": None, "defUid": def_uid, "realEditorValues": []}


def ldtk_field_def(uid, identifier, kind, internal, display="Hidden", default=None, can_be_null=False, minimum=None, maximum=None,
                   color=None, doc=None, chain=False, smart=False):
    return {"identifier": identifier, "doc": doc, "__type": kind, "uid": uid, "type": internal, "isArray": kind.startswith("Array<"),
            "canBeNull": can_be_null, "arrayMinLength": None, "arrayMaxLength": None, "editorDisplayMode": display,
            "editorDisplayScale": 1, "editorDisplayPos": "Above", "editorLinkStyle": "StraightArrow", "editorDisplayColor": color,
            "editorAlwaysShow": False, "editorShowInWorld": True, "editorCutLongValues": True, "editorTextSuffix": None,
            "editorTextPrefix": None, "useForSmartColor": smart, "exportToToc": False, "searchable": False, "min": minimum, "max": maximum,
            "regex": None, "acceptFileTypes": None, "defaultOverride": default, "textLanguageMode": None, "symmetricalRef": False,
            "autoChainRef": chain, "allowOutOfLevelRef": True, "allowedRefs": "Any", "allowedRefsEntityUid": None,
            "allowedRefTags": [], "tilesetUid": None}


def ldtk_entity_def(uid, identifier, color, w, h, pivot, fields, resizable=(False, False), max_count=0, scope="PerLevel",
                    behavior="MoveLastOne", tile=None, tags=()):
    return {"identifier": identifier, "uid": uid, "tags": list(tags), "exportToToc": False, "allowOutOfBounds": False, "doc": None,
            "width": w, "height": h, "resizableX": resizable[0], "resizableY": resizable[1], "minWidth": None, "maxWidth": None,
            "minHeight": None, "maxHeight": None, "keepAspectRatio": False, "tileOpacity": 1, "fillOpacity": 0.08, "lineOpacity": 0,
            "hollow": False, "color": color, "renderMode": "Rectangle", "showName": True, "tilesetId": tile["tilesetUid"] if tile else None,
            "tileRenderMode": "FitInside", "tileRect": tile, "uiTileRect": None, "nineSliceBorders": [], "maxCount": max_count,
            "limitScope": scope, "limitBehavior": behavior, "pivotX": pivot[0], "pivotY": pivot[1], "fieldDefs": fields}


def ldtk_entity(identifier, iid, def_uid, px, w, h, pivot, fields=(), color="#FF0000", tile=None, tags=()):
    return {"__identifier": identifier, "__grid": [px[0] // LDTK_GRID, px[1] // LDTK_GRID], "__pivot": list(pivot), "__tags": list(tags),
            "__tile": tile, "__smartColor": color, "iid": iid, "width": w, "height": h, "defUid": def_uid, "px": list(px),
            "fieldInstances": list(fields), "__worldX": None, "__worldY": None}


def ldtk_project(levels, defs, layout="Free", worlds=(), grid_w=256, grid_h=256, version="1.5.3", external=False):
    doc = {"__header__": {"fileType": "LDtk Project JSON", "app": "LDtk", "doc": "https://ldtk.io/json", "schema": "https://ldtk.io/files/JSON_SCHEMA.json",
                          "appAuthor": "Sebastien 'deepnight' Benard", "appVersion": version, "url": "https://ldtk.io"},
           "iid": "00000000-0000-0000-0000-00000000aaaa", "jsonVersion": version, "appBuildId": 473703, "nextUid": 1000,
           "identifierStyle": "Capitalize", "toc": [], "worldLayout": layout, "worldGridWidth": grid_w, "worldGridHeight": grid_h,
           "defaultLevelWidth": 256, "defaultLevelHeight": 256, "defaultPivotX": 0, "defaultPivotY": 0, "defaultGridSize": LDTK_GRID,
           "defaultEntityWidth": 16, "defaultEntityHeight": 16, "bgColor": "#40465B", "defaultLevelBgColor": "#696A79",
           "minifyJson": False, "externalLevels": external, "exportTiled": False, "simplifiedExport": False, "imageExportMode": "None",
           "exportLevelBg": True, "pngFilePattern": None, "backupOnSave": False, "backupLimit": 10, "backupRelPath": None,
           "levelNamePattern": "Level_%idx", "tutorialDesc": None, "customCommands": [], "flags": ["MultiWorlds"] if worlds else [],
           "defs": defs, "levels": levels, "worlds": list(worlds), "dummyWorldIid": "00000000-0000-0000-0000-00000000bbbb"}
    return doc


def ldtk_defs(layers=(), entities=(), enums=(), external_enums=(), level_fields=(), tilesets=None):
    return {"layers": list(layers), "entities": list(entities), "tilesets": tilesets if tilesets is not None else [ldtk_tileset(1, "Terrain", "art/terrain.png", LDTK_OPAQUE)],
            "enums": list(enums), "externalEnums": list(external_enums), "levelFields": list(level_fields)}


def grid_rows(rows):
    """Text rows (top first, '.' empty, a digit a value) as LDtk's intGridCsv."""
    return [0 if c == "." else int(c) for row in rows for c in row]


# -- LDtk's auto-layer algorithm (LayerInstance.applyRuleAt, applyBreakOnMatchesArea, toJson) for
#    rules without randomness: no chance, no Perlin, one alternative, no random offsets

def deterministic(rule):
    return (rule["active"] and rule["chance"] >= 1 and not rule["perlinActive"] and len(rule.get("tileRectsIds", [])) == 1
            and rule["tileRandomXMin"] == rule["tileRandomXMax"] == rule["tileRandomYMin"] == rule["tileRandomYMax"] == 0)


def ldtk_bake(layer_def, values, cwid, chei, value_groups, optional, use_relevance=True):
    def get(x, y, oob):
        return values[x + y * cwid] if 0 <= x < cwid and 0 <= y < chei else oob

    present = {}   # LDtk's area counts: value or group code -> set of 10x10 areas holding it

    def count(v, x, y):
        present.setdefault(v, set()).add((int(x / 10), int(y / 10)))
        if v < 1000 and v in value_groups:
            count((value_groups[v] + 1) * 1000, x, y)
    for y in range(chei):
        for x in range(cwid):
            if values[x + y * cwid]:
                count(values[x + y * cwid], x, y)

    def relevant(rule, cx, cy):
        r = 1 if rule["size"] <= 1 else rule["size"] // 2
        for v in {p for p in rule["pattern"] if p > 0 and p != ANY}:
            if v not in present:
                return False
            area = lambda x, y: (int(x / 10), int(y / 10)) in present[v]
            if rule["size"] == 1 and not area(cx, cy):
                return False
            if rule["size"] > 1 and not (area(cx - r, cy - r) or area(cx + r, cy - r) or area(cx + r, cy + r) or area(cx - r, cy + r)):
                return False
        return True

    def matches(rule, cx, cy, dx, dy):
        size = rule["size"]
        rad = size // 2
        for py in range(size):
            for px in range(size):
                p = rule["pattern"][px + py * size]
                if p == 0:
                    continue
                v = get(cx + dx * (px - rad), cy + dy * (py - rad), rule["outOfBoundsValue"])
                if v is None:
                    return False
                if abs(p) == ANY:
                    if (p > 0 and v == 0) or (p < 0 and v != 0):
                        return False
                elif abs(p) > 999:
                    group = abs(p) // 1000 - 1
                    vg = value_groups.get(v)
                    if p > 0 and vg != group:
                        return False
                    if p < 0 and vg == group:
                        return False
                elif (p > 0 and v != p) or (p < 0 and v == -p):
                    return False
        return True

    def stamp_offsets(rule, ids, flips):
        cx = [i % LDTK_COLUMNS for i in ids]
        cy = [i // LDTK_COLUMNS for i in ids]
        left, right, top, bottom = min(cx), max(cx), min(cy), max(cy)
        out = {}
        for tid in ids:
            # Std.int truncates toward zero, as Python's int() does
            xo = int((tid % LDTK_COLUMNS - left - rule["pivotX"] * (right - left) + layer_def["tilePivotX"]) * LDTK_GRID) * (-1 if flips & 1 else 1)
            yo = int((tid // LDTK_COLUMNS - top - rule["pivotY"] * (bottom - top) + layer_def["tilePivotY"]) * LDTK_GRID) * (-1 if flips & 2 else 1)
            out[tid] = (xo, yo)
        return out

    def add(cache, rule, cx, cy, flips):
        ids = rule["tileRectsIds"][0]
        stamp = None if rule["tileMode"] == "Single" else stamp_offsets(rule, ids, flips)
        ox = (-1 if flips & 1 else 1) * rule["tileXOffset"]
        oy = (-1 if flips & 2 else 1) * rule["tileYOffset"]
        tiles = cache.setdefault(rule["uid"], {}).setdefault(cx + cy * cwid, [])
        for tid in ids:
            sx, sy = stamp[tid] if stamp else (0, 0)
            tiles.append(ldtk_tile(cx * LDTK_GRID + sx + ox, cy * LDTK_GRID + sy + oy, tid, flips, rule["alpha"], [rule["uid"], cx + cy * cwid]))

    groups = [g for g in layer_def["autoRuleGroups"] if (g["active"] and not g["isOptional"]) or g["uid"] in optional]
    rules = [r for g in groups for r in g["rules"] if r["active"]]
    cache = {}
    for rule in rules:
        assert deterministic(rule) or not use_relevance, rule["uid"]
        if not deterministic(rule):
            continue
        for x in range(cwid):
            for y in range(chei):
                if use_relevance and not relevant(rule, x, y):
                    continue
                if rule["checker"] != "Vertical" and (y - rule["yOffset"]) % rule["yModulo"] != 0:
                    continue
                if rule["checker"] == "Vertical" and (y + (int(x / rule["xModulo"]) % 2)) % rule["yModulo"] != 0:
                    continue
                if rule["checker"] != "Horizontal" and (x - rule["xOffset"]) % rule["xModulo"] != 0:
                    continue
                if rule["checker"] == "Horizontal" and (x + (int(y / rule["yModulo"]) % 2)) % rule["xModulo"] != 0:
                    continue
                matched = False
                for flips, dx, dy, allowed in ((0, 1, 1, True), (1, -1, 1, rule["flipX"]), (2, 1, -1, rule["flipY"]), (3, -1, -1, rule["flipX"] and rule["flipY"])):
                    if not allowed or (matched and rule["breakOnMatch"]):
                        continue
                    if matches(rule, x, y, dx, dy):
                        add(cache, rule, x, y, flips)
                        matched = True
    # break on match, and tiles under an opaque tile of a rule without offsets
    for y in range(chei):
        for x in range(cwid):
            locked = False
            for rule in rules:
                tiles = cache.get(rule["uid"], {}).get(x + y * cwid)
                if tiles is None:
                    continue
                if locked:
                    del cache[rule["uid"]][x + y * cwid]
                elif rule["breakOnMatch"]:
                    locked = True
                elif not (rule["tileXOffset"] or rule["tileYOffset"]) and rule["alpha"] >= 1 and any(t["t"] in LDTK_OPAQUE for t in tiles):
                    locked = True
    # display order: groups and rules last first; a rule's cells in key order
    out = []
    for rule in reversed(rules):
        for coord in sorted(cache.get(rule["uid"], {})):
            out.extend(cache[rule["uid"]][coord])
    return out


def ldtk_rule(uid, pattern, tiles, **extra):
    size = int(round(len(pattern) ** 0.5))
    rule = {"uid": uid, "active": True, "size": size, "tileRectsIds": tiles, "alpha": 1, "chance": 1, "breakOnMatch": True,
            "pattern": pattern, "flipX": False, "flipY": False, "xModulo": 1, "yModulo": 1, "xOffset": 0, "yOffset": 0,
            "tileXOffset": 0, "tileYOffset": 0, "tileRandomXMin": 0, "tileRandomXMax": 0, "tileRandomYMin": 0, "tileRandomYMax": 0,
            "checker": "None", "tileMode": "Single", "pivotX": 0, "pivotY": 0, "outOfBoundsValue": None, "invalidated": False,
            "perlinActive": False, "perlinSeed": 4242, "perlinScale": 0.2, "perlinOctaves": 2}
    rule.update(extra)
    # LDtk's tidy step on save drops a mirror that gives the same pattern
    n, pat = rule["size"], rule["pattern"]
    if rule["flipX"] and all(pat[x + y * n] == pat[n - 1 - x + y * n] for x in range(n) for y in range(n)):
        rule["flipX"] = False
    if rule["flipY"] and all(pat[x + y * n] == pat[x + (n - 1 - y) * n] for x in range(n) for y in range(n)):
        rule["flipY"] = False
    return rule


def ldtk_group(uid, name, rules, active=True, optional=False, color=None, biomes=()):
    return {"uid": uid, "name": name, "color": color, "icon": None, "active": active, "isOptional": optional, "rules": rules,
            "usesWizard": False, "requiredBiomeValues": list(biomes), "biomeRequirementMode": 0}


def p3(n="0", w="0", c="0", e="0", s="0", nw="0", ne="0", sw="0", se="0"):
    """A 3x3 pattern from its cells by direction (north is the top row)."""
    return [int(nw), int(n), int(ne), int(w), int(c), int(e), int(sw), int(s), int(se)]


def write_rules_exact():
    values = [ldtk_value(1, "Solid", "#8A6A3F", 1), ldtk_value(2, "Dirt", "#6B4A2F", 1), ldtk_value(3, "Water", "#3A6FD8", 2),
              ldtk_value(4, "Spike", "#D83A3A")]
    groups = [{"uid": 1, "identifier": "Earth", "color": "#8A6A3F"}, {"uid": 2, "identifier": "Liquid", "color": None}]
    E = -ANY
    walls = [
        ldtk_rule(102, p3(n=E, w=E, c=1), [[2]], flipX=True),
        ldtk_rule(101, p3(n=E, c=1), [[1]]),
        ldtk_rule(103, p3(c=2000, e=-3), [[3]], breakOnMatch=False, tileXOffset=2, tileYOffset=-3, alpha=0.5),
        ldtk_rule(104, [ANY], [[4]], breakOnMatch=False, xModulo=2, yModulo=3, xOffset=1, yOffset=1),
        ldtk_rule(105, [1], [[5]], breakOnMatch=False, xModulo=2, yModulo=2, checker="Vertical"),
        ldtk_rule(106, [2], [[6]], breakOnMatch=False, xModulo=2, yModulo=3, yOffset=1, checker="Horizontal"),
        ldtk_rule(107, p3(c=1, s=1), [[7]], breakOnMatch=False, outOfBoundsValue=None),
        ldtk_rule(108, p3(c=1, w=E), [[8]], breakOnMatch=False, outOfBoundsValue=0),
        ldtk_rule(109, p3(c=3, e=1), [[9]], breakOnMatch=False, outOfBoundsValue=1, flipX=True),
        ldtk_rule(110, p3(n=E, c=3), [[16, 17, 24, 25]], tileMode="Stamp", pivotX=0.5, pivotY=1),
        ldtk_rule(111, p3(c=4, e=-4), [[40, 41, 42]], breakOnMatch=False, tileMode="Stamp", flipX=True, tileXOffset=1),
        ldtk_rule(112, [1], [[13]], active=False),
        ldtk_rule(113, [2], [[10]], breakOnMatch=False),
        ldtk_rule(114, [2000], [[14]], breakOnMatch=False),
        ldtk_rule(115, [0, 0, 0, 0, 0,
                        0, 0, 1, 0, 0,
                        0, 0, 1, 0, 0,
                        0, 0, 0, 0, 0,
                        0, 0, E, 0, 0], [[15]], breakOnMatch=False),
        ldtk_rule(116, p3(c=1, s=-3000), [[16]], breakOnMatch=False, flipX=True, flipY=True),
        ldtk_rule(117, p3(n=-1, c=ANY), [[17]], breakOnMatch=False),
    ]
    rule_groups = [ldtk_group(50, "Walls", walls, color="#FF8800"),
                   ldtk_group(51, "Deco", [ldtk_rule(121, p3(n=1, c=1, e=E), [[21]], breakOnMatch=False)], optional=True),
                   ldtk_group(52, "Off", [ldtk_rule(131, [1], [[31]])], active=False)]
    ground = ldtk_layer_def(102, "Ground", "IntGrid", 1, values, groups, rule_groups)
    shadows = ldtk_layer_def(105, "Shadows", "AutoLayer", 1, rules=[ldtk_group(60, "Shade", [
        ldtk_rule(141, p3(n=1, c=E), [[22]]), ldtk_rule(142, [3], [[23]])])], source=102)
    value_groups = {1: 1, 2: 1, 3: 2}

    maps = {
        "A": ["..........",
              "..11....3.",
              ".1111..33.",
              ".12211....",
              "1112211.44",
              "111111111.",
              "1....33..1",
              "1111111111"],
        "B": ["............",
              "...1111.....",
              "..112211..3.",
              ".11111111333",
              "111122111111",
              "111111111111"],
    }
    levels = []
    for index, (name, optional) in enumerate((("A", [51]), ("B", []))):
        rows = maps[name]
        cwid, chei = len(rows[0]), len(rows)
        csv = grid_rows(rows)
        ground_tiles = ldtk_bake(ground, csv, cwid, chei, value_groups, set(optional))
        assert ground_tiles == ldtk_bake(ground, csv, cwid, chei, value_groups, set(optional), use_relevance=False), name
        shadow_tiles = ldtk_bake(shadows, csv, cwid, chei, value_groups, set())
        layers = [ldtk_layer("Shadows", "AutoLayer", 105, f"rx-{name}-shadows", cwid, chei, 1, auto_tiles=shadow_tiles, seed=11 + index),
                  ldtk_layer("Ground", "IntGrid", 102, f"rx-{name}-ground", cwid, chei, 1, csv=csv, auto_tiles=ground_tiles, optional=optional, seed=7 + index)]
        levels.append(ldtk_level(name, f"rx-level-{name}", index, index * 200, 0, cwid * LDTK_GRID, chei * LDTK_GRID, layers))
    write_json("ldtk_rules_exact.ldtk", ldtk_project(levels, ldtk_defs([ground, shadows])))


def write_rules_features():
    values = [ldtk_value(1, "Solid", "#8A6A3F", 1), ldtk_value(2, "Grass", "#3F8A3F"), ldtk_value(300, "Deep", "#000040")]
    groups = [{"uid": 1, "identifier": "Earth", "color": None}]
    E = -ANY
    rules = [
        ldtk_rule(201, p3(n=E, c=1), [[1]], chance=0.4),
        ldtk_rule(202, [1], [[2]], breakOnMatch=False, perlinActive=True, perlinScale=0.25, perlinOctaves=3, perlinSeed=777),
        ldtk_rule(203, [1], [[3], [4], [5]], breakOnMatch=False),
        ldtk_rule(204, [2], [[6]], breakOnMatch=False, tileRandomXMin=-2, tileRandomXMax=3, tileRandomYMin=-1, tileRandomYMax=4),
        ldtk_rule(205, [1], [[7, 8]], breakOnMatch=False),
        ldtk_rule(206, [9], [[9]]),
        ldtk_rule(207, [300], [[9]]),
        ldtk_rule(208, [1000], [[9]]),
        ldtk_rule(209, [0] * 121, [[9]]),
        ldtk_rule(210, [1], []),
        ldtk_rule(211, [1], [[0, 2]], tileMode="Stamp", breakOnMatch=False, pivotX=0, pivotY=0),
        ldtk_rule(212, [1], [[16, 17], [24, 25, 26]], tileMode="Stamp", breakOnMatch=False, pivotX=0.5, pivotY=0.5),
        ldtk_rule(213, [1], [[999]]),
        ldtk_rule(214, p3(c=2, e=1), [[12]], outOfBoundsValue=300),
        ldtk_rule(215, [2], [[13]], breakOnMatch=False, xModulo=3, yModulo=2, xOffset=4, checker="Vertical"),
        ldtk_rule(217, [2], [[13]], breakOnMatch=False, xModulo=3, yModulo=2, checker="Horizontal"),
        ldtk_rule(218, p3(c=1, ne=1, sw=1), [[11]], breakOnMatch=False, flipX=True, flipY=True),
        ldtk_rule(219, [1], [[30, 31]], tileMode="Stamp", breakOnMatch=False),
    ]
    legacy = ldtk_rule(216, [2], [], tileMode="Stamp", breakOnMatch=False)
    del legacy["tileRectsIds"]
    legacy["tileIds"] = [20, 21, 28, 29]
    rules.append(legacy)
    rule_groups = [ldtk_group(70, "Random", rules), ldtk_group(71, "Snowy", [ldtk_rule(221, [1], [[14]])], biomes=["Snow"]),
                   ldtk_group(72, "Random", [ldtk_rule(222, [2], [[15]], breakOnMatch=False)])]
    ground = ldtk_layer_def(102, "Ground", "IntGrid", 1, values, groups, rule_groups)
    orphan = ldtk_layer_def(106, "Orphan", "AutoLayer", 1, rules=[ldtk_group(80, "Lost", [ldtk_rule(231, [1], [[1]])])], source=None, killed=102)
    unused = ldtk_layer_def(107, "Unused", "IntGrid", 1, [ldtk_value(1, "A", "#FFFFFF"), ldtk_value(2, "B", "#000000")],
                            rules=[ldtk_group(90, "Never", [ldtk_rule(241, [1], [[1]]), ldtk_rule(242, [2], [[2]])])])
    rows = ["....2...",
            ".11112..",
            "11111111"]
    cwid, chei = len(rows[0]), len(rows)
    csv = grid_rows(rows)
    tiles = ldtk_bake(ground, csv, cwid, chei, {1: 1}, set(), use_relevance=False)
    layers = [ldtk_layer("Orphan", "AutoLayer", 106, "rf-orphan", cwid, chei, 1),
              ldtk_layer("Ground", "IntGrid", 102, "rf-ground", cwid, chei, 1, csv=csv, auto_tiles=tiles, seed=3)]
    level = ldtk_level("Features", "rf-level", 0, 0, 0, cwid * LDTK_GRID, chei * LDTK_GRID, layers)
    write_json("ldtk_rules_features.ldtk", ldtk_project([level], ldtk_defs([ground, orphan, unused])))


def levels_defs():
    """The definitions of ldtk_levels.ldtk: entities with every field type, enums, level fields."""
    item = "LocalEnum.ItemType"
    player_fields = [
        ldtk_field_def(1, "life", "Int", "F_Int", "NameAndValue", {"id": "V_Int", "params": [3]}, minimum=1, maximum=10, doc="Hit points"),
        ldtk_field_def(2, "speed", "Float", "F_Float", "RadiusGrid", {"id": "V_Float", "params": [2.5]}),
        ldtk_field_def(3, "alive", "Bool", "F_Bool", "ValueOnly", {"id": "V_Bool", "params": [True]}),
        ldtk_field_def(4, "title", "String", "F_String", default={"id": "V_String", "params": ["Hero"]}, can_be_null=True),
        ldtk_field_def(5, "notes", "String", "F_Text", can_be_null=True),
        ldtk_field_def(6, "tint", "Color", "F_Color", default={"id": "V_Int", "params": [0x11AA33]}, smart=True),
        ldtk_field_def(7, "kind", item, "F_Enum(300)", "NameAndValue", {"id": "V_String", "params": ["Sword"]}, color="#E43B44"),
        ldtk_field_def(8, "script", "FilePath", "F_Path", can_be_null=True),
        ldtk_field_def(9, "target", "Point", "F_Point", "PointStar", can_be_null=True),
        ldtk_field_def(10, "friend", "EntityRef", "F_EntityRef", "RefLinkBetweenCenters", chain=True),
        ldtk_field_def(11, "icon", "Tile", "F_Tile", can_be_null=True),
        ldtk_field_def(12, "path", "Array<Point>", "F_Point", "PointPath"),
        ldtk_field_def(13, "loop", "Array<Point>", "F_Point", "PointPathLoop"),
        ldtk_field_def(14, "loot", "Array<" + item + ">", "F_Enum(300)", "ArrayCountWithLabel"),
        ldtk_field_def(15, "scores", "Array<Int>", "F_Int"),
        ldtk_field_def(16, "links", "Array<EntityRef>", "F_EntityRef", "RefLinkBetweenPivots", can_be_null=True),
        ldtk_field_def(17, "palette", "Array<Color>", "F_Color"),
        ldtk_field_def(18, "lines", "Array<Multilines>", "F_Text"),
        ldtk_field_def(19, "mood", "ExternEnum.Mood", "F_Enum(301)", can_be_null=True),
        ldtk_field_def(20, "reach", "Float", "F_Float", "RadiusPx"),
    ]
    door_fields = [ldtk_field_def(30, "next", "EntityRef", "F_EntityRef", "RefLinkBetweenPivots", can_be_null=True),
                   ldtk_field_def(31, "locked", "Bool", "F_Bool", "Hidden"),
                   ldtk_field_def(32, "count", "Int", "F_Int")]
    layers = [ldtk_layer_def(100, "Objects", "Entities"),
              ldtk_layer_def(101, "Decor", "Tiles", 1),
              ldtk_layer_def(102, "Terrain", "IntGrid", None,
                             [ldtk_value(1, "Solid", "#8A6A3F", 1), ldtk_value(2, "Dirt", "#6B4A2F", 1), ldtk_value(3, "Water", "#3A6FD8", 2),
                              ldtk_value(300, "Lava", "#FF4000"), ldtk_value(7, None, "#00FF00")],
                             [{"uid": 1, "identifier": "Ground", "color": "#8A6A3F"}, {"uid": 2, "identifier": None, "color": None}]),
              ldtk_layer_def(103, "Far", "Tiles", 1, parallax=0.3),
              ldtk_layer_def(104, "Weird", "Tiles", 1)]
    entities = [ldtk_entity_def(200, "Player", "#B8DE4F", 16, 24, (0.5, 1), player_fields, max_count=1, tile={"tilesetUid": 2, "x": 16, "y": 0, "w": 16, "h": 16}, tags=["actor"]),
                ldtk_entity_def(201, "Door", "#BE4A2F", 32, 16, (0, 0), door_fields, resizable=(True, True), max_count=2, scope="PerWorld", behavior="PreventAdding")]
    enums = [{"identifier": "ItemType", "uid": 300, "values": [{"id": "Sword", "tileRect": None, "color": 0xFF0000}, {"id": "Shield", "tileRect": None, "color": 0x00FF00}],
              "iconTilesetUid": None, "externalRelPath": None, "externalFileChecksum": None, "tags": []}]
    external = [{"identifier": "Mood", "uid": 301, "values": [{"id": "Happy", "tileRect": None, "color": 255}, {"id": "Grumpy", "tileRect": None, "color": 0}],
                 "iconTilesetUid": None, "externalRelPath": "enums/mood.hx", "externalFileChecksum": "x", "tags": []}]
    level_fields = [ldtk_field_def(40, "music", "FilePath", "F_Path", can_be_null=True), ldtk_field_def(41, "difficulty", "Int", "F_Int"),
                    ldtk_field_def(42, "spawn", "Point", "F_Point", can_be_null=True), ldtk_field_def(43, "boss", "EntityRef", "F_EntityRef", can_be_null=True),
                    ldtk_field_def(44, "art", "Tile", "F_Tile", can_be_null=True)]
    tilesets = [ldtk_tileset(1, "Terrain", "art/terrain.png", LDTK_OPAQUE), ldtk_tileset(2, "Props", "art/props.png")]
    return ldtk_defs(layers, entities, enums, external, level_fields, tilesets)


def write_levels():
    ref = lambda entity, layer, level: {"entityIid": entity, "layerIid": layer, "levelIid": level, "worldIid": "00000000-0000-0000-0000-00000000bbbb"}
    item = "LocalEnum.ItemType"
    player = ldtk_entity("Player", "ent-player", 200, (24, 40), 16, 24, (0.5, 1), [
        ldtk_field("life", "Int", 7), ldtk_field("speed", "Float", 1.5), ldtk_field("alive", "Bool", False), ldtk_field("title", "String", "Bob"),
        ldtk_field("notes", "Multilines", "line one\nline two"), ldtk_field("tint", "Color", "#FF8800"), ldtk_field("kind", item, "Shield"),
        ldtk_field("script", "FilePath", "scripts/bob.lua"), ldtk_field("target", "Point", {"cx": 3, "cy": 0}),
        ldtk_field("friend", "EntityRef", ref("ent-door-b", "lv-cave-objects", "lv-cave")),
        ldtk_field("icon", "Tile", {"tilesetUid": 1, "x": 0, "y": 0, "w": 16, "h": 16}),
        ldtk_field("path", "Array<Point>", [{"cx": 0, "cy": 0}, {"cx": 2, "cy": 1}]), ldtk_field("loop", "Array<Point>", []),
        ldtk_field("loot", "Array<" + item + ">", ["Sword", "Shield", None]), ldtk_field("scores", "Array<Int>", [1, 2, 3]),
        ldtk_field("links", "Array<EntityRef>", [ref("ent-door-a", "lv-start-objects", "lv-start"), None]),
        ldtk_field("palette", "Array<Color>", ["#000000", "#FFFFFF"]), ldtk_field("lines", "Array<Multilines>", ["a", "b\nc"]),
        ldtk_field("mood", "ExternEnum.Mood", None), ldtk_field("reach", "Float", 24.0)],
        color="#B8DE4F", tile={"tilesetUid": 2, "x": 16, "y": 0, "w": 16, "h": 16}, tags=["actor"])
    door_a = ldtk_entity("Door", "ent-door-a", 201, (0, 16), 32, 16, (0, 0), [
        ldtk_field("next", "EntityRef", ref("ent-player", "lv-start-objects", "lv-start")), ldtk_field("locked", "Bool", True), ldtk_field("count", "Int", 2)])
    start_layers = [
        ldtk_layer("Objects", "Entities", 100, "lv-start-objects", 4, 3, entities=[player, door_a]),
        ldtk_layer("Decor", "Tiles", 101, "lv-start-decor", 4, 3, 1, grid_tiles=[
            ldtk_tile(0, 0, 1), ldtk_tile(0, 0, 2), ldtk_tile(16, 0, 3, a=0.5), ldtk_tile(36, 20, 4), ldtk_tile(48, 32, 5, f=3),
            {"px": [32, 0], "src": [512, 0], "f": 0, "t": 99, "d": [2], "a": 1}], offset=(4, 8), opacity=0.75),
        ldtk_layer("Terrain", "IntGrid", 102, "lv-start-terrain", 4, 3, csv=[1, 2, 0, 3, 300, 7, 9, 0, 1, 1, 1, 1]),
        ldtk_layer("Far", "Tiles", 103, "lv-start-far", 4, 3, 1, grid_tiles=[ldtk_tile(0, 32, 6)], visible=False),
    ]
    start_bg = {"bgRelPath": "art/sky.png", "bgPos": "Cover", "bgPivotX": 0.5, "bgPivotY": 0.25,
                "__bgPos": {"topLeftPx": [-8, -4], "scale": [2, 2], "cropRect": [0, 2, 40, 26]}, "bgColor": "#112233", "__bgColor": "#112233"}
    start = ldtk_level("Start", "lv-start", 0, 0, 0, 64, 48, start_layers, depth=0, bg=start_bg, fields=[
        ldtk_field("music", "FilePath", "audio/start.ogg"), ldtk_field("difficulty", "Int", 2), ldtk_field("spawn", "Point", {"cx": 1, "cy": 2}),
        ldtk_field("boss", "EntityRef", ref("ent-door-b", "lv-cave-objects", "lv-cave")), ldtk_field("art", "Tile", None)])
    door_b = ldtk_entity("Door", "ent-door-b", 201, (16, 32), 48, 32, (0, 0), [
        ldtk_field("next", "EntityRef", ref("ent-gone", "lv-x", "lv-y")), ldtk_field("locked", "Bool", False), ldtk_field("count", "Int", "many")])
    cave = ldtk_level("Cave", "lv-cave", 1, 64, 0, 48, 48, [
        ldtk_layer("Objects", "Entities", 100, "lv-cave-objects", 3, 3, entities=[door_b]),
        ldtk_layer("Terrain", "IntGrid", 102, "lv-cave-terrain", 3, 3, csv=[0, 0, 0, 0, 3, 0, 1, 1, 1])], depth=0, fields=[
        ldtk_field("music", "FilePath", None), ldtk_field("difficulty", "Int", 5), ldtk_field("spawn", "Point", None), ldtk_field("boss", "EntityRef", None)])
    weird = ldtk_layer("Weird", "Mystery", 104, "lv-upper-weird", 2, 2)
    upper = ldtk_level("Upper", "lv-upper", 2, 16, -32, 32, 32, [weird, ldtk_layer("Terrain", "IntGrid", 102, "lv-upper-terrain", 2, 2, csv=[0, 0, 1, 1])], depth=1)
    empty = ldtk_level("Empty", "lv-empty", 3, 200, 200, 16, 16, None)
    write_json("ldtk_levels.ldtk", ldtk_project([start, cave, upper, empty], levels_defs()))


def simple_tiles_defs():
    return ldtk_defs([ldtk_layer_def(101, "Tiles", "Tiles", 1)])


def simple_level(name, uid, x, y, w, h, depth=0, external=None, tiles=None):
    cwid, chei = w // LDTK_GRID, h // LDTK_GRID
    layers = None if external else [ldtk_layer("Tiles", "Tiles", 101, f"{name}-tiles", cwid, chei, 1, grid_tiles=tiles or [ldtk_tile(0, 0, uid + 1)])]
    return ldtk_level(name, f"lv-{name}", uid, x, y, w, h, layers, depth=depth, external=external)


def write_worlds():
    # GridVania of external levels: C is one world cell below A, one depth down
    gv = [("A", 0, 0, 0, 64, 48, 0), ("B", 1, 64, 0, 64, 48, 0), ("C", 2, 0, 48, 128, 48, -1)]
    levels = []
    (HERE / "ldtk_gridvania").mkdir(exist_ok=True)
    for name, uid, x, y, w, h, depth in gv:
        rel = f"ldtk_gridvania/{name}.ldtkl"
        levels.append(simple_level(name, uid, x, y, w, h, depth, external=rel))
        full = simple_level(name, uid, x, y, w, h, depth)
        full["__header__"] = {"fileType": "LDtk Project JSON", "app": "LDtk", "appVersion": "1.5.3"}
        write_json(rel, full)
    write_json("ldtk_gridvania.ldtk", ldtk_project(levels, simple_tiles_defs(), "GridVania", grid_w=64, grid_h=48, external=True))

    for layout, name in (("LinearHorizontal", "ldtk_linear_h.ldtk"), ("LinearVertical", "ldtk_linear_v.ldtk")):
        levels = [simple_level("First", 0, -1, -1, 32, 48), simple_level("Second", 1, -1, -1, 64, 16), simple_level("Third", 2, -1, -1, 16, 32)]
        write_json(name, ldtk_project(levels, simple_tiles_defs(), layout))

    over = [simple_level("Field", 0, 0, 0, 32, 32), simple_level("Hill", 1, 32, -16, 32, 32, depth=2)]
    dungeon = [simple_level("Hall", 2, -1, -1, 48, 32), simple_level("Crypt", 3, -1, -1, 16, 64)]
    worlds = [{"identifier": "Overworld", "iid": "world-over", "levels": over, "worldGridWidth": 256, "worldGridHeight": 256, "worldLayout": "Free",
               "defaultLevelWidth": 256, "defaultLevelHeight": 256},
              {"identifier": "Dungeon", "iid": "world-dungeon", "levels": dungeon, "worldGridWidth": 32, "worldGridHeight": 32, "worldLayout": "LinearVertical",
               "defaultLevelWidth": 256, "defaultLevelHeight": 256}]
    doc = ldtk_project([], simple_tiles_defs(), None, worlds, None, None)
    write_json("ldtk_multiworld.ldtk", doc)


# ---- Tiled object layers (S106 R79)

def tiled_objects():
    """The object layers of objects.tmj and objects.tmx, as .tmj objects."""
    actors = [
        {"id": 1, "name": "Hero", "class": "Player", "x": 16, "y": 32, "width": 16, "height": 16, "rotation": 0, "visible": True,
         "properties": [{"name": "speed", "type": "float", "value": 2.5}, {"name": "lives", "type": "int", "value": 3},
                        {"name": "alive", "type": "bool", "value": True}, {"name": "title", "type": "string", "value": "Bob"},
                        {"name": "tint", "type": "color", "value": "#ff00ff00"}, {"name": "script", "type": "file", "value": "scripts/hero.lua"},
                        {"name": "target", "type": "object", "value": 2}, {"name": "nothing", "type": "object", "value": 0},
                        {"name": "stats", "type": "class", "propertytype": "Stats", "value": {"hp": 3}}]},
        {"id": 2, "name": "Gate", "type": "Door", "x": 40, "y": 16, "width": 32, "height": 16, "rotation": 90, "visible": True},
        {"id": 3, "name": "", "x": 0, "y": 0, "width": 8, "height": 8, "rotation": 0, "visible": True},
        {"id": 4, "name": "Area", "x": 0, "y": 0, "width": 0, "height": 0, "rotation": 0, "visible": True,
         "polygon": [{"x": 0, "y": 0}, {"x": 8, "y": 0}, {"x": 0, "y": 8}]},
        {"id": 5, "name": "Label", "x": 4, "y": 4, "width": 40, "height": 12, "rotation": 0, "visible": True, "text": {"text": "hello", "wrap": True}},
        {"id": 6, "name": "Start", "class": "Spawn", "x": 8, "y": 8, "width": 0, "height": 0, "rotation": 0, "visible": True, "point": True},
        {"id": 7, "name": "", "class": "Coin", "gid": 2 | (1 << 31), "x": 0, "y": 48, "width": 16, "height": 16, "rotation": 0, "visible": True},
        {"id": 8, "name": "Zone", "class": "Trigger", "x": 32, "y": 32, "width": 0, "height": 0, "rotation": 0, "visible": True,
         "polygon": [{"x": 0, "y": 0}, {"x": 16, "y": 0}, {"x": 16, "y": 16}],
         "properties": [{"name": "target", "type": "object", "value": 99}]},
        {"id": 9, "template": "templates/enemy.tx", "x": 24, "y": 24},
    ]
    markers = [{"id": 10, "name": "Mark", "class": "Marker", "x": 4, "y": 44, "width": 8, "height": 8, "rotation": 0, "visible": True, "ellipse": True}]
    return actors, markers


def write_tiled_objects():
    actors, markers = tiled_objects()
    ground = {"type": "tilelayer", "id": 1, "name": "Ground", "width": 4, "height": 3, "data": GIDS}
    layers = [ground, {"type": "objectgroup", "id": 2, "name": "Actors", "offsetx": 8, "offsety": 4, "objects": actors},
              {"type": "group", "id": 3, "name": "Group", "layers": [{"type": "objectgroup", "id": 4, "name": "Markers", "opacity": 0.5, "visible": False, "objects": markers}]}]
    write_json("objects.tmj", tmj_map({}, layers))

    def attrs(o):
        keys = ("id", "name", "type", "class", "gid", "template", "x", "y", "width", "height", "rotation")
        return "".join(f' {k}="{o[k]}"' for k in keys if k in o and o[k] != "")

    def xml_object(o):
        body = ""
        if o.get("ellipse"):
            body += "<ellipse/>"
        if o.get("point"):
            body += "<point/>"
        if "polygon" in o:
            body += '<polygon points="' + " ".join(f'{p["x"]},{p["y"]}' for p in o["polygon"]) + '"/>'
        if "text" in o:
            body += f'<text wrap="1">{o["text"]["text"]}</text>'
        if "properties" in o:
            props = ""
            for p in o["properties"]:
                if p["type"] == "class":
                    props += f'<property name="{p["name"]}" type="class" propertytype="{p["propertytype"]}"><properties><property name="hp" type="int" value="3"/></properties></property>'
                else:
                    value = str(p["value"]).lower() if isinstance(p["value"], bool) else p["value"]
                    props += f'<property name="{p["name"]}" type="{p["type"]}" value="{value}"/>'
            body += f"<properties>{props}</properties>"
        return f"  <object{attrs(o)}>{body}</object>\n" if body else f"  <object{attrs(o)}/>\n"

    text = (tmx_header() + f' <layer id="1" name="Ground" width="4" height="3">\n  <data encoding="csv">{csv_lines(GIDS, 4)}</data>\n </layer>\n'
            ' <objectgroup id="2" name="Actors" offsetx="8" offsety="4">\n' + "".join(xml_object(o) for o in actors) + ' </objectgroup>\n'
            ' <group id="3" name="Group">\n <objectgroup id="4" name="Markers" opacity="0.5" visible="0">\n' + "".join(xml_object(o) for o in markers) +
            ' </objectgroup>\n </group>\n</map>\n')
    (HERE / "objects.tmx").write_text(text, encoding="utf-8")


if __name__ == "__main__":
    main()
