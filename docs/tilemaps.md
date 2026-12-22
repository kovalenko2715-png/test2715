# Grid tilemaps

Build levels from tiles on a grid: rectangle, isometric, staggered isometric and hexagonal layouts,
terrain autotiling, tile collision and animation, chunked rendering with no tile limit. Use values
and Tile Rules for levels a game reads (what each cell is, with the art, colliders and navigation
following from it), and terrains for maps painted by hand.

## Concepts

- **Grid** sets the cell layout (Layout, Cell Size, Cell Gap, Plane) for the Tilemap Layers on its
  GameObject and below it. Cell Size is in world units; with the default Pixels Per Unit of 1 that
  is pixels. Without a Grid, a layer uses a Rectangle grid of its tileset's tile size.
- **Tilemap Layer** holds the cells of one **Tileset**. A Grid can have any number of layers; they
  sort like sprites, by Sorting Layer and Order in Layer.
- **Cells** are addressed by signed (x, y) with y up: row 0 is the bottom row, negative coordinates
  are allowed, and a layer has no tile limit.
- A new **Tilemap Layer** (or Tilemap) is unlit, as a new Sprite ([sprites](sprites.md#lighting)):
  tick its Mesh Renderer's **Receive Lights** to light it. Saved ones keep their value.
- **Tileset** (`.tileset`) is an asset made from a texture slice, a Sprite Atlas or sprite sheet, or an
  Aseprite tileset. It stores each tile's name, probability, offset, collision, animation, terrain
  and properties.

Create one from GameObject > 2D Object > Tilemap (Rectangular, Isometric, Isometric Staggered,
Hexagonal Pointy Top or Flat Top). That makes a Grid with a child Tilemap. Create tilesets from
Assets > Create > 2D > Tileset, or from a texture's right-click menu.

A texture that becomes a tileset's image (Create Tileset, the Tileset Editor, `edit_tileset`, a
Tiled or LDtk import) switches to the pixel-art Sprite import: no mipmaps, Point filtering and no
compression, so tiles never blend with their neighbours in the atlas. The switch is part of the
same undo step, and the Console names any other asset (a material, say) that uses the texture too.
An Aseprite tileset's images follow its file's own import settings.

## The Tile Palette

Window > 2D > Tile Palette paints tiles in the Scene view. Choose the active layer, then a tool:
Select (S), Paint (B), Box (U), Line (L), Flood (G), Eraser (D), Picker (I). The tool keys also work
while the pointer is over the Scene view and a Grid, a layer or an Object Layer is selected. Rotate the
brush with `[` and `]`, flip it with Shift+`[` and Shift+`]`.

- The **layers list** shows the selected Grid's Tilemap Layers and Object Layers in draw order, top
  first, each with its kind's icon (tiles, values, rules, objects), its name, an eye and a lock (the
  Hierarchy's own visibility and lock). Click a row, or press 1 to 9, to make it the active layer;
  Shift+click an eye to show only that layer; drag rows to change their Order in Layer. The Grid
  Inspector's layer rows select a layer too. The palette shows the tabs of the active layer's kind.
- Hold Shift while painting to erase, Ctrl+click to pick from the active layer, Esc to cancel a stroke.
  In a 2D view a right-button drag erases with the tool's shape (a short right click still opens the
  menus; Preferences > Scene View > Right Drag Erases While Painting turns it off).
- Alt+click picks the topmost visible, unlocked tile, value or object under the pointer among the
  Grid's layers, makes its layer active and loads it as the brush (with Focus On set to Layer, the
  active layer only).
- A locked layer refuses the brushes, and each layer remembers its last tool and brush for the session.
- The **Tiles** tab: drag a rectangle to make a multi-tile stamp. The **Random** tab paints weighted
  random tiles, the **Stamps** tab reuses saved stamps.
- A Grid's first layer takes the project's only tileset (with several, a dialog asks which); a layer
  the palette adds takes the active layer's.
- Every stroke is one undo step, and a fast stroke paints every cell on its way.

## Terrains

A terrain set in the Tileset Editor (double-click the `.tileset`) describes how tiles fit together.
Three modes exist:

