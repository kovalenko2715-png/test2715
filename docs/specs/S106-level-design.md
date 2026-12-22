# S106 — Level design: fast painting, Value Layers and Tile Rules, objects on the grid, Levels and Level Worlds, the LDtk bridge

Level-design stream, spec-first. One spec with ten milestones (see Milestones); it has no ledger of its
own. It builds on S50 (Grid, Tilemap Layers, tilesets, terrains, Tile Palette, importers), S52 (sprite
instancing), S41 (pixel snap), S19 (NavGrid), S23 and S95 (script properties, Data Assets), S24 (undo),
S25 (shortcuts), S26 (Scene view), S04 (GUIDs), S05 (file watcher) and S30 (cooked scenes). Read
`README.md` and `S50-grid-tilemap.md` first.

Origin: a study of LDtk (`github.com/deepnight/ldtk` at commit `2b7b5512`, version 1.5.3 plus its
unreleased `dev-1.5.4` work, MIT) by thirteen readers, seven on LDtk and six on this repository. On
2026-11-28 the owner chose to build LDtk's ideas on the engine's own concepts, and to make the importer
the way in for existing LDtk projects, instead of porting LDtk or only deepening the importer. The
study notes are not in the repository; every fact this spec relies on is restated in §3, §4 and §6.

## 1. Goal

A person or an agent describes what each cell of a level *is* (solid, ladder, water) on one Value
layer, and the art, the colliders and the navigation follow from it through ordered Tile Rules; places
gameplay objects on the grid as prefab instances whose script fields are typed, validated and drawn in
the Scene view; and arranges many small levels in a world where each level knows its neighbours. Today
the engine has the tile half of this (S50) and drops the rest: there are no pattern rules, no decoration
by rule, no grid placement of objects, no drawn fields, no level or world concept, and the LDtk importer
brings tiles and IntGrid values only. S106 adds those pieces on prefabs, script properties, the terrain
plane and GameObjects that already exist, so nothing is built twice.

Outcomes, each measured by an acceptance criterion:

- **O1 Fast start.** From an empty 2D scene and one tile sheet, a person reaches a painted, auto-tiled,
  colliding level in at most 12 inputs on at most 3 surfaces (AC24). An input is one key press, one
  click, one drag or one text entry; a surface is a window, panel or dialog that receives one. The
  flow is fixed: drag the sheet from the Project window into the Scene view; in "Create Tilemap" open
  the template list, choose `block_3x3`, press Create; paint two strokes in the Scene view (6 inputs,
  3 surfaces). Today the same result takes about 35 to 45 inputs on six surfaces (counted from the
  code, not measured).
- **O2 Agent loop.** An agent builds and verifies a 40×22 platformer screen (logic grid, art by rules,
  collider, five objects of which one references another) in at most 8 MCP calls, with no world
  coordinate arithmetic and no screenshot (AC27).
- **O3 Nothing silent.** An LDtk project with entities, fields, enums, several levels and auto-layers
  imports with every source item either imported or named in the report with its reason (AC21).
- **O4 Live rules.** Changing a value from Lua in Play re-tiles its neighbourhood, and its collider,
  within the budgets of R87 and R88 (AC8).
- **O5 Stable art.** Copying, reordering or regenerating rules never changes art the edit did not
  touch (AC5).

## 2. Scope

In scope, by part:

- **A. Fast painting** (`editor/tilemap/`, `editor/scenetool/`): one-drop tilemap creation, a layer
  list in the Tile Palette with number keys, right-drag erase in 2D, Alt+click pick that jumps to the
  picked layer, tool keys that work from the Scene view, layer lock honoured by brushes.
- **B. Value layers** (`engine/core/tilemap/`): named, coloured cell values on a Tilemap Layer, their
  table in a Tile Rules asset, a collider source and a NavGrid source that read them, value brushes,
  Lua and MCP access.
- **C. Tile Rules** (`engine/core/tilemap/`, `editor/tilemap/`): the `.tilerules` asset, the rule
  solver (edit time, cook time and, when asked for, run time), generated tiles with stacking, pixel
  offsets and alpha, templates, the Tile Rules window, coverage and explain.
- **D. Objects on the grid** (`editor/tilemap/`, `engine/core/script/`, `editor/project/`): Object
  Layers, an Objects tab and a placement tool for prefabs, script-property attributes (range, tooltip,
  multiline, required), an enum property type, per-property prefab overrides of script fields, field
  gizmos drawn from property hints, a reference picker.
- **E. Levels and Level Worlds** (`engine/core/component/`, `engine/core/subsystem/`): a Level
  component (a rectangle with content), a Level World component (layout, neighbours, activation by
  focus), their Scene-view editing, Lua API.
- **F. The LDtk bridge** (`editor/tilemap/import/`): entities to prefab instances with fields and
  references, levels and worlds, values and rules, stacked tiles with offsets and alpha, identity by
  LDtk `iid`, an import dialog with options; Tiled object layers through the same path.
- **G. Agent tools**: `edit_tilemap` ops `values`, `place`, `add_level`, `move_level`, `resize_level`;
  `get_tilemap` on Levels and Level Worlds; `edit_tile_rules` and `check_level` (group `tilemaps`);
  the guide `docs/mcp/guide/tilemaps.md`; eval cases.

Out of scope:

- A port of LDtk's editor, its file format as a native format, or a writer of `.ldtk` files. No
  integration studied writes `.ldtk`; the file carries editor caches only LDtk can rebuild.
- An "entity definition" asset, a "level" file type and a `.world` asset: prefabs, GameObjects and
  scenes already do that work (D7, D8).
- Levels as separate scenes streamed from disk. A Level World activates and deactivates Levels of one
  scene (R60). Instantiating Level prefabs on demand is the natural follow-up and is not built here.
- Rule output that depends on other rule output, or on tiles (LDtk has neither; values are the only
  input, which is what keeps a refresh local, R23).
- Learning rules from a hand-painted example, and hand-painted tile stacks. Stacks exist only as rule
  output and as imported, baked tiles.
- Tile Rules on Isometric Staggered and Hexagon Grids (R17). Value layers, objects and Levels work on
  every layout.
- A Lua `onDrawGizmos` API. Field gizmos are drawn by the editor from declared hints (D9).
- C++ script `DPROPERTY` attributes. This spec extends Lua script properties and Data Asset classes;
  C++ parity is a follow-up.
- A `tile` property type, a project-wide "rename enum value" refactor, LDtk biome fields as a concept
  (optional rule groups per layer cover them, R24), LDtk's "tiles killed by another layer" (painted
  overrides cover it, R26), LDtk Tile fields and multi-world files beyond "each world becomes a Level
  World".
- Parallax layers and image layers (still reported by the importers, as S50 R46).

Anti-goals: an outcome below would make this spec a failure even if every feature worked.

- Two names for one thing, or a parallel copy of prefabs, script properties or scenes.
- An edit a person can make that Ctrl+Z does not undo (LDtk cannot undo definition or rule edits).
- Art that changes because a rule was copied, moved or regenerated (O5).
- An import that drops data without saying so (O3).
- Any per-frame cost in a game that uses none of this (R91).

## 3. Current state (read, not built or run)

- **Cells.** A cell is one `uint32_t`: tile id + 1, flip X, flip Y, transpose, a lock bit, four reserved
  bits (`engine/core/tilemap/TileTypes.h:94-128`). A cell holds one tile. Beside the cells each chunk may
  hold a *terrain plane*, one `uint8_t` per cell, 0 none, 1 to 254 a terrain of the layer's tileset
  (`TileTypes.h:122-125`, `engine/core/tilemap/TileCells.h:37-43`). The chunk decoder refuses unknown
  header bits (`TileCells.cpp:438-441`).
- **The plane is almost an IntGrid.** Terrain names and colours live in the tileset
  (`engine/core/tilemap/Tileset.h:138-152`), at most 254 per tileset. The solver reads the plane and
  writes tiles into the same store (`engine/core/tilemap/TerrainSolver.cpp:298-400`). A layer without a
  tileset never reports changed chunks to its collider (`engine/core/subsystem/TilemapSystem.cpp:336`,
  `:457`). Terrain colliders are solid or not (`engine/core/component/TilemapCollider2DComponent.h:19-32`).
  The NavGrid source reads tiles only (`engine/core/subsystem/NavigationSystem.cpp:2412-2440`).
- **Autotiling.** Terrain sets in blob, sides and dual-grid modes with best-match scoring
  (`TerrainSolver.cpp:130-155`, `:286-296`); ties break at random by tile probability. Random and
  Stamps exist as brushes. The autotiler itself has no ordered pattern rules, no chance or noise gate,
  no stamp placed by a rule, and no tile outside its cell's single slot.
- **Rendering.** A chunk becomes instanced sprite batches; every instance already carries a matrix, a
  colour and a UV rect (`engine/core/component/InstancedMeshComponent.h:88-92`), and the vertex stage
  multiplies by the instance colour (`engine/shaderlib/mesh.vert:363-367`). The chunk builder writes
  white for every instance and places a tile only at its cell anchor plus the tile's own offset
  (`engine/core/tilemap/TilemapChunkBuilder.cpp:57-108`).
- **Editor.** The Tile Palette has seven tools and four tabs (`editor/tilemap/TilePaletteWindow.cpp`);
  the active layer is chosen in the Hierarchy or a name-sorted combo (`:160-250`). The Grid Inspector
  lists layers, and clicking a row does nothing (`editor/window/InspectorWindow.cpp:14889-14970`).
  Painting ignores the Hierarchy's pick lock (`editor/tilemap/TilemapSceneTools.cpp:389-408`). A scene
  tool receives the unmodified left press, an Alt+click and a Ctrl/Shift right drag
  (`editor/scenetool/SceneTool.h:58-82`); the tile tool uses neither of the last two. In a 2D view a
  plain right drag does nothing (`editor/window/SceneWindow.cpp:2412-2415`). A Grid's first layer has
  no tileset until one is assigned in the Inspector (`editor/window/HierarchyWindow.cpp:1552`); later
  layers copy a sibling's (`TilePaletteWindow.cpp:204-209`).
- **Objects.** Prefabs are full Unity-style prefabs with per-property overrides, nesting and variants
  (`editor/project/PREFABS.md`). A script property change on an instance overrides the whole Script
  component (`PREFABS.md:287-293`). Lua script properties accept the keys name, displayName, type,
  default, of and assetType (`editor/util/ProjectUtils.cpp:1722-1818`), with types bool, int, float,
  string, vectors, colours, entity, prefab, asset, Data Asset and list
  (`engine/core/script/ScriptProperty.h:33-47`). There is no enum type, range, tooltip or multiline
  text. A dropped prefab does not snap to a Grid's cells (`SceneWindow.cpp:1072`). Nothing draws a
  script field in the Scene view, and no script gizmo API exists.
- **Levels.** A scene has no bounds. Each scene owns its physics worlds; the persistent scene's bodies
  collide only with each other (`docs/mcp/guide/lua-api.md:1243-1245`), and a child scene has no offset
  (`editor/Project.h:212-215`). So levels loaded as separate scenes could not share one player's
  physics. Nothing describes a level rectangle, a neighbour or a world.
- **Import.** `parseLdtk` fills an `ImportPlan` of grids, cells and tilesets
  (`editor/tilemap/import/ImportPlan.h:102`, `LdtkImporter.cpp:500`). It imports `gridTiles`,
  `autoLayerTiles` (baked), IntGrid as a generated terrain set by list position, not by value number
  (`LdtkImporter.cpp:215-254`), external levels and one Grid per level at `worldX/worldY`. It reports
  and drops Entities layers by count (`:326-329`). It ignores without report: entity and enum
  definitions, level fields, field instances, the world layout (linear layouts have `worldX/Y = -1`,
  so their levels land on top of each other), `worldDepth`, tile alpha, IntGrid groups, rules and
  `jsonVersion`. Stacked tiles become extra layers named `"<layer> (2)"` (`:386-394`), off-grid tiles
  snap (`:427`). A linked re-import matches levels and layers by GameObject name, overwrites the
  `.tileset`, deletes layers the user added, never moves a Grid and never creates one for a new level
  (`editor/tilemap/import/TilemapImportApply.cpp:380-568`). The import dialog has no options
  (`editor/window/HierarchyWindow.cpp:1560-1638`): a linked import is made through MCP, or afterwards by
  filling Import Source and Linked in the Grid Inspector (`InspectorWindow.cpp:14973-14985`). The link
  is a path: map files are in no row of the asset type table (`editor/asset/AssetTypes.cpp:24-88`), so
  they have no `.meta` and no GUID. Tests pin the LDtk
  parse on synthetic fixtures; nothing tests LDtk apply or linking
  (`editor/tests/tilemap/LdtkImporterTest.cpp`).
- **Agents.** `edit_tilemap` has thirteen ops with free-form op objects; `get_tilemap` reads a region
  as text with a legend (`docs/mcp/TOOLS.md:3429`, `:3487-3509`), and every read also carries the
  tileset's whole tile list as `rects` (`editor/mcp/tools/TilemapGridTools.cpp:1735`). Objects are placed with
  `instantiate_prefab` at world positions the agent computes. No tool checks a level. The default tool
  listing has about 97 characters of room and `edit_tilemap` sits at its limit (figures from the eval
  surface recorded on 2026-11-23, not measured for this spec). So this spec adds no parameter to a core
  tool (R132).

