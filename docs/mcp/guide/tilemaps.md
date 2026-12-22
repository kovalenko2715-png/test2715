# Grid tilemaps (`edit_tilemap`, `get_tilemap`, `edit_tileset`, `edit_tile_rules`, `check_level`, `import_tilemap`)

A **Grid** GameObject holds a Layout, a Cell Size and a Cell Gap; each **Tilemap Layer** below it holds the cells of
one **Tileset** (`.tileset`). `edit_tilemap`, `get_tilemap` and `check_level` are always listed; `edit_tileset`,
`edit_tile_rules` and `import_tilemap` are in the `tilemaps` group (`tool_groups {"enable": ["tilemaps"]}`; callable by
name either way).

## Coordinates

Cells are signed `[x, y]`, y up: row 0 is the bottom row, negatives allowed. `get_tilemap` and `edit_tilemap` print a
region as ASCII with `lines[0]` the **top** row (the highest y), so what you read is what you see in a rectangular
Grid. `.` is empty. Isometric rows print in cell order, not on screen: row y is the cells (x, y), and the diamond
shape is `get_tilemap image`'s job (a CPU composite), not the text's. Hexagon and staggered isometric print the same
way, one text row per cell row. A paint `grid` is the same picture: its bottom line sits at row `at[1]`, its first
character at column `at[0]`.

A tile's flip letters are `x`, `y` and `t` (transpose, applied first, as Tiled does). Hexagon layouts refuse
transpose (`layout_mismatch`).

## edit_tilemap

One call is one undo step; any failing op rolls everything back. `create: {name, parent, position}` makes a Grid and a
child Tilemap Layer named "Tilemap" (`layout` rectangle by default, also `isometric`, `isometric_staggered`,
`hexagon`; `cell_size`, default the tile size). `entity` targets a Grid or layer, `layer` (name or index) picks one
layer of a Grid, default the first; an op's own `layer` overrides it for that op. A Free Tilemap (`rects` on a create,
or an existing one) keeps the old behaviour: run `{"op": "convert"}` first to make it a Grid and a layer.