- **Blob** (Match Corners and Sides): the 47-tile layouts.
- **Sides** (Match Sides): 16 tiles.
- **Dual Grid** (Match Corners): each drawn tile sits between four logical cells; set a layer's Dual
  Grid on.

Use **Apply Terrain Template...** to assign a standard sheet layout (`blob_47`, `blob_47_godot`,
`sides_16`, `dual_grid_4x4`) in one step, and the coverage panel to list the masks no tile matches.
In the Tile Palette's **Terrains** tab, pick a terrain and paint: the tiles around the painted cells
are chosen automatically, and the choice only depends on the painted cells and the layer's seed.
Paint a tile by hand over terrain with Keep Terrain on to lock that one cell.

## Collision

Set per-tile collision in the Tileset Editor: Full, Alpha (traced from the tile's pixels) or Custom
polygons, each Solid, One Way or Sensor. Add a **Tilemap Collider 2D** to the layer's GameObject (a
static Rigidbody2D comes with it). Source Tiles uses each tile's shapes; Source Terrain makes solid
terrains of a Dual Grid or LDtk IntGrid layer collide cell by cell; Source Values builds a Values
layer's cells by their value's collision (see Values). Geometry Outlines makes merged
chains; a body resting on them slides across chunk borders without catching. Outlines have no area,
so an overlap test at a point inside solid ground misses: use Geometry Polygons when your game
queries points inside walls. Outlines are one-sided: a body that gets behind a segment (a fast one,
or one meeting a sharp corner where two tiles' shapes meet) is not pushed back and can pass through
the ground. Use Geometry Polygons, which are solid, for fast dynamic bodies.

## Animated tiles

A tile may list frames with durations. Animated tiles run on the game clock, times the layer's
Animation Speed; in Edit mode they move only while Always Refresh is on.

## Lua

The tile API (values, rules and Levels have theirs in their sections):

```lua
local grid  = Grid(scene, gridEntity)
local layer = TilemapLayer(scene, layerEntity)
local ts    = layer.tileset

local lava = ts:findTile("lava")
layer:setCell(4, -2, lava)
layer:setCell(5, -2, lava, TileFlip.X | TileFlip.TRANSPOSE)
local id, flags = layer:getCell(4, -2)
layer:fill(0, 0, 9, 3, ts:findTile("stone"))
layer:eraseCell(4, -2)

local x, y = layer:worldToCell(player.position)
local p = layer:cellToWorld(x, y)
local tile, cx, cy = layer:getCellAt(contact.point)
print(ts:getProperty(tile, "damage"))

layer:setTerrain(3, 3, "Water")
layer:fillTerrain(0, 0, 15, 15, "Grass")
print(layer:getTerrain(3, 3))
layer:refreshAutotile(0, 0, 31, 31)

local r = layer.usedRect
print(layer.cellCount, grid.cellSize, grid.layout)
```

Edits in one frame redraw each touched chunk once. A Tilemap Collider 2D has the new cells as soon as
`setCell` returns: the next 2D query (`Physics2D.raycast`, an overlap or a cast, a Character Controller
2D's move), in the same callback or a later one, and the next physics step see them. The edits made
before that query or step rebuild each touched chunk once, so set many cells first and query after.
Edits in Play are not saved.

## Values

A **Values layer** says what each cell *is* (solid, ladder, water) instead of how it looks. It is a
Tilemap Layer with a **Tile Rules** asset (`.tilerules`) and an empty **Rule Layer**: each cell holds a
value of the asset's table, by name and colour. A Values layer needs no tileset, holds no tiles (a tile
or terrain write on it fails with `values_layer`) and draws nothing in the game.

Each value has a collision kind: none, Solid, One Way (with a direction) or Sensor, and may have a
navigation area. A **Tilemap Collider 2D** with Source **Values** on the Values layer builds merged
shapes for the solid cells, one-way edges and sensor polygons; a NavGrid whose source is the Values
layer takes each value's area, and a solid value without one is not walkable.

Values are numbers 1 to 254 that never change once given, so renaming a value keeps every scene that
uses it. A Values layer under a Level only stores values inside the Level's rectangle; writes outside
it are dropped and counted.

**Start from a tile sheet.** Drag a tile sheet (or a `.tileset`) from the Project window into the Scene
view. In **Create Tilemap**, choose a **Tile Rules** template (`blob_47`, `blob_47_godot`, `sides_16` or
`block_3x3`) and the **Origin Tile**, the top-left tile of the block on the sheet, then Create. That
writes a `.tilerules` beside the tileset with one value, **Solid** (it collides), whose rules the
template made, and a Grid with a Values layer, a Rule layer and a Tilemap Collider 2D, all one undo
step. The Tile Palette opens on the Values layer with Paint armed: two strokes give a floor and a wall
that collide and show their edges and corners. Dropping a `.tilerules` makes the same from that asset:
a Values layer and one Rule layer per rule layer.

**Paint values.** Make the Values layer active in the Tile Palette's layers list (its icon is a grid of
squares; a Rule layer's is a wand). The palette then shows the **Values** tab: the asset's values as
coloured rows, with **Erase (0)** first. Click a value, then use Paint, Box, Line, Flood, Eraser and
Picker in the Scene view as with tiles: Shift or a right drag erases, Ctrl+click picks the value under
the pointer, and Alt+click picks the value under a Rule layer's tiles and makes the Values layer
active. Each stroke is one undo step, and the art and the collider follow while you paint. Under a
Level the brushes paint only inside it, and the Scene view outlines the Level's cells while a tool is
up. A locked layer refuses the brushes.

**See values.** While a tool is up on a Values layer, its cells show in their values' colours over the
art; turn on **Show Values** in the Scene view's Gizmos menu to see every Values layer's at any time.
The Scene view's status reads the cell under the pointer, its value, and the rule layer and rule that
drew the top tile there: `Cell (12, -3) · Solid · Walls: grass top`.

**The Tilemap Layer Inspector** shows a layer's **Tile Rules** (a layer whose cells hold terrains cannot
take one: clear the terrain or use a new layer), its **Rule Layer** (None: a Values layer), and the rows
of its kind: a Rule layer's **Value Source** (the Values layers under its Grid), **Enabled Groups** and
the read-only **Generated Tiles** count; a Values layer's **Runtime Rules**. **Edit Rules** opens the
asset in the Tile Rules window with the layer's rule layer selected, and **Refresh** reads it again
and re-draws the Rule layers that use it.