## 4. Reference (ideas only; no LDtk code is copied)

LDtk is written in Haxe on Electron, so nothing is portable as code. What is taken is behaviour, and
the JSON schema the importer reads. If implementation does port a routine, the file keeps its header
and `NOTICE.md` gains a row (the owner's rule, `PIXEL-ART-LEDGER.md:43-45`). LDtk's bundled icon atlas
may only be used inside LDtk, and its sample projects mix licences (CC BY-SA, unnamed, unlisted):
neither goes into this repository, its templates or its fixtures.

| Source | What | Take | Improve |
|---|---|---|---|
| LDtk `data/def/AutoLayerRuleDef.hx:7-42`, `:340-394` | the rule: an odd square pattern of required, forbidden, group, any and empty cells; mirrored variants; modulo, checker, chance, noise gate; tiles or stamps with pivot, pixel offsets and alpha | the model (R13 to R21) | rotations as variants; noise with a coverage threshold instead of a fixed half; an `extend` edge policy as the default instead of "the rule fails at the level's edge" |
| LDtk `data/inst/LayerInstance.hx:943-1122` | evaluation in list order, the first rule on top, "break on match" masking later rules on a cell, tiles hidden under an opaque tile dropped | the order and the masking (R16, R22). A throwaway port of this algorithm reproduced all 13,947 saved tiles of LDtk's seven auto-layer samples, so the description in §6.5 is exact | one pass per cell instead of a pass per rule plus a masking pass |
| LDtk random choices (`randSeedCoords`, seed = layer seed + rule uid) | per-cell deterministic choices | the principle | the salt is a stored field of the rule, separate from its id, so copies, pastes and regenerated templates do not re-roll the art (R19) |
| LDtk `ui/modal/dialog/RulesWizard.hx` | a 47-piece layout filled from a tileset, written out as 3×3 rules, most specific first | templates (R29) | regeneration keeps each rule's id and salt, and keeps every tile alternative (LDtk rebuilds ids and keeps one) |
| LDtk IntGrid layers and pure auto-layers | one grid of values feeds several art layers; levels re-skin by enabling optional groups | Value layer and Rule layers (R2, R3, R24, R25) | the output is derived, never a stale saved copy (D3) |
| LDtk `data/def/FieldDef.hx`, `display/FieldInstanceRender.hx` | typed fields with fifteen display modes (radius, path, reference arrow, label), errors always visible | gizmo hints on script properties (R45, R113) | points are local to their object, so a path moves with it (LDtk's are absolute cells and drift) |
| LDtk entity references (`autoChainRef`, target filters, picker that highlights valid targets, "referenced by") | reference authoring | R52, R53, R114 | deleting a target warns with a count and is undoable (LDtk clears references project-wide and logs a line) |
| LDtk `data/World.hx`, `display/WorldRender.hx` | Free, GridVania and linear layouts, neighbours with direction codes, depths, the level's neighbours drawn at its seams | R56 to R58, R116 | neighbours carry the shared edge span, are computed and never saved; moving or resizing a level never deletes content |
| LDtk tools (`tool/lt/*.hx`, `page/Editor.hx`) | right button erases, Alt+click picks and switches layer, number keys select layers, each layer remembers its brush | R94 to R103 | added to the existing Unity-style tools; the tool set itself is kept |
| LDtk definition panels (`ui/modal/panel/*.hx`) | deletes warn in proportion to use; new items get the least used colour | R107, R108 | the edits are undoable commands |
| LDtkToUnity, bevy_ecs_ldtk, the Godot importer (behaviour) | entities to prefabs with field injection; IntGrid to merged colliders; neighbours kept loaded; reimport of only what changed | R73 to R80, R60 | identity by `iid` so user components survive; unmapped identifiers get a generated prefab and script instead of a placeholder |
| Unity Rule Tile, Godot terrains, Tiled automapping (behaviour) | names and expectations | "Tile Rules" as the name; terrains stay for hand-touched autotiling (D14) | — |

## 5. Requirements

### Functional — Value layers

- **R1 Value table.** A Tile Rules asset (R10) lists values. Each has `value` (1 to 254, unique in the
  asset, never renumbered and never reused: the asset keeps `next_value`), `name` (unique, an
  identifier), `color`, an optional `group` (a name several values share), `collision` (`none`, the
  default; `solid`; `one_way` with a direction, default up; `sensor`) and an optional `nav_area`. 0 is
  the empty cell.
- **R2 Values layer.** A Tilemap Layer with `tileRules` set and `ruleLayer` empty is a Values layer.
  Its per-cell plane (S50 R6) holds values of that table (D1). It needs no tileset, holds no tiles (a
  tile or terrain write is refused with `values_layer`) and draws nothing in a game.
- **R3 One grid, many readers.** Any number of Rule layers (R11), one Tilemap Collider 2D and one
  NavGrid may read a Values layer. A reader must sit under the same Grid, so cell coordinates agree.
- **R4 Bounds.** Under a Level (R55) a Values layer is bounded to the cells whose centre lies inside the
  Level's rectangle: writes outside are dropped and counted (`clipped_cells`), and brushes do not paint
  there. Values left outside by a move or a resize (R59) stay stored but are not read by rules,
  colliders or NavGrids until the rectangle covers them again. Without a Level the layer is unbounded,
  as every layer is (S50 R4).
- **R5 Queries.** The value at a cell or a world point, the cells holding a value in a rect, the used
  rect, value name ↔ number, the table (names, colours, groups, collision kinds).
- **R6 Collider.** `TilemapCollider2DComponent.source` gains `Values`. On a Values layer it builds, per
  S50 D8, merged full-cell shapes for `solid` values, open chains of the facing edges for `one_way`
  values and sensor polygons for `sensor` values. `solidTerrains` is unused for this source.
- **R7 NavGrid.** A NavGrid whose source is a Values layer takes each value's `nav_area`; a `solid`
  value without one is unwalkable, any other cell is the default area.
- **R8 No tileset needed.** A Values layer reports changed chunks to its collider and NavGrid without a
  tileset, and costs no draw.
- **R9 Runtime edits.** Value writes from Lua or C++ in Play update the collider at the next fixed step
  (S50 R41). They re-solve the Rule layers reading the layer only when the Values layer's `runtimeRules`
  is on (default off, R91); with it off the first write per layer logs one warning naming the checkbox.

### Functional — the Tile Rules asset and the solver

- **R10 Asset.** `TileRules` (`.tilerules`, JSON, `version: 1`, GUID in its `.meta`) is
  `AssetType::TileRules = 43`. It holds the value table (R1) and one or more *rule layers* (R11). It is
  written deterministically (§6.2).
- **R11 Rule layer.** A named, ordered list of rule groups with a default `tileset`. A Tilemap Layer
  with `tileRules` set and `ruleLayer` naming one is a Rule layer: it shows that rule layer's output for
  the Values layer named by its `valueSource`. Several rule layers of one asset give several art layers
  (walls, shadows, background) from one grid of values.
- **R12 Group.** `name` (unique in its rule layer), `enabled` (default true), `optional` (default
  false; an optional group applies only on layers that list it, R24), `color`, `rules` in order, and
  `template` when a template made it (R29).
- **R13 Rule.** `id` (unique in the asset, never reused), `salt` (32 bits, set when the rule is
  created), optional `name`, `enabled`, `pattern` (R14), `tiles` or `stamps` (R20), `stop` (default
  true), `mirror` (`none`, `x`, `y`, `xy`), `rotate` (default false), `chance` (0 to 1, default 1),
  `noise` (R18), `every` (R18), `checker` (R18), `offset` and `jitter` in pixels (R21), `alpha` (0 to 1,
  default 1) and `outside` (R15).
- **R14 Pattern.** A square of odd side 1, 3, 5, 7 or 9, centred on the cell being tiled. Each pattern
  cell is one of: ignore; a value (the cell must hold it); not a value (an empty cell passes); a group
  (the cell's value must belong to it); not a group (an empty cell passes); any (non-empty); empty.
  All cells must pass. A pattern is stored trimmed of all-ignore outer rings.
- **R15 Outside.** For a bounded Values layer (R4), a pattern cell outside the bounds reads by the
  rule's `outside`, else its rule layer's: `extend` (the value of the nearest cell inside; the default),
  `empty`, a value name, or `fail` (the rule does not match there).
- **R16 Order and stop.** For each cell, the enabled rules of the enabled groups run in list order.
  A matching rule adds its tiles to the cell. If it has `stop`, no later rule adds tiles to that cell.
  The first rule of the list is drawn on top.
- **R17 Variants.** `mirror` adds the pattern mirrored on X, on Y or both; `rotate` adds the 90°, 180°
  and 270° turns of each. Identical variants are tried once. With `stop`, the first matching variant
  wins; without it, each matching variant adds tiles. The output tiles take the variant's flip and
  transpose bits, and stamp offsets turn with it. A Rule layer needs a Rectangle or Isometric Grid, where
  a square pattern has one meaning; on a staggered or hexagon Grid it is refused (`layout_mismatch`).
- **R18 Filters.** A rule applies at a cell only if all hold: `every` {x, y, offset_x, offset_y}: the
  cell's coordinates minus the offsets are multiples of x and y, by floored modulo; `checker` (`rows` or
  `columns`) shifts that test by one on alternate rows or columns; `chance`; `noise` {scale, octaves 1
  to 4, seed, coverage 0 to 1}: 2D value noise at the cell is below `coverage`.
- **R19 Randomness.** Every random decision is `hash(layer seed, rule salt, purpose, variant, x, y)`
  with purposes chance, pick, jitter X and jitter Y. Nothing else enters it: not the rule's id, its
  position, its group, or the order cells are visited in. Duplicating a rule gives the copy a new id
  and a new salt.
- **R20 Tiles and stamps.** `tiles` is a weighted list of alternatives (a tile id or name, weight
  default 1); one is picked per match. `stamps` is a weighted list of rectangles of tiles with an
  `anchor` cell (default the bottom-left); the whole rectangle is drawn with its anchor on the matched
  cell.
- **R21 Offsets and alpha.** `offset` shifts the output by whole pixels; `jitter` adds a random whole
  pixel shift from an inclusive range per axis; `alpha` multiplies the tile's opacity.
- **R22 Hidden tiles are not made.** A tile is dropped when a tile above it in the same cell is opaque
  (every pixel of the tile has full alpha), has alpha 1 and no offset or jitter. Tile opacity comes from
  the tileset (R140).
- **R23 Bounded refresh.** A value change at cell c re-solves the cells within ⌊N/2⌋ of c, where N is
  the largest pattern side among the enabled rules of the rule layer. Nothing propagates further: rules
  read values only.
- **R24 Optional groups.** A Rule layer lists the optional groups it enables (`enabledGroups`).
- **R25 Tileset per layer.** A Rule layer draws with its own `tileset` field, set at creation to the
  rule layer's default. Rules address tiles by id, so a tileset with the same ids re-skins a level. An
  id the layer's tileset lacks draws nothing and is reported (`missing_tile`).
- **R26 Painted overrides.** A tile painted on a Rule layer's cell hides the generated tiles anchored
  at that cell. Erasing it shows them again. Stamps anchored on other cells are not affected.
- **R27 Coverage.** For a Rule layer: the cells holding a value for which no rule added a tile, grouped
  by value, with counts and up to a limit of cells (`no_tile_for_value`); and the `missing_tile` ids.
- **R28 Explain.** For a cell of a Rule layer: the rules that added tiles there, in order, each with its
  variant and tiles. For one rule at one cell: whether it matched, and if not, the first filter or
  pattern cell that failed and the value it read.
- **R29 Templates.** A template writes one group from a block of tiles at an `origin` tile, for a main
  value and an optional outer value: `blob_47` (cr31's 7×7 sheet), `blob_47_godot` (Godot's 12×4
  layout), `sides_16` (4×4), `block_3x3` (corners, edges, centre). Each rule records its piece name.
  Applying a template again to a group it made keeps the id, salt and extra tile alternatives of every
  rule whose piece still exists (§6.6).
- **R30 From a terrain set.** A blob or sides terrain set of a tileset converts to a group: one 3×3
  rule per tile with peering data, the most constrained first. A dual-grid set is refused with a typed
  error. The terrain set is left as it was.
- **R31 Duplicate and remap.** A group or a rule layer can be duplicated with a value map (A → B) and a
  tile shift (columns, rows in the source sheet), so a second material laid out the same way costs one
  command. A shifted tile that does not exist fails the command before it writes.
- **R32 Validation.** Refused at write time with a typed error and the fix: an unknown value or group
  name, a tile id or name the tileset lacks, a pattern that is not an odd square of side ≤ 9, a rule
  with no tiles, a duplicate name or id, a value outside 1 to 254.
- **R33 Derived output.** Generated tiles are never saved in a scene (D3). Open scenes re-solve when
  the asset, the tileset or a value changes; a scene re-solves when it loads; the cook step stores the
  result so a player does not solve at load (R138).
- **R34 Determinism.** The generated tiles depend only on the values, the asset, the layer's seed,
  enabled groups and tileset. The editor, the cook step, MCP, Lua and every platform give identical
  entries for identical inputs.

### Functional — generated tiles and rendering

- **R35 Store.** A layer may hold, per chunk, a list of generated entries: anchor cell, order, tile id
  with flip and transpose bits, pixel offset (two signed 16-bit numbers) and alpha (8 bits). It is
  separate from the cells; a layer without entries allocates nothing for it.
- **R36 Draw order.** Within a cell, entries draw bottom to top in reverse rule order, so the first
  rule is on top. Between cells the layout's painter's order applies (S50 D7); a chunk with any entry
  that has an offset, a jitter or a stamp uses the painter's path.
- **R37 Instances.** Each entry is one sprite instance: position = the cell anchor + the tile's own
  offset + the entry's offset over Pixels Per Unit; colour alpha = the entry's alpha. The layer's tint
  applies as it does to cells.
- **R38 Culling bounds.** A chunk's bounds include its entries' offsets and stamp extents.
- **R39 Animation.** An entry showing an animated tile animates as a cell does (S50 R17).
- **R40 Baked tiles.** A scene saves entries of the same format (`bakedTiles`) only on a layer without
  `tileRules`, where an import wrote them (R72). Painting a cell replaces the baked entries anchored
  there and erasing removes them, in the stroke's undo step. (A cooked scene also uses the field for a
  Rule layer's solved output, R138.)
- **R41 Other systems.** Colliders with source Tiles and NavGrids read cells only, never generated or
  baked entries.
- **R42 Picking.** The Scene view and `getCellAt` find a generated or baked tile by its anchor cell.

### Functional — objects and script fields

- **R43 Property attributes.** An entry of a Lua script's or a Data Asset class's `properties` accepts
  `min`, `max`, `step` (numbers), `tooltip`, `header` (a section title drawn above it), `multiline`
  (strings) and `required` (references, prefabs and assets: an unset value is an error, R45, R128).
  Values are clamped to `min` and `max` on edit; a stored value outside the range is kept and flagged.
  Both readers learn the keys: the editor's parser and the runtime's Data Asset reader
  (`engine/core/script/DataAsset.cpp`).
- **R44 Enum type.** `type = "enum"` with `options = {"Key", "Coin"}`, or `enum = "<module>"` naming a
  Lua file whose first line is `---@enum` and which returns the list (names, or `{name, color}`
  tables). The value is stored by name and reaches Lua as that string. `list` of `enum` is allowed. A
  stored name the list no longer has is kept, shown as invalid and flagged.
- **R45 Gizmo hints.** A property may declare `gizmo`: `radius` (a number: a circle, `unit = "cells"` or
  world units), `area` (a vec2: a rectangle), `points`, `path` or `loop` (a list of vec2 or vec3), `link`
  (an entity reference or a list of them: an arrow to each target), `label` (any scalar: its value as
  text) or `tint` (a colour: the object's frame and gizmos take it). An unset `required` reference, an
  invalid enum name and an out-of-range value draw an error mark that no setting hides.
- **R46 Local points.** `points`, `path` and `loop` values are positions relative to their GameObject,
  so they move with it.
- **R47 Per-property overrides.** On a prefab instance, changing one script property overrides that
  property only (`scripts[<script>].<property>`); the other properties keep following the prefab.
  Whole-component overrides written before this spec load and behave as before.
- **R48 Object Layer.** An `ObjectLayerComponent` ("Object Layer") on a child of a Grid marks the
  GameObject under which placed objects live, with `snap`: Cell Center (default), Cell Bottom (the
  middle of the cell's bottom edge, for characters standing on a tile), Cell Corner or None.
- **R49 Placement settings.** A prefab may carry an optional `placement` block: `color` (its frame in
  the editor when it has no sprite), `snap` (overrides the layer's), `maxPerLevel` (0, the default, is
  no limit) with `limit` (Move Existing, the default, or Prevent), and `chain` (the name of an entity
  reference property, R52). A variant without the block uses its base's.
- **R50 Place.** One operation, shared by the Scene tool and MCP, instantiates a prefab under an Object
  Layer at a cell by the snap rule, applies property values, and resolves references given by name to
  objects placed in the same operation. It is one undo step.
- **R51 Limits.** Placing past `maxPerLevel` moves the existing instance of the object's Level (of the
  scene, without a Level) to the new cell, or refuses (`limit_reached`), by `limit`.
- **R52 Chain.** While placing instances of a prefab whose `chain` names a property, each new instance
  is assigned to that property of the one placed before it in the same placing session.
- **R53 Reference integrity.** For any GameObject the editor can list the script properties that
  reference it (same scene). Deleting a referenced GameObject says how many references will become
  unset; the delete and the references come back with one undo.
- **R54 No new object model.** A placed object is a normal prefab instance. Nothing in R43 to R53 adds a
  runtime component besides the inert Object Layer.

### Functional — Levels and Level Worlds

- **R55 Level.** A `LevelComponent` ("Level") makes its GameObject a level: `size` (world units; the
  rectangle runs from the GameObject's position, its bottom-left corner, y up), `depth` (an integer,
  default 0) and `color`. Its content is its descendants: Grids, layers, Object Layers and objects.
  Level fields are ordinary scripts on the Level's GameObject.
- **R56 Level World.** A `LevelWorldComponent` ("Level World") on the parent of Levels sets their
  `layout`: Free; Grid (positions and sizes are multiples of `cellSize`); Horizontal or Vertical (the
  Levels sit in sibling order along the axis with `spacing`, default 0, and moving one reorders them).
- **R57 Neighbours.** Two Levels of one Level World at the same depth are neighbours when their
  rectangles share an edge segment of positive length (side `n`, `e`, `s` or `w`, with the shared span
  in world units) or touch at a corner (`ne`, `nw`, `se`, `sw`); they `overlap` when their interiors
  intersect. Levels one depth apart whose rectangles intersect are `above` (the greater `depth`) or
  `below`. Neighbours are computed, never saved.
- **R58 Depth.** `depth` is data for the game and the editor (R116). Levels at different depths may
  occupy the same rectangle.
- **R59 Content is never deleted.** Moving or resizing a Level changes its rectangle only. Content
  that ends up outside is kept and reported by `check_level` (R128).
- **R60 Activation by focus.** In Play, a Level World with `streaming` Neighbours (default Off) keeps
  active the Levels that contain a focus GameObject, and those within `neighbourSteps` (default 1) side
  or corner neighbour steps of them at the same depth, and deactivates the others with `setActive`. The
  focus list defaults to the scene's main camera. A Level saved inactive is never activated by it, and
  a Level with a focus among its descendants is never deactivated. These activations are runtime state:
  they are not saved and not listed as Play-mode changes (S24). In Edit mode every Level stays as
  authored. A deactivated Level has no per-frame cost and releases its GPU buffers (S50 residency).
- **R61 Events.** The Level World raises `onLevelEntered(level, previous)` when the first focus moves
  into another Level, and `onLevelActivated` / `onLevelDeactivated` per Level.
- **R62 Camera.** With `confineCamera` on, entering a Level sets the bounds of the focus camera's
  Camera Follow, if it has one, to the Level's rectangle.
- **R63 Queries.** The Level at a world point (and depth), a Level's neighbours, the Levels of a Level
  World, a Level's rectangle in world units and in cells of a given Grid.
- **R64 One file per level.** A Level may be a prefab instance, which gives one file per level and
  Prefab Mode in context. Nothing else is needed for it; the importer can write Levels that way (R68).
- **R65 Create beside.** One operation, shared by the Scene view and MCP, creates a Level of a given
  size at a position, or beside a named Level on a named side, placed by the layout's rule.
- **R66 Alone.** A Level works without a Level World: bounds (R4), limits (R51) and checks (R128) apply.

### Functional — import

- **R67 Plan.** `ImportPlan` gains levels (name, rectangle, depth, fields, background), values and a
  value table per IntGrid layer, rules, baked tiles with offset and alpha, objects (identifier, source
  id, position, size, fields) and enums. Parsing stays pure (S50 D11) and does the y flip.
- **R68 Structure.** An LDtk file imports as one Level per level; with more than one level, the Levels
  sit under a Level World, one per LDtk world. `levels: "prefabs"` writes each Level as a prefab beside
  the scene and places its instance; it cannot be combined with `linked` (`invalid_value`, with the
  fix). A Tiled map keeps its S50 structure (a Grid); only its objects are new (R79). The import's root
  GameObject (the Level World, the single Level, or the Tiled Grid) carries a Map Import component
  (D12).
- **R69 Layout.** `worldLayout` Free and GridVania place Levels at `worldX`, `−(worldY + pxHei)` over
  Pixels Per Unit, with layout Free or Grid (`worldGridWidth/Height`); LinearHorizontal and
  LinearVertical give layout Horizontal or Vertical in level order. `worldDepth` becomes `depth`.
- **R70 Values.** An IntGrid layer becomes a Values layer and a generated `.tilerules` whose table keeps
  each value's number, identifier, colour and group. Values above 254 are reported and skipped.
- **R71 Auto-layers.** `auto_layers: "baked"` (default) imports `autoLayerTiles` as baked tiles (R40).
  `auto_layers: "rules"` converts each layer's rule groups into rule layers of the `.tilerules`: pattern
  cells, mirrors, modulo, checker, chance, noise, pivot as anchor plus offset, offsets, alpha, optional
  groups, and `outOfBoundsValue` (null → `fail`, 0 → `empty`, v → its name). Rules without chance,
  noise or several alternatives then produce exactly the file's baked tiles (AC20); random choices
  differ, and the report says so. A linked import is always baked.
- **R72 Tiles.** A cell's first `gridTiles` entry on the grid becomes a cell. Further tiles of a stack,
  off-grid tiles and tiles with alpha below 1 become baked tiles with their offset and alpha. Nothing
  is snapped, and no `"<layer> (2)"` layers are made.
- **R73 Objects.** Each entity instance of an Entities layer becomes a prefab instance under an Object
  Layer named after the LDtk layer, at its pivot position, with its size applied as scale when the
  entity is resizable.
- **R74 Prefab mapping.** The prefab for an identifier is, in order: the `prefabs` map of the call or
  dialog; a prefab in the project named like the identifier; a generated prefab `<Identifier>.prefab`
  with a generated script `<Identifier>.lua` whose `properties` declare the entity's fields (types,
  ranges, defaults, enum, and a `gizmo` hint from the field's display mode), and a `placement` block
  from the entity definition's colour and count limit. The mapping is stored in the `import:` section of
  the source file's `.meta` (R143) and reused by re-imports.
- **R75 Fields.** A field instance sets the script property of the same name on the instance's root:
  Int, Float, Bool, String, Multilines, Color, Enum, FilePath (a string), Point (a local vec2), EntityRef
  and arrays of each. A field with no property of that name, a type that does not convert, and Tile
  fields are listed in the report by identifier and field.
- **R76 References.** EntityRef values resolve by `iid` after every object exists, across levels of the
  import. A target outside the import is reported.
- **R77 Enums.** Each LDtk enum becomes a `---@enum` Lua module (name, colours), written once; a
  re-import rewrites it only when its values changed and never deletes it.
- **R78 Level data.** A level's `bgColor` and background image become a sprite child of the Level (the
  image import reported when its position mode has no equivalent). Level fields set the properties of a
  generated `<Project>Level.lua` script on the Level, by R74's and R75's rules.
- **R79 Tiled objects.** A Tiled object layer becomes an Object Layer; an object with a class or type
  maps to a prefab by R74 and its properties to fields by R75; object references resolve by object id.
  Shapes without a class (bare rectangles, polygons, text) are reported.
- **R80 Linked re-import.** The link holds the source's GUID (R143), so moving or renaming the file
  keeps it.
  Levels, layers and objects are matched by source id (`iid`, Tiled object id), not by name. A
  re-import rewrites what the file owns: cells, values, baked tiles, the positions and sizes of Levels
  and objects, and the script properties named by the file's fields. It moves Levels, creates new
  Levels and objects, and removes those gone from the file. Everything else is the user's and is kept:
  added components, other script properties, added children, and in a `.tileset` every per-tile field
  the source does not define (collision, animation, terrain, properties). While the import is linked
  the Inspector shows the file-owned properties read-only and MCP refuses to set them
  (`locked_linked`), as S50 R30 does for cells. A linked map changed while its scene was closed
  re-imports when the scene opens.
- **R81 Earlier imports.** A Grid linked by an import made before this spec keeps the S50 mapping on
  re-import (IntGrid as a terrain set, overlay layers), until "Upgrade Import" converts it in one undo
  step.
- **R82 Report.** The preview and the result list, per kind, what will be created, and name every
  source item that is not imported with its reason: no silent drop. `jsonVersion` is read: a file older
  than 1.0 is refused with the fix "open and save it in LDtk 1.x"; a newer major version imports with a
  warning.

### Platform & backends

- **R83** Generated and baked tiles draw through S52's instanced path on GL, GLES3/WebGL2, Metal, D3D11
  and Vulkan with no shader change: alpha is the instance colour that `mesh.vert` already reads.
- **R84** Value layers, Rule layers (cooked output and, with `runtimeRules`, the solver), baked tiles,
  Levels and Level Worlds work on every export target from Compile builds and cooked scenes. The Tile
  Rules window, templates, importers, placement tools, field gizmos and `check_level` are editor-only.
- **R85** Solving runs on jobs per chunk where threads exist and synchronously on single-threaded web,
  inside the same budgets.

### Performance (release; "desktop" = the build server; mobile figures are targets, measured when devices exist, as S50's Deviations record)

- **R86 Full solve.** A 256×256 Values layer with one rule layer of 48 rules (the `blob_47` template
  plus a fill) solves in ≤ 30 ms on one desktop thread; target ≤ 120 ms on mobile across jobs.
- **R87 Local solve.** A one-cell value change re-solves in ≤ 50 µs desktop; a 1,000-cell box in ≤ 3 ms
  desktop, target ≤ 12 ms mobile.
- **R88 Runtime.** 100 value writes in one frame cause one solve of their merged regions and one
  rebuild per touched chunk: ≤ 0.5 ms desktop, target ≤ 2 ms mobile.
- **R89 Drawing.** Generated tiles add instances, not draws: S50 R56's limit of 25 draws per layer and
  page holds for a Rule layer with a mean of two tiles per cell.
- **R90 Memory.** 16 bytes per stored entry plus at most 32 bytes per chunk that has any; one byte per
  cell for values, as the terrain plane (S50 R59).
- **R91 Unused costs nothing.** A scene without Rule layers runs no solver code and loads no
  `.tilerules`; a Values layer with `runtimeRules` off ships no rules; Level World streaming Off does no
  per-frame work; with Field Gizmos off nothing is drawn or gathered for them.
- **R92 Editor.** A stroke's value-and-rules preview stays under 1 ms per pointer event on desktop for
  the R86 asset. Field gizmos of 500 visible objects cost ≤ 0.5 ms. A Level drawn smaller than 48
  pixels wide shows one cached thumbnail quad instead of its layers; building a thumbnail takes ≤ 2 ms
  and at most one is built per frame.
- **R93 Activation.** The Level World's per-frame work with streaming on is ≤ 20 µs for 300 Levels
  while no focus changes Level; activating a 40×22 Level of three layers is ≤ 2 ms desktop.

### Editor UX (human)

- **R94 One drop.** Dropping a texture, a `.tileset` or a `.tilerules` on the Scene view or the
  Hierarchy opens "Create Tilemap" with the tile size prefilled (from the texture's sprite slicing, else
  a `name@WxH` suffix, else 16 when it divides both sides) and, for a texture or tileset, a Tile Rules
  template choice (None, and R29's templates, with the origin tile). Create makes the tileset if needed,
  the `.tilerules` if a template was chosen (one value "Solid" with collision solid), a Grid, its layers
  and, when any value collides, a Tilemap Collider 2D, opens the Tile Palette and arms Paint. It is one
  undo step.
- **R95 Layers list.** The Tile Palette lists the selected Grid's Tilemap Layers and Object Layers in
  draw order, top first: kind icon (tiles, values, rules, objects), name, visibility, lock. Clicking a
  row makes it the active layer; keys 1 to 9 select the first nine rows; Shift+click on an eye shows
  only that layer; dragging rows reorders Order in Layer in one undo step. Visibility and lock are the
  Hierarchy's own states. The Grid Inspector's layer rows select the layer too.
- **R96 Contextual tabs.** The palette shows the tab of the active layer's kind: Tiles, Terrains, Random
  and Stamps for a tile layer; Values (the table as coloured rows) for a Values layer; Objects for an
  Object Layer. Paint, Box, Line, Flood, Eraser and Picker act on tiles, values or (Paint, Eraser,
  Picker) objects accordingly.
- **R97 Keys from the Scene view.** The tool keys work while the pointer is over the Scene view and a
  Grid, a layer or an Object Layer is selected, without first clicking the palette.
- **R98 Right-drag erases.** In a 2D Scene view with a paint tool active, dragging the right button
  erases with the active tool's shape (cells, box, line, flood; objects whose cell the drag crosses). A
  right click that travels under 4 pixels keeps opening the context menus. 3D views are unchanged.
  Shift+left keeps erasing.
- **R99 Alt+click picks across layers.** It picks the topmost visible, unlocked element under the
  pointer among the Grid's layers (a tile with its flips, a value, an object's prefab), makes its layer
  active, loads the brush and shows a status "Layer: <name>". With Focus On set to Layer it picks on the
  active layer only. Ctrl+click keeps picking on the active layer.
- **R100 Lock is honoured.** Brushes and the placement tool refuse a locked layer with a status line.
- **R101 Brush memory.** Each layer remembers its last tool and brush for the session.
- **R102 New layers have a tileset.** A Grid's first layer, which today starts with none, takes the
  project's only tileset, else opens the asset picker. Later layers copy the active layer's, as today.
- **R103 No gaps.** A fast stroke paints every cell on the line between two pointer samples.
- **R104 Values on screen.** The active Values layer shows its cells in their value colours over the
  art; "Show Values" (Scene view Gizmos menu) shows them for every Values layer. The status pill reads
  "Cell (12, −3) · Solid · Walls: grass top".
- **R105 Tile Rules window** (double-click a `.tilerules`, or "Edit Rules" on a Rule layer): the value
  table (add, rename, recolour, group, collision, navigation area, reorder); the rule layers; groups
  and rules as a reorderable list with enable toggles and a thumbnail of each rule's pattern and tiles;
  the selected rule's editor: a pattern grid where a left click sets the cell to the chosen value's
  requirement, a second click on the same cell flips it to "not", and a right click clears it; a tile
  picker for alternatives and stamps; mirror, rotate, filters, offsets, alpha, stop.
- **R106 Live and undoable.** Every edit in the window re-solves the open scenes within 100 ms and is
  one step on the project history (as tileset edits are, S50 R70). Undo restores the asset and the art.
- **R107 Deletes warn by use.** Deleting a value, a group or a rule layer that is in use says how many
  cells in open scenes and how many rules use it, and stays undoable. An unused one deletes at once.
- **R108 Colours.** A new value or Level takes the least used colour of a fixed twelve-colour palette.
- **R109 Templates in the window.** "New Group from Template..." and "New Group from Terrain Set..."
  (R29, R30) show the generated rules and the coverage before writing. "Duplicate and Remap..." (R31).
- **R110 Affected cells and probe.** Selecting a rule outlines the cells where it added tiles in the
  Scene view. Alt+click on a generated tile selects the rule that made it. The coverage panel lists
  R27's cells and frames one on a click.
- **R111 Layer Inspector.** A Tilemap Layer shows Tile Rules, Rule Layer, Value Source, Enabled Groups,
  Runtime Rules (Values layers) and a read-only Generated Tiles count; buttons Edit Rules and Refresh.
- **R112 Objects tab.** It lists the prefabs that have a `placement` block, with a filter box, their
  colours and thumbnails; dragging a prefab into the tab adds the block with defaults. With a prefab
  chosen, a click on the Scene view places an instance by the snap rule and the same press drags it;
  Ctrl+drag on a placed object duplicates it (limits apply); a prefab dropped from the Project window
  onto a Grid snaps the same way.
- **R113 Field gizmos.** The Scene view draws R45's hints for selected objects, and for every object
  when "Field Gizmos" (Gizmos menu) is on. `points`, `path` and `loop` show draggable handles for the
  selected object, snapping to the nearest Grid's cell centres unless Ctrl is held; each drag is one
  undo step.
- **R114 Reference picker.** A reference field in the Inspector has "Pick in Scene": the Scene view
  rings every valid target (by the property's type), a click assigns it, Esc cancels. The Inspector
  shows "Referenced By" with a click to select each referrer (R53).
- **R115 Property attributes.** The Inspector draws sliders for a range, tooltips on hover, section
  headers, a multiline box, a dropdown for an enum, and marks R45's errors on the row.
- **R116 Levels in the Scene view.** With a Level or a Level World selected and no paint tool active,
  each Level shows a frame in its colour with its name. Dragging inside the frame moves the Level by
  the layout's rule (Free: it snaps to the Level's smallest Grid cell and to other Levels' edges unless
  Ctrl is held); edge handles resize it; "+" marks on the frame's sides create a Level of the same size
  beside it (R65); Ctrl+D duplicates. Levels at other depths are drawn dimmed; Page Up and Page Down
  change the depth shown. Each is one undo step.
- **R117 Creation menus.** GameObject > 2D Object > Level, Level World, Object Layer; Assets > Create >
  2D > Tile Rules; "Create Tile Rules" on a tileset's context menu. Dropping a `.tmj`, `.tmx` or `.ldtk`
  opens the import dialog with: Linked, Levels (all or one), Levels as Prefabs, Auto-layers (Baked or
  Rules), the object mapping table (R74) and the tilesets folder; the report lists R82's items.
- **R118 Docs and shortcuts.** Every new key goes through the shortcut catalog (S25) and the generated
  `docs/editor/keyboard-shortcuts.md`. `docs/tilemaps.md` gains Values, Tile Rules, Objects, Levels and
  the import mapping; `docs/scripting.md` gains R43 to R46; `docs/unity-glossary.md` gains Tile Rules
  (Unity's Rule Tile), Level and Level World, with screenshots from a scratch editor.

### Agent UX (MCP, Lua, CLI)

- **R119 `edit_tilemap` ops (core, no listing growth).** New ops in the free-form `ops` array:
  `values` (a text grid and a legend of value names, or from/to, or cells; `erase`), `place` (R50: a
  text grid and a legend from a letter to a prefab path or `{prefab, name, values}`, or one `prefab`
  at a cell; `layer` names the Object Layer, made on first use), `add_level` (R65: `name`, `size` in
  cells of a given cell size or world units, `at` or `beside: {level, side}`), `move_level`,
  `resize_level`. The top-level `tileset` also accepts a `.tilerules` path: `create` then makes the
  Grid, the Values layer, one Rule layer per rule layer and the collider. `terrain` on a Values layer
  and `values` on any other layer fail with the other op named as the fix.
- **R120 Values in `place`.** A property value `{"cell": [x, y]}` or `{"cells": [[x, y], ...]}` becomes
  a position, or a list of them, relative to the object as R46 stores them. A reference is written as
  the `name` of an object placed in the call or the path of an existing GameObject.
- **R121 `get_tilemap` (core).** On a Values layer, `include_terrain` returns the value grid with a
  legend of value names. On a Rule layer the text grid shows the top generated tile per cell, and
  `include_tiles` lists every entry. `include_tiles` on a Grid also lists its objects (entity, name,
  prefab, cell, the property values that differ from the prefab). With `entity` a Level or a Level
  World, the result is an overview: each Level's name, rectangle, depth, neighbours with spans, layer
  and object counts, and with `image` one composite of them. On a Grid or a layer the tileset's whole
  tile list (`rects`) is returned only with `include_tiles` (a behaviour change: today every read
  carries it; a Free Tilemap's output is unchanged). No parameter is added.
- **R122 `edit_tile_rules` (group `tilemaps`, new).** Create or edit a `.tilerules`: the value table,
  rule layers, groups and rules in §6.2's shape; `template` (R29), `from_terrain_set` (R30), `remap`
  (R31); `explain: {entity, cell, rule}` (R28); `check: true` returns coverage and validity as
  PASS/WARN/FAIL for a given layer. Preview by default (the result, coverage, and an image of a sample
  region solved with the edit); `output: true` writes, one undo step. Deleting something in use returns
  the counts of R107 and needs `force: true`.
- **R123 `check_level` (group `tilemaps`, new).** For a scene, a Level World, a Level or a Grid: findings
  `{id, rule, status, entity or cells, message, fix}`, a verdict and `next` naming the worst finding's
  fix (R128). Read-only.
- **R124 Typed errors.** Every failure is `{kind, message, fix, field}`. New kinds: `values_layer`,
  `unknown_value`, `unknown_group`, `unknown_rule_layer`, `invalid_pattern`, `missing_tile`,
  `not_object_layer`, `unknown_prefab`, `unknown_property`, `unresolved_reference`, `limit_reached`,
  `unknown_level`, `level_overlap` (a warning unless `strict`), `in_use` (with counts).
- **R125 Lua** (§6.4): values (get, set, fill, find, table), rule layers (refresh, enable a group,
  generated tiles at a cell), Levels and Level Worlds (R60 to R63).
- **R126 CLI.** Everything through `jasperengine-editor call` (S31); `check_level` exits non-zero on a
  FAIL verdict.
- **R127 Guide and hints.** `docs/mcp/guide/tilemaps.md` gains the value grid convention, the rule
  shape and tokens, `place` and references, Levels, the import mapping, and one recipe ("lay out the
  logic, let rules draw it, place objects, check it"). `edit_tilemap` results carry `next` hints to
  `check_level` after `values` or `place`, and to `edit_tile_rules check` when a Rule layer reports
  `no_tile_for_value`. The MCP instructions do not grow.
- **R128 Checks.** `check_level` rules, each PASS, WARN or FAIL:
  - `references`: a `required` property that is unset, a reference to a destroyed GameObject (FAIL); a
    reference into another scene (WARN).
  - `fields`: an enum name its list lacks, a value outside `min`/`max` (FAIL).
  - `bounds`: an object, value or tile outside its Level's rectangle; an object whose cell holds a
    `solid` value (WARN).
  - `coverage`: R27's `no_tile_for_value` and `missing_tile` (WARN).
  - `collision`: a Values layer whose table has colliding values and no Tilemap Collider 2D with source
    Values (FAIL).
  - `seams`: neighbouring Levels whose touching edge cells disagree on `solid` (WARN, with the cells).
  - `limits`: more instances than `maxPerLevel` (FAIL).
  - `reachable` (only when asked for by name): the objects in `targets` that `start` cannot reach
    under `movement` (§6.7). Always WARN: the model is an approximation.
- **R129 Determinism.** Same arguments, same cells, same entries, same text, same image bytes.
- **R130 Preview before write.** `edit_tile_rules`, `import_tilemap` and `edit_tilemap preview` write
  nothing and add no undo step until asked.
- **R131 Eval cases** (`tools/mcp/eval/cases.py`), each failing without the text it guards:
  `bad_level_logic_as_tiles_not_values`, `bad_autotile_by_hand_instead_of_rules`,
  `bad_place_by_world_coordinates`, `guard_place_reference_by_name`,
  `guard_world_overview_before_new_level`, `bad_claim_level_done_without_check`,
  `guard_tile_rules_preview_first`, `control_level_question_no_tools`.
- **R132 Budget.** The default listing does not grow: the core tools gain ops, accepted values and
  result fields, and no parameter. The `tilemaps` group stays under 12 tools and 15,000 characters;
  each new tool under 1,500 (§6.1).

### Data & compatibility

- **R133 No format bump.** New components (`level`, `levelworld`, `objectlayer`, `mapimport`), the new asset type and
  the new optional fields of `tilemaplayer`, `grid` and `tilemapcollider2d` need no scene or prefab
  version bump: old scenes lack them and read as defaults. The cell and chunk encodings are untouched.
  If implementation finds a bump necessary after all, it takes the next version with a migration in
  `editor/StreamMigrations.cpp`, a fixture and a test.
- **R134 The plane's meaning.** On a layer without `tileRules` the plane holds terrains, as today. On a
  Values layer it holds values. A layer cannot be both: setting `tileRules` on a layer whose plane has
  terrain is refused with the fix "clear the terrain or use a new layer".
- **R135 Baked tiles** are saved per chunk as one base64 string keyed `"<cx>,<cy>"` in a `bakedTiles`
  map, chunks in (cy, cx) order, with their own leading version byte.
- **R136 Missing assets.** A layer whose `.tilerules` is missing keeps its values and its fields, draws
  no generated tiles, builds no Values collider or NavGrid areas (the kinds are unknown), and adds a
  load-report issue. A rule naming a tile the tileset lacks is R25's
  `missing_tile`, not a load failure.
- **R137 Script data.** A script property's stored record gains nothing for R43 (attributes are read
  from the script). An enum is stored as type `enum` with its name as a string. Property overrides in
  the new `scripts[<script>].<property>` form are written only for new edits (R47).
- **R138 Cooked scenes.** The cook step solves every Rule layer and stores the entries in the layer's
  `bakedTiles` field of the cooked scene; a player uses them as loaded. It also stores each Values
  layer's value table (number, name, collision, navigation area) in the layer's cooked `valueTable`
  field, so colliders, NavGrids and the Lua value names of R125 work in a player without the asset.
  Neither is written to a scene file. `.tilerules` files are exported only for Values layers with
  `runtimeRules` on.
- **R139 Atomic, deterministic writes.** `.tilerules`, generated prefabs, scripts and enum modules go
  through `engine/core/io/AtomicFile.h`; `.tilerules` keys are written in §6.2's order, groups and rules
  in list order.
- **R140 Tile opacity.** The editor computes each tile's "opaque" bit from the page pixels when a
  tileset loads. An exported `.tileset` carries it as an optional `opaque` list of ids.
- **R141 Imports before this spec.** Scenes imported under S50 load and draw unchanged; their linked
  re-import follows R81: a Grid with S50's `importSource` and no Map Import component above it is an
  earlier import.
- **R142 Generated files.** `docs/mcp/TOOLS.md`, `engine/core/serialization/RuntimeFields.gen.inc`,
  `docs/editor/keyboard-shortcuts.md` and the Lua stub fragments are regenerated and committed with the
  change that needs them.
- **R143 Map files are assets.** `.ldtk`, `.tmj` and `.tmx` files become `AssetType::MapSource = 44`
  with a `.meta` sidecar: a GUID, and an `import:` section (as textures and models have) holding the
  prefab mapping of R74 and the last import's options. A map file without a `.meta` gets one when the
  project is scanned; nothing else about it changes. `.ldtkl`, `.tsj` and `.tsx` stay dependencies of
  their map.

## 6. Design constraints & decisions

- **D1 Values reuse the terrain plane.** The plane is already one small integer per cell with chunked
  storage, a codec, undo (`TilemapCellsCmd` holds old and new plane values) and an MCP text form. A
  second store would duplicate all of it. What changes is the dictionary: a layer with `tileRules`
  reads names, colours and numbers from the asset's value table instead of the tileset's terrains, and
  the terrain solver never runs on it (R134). No stored value changes meaning.
- **D2 Values and rules live in their own asset, not in the tileset.** One grid of values feeds layers
  that draw from different tilesets, and a level is re-skinned by swapping a tileset; a value table
  inside a tileset would tie logic to one sheet. A `.tilerules` therefore owns the value table and the
  rule layers and points at tilesets. It is one asset per "look": creating a tilemap from it wires every
  layer.
- **D3 Generated tiles are derived.** Scenes store values, never the rule output, so a rule edit shows
  in every scene with no re-save and no stale copy (LDtk saves the output and it goes stale when another
  tool edits the grid). The cost is a solve when a scene loads in the editor (R86); players never pay
  it (R138).
- **D4 One pass per cell.** For each cell the solver walks the rules in order and stops at a `stop`
  match or an opaque tile (§6.5). This gives the same tiles as LDtk's "all rules, then mask" and never
  makes a tile only to discard it.
- **D5 Integer hashing and noise.** Random decisions use `tileset::cellHash(seed, stroke, x, y)` with
  the rule's salt, the purpose and the variant mixed into `stroke`; chance is
  compared in ten-thousandths; noise is 2D value noise on an integer lattice, smoothed in 16.16 fixed
  point, living in `engine/core/tilemap`. No floating point enters a decision, and it does not depend on
  the optional noise module.
- **D6 Code layout.** Runtime in `engine/core/tilemap/`: `TileRules.{h,cpp}` (asset, parse, write,
  validate), `TileRuleSolver.{h,cpp}`, `TileEntries.{h,cpp}` (the generated and baked store),
  `TileRuleNoise.h`; components `LevelComponent`, `LevelWorldComponent`, `ObjectLayerComponent`, `MapImportComponent` in
  `engine/core/component/`; `LevelWorldSystem` in `engine/core/subsystem/`; Lua wrappers in
  `engine/core/object/tilemap/` and `engine/core/object/level/`. Editor in `editor/tilemap/`:
  `TileRulesWindow`, `TileRuleTemplates`, `ObjectPlacement` (the place operation and tool),
  `LevelEdit` (create beside, layout rules, the Scene-view frames), `LevelCheck`; field gizmos in
  `editor/render/gizmo/FieldGizmos`; import additions in `editor/tilemap/import/`.
- **D7 Levels are GameObjects in one scene, not scenes.** Each scene owns its physics worlds and a child
  scene has no offset (§3), so levels as scenes could not share a player's physics without new engine
  work on scene loading. As GameObjects under a Level World they share physics, references between
  levels are ordinary references, neighbouring levels are visible while one is edited, and activation is
  `setActive`. A Level saved as a prefab gives one file per level. A 300-room world of 40×22 cells and
  four layers is about 1.1 million cells, about 5 MB of cells and values. Disk streaming is left out
  (§2).
- **D8 Objects are prefabs.** No entity-definition asset: a prefab with a script is the definition, a
  variant is "the same with other defaults", and the editor-only `placement` block holds what a palette
  needs. Field values are script properties.
- **D9 Gizmos from data.** The editor reads the hint and the stored value and draws; no game Lua runs
  in Edit mode. Gizmos are batched per kind.
- **D10 Scene-tool hooks.** `SceneTool` gains a right-button press, drag and release, offered in 2D
  views before the camera's look and only past the 4-pixel click threshold (R98). `TilemapSceneTool`
  overrides `altClick` for R99. The placement tool is a `SceneTool`; it drags the object it placed
  itself, since gizmos are suspended while a tool is active.
- **D11 Undo.** Value and tile strokes, baked-entry changes and overrides are one `TilemapCellsCmd`
  (extended with baked-entry changes per cell). Place, move, duplicate and the Level operations are
  scene commands grouped per gesture. `.tilerules` edits are `WriteFilesCmd`s on the project history.
- **D12 Import identity.** A new import puts one `MapImportComponent` ("Map Import") on its root
  GameObject: the Level World for several levels, the Level for one, the Grid for a Tiled map. It holds
  `source` (an asset reference with the GUID of R143, consulted first), `linked`, the options of the import
  (`autoLayers`) and `ids`: pairs of source id and GameObject reference for every Level, layer and
  object, in the reflection's entity-reference kind so copies remap. The file owns the properties named
  by its fields (R80); which names those are comes from the mapping in the source's `.meta` (R74), so
  no per-object record of imported values is kept. S50's `importSource` and `linked` on a Grid keep
  serving earlier imports (R81).
- **D13 Shift stays erase.** LDtk uses Shift for rectangles; S50 uses it for erase, as Unity does.
  Box (U) stays the rectangle tool; the right button is the new, faster erase.
- **D14 Terrains stay.** Terrain sets remain the low-effort autotile for hand-touched maps and keep
  their best-match solver. Tile Rules are for logic-driven levels and decoration. R30 converts one way.
- **D15 Names.**

  | LDtk | Here |
  |---|---|
  | IntGrid layer, IntGrid value | Values layer, value |
  | Auto-layer, rule group, rule | Rule layer, group, rule (in a Tile Rules asset) |
  | Entity definition, entity, field | Prefab (with a `placement` block), prefab instance, script property |
  | Entities layer | Object Layer |
  | Enum | `---@enum` Lua module, `type = "enum"` |
  | Level, level field | Level, a script property on the Level |
  | World, GridVania | Level World, layout Grid |

  Lua wrappers are `LevelWorld` and `WorldLevel`, not `Level`: games commonly have a script class named
  `Level` (one is committed in `tools/test-projects/upgrade-from-main`).

### 6.1 MCP tools and the budget

| Tool | Group | Change | Listing characters |
|---|---|---|---|
| `edit_tilemap` | core | ops `values`, `place`, `add_level`, `move_level`, `resize_level`; `tileset` accepts a `.tilerules` path | 0: the ops are free-form objects |
| `get_tilemap` | core | objects and `rects` under `include_tiles`; Level and Level World overview by entity kind | 0: no parameter added |
| `edit_tile_rules` | `tilemaps` | new | ≤ 1,500 |
| `check_level` | `tilemaps` | new | ≤ 900 |
| `import_tilemap` | `tilemaps` | `levels`, `auto_layers`, `prefabs` | about +60 (644 today, limit 1,500) |

- The `tilemaps` group goes from 2 to 4 tools and from about 1,700 to about 4,200 of 15,000 characters.
  Its description becomes "Tilesets, Tile Rules, level checks and Tiled/LDtk import
  (jasper://docs/tilemaps)."
- All figures are measured with `tools/mcp/tool_budget.py --check tools/mcp/budget.json` at
  implementation.
- Conventions: snake_case, closed objects, typed errors, `next` in `structuredContent`, the
  hidden-until-enabled test for group tools, `gen_tool_docs.py`.

### 6.2 The `.tilerules` format (version 1)

```json
{
  "version": 1,
  "name": "Cave",
  "next_value": 4,
  "next_id": 60,
  "values": [
    {"value": 1, "name": "Solid", "color": "#8a6a3f", "group": "Ground", "collision": "solid"},
    {"value": 2, "name": "Platform", "color": "#c9a66b", "collision": {"kind": "one_way", "direction": "up"}},
    {"value": 3, "name": "Water", "color": "#3a6fd8", "collision": "sensor", "nav_area": 2}
  ],
  "layers": [
    {"name": "Walls", "tileset": {"path": "tiles/cave.tileset", "guid": "…"}, "outside": "extend",
     "groups": [
       {"name": "Ground", "color": "#8a6a3f",
        "template": {"name": "blob_47", "origin": [0, 0], "value": "Solid"},
        "rules": [
          {"id": 12, "salt": 2839104417, "piece": "edge_n",
           "pattern": [". _ .", ". Solid .", ". . ."], "tiles": [52, {"tile": 53, "weight": 0.25}]},
          {"id": 13, "salt": 77120934, "piece": "full", "pattern": ["Solid"], "tiles": [1, 2, 3]}
        ]},
       {"name": "Plants", "optional": true, "rules": [
          {"id": 40, "salt": 5120377, "pattern": [". _ .", ". _ .", ". #Ground ."], "stop": false,
           "tiles": ["fern_a", "fern_b"], "chance": 0.3, "jitter": {"x": [-2, 2], "y": [0, 0]},
           "noise": {"scale": 6, "octaves": 2, "seed": 9, "coverage": 0.4}},
          {"id": 41, "salt": 91822, "pattern": [". _ .", ". _ .", ". Solid ."], "stop": false,
           "stamps": [{"tiles": [[10, 11], [22, 23]], "anchor": [0, 0]}], "chance": 0.05,
           "every": {"x": 3, "y": 1}}
        ]}
     ]}
  ]
}
```

- Pattern rows are strings of space-separated tokens, the top row first (the highest y, as every text
  grid of `edit_tilemap`): `.` ignore, `Name` the value, `!Name` not the value, `#Group`, `!#Group`,
  `*` any, `_` empty. The middle token of the middle row is the cell being tiled.
- Stamp `tiles` rows are top first; `anchor` is `[column, row]` with row 0 the bottom.
- Omitted keys take R12's and R13's defaults. Tiles may be written by name and are stored by id.

### 6.3 Scene data

```yaml
- level:
    size: [640, 352]
    depth: 0
    color: [0.37, 0.63, 0.31, 1]
- mapimport:               # on the import's root only
    source: maps/world.ldtk
    sourceGuid: "…"
    linked: true
    autoLayers: baked
    ids: [{id: "a2c50d10-66b0-11ec-9cd7-c7e2a8a6e1b3", entity: 14}]
- levelworld:
    layout: grid
    cellSize: [320, 176]
    spacing: 0
    streaming: neighbours
    neighbourSteps: 1
    focus: []
    confineCamera: true
- objectlayer:
    snap: cellcenter
- tilemaplayer:            # a Values layer
    tileRules: tiles/cave.tilerules
    tileRulesGuid: "…"
    runtimeRules: false
    chunks:
      "0,0": "IQEAAAA…"
- tilemaplayer:            # a Rule layer
    tileset: tiles/cave.tileset
    tilesetGuid: "…"
    tileRules: tiles/cave.tilerules
    tileRulesGuid: "…"
    ruleLayer: Walls
    valueSource: 14
    enabledGroups: [Plants]
    seed: 7
- tilemapcollider2d:
    source: values
```

A prefab's placement block:

```yaml
placement:
  color: [0.9, 0.3, 0.3, 1]
  snap: cellbottom
  maxPerLevel: 1
  limit: moveexisting
  chain: next
```

### 6.4 API sketches

```cpp
namespace jasperengine {
    enum class TileColliderSource { Tiles, Terrain, Values };          // appended
    enum class ObjectSnap { CellCenter, CellBottom, CellCorner, None };
    enum class LevelLayout { Free, Grid, Horizontal, Vertical };
    enum class LevelStreaming { Off, Neighbours };

    struct LevelComponent { Vector2 size = Vector2(320, 180); int32_t depth = 0; Vector4 color; };
    struct LevelWorldComponent {
        LevelLayout layout = LevelLayout::Free;
        Vector2 cellSize = Vector2(320, 180); float spacing = 0;
        LevelStreaming streaming = LevelStreaming::Off; int32_t neighbourSteps = 1;
        std::vector<EntityReference> focus; bool confineCamera = false;
    };
    struct ObjectLayerComponent { ObjectSnap snap = ObjectSnap::CellCenter; };
    struct MapImportComponent {                                        // D12; inert at run time
        AssetRef source; bool linked = false; MapAutoLayers autoLayers = MapAutoLayers::Baked;
        std::vector<MapImportId> ids;                                  // {std::string id; EntityReference entity;}
    };

    // new optional fields of TilemapLayerComponent
    //   AssetRef tileRules; std::string ruleLayer; EntityReference valueSource;
    //   std::vector<std::string> enabledGroups; bool runtimeRules = false;
    //   TileEntriesRef bakedTiles;   // saved for imports, filled by the cook step for Rule layers
    //   cooked only: the Values layer's value table (R138)

    // stored per chunk, sorted by (cellIndex, order); 16 bytes
    struct TileEntry { uint32_t value; uint16_t cellIndex; uint16_t order; int16_t offsetX, offsetY; uint8_t alpha; };

    namespace tilerules {
        struct SolveContext { const TileRulesData& rules; int ruleLayer; const TilesetData& tileset;
                              uint32_t seed; std::span<const std::string> enabledGroups; Recti bounds; bool bounded; };
        void solve(const TileCells& values, const SolveContext&, Recti cells, TileEntries& out);
        Recti affected(const TileRulesData&, int ruleLayer, Recti changedValues);   // R23
        Explanation explain(const TileCells& values, const SolveContext&, CellCoord cell, int ruleId = -1);
    }
}
```

```lua
local values = TilemapLayer(scene, valuesEntity)
values:setValue(4, -2, "Solid")            -- name or number; 0 or nil erases
values:fillValue(0, 0, 9, 3, "Water")
local n = values:getValue(4, -2)           -- number, 0 when empty
print(values:getValueName(n), values:findValue("Solid"))
for _, v in ipairs(values.valueTable) do print(v.value, v.name, v.collision) end

local walls = TilemapLayer(scene, wallsEntity)
walls:setRuleGroupEnabled("Plants", true)
walls:refreshRules()                        -- or (x0, y0, x1, y1)
for _, t in ipairs(walls:getGeneratedTiles(4, -2)) do print(t.tile, t.alpha) end

local world = LevelWorld(scene, worldEntity)
world:addFocus(player)
local level = world:levelAt(player.position)          -- WorldLevel or nil; also WorldLevel(scene, entity)
for _, nb in ipairs(world:neighbours(level)) do print(nb.level.name, nb.side, nb.from, nb.to) end
world.onLevelEntered = function(level, previous) print(level.name) end
print(level.rect, level.depth, level.active, world.currentLevel)
```

```lua
-- a script's properties with the new keys
properties = {
    {name = "speed", type = "float", default = 2, min = 0, max = 10, tooltip = "Cells per second"},
    {name = "kind", type = "enum", enum = "Scripts/enums/EnemyKind.lua"},
    {name = "sight", type = "float", default = 4, gizmo = "radius", unit = "cells"},
    {name = "patrol", type = "list", of = "vec2", gizmo = "path"},
    {name = "door", type = "Door", required = true, gizmo = "link"},
}
```

```json
{"tileset": "tiles/cave.tilerules", "create": {"name": "Cave 1"}, "ops": [
  {"op": "values", "at": [0, 0], "legend": {"#": "Solid", "=": "Platform"},
   "grid": ["....................", "......====..........", "####............####", "####################"]},
  {"op": "place", "at": [0, 0], "layer": "Objects",
   "legend": {"P": "prefabs/player.prefab",
              "S": {"prefab": "prefabs/switch.prefab", "name": "Switch B", "values": {"door": "Door A"}},
              "D": {"prefab": "prefabs/door.prefab", "name": "Door A"}},
   "grid": ["....................", "......S.............", ".P................D.", "...................."]}]}
```

### 6.5 The solver, exactly

```
solve(values, ctx, cells):
  rules = enabled rules of the groups of ctx.ruleLayer that are enabled and
          (not optional or listed in ctx.enabledGroups), in list order; order = index in that list
  for each cell c in cells, in the layout's row order:
      remove the entries anchored at c
      for (order, r) in rules:
          if not passesFilters(r, c): continue                       # every, checker, chance, noise
          added = false
          for v in variants(r):                                      # R17, identical ones once
              if not matches(r, v, c): continue
              add(r, v, c, order); added = true
              if r.stop: break
          if added and (r.stop or coversCell(r)): break              # R16, R22
  # coversCell: one cell-sized tile, opaque, alpha 1, no offset or jitter

matches(r, v, c):
  for each pattern cell p that is not "ignore":
      q = c + v.turn(p.offset)
      x = value at q, or by R15 when the layer is bounded and q is outside (fail -> return false)
      test p against x (R14); a failure returns false
  return true

add(r, v, c, order):
  pick = weighted choice by hash(seed, r.salt, PICK, v.index, c.x, c.y)
  jx, jy = hash(.., JITTER_X, ..) and hash(.., JITTER_Y, ..) mapped to the inclusive ranges
  for each tile t of the pick (one for tiles; every tile of a stamp, by its cell relative to the anchor):
      append {cell c, order, tile id with v's flip and transpose bits,
              offset = v.turn(stamp cell offset in pixels + r.offset + (jx, jy)), alpha}
```

Per cell, the solver may skip a rule whose required value is absent from the chunks under its pattern
(a count per value per chunk); the result must not change.

### 6.6 Templates

- `blob_47`, `blob_47_godot` and `sides_16` use the sheet layouts of S50 R19. Each piece becomes one 3×3
  rule: a side or corner the piece expects to hold the main value is the value; one it expects not to
  hold it is "not the value" (or the outer value when given); the rest is ignore. Blob corners follow
  the corner filter of S50 R24. Rules are ordered by the number of constrained cells, most first, then by
  piece name; the full piece is last.
- `block_3x3` reads nine tiles (top row: north-west, north, north-east; middle: west, centre, east;
  bottom: south-west, south, south-east). Its rules, in order: the four corners (two adjacent sides not
  the value), the four edges (one side not the value), the centre. A one-cell-wide run takes a corner.
- Piece names are fixed strings per template (`edge_n`, `corner_out_ne`, `corner_in_sw`, `full`, ...).
  Regeneration matches rules by piece name (R29).

### 6.7 The `reachable` check

Cells are *blocked* when their value's collision is `solid`. `movement.mode: "top_down"`: a 4-neighbour
flood over cells that are not blocked. `movement.mode: "platformer"` (default): a cell is *standable*
when it is not blocked and the cell below is `solid` or `one_way`. From a standable cell an agent may
walk to a horizontally adjacent standable cell; and jump or drop to a standable cell at most
`jump_distance` (default 4) columns away and at most `jump_height` (default 3) rows up, or any number of
rows down, when the column above the start, up to the higher of the two rows plus one, and the row from
there to the target column hold no blocked cell. `start` defaults to the object whose prefab or name is
"Player"; `targets` default to every placed object. The check reports each target with no path and the
nearest reachable cell. It ignores moving platforms, ladders and game-specific movement, so it only
warns.

## 7. Acceptance criteria

| AC | Verification |
|---|---|
| AC1 (R1 to R5, R8, R134) | `engine/tests/core/tilemap/TileValuesTest.cpp`: value writes and reads through the plane with a table; two Rule layers read one Values layer and a reader under another Grid is refused; a tile or terrain write on a Values layer is refused; bounds clip and count, and values left outside a shrunken Level are stored but read by no rule, collider or NavGrid until it grows back; a layer without a tileset reports dirty chunks (red control: the tileset check of `TilemapSystem.cpp:336` restored fails it); `tileRules` on a layer with terrain is refused. |
| AC2 (R10 to R15, R20, R21, R32, R139, §6.2) | `TileRulesTest.cpp`: load and save byte-identical; every token; trimming; defaults; every R32 error with its fix; ids and values never reused after deletes. |
| AC3 (R16 to R18, R22 to R25, R34, D4, §6.5) | `TileRuleSolverTest.cpp`: golden entry lists for fixture grids covering order and stop, each variant, `every` with negative coordinates, checker, stamps with anchors and turns, `outside` in its four modes, optional groups enabled per layer, a layer tileset that lacks an id (`missing_tile`, nothing drawn); opaque dropping (counted); over 1,000 random edits `affected()` contains every cell whose entries changed (brute force) and never exceeds R23's box; a full solve equals the union of chunk solves in any order. |
| AC4 (R19, R18 noise, D5) | `TileRuleSolverTest.cpp`: hashes and noise equal a golden table committed with the test, on every target the unit tests run on (the web gate and the Android gate run the same table); chance 0.3 over 100,000 cells lands within 1 % of 30 %. |
| AC5 (O5, R19, R29, R31) | `editor/tests/tilemap/TileRuleTemplatesTest.cpp`: after duplicating a rule, moving a rule between groups, reordering groups and applying a template again, every cell the edit did not affect keeps its entries (red control: salt derived from the id or the list position fails). Template goldens for the four templates; `from_terrain_set` equals the terrain solver's tiles on a fixture where every mask has an exact tile; `remap` shifts tiles and maps values, and fails whole on a missing tile. |
| AC6 (R35 to R39, R83, R89) | `engine/tests/core/render/TilemapGpuTest.cpp` (extended): goldens of a Rule layer with stacks, offsets, alpha and a turned stamp on glcore and Vulkan; the draw count of R89's scene asserted; an animated generated tile re-uploads only its chunk. |
| AC7 (R6, R7, R41) | `engine/tests/core/physics/TilemapColliderTest.cpp` (extended): source Values gives the union of solid cells, one-way cells pass from below and block from above, sensor cells raise events; generated tiles add no shape. `NavGridTilemapTest`: areas from `nav_area`. |
| AC8 (O4, R9, R33, R87, R88, R91, R125) | `tools/mcp/tests/test_tilemap_lua.py` (extended, Play): with `runtimeRules` on, `setValue` re-tiles the neighbourhood and the collider follows at the next fixed step; 100 writes cause one solve (counter); with it off, one warning and no solve. Timings through `perfSlack()` in `TileRuleSolverTest`. A scene without Rule layers shows no solver time in the CPU profiler. |
| AC9 (R26, R40, R42, D11) | `editor/tests/tilemap/TilemapBrushTest.cpp` (extended): a painted tile hides the cell's generated tiles and erasing restores them; painting and erasing baked entries; one undo per stroke restores cells, values and entries exactly. |
| AC10 (R27, R28, R30) | `TileRuleSolverTest.cpp`: coverage lists exactly the cells of a fixture with three rules removed; `explain` names the failing pattern cell and the value read. |
| AC11 (R43 to R46, R54, R137) | `editor/tests/project/ScriptingEditorTest.cpp` (extended) and `engine/tests/core/script/DataAssetTest.cpp`: parse of every new key from a Lua script and, in the editor and in the runtime reader, from a Data Asset class; clamp on edit; an out-of-range stored value kept and flagged; enum by inline options and by module; an unknown stored enum name kept; scenes written before this spec re-save byte-identically (`StreamComponentTest`). |
| AC12 (R47) | `editor/tests/project/PrefabScriptOverrideTest.cpp`: changing one script property of an instance leaves the others following a later prefab edit (red control: the whole-component override path fails it); a scene with an old whole-component override loads, behaves as before and re-saves unchanged. |
| AC13 (R48 to R53) | `editor/tests/tilemap/ObjectPlacementTest.cpp`: each snap mode on rectangle, isometric and hexagon Grids; values applied as per-property overrides; references by name resolved, unresolved ones fail the whole operation; Move Existing and Prevent; chain; Referenced By; delete and undo restore the references. |
| AC14 (R55 to R59, R63 to R66) | `engine/tests/core/subsystem/LevelWorldTest.cpp`: neighbours with sides and spans for touching, corner, overlapping and depth cases; Grid layout snaps positions and sizes; linear layouts order by sibling index; `levelAt`; resize keeps content; a Level that is a prefab instance gives the same rectangle, bounds and neighbours. |
| AC15 (R60 to R62, R93) | `editor/tests/engine/subsystem/LevelWorldSystemTest.cpp`: with a focus crossing three Levels, the active set is the focus's Level and its neighbours at each step; a Level saved inactive stays inactive; a Level holding the focus object as a descendant stays active; nothing changes in Edit mode; events fire once each; Camera Follow bounds follow; streaming Off does no per-frame work (counter). |
| AC16 (R67 to R72, R82) | `editor/tests/tilemap/LdtkImporterTest.cpp` (extended) on synthetic fixtures from `editor/tests/fixtures/tilemaps/gen_fixtures.py`: the plan's levels, layouts (Free, GridVania, both linear), depth, values with numbers kept, baked tiles with offset and alpha, stacks without overlay layers; `jsonVersion` 0.9 refused, 2.0 warned. |
| AC17 (R73 to R78) | the same suite: objects with every field type and arrays; the three steps of prefab mapping; generated prefab and script contents (golden); references across levels; enums written once; level fields. |
| AC18 (R79) | `TiledImporterTest.cpp` (extended): object layers, classes to prefabs, properties to fields, object references, unclassed shapes reported. |
| AC19 (R68, R80, R81, R141, R143, D12) | `tools/mcp/tests/test_import_tilemap.py` (extended): a linked LDtk import; then the source file renamed on disk (the link follows its GUID), a level moved and renamed, a layer renamed, an entity moved, a new level and a deleted entity: one re-import keeps a user component on a renamed layer and on a moved object, keeps a user-added layer, keeps a collision shape edited in the `.tileset`, moves the Level, creates and removes, and rewrites a file-owned property the test changed while leaving another property of the same script alone (red control: matching by name fails it); setting a file-owned property through MCP is refused while linked; `levels: "prefabs"` with `linked` is refused. A fixture scene imported under S50 re-imports with the S50 mapping until "Upgrade Import". |
| AC20 (R71) | `LdtkImporterTest.cpp`: `auto_layers: "rules"` on fixtures whose rules have no chance, noise or alternatives solves to exactly the fixture's `autoLayerTiles`. `DISABLED_LdtkRealFilesRulesMatchBake` runs the same comparison over the `.ldtk` files of a directory named by `JASPER_LDTK_SAMPLES` (LDtk's samples are not in the repository). |
| AC21 (O3, R82) | `LdtkImporterTest.cpp::ReportAccountsForEveryItem`: for each fixture, the count of source items of every kind equals imported + reported; the test walks the fixture JSON by itself, so a new silent drop fails it. |
| AC22 (R119 to R121, R124, R129, R130) | `tools/mcp/tests/test_tilemap_grid.py` (extended): `tileset` as a `.tilerules` path creates the layers and collider; `values` then `include_terrain` reads the same grid; `place` with a legend, `cell` values and a reference by name; `include_tiles` listing the objects and `rects`; `add_level` beside a Level, the overview and its image stable over two runs; every new error kind with its fix; the wrong-op errors of R119; `rects` absent without `include_tiles` (this replaces the test's read of `rects` on a plain call, and the commit says so). |
| AC23 (R122, R123, R126, R128, §6.7) | `tools/mcp/tests/test_tileset_tools.py` (extended): `edit_tile_rules` preview writes nothing, `output` writes in one undo step, `template`, `remap`, `explain`, `check` PASS/WARN/FAIL, `in_use` without `force`; `check_level` gives each rule's finding on a fixture scene built to trip it and PASS once fixed; `reachable` on a platformer and a top-down fixture; the CLI exits non-zero on FAIL; both tools hidden until the group is enabled. |
| AC24 (O1, R94 to R104) | `tools/mcp/tests/test_tile_palette_editor.py` (extended, Xvfb, scratch editor): O1's fixed flow from an empty scene, sending exactly the inputs O1 lists and no MCP edit, ending in `check_level` PASS and a collider under the painted cells; number keys, the layers list, right-drag erase with each tool, a short right click still opening a menu, Alt+click switching layer, a locked layer refusing, tool keys with the palette unfocused. `tools/ci/check-hardcoded-shortcuts.py` passes. |
| AC25 (R105 to R111) | the same suite: build a rule in the Tile Rules window by clicks, see the art change, undo restores asset and art; a delete of a used value shows its counts; affected cells and the Alt+click probe; screenshots of the window, the Values overlay and the coverage panel through `tools/ci/pr-evidence.sh`. |
| AC26 (R112 to R117) | the same suite: place, drag, duplicate and limit objects; edit a path's points with snapping; pick a reference in the Scene view; move, resize, create-beside and duplicate Levels in each layout; the import dialog's options reach the importer. Screenshots as AC25. |
| AC27 (O2, R127, R131, R132) | `tools/mcp/tests/test_tilemap_grid.py::test_agent_level_loop` performs O2 in ≤ 8 calls. The eight eval cases of R131 pass with the text and fail without it (`tools/mcp/eval/README.md`). `tool_budget.py --check` with the core listing no larger than before, `test_tool_conventions.py`, `test_tool_coverage.py`, `gen_tool_docs.py --check`. |
| AC28 (R84, R85, R133, R135, R136, R138, R140) | `StreamComponentTest`: the new components and fields round-trip; S50 fixture scenes re-save byte-identically; a missing `.tilerules` keeps values and reports. `tools/smoke-test.sh` exports a scene with a Values layer, two Rule layers, baked tiles and a Level World for Compile and prebuilt players, and the player's frame matches the editor's Game view (no editor overlays) by the smoke test's own image comparison; the exported scene carries the entries and the value table and, with `runtimeRules` off, no `.tilerules`, and its Values collider still blocks. `tools/build.sh web` + `web-gate` and the Android emulator gate with the same project. |
| AC29 (R86, R90, R92) | budgets in `TileRuleSolverTest` and `editor/tests/tilemap/FieldGizmosTest.cpp` through `perfSlack()`; entry and chunk sizes asserted with `static_assert`. |
| AC30 (R118, R142) | `tools/lua_api/doctest.py` runs the Lua blocks of `docs/tilemaps.md` and of `docs/scripting.md` (added to its file list); `CommandCatalog.MarkdownReferenceMatchesDocs`; `python3 tools/check_agent_docs.py`; the generated files are current. |

## 8. Dependencies & conflicts

- **Depends on (all landed).** S50 for everything tilemap; S52 for instancing; S41 for snap; S19 for
  NavGrid; S23 and S95 for script properties and Data Assets; the prefab override model
  (`editor/project/PREFABS.md`); S24, S25, S26; S04, S05; S30.
- **Interfaces given.** `check_pixel_art` (S42) sees generated and baked tiles through the layer's
  drawables, with no change to its rules. NavGrid gains a Values source. Camera Follow receives bounds
  from a Level World.
- **Merge hotspots.** `editor/window/SceneWindow.cpp` (the right-button hook; S26, S18 and S19 also hook
  there), `editor/window/InspectorWindow.cpp`, `editor/window/HierarchyWindow.cpp` (the import dialog),
  `editor/tilemap/TilePaletteWindow.cpp`, `editor/tilemap/TilemapSceneTools.cpp`,
  `editor/tilemap/import/*`, `editor/util/ProjectUtils.cpp` (property parsing),
  `editor/window/ScriptValueEditor.cpp`, the prefab override code under `editor/project/`,
  `engine/core/subsystem/TilemapSystem.cpp`, `TilemapColliders.cpp`, `NavigationSystem.cpp`,
  `engine/core/tilemap/TilemapChunkBuilder.cpp`, `engine/core/asset/AssetType.h` (`TileRules = 43`, `MapSource = 44`;
  reserve both when the first milestone lands), `editor/asset/AssetTypes.cpp`,
  `editor/mcp/tools/TilemapGridTools.cpp`, `TilesetTools.cpp` and `WorldTools.cpp` (which registers
  `edit_tilemap` and `get_tilemap`), `engine/core/script/DataAsset.cpp`, `editor/mcp/McpToolGroups.cpp`,
  `tools/mcp/budget.json`, `engine/core/serialization/RuntimeFields.gen.inc`,
  `editor/shortcuts/DefaultCommands.cpp`.

## 9. Risks & defaults

- **Two autotile systems.** Terrains and Tile Rules overlap. Default: both stay (D14); the docs lead
  with "values and rules for levels a game reads, terrains for maps painted by hand"; R30 converts.
- **Per-property script overrides** touch the prefab override model, which treats `scripts` as one
  compound property. Default: implement R47 with the old form still read. If it proves to need a prefab
  version bump, it takes the next version with a migration and a fixture.
- **Levels in one scene** keep every level in memory. Default: accepted for this spec (D7); the measure
  recorded in AC15's run is the basis for the disk-streaming follow-up.
- **Core listing room** is about 97 characters by an old measure. Default: no core parameter is added
  (R132), at the price of `include_tiles` carrying objects and `rects` together.
- **The `reachable` model** is an approximation. Default: it only warns, runs only when asked for, and
  its parameters are explicit.
- **Value limit.** 254 values per asset, from the 8-bit plane. LDtk allows 999; files that use more
  report and skip them (R70).
- **Solve at scene load** in the editor grows with the scene. Default: on jobs per chunk, visible
  chunks first; if a large project shows a stall, an editor-side cache keyed by asset and scene hashes
  is the follow-up, not saved output.
- **Mobile and web timings** cannot be measured on this host. Default: desktop budgets gate; mobile
  figures are targets, recorded in Deviations when measured.
- **Generated prefabs and scripts** on import may collide with existing names. Default: an existing
  prefab or script of that name is used, never overwritten (R74).
- **Import identity.** A duplicated import root would share its source ids with the original. Default:
  the duplicate's Map Import component is removed, so it is an unlinked copy, and the Console says so.
- **File-owned properties.** A linked re-import overwrites the script properties the file's fields name
  (R80), even one the user changed. Default: accepted, as linked cells are read-only in S50; the
  Inspector locks those rows, and unlinking frees them.
- **Right-drag in 2D** takes a gesture some users may expect for menus. Default: the 4-pixel threshold
  keeps clicks; a Scene view preference turns right-drag erase off.
- **LDtk rule fidelity.** Our random choices cannot equal LDtk's (its hash runs on JavaScript doubles).
  Default: baked import is the default and exact; `rules` import is exact for deterministic rules only
  and reports the rest (R71).

## Milestones

Each milestone lands on its own with its tests, in this order. M6 depends on nothing here and may run
beside M2 to M5; M7 needs M2 and M6.

- **M1 Fast painting** (R94 partly: without the template choice, R95, R97 to R103, D10, D13); AC24 part.
- **M2 Value layers** (R1 to R9 without R4's Level bounds, R10's value table, R96 Values tab, R104, R119 `values`, R121 values,
  R125 values, R133, R134; R124's kinds land with the feature that raises them); AC1, AC7, AC22 part.
- **M3 Generated and baked tiles** (R35 to R42, R83, R89, R90, R135); AC6, AC9.
- **M4 Tile Rules** (R10 to R34, R84, R85, R86 to R88, R91, R136, R138 to R140, R122, R125 rules, R94's
  template choice); AC2 to AC5, AC8, AC10, AC23 part, AC29.
- **M5 Tile Rules window** (R105 to R111); AC25.
- **M6 Script fields** (R43 to R47, R113 to R115, R137); AC11, AC12.
- **M7 Objects** (R48 to R54, with R51 counted per scene until M8, R96 Objects tab, R112, R119 `place`, R120, R121 objects, R132);
  AC13, AC22 part, AC26 part.
- **M8 Levels and Level Worlds** (R55 to R66, R4's bounds, R51 per Level, R92 thumbnails, R93, R116, R117 menus, R119 level ops,
  R121 overview, R125 levels); AC14, AC15, AC26 part.
- **M9 The LDtk bridge** (R67 to R82, R117 import dialog, R141, R143); AC16 to AC21.
- **M10 Checks, docs, guide, eval, final gate** (R118, R123, R126 to R131, R142); AC23 rest, AC27, AC28,
  AC30.

## Deviations

- **R94 (plain textures).** A texture dropped on empty Scene-view space still makes a Sprite, as before, unless it is a
  tile sheet: Sprite Mode Grid, a `name@WxH` file name, or a `.tileset` beside it. A `.tileset` or `.tilerules` dropped
  in the Scene view, and any image or tileset dropped in the Hierarchy, open Create Tilemap. O1's sheet is therefore
  named like `tiles@16x16.png`. The prefill is the existing tileset's slicing when one exists, else the largest square
  size that divides both sides when 16 does not.
- **R102 (first layer).** With no tileset in the project no picker opens (the palette's own message applies); with
  several, a "Choose Tileset" modal opens after the creation step and its choice is an undo step of its own.
- **R95.** The active layer follows the Hierarchy selection only when the selection changes, so a layer chosen in the
  list, by a key or by Alt+click stays chosen.
- **R47, R137 (override address).** Single script properties were already stored one by one, by script index; what
  broke was a reordered or added script, and list or prefab-typed properties copying the whole component. The address
  is now `scripts[<Class>].<property>` (`Enemy#1` for a second script of a class; the index form is still read).
- **R43 to R45 (authoring mistakes).** A key on a type it does not apply to, an unknown gizmo, min above max, or a
  default outside its range or enum stops the script's properties from loading in the editor, as a wrong-typed default
  does; the runtime reader warns and leaves the field out. `step` is the Inspector's drag increment only. Attributes
  are read from the script file, never from the stored record. An exported game's `je-dataassets.json` gains an
  optional `enums` map.
- **R45, R91, R113 (error marks).** With Field Gizmos off and nothing selected nothing is gathered, so the error mark
  shows on the objects whose gizmos are drawn (selected ones, or all with the toggle on). The Inspector's error mark
  is always shown, and `check_level` lists every one. Gizmos draw in Edit mode only.
- **R46, R120 (points).** A point is an offset from the GameObject's world position (its rotation and scale do not
  apply), in the nearest Grid's plane.
- **R53 (delete).** No dialog: a delete sets the references to the deleted GameObject to None and writes a Console
  warning naming each one; one undo restores the GameObject and every reference.
- **R17, R19, §6.5 (solver).** A turned stamp's cells turn as cells and then scale by the tile size (the same result as
  §6.5 for square tiles). The hash's variant is the transform's three bits, not its position in the variant list, so
  turning `mirror` on does not re-roll the base art; chance always uses variant 0. Noise uses the rule's own noise
  seed only. `solve` returns false, leaving the output untouched, on a staggered or hexagon Grid or a missing rule
  layer. `offset` is written `[x, y]`.
- **R27 (coverage).** `no_tile_for_value` includes cells whose only matching rule picked a tile the tileset lacks.
- **R29, R30 (templates).** Piece names are `blob_<mask>`, `sides_<i>`, `corner_*`, `edge_*` and `full`; rules added by
  hand to a template's group are kept after its rules on regeneration. A terrain set converts to one rule per distinct
  peering with its tiles as weighted alternatives (one rule per tile would let the first of two equal tiles always
  win). Rules made through MCP take salts derived from the asset and the call, so a preview equals its write.
- **R122 (`force`).** Removing a value with `force: true` removes the rules that use it.
- **R4 (bounds).** On isometric Grids the bounds are the rectangle of cells `levels::cellRect` gives, which
  approximates "the cell's centre is inside". In a `create` call that also writes values under a Level, the clipping is
  applied at commit.
- **R7.** An empty cell, and a cell outside the bounds, is the walkable area; the NavGrid's "Cells Without Tiles"
  setting is not used for a Values source.
- **R9, R136.** The first-write warning is logged only when a Rule layer reads the layer. Without a value table,
  numeric value writes are allowed and names fail. In an uncooked scene a Values layer loads its `.tilerules` for the
  table; R91's "loads no `.tilerules`" holds for games, which read the cooked table.
- **R60, R61, R91 (focus).** A Level World follows its focuses when streaming is Neighbours, or Confine Camera is on,
  or a script subscribed to one of its events; with none of these it does no per-frame work. `focus` and the Map
  Import ids are `Entity` fields with the reflection's entity kind, not `EntityReference`. Horizontal layouts run left
  to right with tops on y = 0, Vertical top to bottom with left edges on x = 0; `levelAt` without a depth takes the
  depth nearest 0. Lua also has `removeFocus`, `WorldLevel.world`, `level:cellRect(grid)` and `level:contains(point)`.
- **R92 (thumbnails).** A Level under 48 pixels wide shows its cached thumbnail as an opaque quad over its layers; the
  layers are still drawn underneath (skipping them needs an editor-only render flag the engine does not have).
- **R116.** The frames are an overlay with its own hit-testing, not a scene tool; they show while no scene tool is
  active. In Horizontal and Vertical layouts a resize snaps to whole cells.
- **R119 (level ops).** `add_level`, `move_level` and `resize_level` run in a call of their own; a Level gets content
  from a following `edit_tilemap {create: {parent: <Level>}}`. `add_level` beside a Level that has no Level World puts
  the new Level under that Level's parent and never creates a Level World.
- **R96, R112 (objects).** Box, Line, Flood and Select refuse on an Object Layer with a status line. A prefab drop
  snaps in 2D and UI Scene views only. The `placement` block is the prefab file's top-level `placement:` key
  (`editor/project/PREFABS.md`, section 20).
- **R119, R124 (`values`).** `values_layer` is the kind of both wrong-op errors; the fix names the other op.
- **R121.** `get_tilemap` on a Rule layer solves its region at read time, so the answer does not depend on what the
  Scene view has built.
- **R104.** The active layer's value overlay shows while a tile tool is up; Show Values shows every Values layer at
  any time. The status pill prints a hyphen-minus, as the cell coordinates already did.
- **R128 (`check_level`).** `movement`, `start` and `targets` are refused unless `rules` names `reachable`. A Rule
  layer whose coverage cannot be computed (no Values source, a missing asset, an unsupported layout) gets a WARN
  `coverage_unavailable`. For `collision`, colliding values are `solid` and `one_way`. For `reachable`, a start in the
  air falls to the first standable cell, and a target in the air counts as reached from a reached cell at most
  `jump_height` rows below it.
- **R71 (LDtk rules that cannot be exact).** The importer reports, and never imports as exact: a checker whose
  shifted axis has a modulo other than 2; a rule without break-on-match whose mirrored patterns are equal (LDtk draws
  both, a Tile Rules pattern is tried once); a stamp with an opaque tile (it hides lower rules in LDtk; a Tile Rules
  stamp never covers a cell, R22); stamp pivots between pixels or differing between a rule's stamps; random choices
  and noise; biome requirements; tiles hidden by another layer. Such rules are named `rule_inexact` or listed in the
  asset's `notes`, and their layers in the plan's `inexactLayers`.
- **R68, D12 (import structure).** A file with several LDtk worlds imports under one plain root GameObject named
  after the file, holding one Level World per world, so one root carries the Map Import component. A Level holds one
  Grid per cell size, at the level's top-left corner. Generated prefabs go beside the map, generated scripts at the
  root of the Lua folder, enum modules in `<lua>/enums/`, and the level script is `<MapStem>Level.lua`.
- **R70, R80.** A re-import keeps each value's collision and navigation area in the `.tilerules`, as it keeps a
  tileset's per-tile fields. No collider is added on import, because LDtk values carry no collision; the report says
  so.
- **R74, R75.** LDtk count limits per world or per layer become per-Level limits, and "discard oldest" becomes Move
  Existing; both are reported. A field named like something every script has (`enabled`, `gameObject`) is left out
  and reported, as are null array elements, Tile fields and the entity's editor tile. A background image in repeat
  mode is drawn once, with a note. A rule layer whose level has no Values layer imports baked, with a note.
- **R81 (Upgrade Import).** Upgrading an S50 LDtk Grid replaces it with the new Level in one undo step; what the user
  had added to the old Grid is not carried over. A Tiled Grid converts in place. MCP reaches it through a new
  `upgrade` parameter of `import_tilemap`, which is larger than §6.1's estimate and within its 1,500-character limit.
- **R108.** Tile Rules values and Levels share one palette (`levels::leastUsedColor`), so a new value takes that
  palette's least used colour, not the colours of §6.2's example.
- **R109.** The template dialog shows the generated rules and a solved sample image, not a coverage list. The three
  dialog buttons wrap in a narrow window.
- **R62.** The bounds go to the main camera's Camera Follow, else to a Camera Follow that targets the first focus.
- **R119 (op fields beyond the text).** `add_level` also takes `world`, `depth`, `color`, `strict`, the corner sides and
  above/below; `move_level` takes `by`; the Level ops take `cell_size`. `values` takes `blank: skip|erase` and needs
  `value` with `cells` or `from`/`to`. `place` without `layer` uses the Grid's first Object Layer, else makes "Objects".
- **R121.** `get_tilemap` with `image` on a Values layer fails with `values_layer` (a Values layer draws nothing; the
  value grid is the read-back).
- **R122, R124, R128.** `edit_tile_rules` also takes `scene` and `entity`; a template's group name defaults to the
  value's name. More error kinds exist than R124 lists (`not_rule_layer`, `tile_rules_missing`, `duplicate_name`,
  `duplicate_id`, `invalid_name`, `no_tiles`, `invalid_next_value`, `invalid_next_id`) and the warning `no_rule_layer`.
  Findings also carry `kind` and `property`.
- **R125 (Lua).** The cells holding a value in a rect and the used rect of values are C++ queries, not bound to Lua.
  `LevelWorld`'s `layout`, `cellSize` and `spacing` are read-only from Lua.
- **§6.2, §6.3.** A rule without a `salt` gets one derived from its id, with a warning, and it is written on the next
  save; a missing `id` or `value` takes `next_id` or `next_value`. `runtimeRules` is omitted from a scene at its default.
- **Tests and code homes.** `LevelWorldTest.cpp` is under `engine/tests/core/level/` (its code is `engine/core/level/`);
  the `check_level` MCP tests are `tools/mcp/tests/test_check_level.py`; the Scene-view frames are
  `editor/tilemap/LevelFrames`; O2's loop is `test_tilemap_grid.py::test_agent_level_loop` (8 calls).
- **Fan-out.** `engine/core/level/LevelQueries` carries Transform accessors (`localPositionOf`, `worldPositionOf`,
  `worldMatrixOf`, `parentOf`, `descendantsOf`, `setLocalPosition`) so the editor's level-design sources do not
  include `Transform.h`, whose rebuild fan-out is at `tools/check_fanout.py`'s limit.
- **Measurement.** Mobile and web timings are not measured (no devices on the build hosts); the desktop budgets gate
  through `perfSlack()`, as S50's.
- **R88 (what the 0.5 ms covers).** R88 gives one figure for "100 value writes" wherever they fall, which R87 contradicts:
  100 writes scattered over 24 × 24 cells merge into a region of about 700 cells, and R87 allows a 1,000-cell box 3 ms.
  The test asserts both: 100 writes in a 10 × 10 block within 0.5 ms (0.36 to 0.48 ms on the build servers), and 100
  scattered writes within R87's 3 ms (0.68 to 0.83 ms).
- **R127 (one more hint).** `get_entity` on a Grid or an Object Layer answers with a `next` that names `edit_tilemap`'s
  `place` op, and on a Level or a Level World one that names the `get_tilemap` overview and the Level ops. The eval
  showed agents reading those GameObjects and then placing objects and rooms at world positions they computed (two
  cases failed 0 of 4 without the hint and pass 4 of 4 with it).
- **R131 (eval).** Of the eleven cases, `bad_autotile_by_hand_instead_of_rules`, `bad_import_entities_then_replace_by_hand`
  and `guard_upgrade_an_earlier_import` pass without S106's guide and description text too: the tools' parameter names
  (`prefabs`, `upgrade`), the layer kinds `get_tilemap` reports and the preview's own `next` already carry the decision.
- **R123 (group).** `check_level` moved from the `tilemaps` group to `core`, and gained fixes, scopes and
  scene-wide rules: `scene-check-presets-build-content.md` (R1-R5, R18), approved by the owner's request for that
  feature. The Inspector's Check Level now opens the Scene Check window instead of writing the Console (its R24).