`tileset` is a `.tileset` path, or a slice object (`columns`/`rows` or `tile_size`, `offset`, `padding`, `count`,
`names`, `prefix`), which writes `<texture>.tileset` beside `texture` (re-slicing keeps the tile ids) and assigns it.
With `create`, `tileset` may also be a `.tilerules` path: the Grid gets a **Values layer**, one **Rule layer** per rule
layer of the asset and, when a value collides, a Tilemap Collider 2D ([Values and Tile Rules](#values-and-tile-rules)).

`preview: true` runs everything and returns the result and an image, writing nothing. Every result has `grid` (the
Grid's id and name, plus the ASCII view of the touched region: `lines`, `legend`, `columns`, `rows`), `tilemap` and
`layer` (the layer), `created`, `tiles`, `tile_rects`, `changed_cells`, `dirty_chunks` and `warnings`
(`no_tile_for_terrain`, tileset load warnings). `image: true` adds the composite to a non-preview call.

### Ops

Ops run in order. Those taking `keep_terrain` (paint, fill, set, line, flood, random, stamp) lock the cell when the
manual tile lands on a terrain cell, so refresh leaves it alone (R26); `terrain` with `keep_terrain` only fills cells
with no terrain yet.

| op | fields | effect |
|---|---|---|
| `paint` | `grid` (string or lines), `legend` (char -> tile name/id/null, or `[tile, flips]`), `at`, `blank: skip\|erase`, `keep_terrain` | ASCII stamp, the bottom line at `at` |
| `fill` | `tile`, `flip`, `from`, `to` (inclusive), `erase`, `keep_terrain` | box of one tile |
| `erase` | `from`/`to` or `cells` | empties tiles (a terrain stays until a `terrain` op) |
| `set` | `cells: [[x, y, tile, flips?], ...]` (tile null erases) | individual cells |
| `clear` | none | removes every tile and terrain of the layer |
| `line` | `tile`, `flip`, `from`, `to`, `erase` | a line of cells on the layout (Bresenham; cube line on hexagons) |
| `flood` | `tile`, `at`, `scope: contiguous\|every`, `erase` | replaces cells equal to the start, connected or everywhere; bounded at 1,000,000 cells |
| `random` | `tiles: [name \| id \| {tile, weight, flip}]`, `cells` or `from`/`to`, `seed` | each cell by a hash of (layer seed, stroke seed, x, y): same arguments, same map |
| `terrain` | `terrain` (name) + `cells` or `from`/`to`, or `grid` + `legend` (char -> terrain name/null); `erase`, `keep_terrain` | paints the terrain plane and re-chooses the tiles of the changed masks |
| `refresh` | `from`/`to` (default: the used rect) | re-chooses the tiles of every terrain cell in the rectangle |
| `stamp` | `name` (a stamp of the tileset), `at`, `keep_terrain` | stamps its cells at `at` |
| `add_layer` | `name`, `tileset`, `dual_grid` | adds a layer (next Order in Layer); later ops reach it with `layer` |
| `convert` | none, first and alone on a Free Tilemap | Grid + layer on the same GameObject; `preview` only checks it |
| `place` | `grid` + `legend` (char -> prefab path or `{prefab, name, values}`) and `at`, or `prefab`, `name`, `values`, `at`; `layer` | prefab instances on an Object Layer at cells ([Objects](#objects-the-place-op)) |
| `values` | `grid` + `legend` (char -> value name, number or null) and `at`, `blank: skip\|erase`; or `value` + `cells` or `from`/`to`; `erase` | a Values layer's values ([Values and Tile Rules](#values-and-tile-rules)) |
| `add_level`, `move_level`, `resize_level` | see [Levels](#levels) | Levels, in a call of their own |

Errors are `{kind, message, fix, field}` and name the op (`ops[2].legend`): `unknown_tile`, `unknown_terrain`,
`unknown_layer`, `layout_mismatch`, `not_grid_aligned` (convert), `tileset_missing`, `locked_linked`,
`region_too_large` (over 1,000,000 cells), `parse` (import), `invalid_peering` and `unknown_property` (tilesets);
`place` adds `not_object_layer`, `unknown_prefab`, `unknown_property`, `unresolved_reference` and `limit_reached`;
values add `values_layer` (a tile or terrain op on a Values layer, or `values` on another layer: the fix names the
other op), `unknown_value`, `unknown_rule_layer` and `tile_rules_missing`.

## get_tilemap

`entity`: a Grid or a layer; on a Free Tilemap it answers the old shape; on a Level or a Level World, the overview
(Levels, below). Result: `layout`, `cell_size`, `layers` (name,
entity, tileset, sorting, cells, used rect) and, for the chosen `layer` and `region` (`[x0, y0, x1, y1]`, default the
used rect), `grid` (ASCII as in edit_tilemap; `max_cells` caps the lines, `lines_omitted` says so). Options:

- `include_terrain`: `terrain` (a second ASCII grid of terrain names, `.` is none); on a Values layer, its values
  with a legend of value names.
- `include_tiles`: `cells` as `[x, y, tile, flags]`, up to `limit`, the Grid's `objects` (`entity`, `name`,
  `prefab`, `layer`, `cell`, `values`: the script properties that differ from the prefab), the tileset's whole tile
  list `rects` (only here), and on a Rule layer (or an imported layer with baked tiles) every `entries` item
  (`cell`, `tile`, `name`, `flags`, `order`: 0 on top, `offset` in pixels, `alpha`). A Grid with Object Layers and no
  Tilemap Layer answers with its objects alone.
- `missing_tiles`: `missing_tiles` as `[x, y, tile]`, cells whose id the tileset lacks, `missing_count`.
- `image` with `scale` 1-8: a PNG composite of the region with no GPU (the same arguments give the same bytes).

Each `layers` item has a `kind`: `tiles`, `values` (with `tile_rules`) or `rules` (with `tile_rules`, `rule_layer`,
`value_source`). A Rule layer reads as it draws: its `grid` shows the top tile per cell (a painted override, else
the first rule's), by default over every cell its rules reach, with `generated_tiles`; `image` draws the generated
tiles with their offsets and alpha. A Values layer draws nothing: read it with `include_terrain`.

## Values and Tile Rules

A level's logic is a grid of **values** (Solid, Water, Ladder: the `.tilerules` value table) on a **Values layer**;
its art is what the asset's rules draw from them on each **Rule layer**, and its Tilemap Collider 2D (source Values)
follows the colliding values. Lay out the logic as values, never as tiles: an edge or a corner is a rule's job.

```json
{"tool": "edit_tilemap", "create": {"name": "Cave 1"}, "tileset": "assets/Tilesets/cave.tilerules", "ops": [
  {"op": "values", "at": [0, 0], "legend": {"#": "Solid", "=": "Platform"},
   "grid": ["....................", "......====..........", "####............####", "####################"]}]}
```

- The value grid reads as paint's: the top line is the highest row, the bottom line sits at row `at[1]`, `.` and
  space leave a cell alone (`blank: "erase"` empties them); a legend entry is a value name, a number or `null` (0,
  empty). `value` with `cells` or `from`/`to` writes one value; `erase: true` writes 0.
- The call's result has `values_written`, `clipped_cells` (under a Level only its cells hold values), `rule_layers`
  and `collider` on a create, and a `next` hint when a Rule layer draws nothing on cells you wrote.
- `get_tilemap` on the Values layer with `include_terrain` gives the value grid back; on a Rule layer it shows the
  art (`include_tiles` for each entry, `image` for a picture).
- `edit_tile_rules {"explain": {"entity": <Rule layer>, "cell": [x, y]}}` lists the rules that drew the cell, top
  first; with `"rule": <id>` it says whether that rule matches there and, if not, the first filter or pattern cell
  that failed and the value it read.
- `edit_tile_rules {"check": true, "entity": <Rule or Values layer>}` adds each Rule layer's coverage to the asset's
  checks: `no_tile_for_value` (cells holding a value no rule draws, with their cells) and `missing_tile` are WARN.

Recipe: lay out the logic, let rules draw it, place objects, check it.

1. The art's rules: `edit_tile_rules` with a `template` over the sheet's block (a preview, then `output: true`).
2. For a screen of its own, `add_level` first (sized in cells with `cell_size`), then build inside it with
   `create: {parent: <Level>}`.
3. `edit_tilemap` with `create` and the `.tilerules` `tileset`: its `values` op lays out the level and a `place` op in
   the same call puts the objects on it ([Objects](#objects-the-place-op)).
4. `check_level` with the arguments the result's `next` names, before calling the level done. A coverage finding is
   fixed by a rule or a template in the asset (`edit_tile_rules`), never by painting tiles.
5. Read it back: `get_tilemap` on the Grid with `layer`, `include_terrain` and `include_tiles` gives the values, the
   layers and the objects with their `values`; `image: true` on the Rule layer shows the art.

## Objects: the place op

Gameplay objects are prefab instances under an **Object Layer**, a child of the Grid. Place them with the `place` op
at cells, never at world positions you compute: the op snaps each one to its cell (Cell Center unless the layer or the
prefab says Cell Bottom, Cell Corner or None) on every layout.

```json
{"tool": "edit_tilemap", "entity": "Cave 1", "ops": [
  {"op": "place", "layer": "Objects", "at": [0, 0],
   "legend": {"P": "prefabs/player.prefab",
              "S": {"prefab": "prefabs/switch.prefab", "name": "Switch B", "values": {"door": "Door A", "patrol": {"cells": [[3, 1], [6, 1]]}}},
              "D": {"prefab": "prefabs/door.prefab", "name": "Door A"}},
   "grid": ["......S.....", ".P........D."]}]}
```

- `grid` and `legend` read as paint's (top line first, `.` and space empty, the bottom line at `at`); or one `prefab`
  at the cell `at`, with `name` and `values`. A legend entry with a `name` is one object.
- `layer` names the Object Layer; it is made on first use. Default: the Grid's first Object Layer, else "Objects".
- `values` are script properties as `set_properties` takes them, each one a per-property override of the instance. On
  a GameObject reference property, a string is the `name` of an object placed in the same call (any op of it) or
  the path of a GameObject of the scene: place a switch and its door in one call and name the door; do not place,
  read ids and set them after. `{"cell": [x, y]}` on a vec2 / vec3 property and `{"cells": [[x, y], ...]}` on a list
  of them become the cells' centres as offsets from the object's world position, what the field gizmos draw.
- A reference that resolves to nothing fails the call (`unresolved_reference`) and nothing is written, tiles included.
- A prefab's `placement` block (written by the Tile Palette's Objects tab) adds rules: `maxPerLevel` instances per
  Level (per scene without one); past it `limit` Move Existing moves the existing one to the new cell (`moved: true`),
  Prevent fails `limit_reached`. `chain` names a reference property: each new instance of the prefab is set on it of
  the one placed before it in the call, in reading order.
- The result lists `objects`: `entity`, `name`, `prefab`, `cell`, `layer`, `moved`. `get_tilemap include_tiles` reads
  them back with their `values`.

## Levels

A **Level** is a GameObject whose rectangle (its position is the bottom-left corner, `size` in world units, y up) holds
its content: Grids, layers, objects. A **Level World** is the parent of Levels and lays them out: `free`, `grid`
(positions and sizes in whole `cell_size` steps), `horizontal` or `vertical` (sibling order, `spacing` apart). A Level
works alone too. Before adding a Level to a World, read the World: `get_tilemap {entity: <Level World>}` answers with
the overview: `world` (layout, position) and per Level `name`, `rect` `[x, y, width, height]` in the World's space,
`depth`, `neighbours` (`level`, `side` n/e/s/w with `span` `[from, to]`, ne/nw/se/sw corners, `overlap`, `above`,
`below`), `grids`, `layers`, `objects`; `image: true` adds one composite of every Level (same scene, same bytes). On a
Level it answers for that Level alone.

The Level ops run in an `edit_tilemap` call of their own (`entity` optional: a Level World or a Level), as one undo
step; any failing op rolls them all back; `preview` writes nothing. `size`, `at` and `by` are world units, or cells
when the op has `cell_size: [w, h]`.

| op | fields | effect |
|---|---|---|
| `add_level` | `name`, `size`, `at` or `beside: {level, side}`, `world` (default: `entity`'s World, else the scene root), `depth`, `color`, `strict` | a Level placed by the layout: `beside` takes n e s w, ne nw se sw, above, below (linear Worlds: their axis only); a linear World without `at` appends it |
| `move_level` | `level` (default `entity`), `at` or `by`, `strict` | Grid snaps, linear layouts reorder; content is never deleted |
| `resize_level` | `level`, `size`, `at` (default: the corner stays), `strict` | the rectangle only |

The result lists each Level made or changed (as the overview does, `created` on new ones) and `warnings`. Errors:
`unknown_level` (lists the scene's Levels), `level_overlap` (a warning, an error with `strict: true`),
`invalid_value`. Give a new Level content with `edit_tilemap {create: {parent: <Level>}, tileset: ...}`.

## Tilesets: edit_tileset

A preview by default: the report, plus a contact sheet image with each tile's id. `output: true` writes it (one undo
step). `check: true` returns only the report (`verdict` PASS/WARN/FAIL: FAIL on a validity problem, WARN on masks
without a tile, `terrain_sets` per set: `required`, `missing_count`, `missing` masks; `allow_transforms` counts flips
of square tiles as candidates).

| Field | Shape |
|---|---|
| `sources` | `{texture, tile_size, margin, spacing, skip_empty}` (slices by Tiled's names; re-slicing keeps ids); `{sheet, frames}`; `{file, tileset}` (an .aseprite tileset) |
| `tiles` | edits selected by `id`, `tile` (name or id) or `range: [first, last]`: `name`, `probability`, `offset`, `random_start`, `nav_area`, `animation: [{tile, ms}]`, `properties: {name: value}`, `collision: {mode: none\|full\|alpha\|custom, threshold, kind: solid\|one_way\|sensor, polygons}`, `terrain: {set, center, peering}` |
| `property_schema` | `[{name, type: bool\|int\|float\|string\|color, default}]`: undeclared properties are refused (`unknown_property`) |
| `terrain_sets` | `[{name, mode: blob\|sides\|dual_grid, two_surface, terrains: [{name, color}], template, origin, terrain, second_terrain}]`: `template` + `origin` assigns names and peering values to the block of tiles whose top-left tile is `origin` |
| `stamps` | `[{name, size, cells: [[x, y, tile, flips?], ...]}]` |

### Terrain masks

Peering keys are `n ne e se s sw w nw` (rectangle, isometric); hexagons use their six sides and six `c_*` corners. A
value is `any` (no constraint), `none` (no terrain of this set) or a terrain of the set. Templates (block's top-left
tile is `origin`): `blob_47` (cr31's 7x7 sheet), `blob_47_godot` (Godot's 12x4 "3x3 minimal"), `sides_16` (4x4, tile i
has the sides of i: N=1 E=2 S=4 W=8), `dual_grid_4x4` (SpriteCook: masks TL=1 TR=2 BL=4 BR=8; frame 12 is the second
surface of a `two_surface` set). A dual-grid layer's tile (x, y) sits between logical cells (x-1, y-1)..(x, y).

## Tile Rules: edit_tile_rules

A **Tile Rules** asset (`.tilerules`) holds a **value table** (what a cell *is*: Solid, Water, Ladder) and **rule layers**
that turn a grid of values into tiles. Levels are laid out as values; the rules draw the art, so an edge, corner or
decoration tile is never placed by hand: write or generate a rule for it.

On a scene's layer, `explain` and `check` with `entity` ([Values and Tile Rules](#values-and-tile-rules)) read
the layer's own asset; `path` is not needed.

Preview first: a call returns the asset's summary, the touched groups' rules as the file holds them (with their `id`s),
`validation` and an image of a built-in sample solved by the edited rule layer, and writes nothing. Pass `output: true`
to write it (one undo step). `check: true` returns only `validation`: `verdict` PASS/WARN/FAIL, `problems` (FAIL: the
asset would not load or names a tile its tileset lacks) and `warnings` (`tileset_missing`, `empty_group`,
`shadowed_rule`, `no_rule_for_value`).

Edits run in this order; any error writes nothing:

| Field | Shape |
|---|---|
| `values` | `[{name, rename, color, group, collision: none\|solid\|sensor\|one_way or {kind: one_way, direction}, nav_area, remove}]`: a new name adds the value (numbers are given by the asset and never reused) |
| `layers` | `[{name, rename, tileset, outside: extend\|empty\|fail\|<value>, remove}]` |
| `groups` | `[{layer, name, rename, enabled, optional, color, move_to, remove}]`: `layer` may be left out when the asset has one |
| `rules` | a new rule: `{layer, group, ...the rule}`; an edit: `{id, ...the keys to change}` (null deletes a key; `layer`/`group` move it; `move_to` reorders; `remove: true`) |
| `template` | `{layer, group, name: blob_47\|blob_47_godot\|sides_16\|block_3x3, origin, value, outer}`: one group from a block of tiles whose top-left tile is `origin` (id, name or `[column, row]`); applying it again to its group keeps every rule's id and salt |
| `from_terrain_set` | `{layer, group, set, values: {terrain: value}, tileset}`: a blob or sides terrain set of the tileset as rules (terrains without a mapped value become values of their name) |
| `remap` | `{layer, group, name, values: {A: B}, shift: [columns, rows]}`: copies a group (or, without `group`, the rule layer) as `name` with values swapped and every tile moved in the sheet (rows count down the image) |

A rule (the file's shape): `pattern` rows of space-separated tokens, the top row first, an odd square of side 1 to 9
whose middle token is the cell being tiled: `.` ignore, `Name` the value, `!Name` not the value, `#Group` / `!#Group`
a value group, `*` any value, `_` empty. `tiles` lists alternatives (`52`, `"fern_a"` or `{"tile": 53, "weight": 0.25}`),
or `stamps` `[{tiles: [[10, 11], [22, 23]], anchor: [column, row]}]` (rows top first, anchor row 0 the bottom).
Optional: `stop` (default true: later rules add nothing to the cell), `mirror: x|y|xy`, `rotate`, `chance` (0-1),
`noise: {scale, octaves, seed, coverage}`, `every: {x, y, offset_x, offset_y}`, `checker: rows|columns`,
`offset: [x, y]` and `jitter: {x: [lo, hi], y: [lo, hi]}` in pixels, `alpha`, `outside`. The first rule of a layer draws
on top. A new rule gets its `id` and `salt` from the asset; deleting a value, group or rule layer that rules use fails
with `in_use` and its `counts` until `force: true`.

```json
{"tool": "edit_tile_rules", "path": "assets/Tilesets/cave.tilerules",
 "values": [{"name": "Solid", "collision": "solid"}], "layers": [{"name": "Walls", "tileset": "assets/Tilesets/cave.tileset"}],
 "template": {"name": "blob_47", "origin": 0, "value": "Solid", "group": "Ground"}}
```

## Checking a level: check_level

A level is done when `check_level` passes, not when it looks right in a screenshot. Run it after placing objects or
writing values (an `edit_tilemap` result that did either names the call in `next`), and before you report the level
finished. `entity` is a Level World, a Level or a Grid; without it the whole scene is checked. `only` narrows the
findings to the GameObjects the Scene view shows (`visible`: active and inside its camera's view) or to the selection
and its children (`selection`). The same tool is the Scene Check of any scene (Window > General > Scene Check).

| Rule | Finds | Status |
|---|---|---|
| `references` | a `required` script property left unset, a reference to a GameObject that no longer exists; a reference into another scene | FAIL; WARN |
| `fields` | an enum name its list lacks, a number outside `min`/`max` | FAIL |
| `bounds` | an object, value or tile outside its Level's rectangle; an object standing in a `solid` cell | WARN |
| `coverage` | a Rule layer's cells holding a value no rule draws (`no_tile_for_value`), tile ids its rules name that its tileset lacks (`missing_tile`) | WARN |
| `collision` | a Values layer with `solid` or `one_way` values and no Tilemap Collider 2D with source Values | FAIL |
| `seams` | side neighbours of a Level World whose touching edge cells disagree on `solid` (both sides' cells listed) | WARN |
| `limits` | more instances of a prefab in one Level than its placement block's `maxPerLevel` | FAIL |
| `missing_asset` | a GameObject holding a reference to an asset the project does not have (one finding per field) | FAIL |
| `stacked_duplicates` | a later copy of a GameObject: same parent, components, values and children, transform within `epsilon` (default 0.001: position and scale per axis, rotation in degrees x 0.01) | WARN |
| `zero_scale` | a zero axis of the local scale on something that draws, collides or has children | FAIL |
| `empty_objects` | a childless GameObject with only a Transform that no script or component references | WARN |
| `reachable` | each target `start` cannot reach, with the nearest cell it does reach | WARN |

`rules` picks a subset; by default every rule runs but `empty_objects` and `reachable`, which run only when named. Its `movement` is
`{mode: platformer|top_down, jump_height, jump_distance}` (default platformer, 3 rows, 4 columns), `start` defaults to
the object named Player (or of a `player` prefab), `targets` to every other object on its Grid. A platformer stands on
a cell above `solid` or `one_way`, walks to an adjacent one, and jumps up to `jump_height` rows and across up to
`jump_distance` columns when the column above it and the row at the jump's top are free of `solid`; top-down moves to
the four neighbours. It knows no ladders or moving platforms, so it only warns.

The result: `verdict` (the worst status), `rules` (each rule's status), `findings` (each `{id, rule, status, kind,
entity or layer and cells, message, fix, fixable, cant_fix}`; the same problem keeps its `id` from run to run) and
`next`. Fix FAIL findings first, then call it again until the verdict is PASS. From a shell,
`jasperengine-editor call check_level` exits 1 on a FAIL verdict.

**Fixes.** Some findings fix themselves: a dead reference is cleared, a number is clamped into its range, a later
stacked copy or an empty object is deleted, a zero scale axis is set to 1. A copy that something references, or one inside
a prefab instance, is not fixed: its `cant_fix` says what to do. `fix` takes finding ids, rule ids or
`"all"` and previews a `fix_plan` (and `not_fixable` with what a person must do); the same call with `output: true`
applies the plan as one undo step (`applied.undo_step`) and checks again. An id the current check does not have fails
and lists this check's ids: check again, then fix from its result. Fixes are refused while a scene plays.

## Importing maps: import_tilemap

`file` (`.tmj`, `.tmx`, `.ldtk`), `level` (one LDtk level), `scene`/`parent` or `prefab`, `tilesets_dir` (default
next to the map), `linked`, `levels` (`scene`, or `prefabs`: each Level a prefab beside the scene; not with
`linked`), `auto_layers` (`baked`, or `rules`: Rule layers of the generated Tile Rules; a linked import is
always baked), `prefabs` (`{identifier: prefab path}`). A preview by default: what it makes per kind (`levels`,
`worlds`, `tilesets`, `tile_rules`, `prefabs` with where each comes from, `files`) and `not_imported`, every item it
leaves out with its reason. `output: true` imports in one undo step (a job when large: `get_job`).

Mapping: an LDtk level becomes a Level (several under a Level World per LDtk world), its IntGrid layers Values
layers with their numbers and a `.tilerules` of their values, its auto-layer art baked tiles, its entities prefab
instances under Object Layers with their fields as script properties. An identifier's prefab is the `prefabs` map's,
else a project prefab of that name, else a generated prefab and Lua script (never written over). A Tiled map
becomes one Grid with its tile layers and Object Layers. Read `not_imported` before relying on the result.

A linked import's root has a `mapimport` component; what the file owns (cells, Level and object places, the
fields' properties) is refused with `locked_linked` until `mapimport.linked` is false. A Grid of an earlier import
(an `importSource` and no `mapimport` above it) keeps the old mapping until `upgrade: <grid>` with `output: true`.

## Recipes

Paint a lake with a water terrain, then read it back as an image:

```json
{"tool": "edit_tilemap", "create": {"name": "Lake"}, "tileset": "assets/Tilesets/overworld.tileset",
 "ops": [{"op": "terrain", "terrain": "Water", "from": [2, 2], "to": [10, 8]}]}
{"tool": "get_tilemap", "entity": "Lake", "include_terrain": true, "missing_tiles": true, "image": true, "scale": 2}
```

`edit_tileset {"path": "...", "check": true}` tells you whether every mask has a tile before you paint.