```lua
local values = TilemapLayer(scene, valuesEntity)
values:setValue(4, -2, "Solid")            -- a name or a number; 0 or nil erases
values:fillValue(0, 0, 9, 3, "Water")
local n = values:getValue(4, -2)           -- 0 when empty
print(values:getValueName(n), values:findValue("Solid"))
for _, v in ipairs(values.valueTable) do print(v.value, v.name, v.collision) end
```

`setValue` and `fillValue` return how many cells fell outside the layer's Level.

## Tile Rules

A **Rule layer** draws tiles chosen from the values: a Tilemap Layer with the same Tile Rules asset, a
**Rule Layer** naming one of its rule layers, a **Value Source** pointing at the Values layer (under the
same Grid) and its own tileset. Several Rule layers can read one Values layer (walls, shadows,
decorations). Each rule matches a pattern of values around a cell and adds one of its tiles or stamps,
with optional pixel offsets, jitter and alpha; rules run in order and the first rule is drawn on top.
**Enabled Groups** turns on optional groups per layer, for example plants on one level only. Rule
layers need a Rectangle or Isometric Grid.

The generated tiles are never saved in the scene: the editor works them out when the scene opens and
whenever a value, the asset or the tileset changes. A tile painted on a Rule layer's cell hides the
generated tiles of that cell; erase it to see them again. Building the game stores the generated tiles
and each Values layer's value table in the exported scene, so the game draws and collides without the
`.tilerules` and solves nothing when a level loads.

Turn on **Runtime Rules** on a Values layer when the game changes values while it runs and the art
should follow: the Rule layers reading it then re-tile the cells around each change, and its
`.tilerules` ships with the game. With it off, value changes in Play still update the collider, the
art keeps its tiles, and the first change logs a warning naming the checkbox.

```lua
local walls = TilemapLayer(scene, wallsEntity)
walls:setRuleGroupEnabled("Plants", true)  -- needs Runtime Rules on its Values layer in a game
walls:refreshRules()                        -- or walls:refreshRules(x0, y0, x1, y1)
for _, t in ipairs(walls:getGeneratedTiles(4, -2)) do print(t.tile, t.alpha, t.offsetX, t.offsetY) end
local tile, cx, cy = walls:getCellAt(player.position)   -- a generated tile counts, by its cell
```

### The Tile Rules window

Double-click a `.tilerules` in the Project window, or open **Window > 2D > Tile Rules**, to edit an
asset. Make one with **Assets > Create > 2D > Tile Rules**, or **Create Tile Rules** on a tileset.
Every change is written at once and is one step of **Edit > Undo**; dragging a slider is one step.

**Values.** The table lists what a cell can be: a name, a colour, an optional group, a collision kind
(None, Solid, One Way with its direction, Sensor) and a navigation area. **Add Value** gives the new value
the colour of the twelve-colour palette that the fewest values use (new Levels take theirs from the
same palette). Drag a row's number to reorder the table. Click a
row's number to draw that value in patterns. Renaming a value keeps every scene and rule that uses it.
Values that share a group name can be matched together, for example `#Ground` for both Solid and Sand.

**Rule layers.** Each rule layer is a separate art layer drawn from the same values, for example
walls, shadows and decorations. A rule layer has its own default tileset and an **Outside** setting
for cells beyond a Level's edge: Extend, Empty, Fail or a value. A Rule layer in a scene names the
rule layer it draws.

**Groups and rules.** A rule layer holds groups of rules in order. For each cell, the rules run from
the top of the list, and the first rule that matches is drawn on top. Each row has a checkbox to turn
it on or off and a thumbnail of its pattern and first tile. Drag rows to reorder them, or drop a rule
on a group's row to move it into that group. An **Optional** group draws only on the Rule layers that
list it in **Enabled Groups**, for example plants on some levels only. Copy (`Ctrl+C`), paste (`Ctrl+V`)
and duplicate (`Ctrl+D`) work on the selected rule or group. A copy has its own random choices, so the
original's art does not change.

![The Tile Rules window: the value table, a rule layer, a group with its rules' thumbnails, and the selected rule's pattern grid, palette and tile picker](img/tilemaps/tile-rules-window.png)

**The pattern grid.** The selected rule's pattern is centred on the cell being tiled, with a faint
ring of empty cells around it so it can grow to 9 × 9. Choose a value, a group, Any or Empty in the
list beside the grid. Then:

- a left click makes the cell require it;
- a second left click on the same cell makes it require "not" that value or group, and Any becomes
  Empty;
- a right click clears the cell.

Unused outer rings are removed when the pattern is saved. Below the grid, pick the rule's tiles from
the sheet: click tiles to add them as alternatives, each with a weight, or switch to **Stamps** and
drag a rectangle to add a stamp, then click one of its tiles to make it the anchor. The rest of the
editor holds **Stop**, **Mirror**, **Rotate**, **Chance**, **Every** with its offset, **Checker**,
**Noise**, **Offset**, **Jitter**, **Alpha** and the rule's own **Outside**.

![New Group from Template: the rules a Block 3x3 would write and the sample drawn with them](img/tilemaps/tile-rules-template.png)

**Templates.** **New Group from Template...** writes a group from a block of tiles whose top-left tile
is the **Origin Tile**. The choices are Blob 47 (cr31's 7×7 sheet or Godot's 12×4), Sides 16 and
Block 3x3, for a value and an optional outer value. The dialog shows the rules and the sample drawn
with them before anything is written. Writing it again with the same group name keeps the random
choices of the rules that stay. **New Group from Terrain Set...** turns a blob or sides terrain set of
the rule layer's tileset into a group, with a value for each terrain. **Duplicate and Remap...**
copies a group or the whole rule layer with values swapped and tiles shifted in their sheet, for a
second material laid out the same way.

**Checks and preview.** The strip under the toolbar lists the asset's problems, such as a rule without
tiles or a tile the tileset lacks. Click a problem to select its rule. The **Preview** draws a sample
area solved with the asset after every edit; it is the same image `edit_tile_rules` returns. Deleting
a value, a group or a rule layer that rules or open scenes use asks first and says how many. An unused
one is deleted at once.

**In the scene.** Edits show in the open scenes at once, and undo brings the art back with the asset.
While a rule is selected, the Scene view outlines the cells where it added tiles. With a tile tool up,
Alt+click on a generated tile selects the rule that made it. **Coverage of the Active Rule Layer**
lists, by value, the cells of the selected Rule layer that hold a value but got no tile; click a cell
to centre the Scene view on it. Docked beside the Scene view, the window leaves the outline in sight.

## Objects

Gameplay objects (the player, coins, doors, switches) are ordinary prefab instances placed on a
Grid's cells. They live under an **Object Layer**, a child of the Grid: GameObject > 2D Object >
Object Layer, or **+ Object Layer** in the Tile Palette's layers list. Its Snap says where an object
stands in its cell: Cell Center (default), Cell Bottom (the middle of the cell's bottom edge, for a
character standing on a tile), Cell Corner (the cell's anchor) or None (where it was dropped). It
works the same on rectangle, isometric and hexagon Grids.

Make the Object Layer the active layer (its row in the Tile Palette, or select it in the Hierarchy)
and the palette shows the **Objects** tab: the prefabs that have a placement block, with a filter
box, their thumbnails and colours. Drag a prefab from the Project window into the tab to give it a
block. With a prefab chosen:

- Paint: a click places an instance in the cell under the pointer, and the same press drags it to
  another cell. A press on a placed object drags it; Ctrl+drag duplicates it.
- Shift+drag, the Eraser or a right-button drag erase the objects whose cell the drag crosses.
- The Picker, or Alt+click on any layer, picks an object's prefab (Alt+click also makes its layer
  the active one).
- A locked layer refuses all of them. Each gesture is one undo step.
- A prefab dragged from the Project window into the Scene view while an Object Layer is active (or
  a Grid with one is selected) snaps the same way and goes under the layer.

The block's settings, under the list (each change is one undo step):

- **Color**: the object's frame in the Scene view when it draws nothing (no sprite or mesh).
- **Snap**: overrides the layer's.
- **Max Per Level** and **Limit**: how many instances one Level may hold (the scene, without a
  Level; 0 is no limit), and what placing one more does: Move Existing moves the one there is to
  the new cell, Prevent refuses.
- **Chain**: a GameObject reference property of the prefab's scripts. While you place instances,
  each new one is set on that property of the one placed before it (a patrol route, a chain of
  platforms).

The block is stored in the prefab file, for the editor only; a Prefab Variant without one uses its
base's. Script values you give a placed object are overrides of that object only: its other
properties keep following the prefab. Nothing here adds a component to your game: a placed object
is a prefab instance like any other, so Lua sees it as one.

## Levels and Level Worlds

A **Level** is a GameObject that is one room of a game: a rectangle of the world with its content
below it (Grids, layers, Object Layers, objects). Its rectangle runs from the GameObject's position,
its bottom-left corner, Size world units right and up. Depth is data for your game and the editor:
Levels at different depths may share a rectangle (floors of a building). Level data is ordinary
scripts on the Level's GameObject. A new Level takes the colour of the twelve-colour palette that
the fewest of its World's Levels use. Make a Level a prefab to keep each one in a file of its own.

A **Level World** is the parent of Levels: its children with a Level component. Its Layout places
them: Free (anywhere), Grid (positions and sizes in whole Cell Size steps), Horizontal or Vertical
(one after the other in Hierarchy order, Spacing apart; moving one reorders them). Two Levels at the
same depth are neighbours when they share an edge (a side, n e s w, with the span they share) or touch
at a corner (ne nw se sw); Levels one depth apart that intersect are above or below each other.
Neighbours are worked out, never saved. Moving or resizing a Level changes its rectangle only: what
it holds is never deleted.

In Play, a Level World with Streaming set to Neighbours keeps active the Levels that hold a focus and
those Neighbour Steps side or corner steps from them, and deactivates the others. The focuses are
the Focus list, else the main camera. A focus belongs to the Level it is a child of, else to the
Level its position is in. A Level saved inactive is never activated, and a Level holding a focus as
a descendant is never deactivated. Confine Camera sets the main camera's Camera Follow bounds to the
Level the first focus enters. None of this is saved, and in Edit mode every Level stays as authored.
With Streaming Off and nothing listening to its events, a Level World costs nothing per frame.

Create them from GameObject > 2D Object > Level World (a World with its first Level), Level (with a
World selected, the next Level in it; with a Level selected, one beside it) and Object Layer (under
the selected Grid, else under a new one). Each is one undo step.

### Editing Levels in the Scene view

Select a Level or a Level World (with no Tile Palette tool up) and every Level of that World shows a
frame in its colour with its name:

- **Move**: drag inside a frame. In a Free World the Level snaps to the cells of its smallest Grid
  and to the other Levels' edges (hold Ctrl to place it freely); a Grid World snaps it to whole Cell
  Size steps; in a Horizontal or Vertical World dropping it between two Levels reorders them.
- **Resize**: drag a frame's edge or corner handles. Only the rectangle changes: what the Level holds
  stays, also when it ends up outside.
- **Create beside**: the "+" marks on the selected Level's sides (and the one under the pointer) make
  a Level of the same size there (a Horizontal World offers east and west, a Vertical one north and
  south).
- **Duplicate**: Ctrl+D copies the selected Levels with their content; each copy lands beside its
  source where it overlaps no other Level (a linear World puts it right after its source).
- **Select**: a click inside a frame selects what is under the pointer in that Level, else the Level.
- **Depth**: Levels at other depths are drawn dimmed and take no clicks; Page Up and Page Down change
  the depth you edit (the pill at the bottom left of the view shows it).

Each move, resize, creation and duplicate is one undo step; Esc during a drag cancels it. Zoomed out
so that a Level is drawn under 48 pixels wide, it shows a small picture of its layers instead (one
pixel per cell, rebuilt when its layers change).

![Level frames with their names, the "+" marks of the selected Level and a dimmed Level at another depth](img/tilemaps/level-frames.png)

The Inspector of a Level lists its neighbours (a click selects one); a Level World's has Create
Level, which adds a Level beside its last one.

The Lua names are `LevelWorld` and `WorldLevel`, so your own `Level` script class stays free:

```lua
local world = LevelWorld(scene, scene:findEntity("Level World"))
world:addFocus(player)
local level = world:levelAt(player.position)          -- WorldLevel or nil; levelAt(point, depth) too
for _, nb in ipairs(world:neighbours(level)) do print(nb.level.name, nb.side, nb.from, nb.to) end
world.onLevelEntered = function(entered, previous) print(entered.name, previous and previous.name) end
world.onLevelActivated = function(activated) print("on", activated.name) end
world.onLevelDeactivated = function(deactivated) print("off", deactivated.name) end
print(level.rect, level.size, level.depth, level.active, world.currentLevel)
for _, each in ipairs(world.levels) do print(each.name, each:contains(player.position)) end
local cells = level:cellRect(GameObject(scene, scene:findEntity("Grid")))   -- x, y, width, height in cells
world.streaming = LevelStreaming.NEIGHBOURS
world.neighbourSteps = 2
print(world.layout == LevelLayout.GRID, world.cellSize, world.spacing, world.confineCamera, level.world)
world:removeFocus(player)
```

## Checking

**Check Level** on the Inspector of a Level, a Level World or a Grid opens the Scene Check window
(Window > General > Scene Check, [editor/scene-check.md](editor/scene-check.md)) on that GameObject:
it lists each finding as WARN or FAIL with its fix, fixes the ones it can (one undo step), and a
double-click selects the GameObject a finding names, or frames the cells it lists in the Scene view.
It looks for what usually breaks a level:

- a script property marked `required` left unset, or a reference to a GameObject that is gone
  (FAIL), or into another scene (WARN);
- an enum name its list no longer has, a number outside its `min` and `max` (FAIL);
- an object, value or tile outside its Level's rectangle, an object standing in a solid cell (WARN);
- cells of a Rule layer whose value no rule draws, tiles the rules name that the tileset lacks (WARN);
- a Values layer with solid or one-way values and no Tilemap Collider 2D with Source Values (FAIL);
- neighbouring Levels whose touching edge cells disagree on solid (WARN);
- more instances of a prefab in a Level than its placement block's Max Per Level (FAIL).

Agents run the same checks with `check_level`, which can also test whether a player can reach each
object (`reachable`: platformer jumps or top-down moves over the solid cells, a warning only). From
a shell, `jasperengine-editor call check_level` exits 1 when a check fails.

## Importing

Drop a Tiled (`.tmj`, `.tmx`) or LDtk (`.ldtk`) file into the Scene view or the Hierarchy. The import dialog
shows what the import makes, kind by kind, and every item of the file it leaves out with the reason. Its
options:

- **Linked**: the import follows the file. A change of the file imports it again, and what the file owns
  is read-only meanwhile: cells, values and baked tiles, the place and size of Levels and objects, and
  the script properties named by the file's fields. Turn off Linked on the import's Map Import
  component to edit them in the engine.
- **Levels**: all levels, or one (LDtk).
- **Levels as Prefabs**: each Level written as a prefab beside the scene, placed as its instance. It
  cannot be combined with Linked.
- **Auto-layers**: **Baked** (the default) keeps the art LDtk saved as baked tiles. **Rules** turns each
  layer's rules into the rule layers of a Tile Rules asset, so the art is generated: exact for rules
  without chance, noise or several tiles; the report names the layers whose art can differ. A linked
  import is always Baked.
- The **object mapping**: the prefab each entity identifier (each Tiled class) becomes. Left empty, a
  prefab of the project named like the identifier is used, else a prefab and a Lua script are
  generated beside the map.
- The **tilesets folder**: where the tilesets and Tile Rules go (next to the map by default).

What a map becomes:

| In the file | In the scene |
|---|---|
| LDtk world, several levels | a **Level World** (layout Free, Grid for GridVania, Horizontal, Vertical) |
| LDtk level | a **Level** at its place (over Pixels Per Unit), with its depth, and a Grid per cell size at its top-left corner |
| IntGrid layer | a **Values** layer with the file's numbers, and a generated `.tilerules` holding the values (name, colour, group) |
| its auto-layer rules, auto-layer | baked tiles on a Tilemap Layer, or a **Rule** layer (Auto-layers Rules) |
| Tiles layer | a Tilemap Layer: the first tile of a cell is the cell; the rest of a stack, off-grid and translucent tiles are baked tiles with their offset and alpha |
| Entities layer, Tiled object layer | an **Object Layer** |
| entity, Tiled object with a class | a prefab instance at its pivot (size as scale when resizable), its fields as script properties of the instance |
| entity reference | a GameObject reference, resolved across levels |
| enum | a `---@enum` Lua module, written once and again only when its values change |
| level fields | a generated `<Map>Level.lua` script on each Level |
| level background | a sprite under the Level |
| a Tiled map | S50's Grid with its tile layers, plus its Object Layers |

A generated prefab's script declares the entity's fields with their types, ranges, defaults, enum and
gizmo hints, and its placement block takes the entity's colour and count limit. An existing prefab or
script of the generated name is used, never written over. The mapping and the last options are stored
in the `import:` section of the map's `.meta` and used by the next import.

LDtk's values carry no collision, so a Values layer gets no Tilemap Collider 2D: give the values a
collision kind in their Tile Rules, then add a Tilemap Collider 2D with source Values.

The import's root (the Level World, the single Level, or the Tiled Grid) carries the **Map Import**
component: the map's GUID (so a moved or renamed file stays linked) and the id of every Level, layer and
object. A linked import matches them by these ids, never by name: renaming or moving one in the file
renames or moves the same GameObject, and the components, children and properties you added stay. A
duplicate of the root loses its Map Import component (the Console says so): it is a plain copy.

Imported maps can also carry **baked tiles**: stacked, off-grid or translucent tiles saved on a layer
without Tile Rules. They draw over the layer's cells; painting a cell replaces the baked tiles anchored
there and erasing it removes them, in the stroke's undo step.

A Grid imported before Levels existed keeps the old mapping (IntGrid as a terrain set, stacked tiles as
extra layers) when it re-imports, until **Upgrade Import** in its Inspector converts it, in one undo step.

Aseprite tilemap layers import with "Create Tilemap from Aseprite". Convert an older Free Tilemap with the
Convert to Grid Tilemap button in its Inspector.
