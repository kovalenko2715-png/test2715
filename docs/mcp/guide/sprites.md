# Sprites: sheets, frames and Aseprite files

A Sprite shows frames of a **sheet**: an `.aseprite` file's import, a texture (one frame, or the
frames of its **Sprite Mode**), or a **Sprite Atlas** (`.spriteatlas`). Old sprites may still carry
**inline frames** of their texture (legacy). `set_sprite_frames` sets a Sprite's frames;
`set_sprite_import_settings`, `edit_sprite_atlas` and `get_sprite_atlas` are in group `sprites`.
People have the same things as the Sprite's **Sprite** field, the texture importer's **Sprite
Mode**, the **Aseprite Importer** and the **Sprite Atlas** Inspector of a selected file, and
**Window > 2D > Sprite Preview**.

## Import

An `.aseprite` / `.ase` file in the assets is imported on a background job whenever it changes
(a save from Aseprite, `set_sprite_import_settings {output: true}`, a reimport). The file never
ships: exports carry its import under `assets/je-imported/`.

### Outputs and reference strings

`get_asset_info` on the file gives the summary (frames, layers, tags, slices, no cels), the
stored and resolved settings, the outputs with their GUIDs and reference strings, the warnings
and the cache state. Use the reference strings as given:

| Output | Reference | Used by |
|---|---|---|
| the sheet | `assets/sprites/hero.aseprite` | a Sprite's `sheet`, `SpriteSheet.load` |
| a frame | index `3` or name `hero 3` (`Body/3` in `layers_as_sprites`) | `set_sprite_frames {frame}`, `Sprite.frame`, `Sprite.frameName` |
| a tag's clip | `assets/sprites/hero.aseprite#walk` | Animation Player entries, `get_animation`, `create {from}` |
| the clip of a file without tags | `assets/sprites/hero.aseprite#hero` | as above |
| a slice | its name (`hurt`) | a 2D collider's `slice`, `Sprite:getSlice` |

Tag clips are read-only: `edit_animation` on one fails with `read_only_clip`. To change one,
extract it: `edit_animation {clip: "assets/anim/walk.anim", create: {from: "assets/sprites/hero.aseprite#walk"}}`.

### Settings keys

`set_sprite_import_settings {paths, settings}` merges `settings` into each file's current ones
(a partial update; unknown keys fail with `invalid_settings` naming the key):

| Key | Values (default) |
|---|---|
| `import_mode` | `sprite_sheet` (layers flattened) or `layers_as_sprites` (frames per top-level layer, one child Sprite each) |
| `layers.include_hidden` | `false` |
| `layers.ignore_prefixes` | names starting with these are left out (`[]`) |
| `layers.include`, `layers.exclude` | layer names or paths (`[]`: by the rules above); an unknown one fails with `unknown_layer` listing the layers |
| `pixels_per_unit` | `"project"` or a number |
| `pivot.source` | `slice` (a slice named `pivot`, else the first with a pivot, else the preset), `preset` or `custom` |
| `pivot.slice`, `pivot.preset`, `pivot.custom` | `""`, `bottom_center`, `[0.5, 0.0]` |
| `border.slice` | `""` (the first 9-patch slice) or `"none"` |
| `trim` | `true` (alpha 0 only) |
| `clips.generate`, `clips.tags`, `clips.events.layer` | `true`, `[]` (all), `events` |
| `texture.layout` | `packed` or `grid` |
| `texture.padding`, `texture.extrude`, `texture.max_size` | `1`, `1`, `2048` |
| `texture.compression` | `none` (lossless) or `project` (the project's sprite texture rules) |

### The loop

1. `set_sprite_import_settings {paths, settings}` without `output`: a preview (frames, pages and
   their sizes, clips with lengths, slices, warnings; `include_preview` adds a contact sheet).
   Nothing is written.
2. The same arguments with `output: true`: the metas are written as one undo step
   (`undo {scope: "project"}`) and the files are imported again; the result has the outputs.
3. When a person saves the file in Aseprite, the editor imports it again by itself: read
   `get_asset_info` again for the new outputs. The next call's `external_changes.problems` lists
   what the import warned about.

`view_asset` on the file shows the imported frames as a contact sheet with frame indices and tag
bands. `get_animation {clip: "assets/sprites/hero.aseprite#walk"}` reads a tag clip's keys.

### Errors

Every error has `kind`, `field`, `message` and `fix`:

| Kind | Meaning |
|---|---|
| `not_aseprite`, `truncated`, `corrupt_chunk`, `too_large`, `unsupported_depth` | the file cannot be read (`field`: the chunk and offset) |
| `unknown_layer`, `unknown_tag`, `unknown_slice` | a setting names something the file lacks; `fix` lists what it has |
| `invalid_settings` | a key or value is wrong (`field`: the key) |
| `read_only_clip` | `edit_animation` on a tag clip |
| `unknown_frame`, `not_a_sheet` | `set_sprite_frames` named a frame or sheet that is not there |
| `sheet_conflict` | `convert`: the texture already has another Sprite Mode; `fix` says to keep the sprite inline |
| `frame_too_large` | an atlas frame does not fit `max_size` (`field`: the frame) |
| `missing_member`, `double_packed` | an atlas member is gone; a source is packed by two atlases in use |
| `atlas_version` | the `.spriteatlas` was written by a newer editor (read-only) |
| `import_failed` | anything else; the message says what |

## Sprites from sheets: `set_sprite_frames`

- `sheet`: an `.aseprite` file or a texture, project-relative (`assets/sprites/hero.aseprite`) or
  relative to the assets folder (`sprites/hero.aseprite`), as `set_properties` takes every asset
  path; the scene stores the second form. The Sprite takes its frames from it (its inline
  frames and texture are then unused). `frame` is an index or a frame name. With an `.aseprite`
  sheet, `clips` (default `true`) lists the tag clips on the GameObject's Animation Player (added
  when missing, Default Clip a tag named `idle`, else the first, Play Automatically on).
- `create` instead of `entity` makes the GameObject; with an `.aseprite` sheet it also gets the
  file's sprite properties (user properties named `<component>.<property>`, such as
  `light2d.intensity`), as dropping the file in the Scene view does.
- Without `sheet`: `texture` with `slice` (row-major cells: `tile_size`, `columns`, `rows`,
  `offset`, `padding`, `count`, `names`, `prefix` (default `frame_`), `sheet_size` when the image is unreadable) or
  `frames` (pixel rects `[x, y, w, h]` from the image's top-left). They write the texture's
  Sprite Mode (Multiple) and make the Sprite show one of its frames, so every sprite of that texture
  can use them; `inline: true` keeps them in the Sprite instead (legacy). `frames` join the frames
  the texture already has: a rect it has is that frame, a name it has takes the new rect, the rest
  are added at the end, so the frames other sprites show keep their indices (`frame_indices` in the
  result). `slice` rewrites the whole Sprite Mode.
- `convert: true` moves a legacy Sprite's inline frames into its texture's Sprite Mode (names and
  order kept, so clip keys and Sprite Animations keep their indices); `all_users: true` converts
  every sprite of the project using that texture with the same frames (open and closed scenes,
  prefabs). One `undo {scope: "project"}` restores all of it.
- `frame` (default 0, an index into the call's frames) picks the frame shown; `resize` (default true)
  makes the Sprite native: `0` width and height, each texture and frame at its own size; `size` sets
  its own; `pivot` takes a preset or `frame` (the frame's own pivot, a texture's centre). The result's
  `native` says which.
- A Sprite's first image, a texture or a `sheet` (texture drop, Inspector, `set_sprite_frames`,
  `set_properties`, `create_entity`), makes it native and its pivot `frame`, unless the same call
  sets its width, height, size or pivot, or it had been sized or pivoted before: those stand. A
  saved sprite keeps its stored size and pivot.
- Animate: an Animation Player with the tag clips, `set_sprite_animation`, or scripts:
  `Sprite:setFrame(index or name)`, `Sprite:playTag("walk")`.

## Slice colliders

A Rigidbody 2D collider with `slice: "<name>"` is that slice's box on every frame of a sheet
Sprite (rebuilt when the box changes) and has no shape on frames where the slice is hidden. The
Sprite Inspector's **Create Colliders from Slices** adds one per slice (Is Trigger when the slice's
user data has `sensor: true`). Over MCP set the collider list with `set_properties`
(`rigidbody2d.colliders`) giving each collider a `slice`.

## Sheets: a texture's Sprite Mode

A texture is a sheet of its own frames when its import settings say so (`import.spriteSheet` in
its meta), with no atlas needed:

| Mode | Frames |
|---|---|
| `single` (default) | the whole image, named by its stem |
| `grid` | `cell [w, h]`, `offset [x, y]`, `spacing [x, y]`, `count` (0: all), `skip_empty` (default true), `prefix` |
| `multiple` | `frames: [{name, rect: [x, y, w, h], pivot?: [x, y], border?: [l, t, r, b]}]` |

`pivot` is the default of frames without their own: a preset (`bottom_center`, ...) or `[x, y]`
normalized from the bottom-left. A file named `name@WxH.png` (`coin@16x16.png`) is a grid of
`W x H` cells named `coin_0`, `coin_1`... without anything written. `get_asset_info` on a texture
reports `sprite_mode` (the settings, where they come from, the frames) and `packed_in`. A frame
with a `border` can be drawn **Sliced** (`set_properties` `{component: "sprite", property: "drawMode", value: "sliced"}` with a
`width` and `height`): corners keep their size, edges and centre stretch.

## Photoshop layers: `import_mode: layers`

A `.psd` or `.psb` is one flattened texture by default. `set_texture_import_settings` with
`settings: {import_mode: "layers"}` makes every visible pixel layer a sprite of one packed sheet
(the document is its sheet, each frame named after its layer, key `layer:<id>`), and writes
`<file>.prefab` beside it (`art/hero.psd.prefab`): a Sprite per layer at its place, layer groups as
parents, stack order as Order in Layer. The result lists `layers` (sprites, prefab, warnings);
`instantiate_prefab` places them. A reimport (the file saved again) keeps each layer's key and
prefab GameObject when layers are renamed or reordered. `character_rig: true` adds the layers'
skin bones to the prefab as GameObjects with each layer's Sprite Skin bound to them.

## Skinning: `edit_sprite_skin`

A Sprite bends with bones (Unity's Sprite Skin). The skin belongs to the frame and lives in the
meta of its source (a texture, or a PSD/PSB in Layers mode), so every Sprite of that frame shares
it. Coordinates are the frame's pixels: top-left origin, y down.

1. `bones: {create: [{name, head: [x, y], tail: [x, y], parent?}]}` (`remove: [names]`).
2. `auto_geometry: true` (or `{cell_size, alpha_tolerance}`): a triangle grid over the opaque pixels.
3. `auto_weights: true`, or `set_weights: [{bone, weight, vertices | rect}]`; weight 1 on all
   vertices binds a rigid part to one bone.

One call may do all three, and it is one undo step (scope timeline). It makes a GameObject per
bone under the Sprite at the rest pose and binds the Sprite Skin (`bind: false` edits the skin
only). Pose by moving or rotating the bone GameObjects (`set_properties` transform, clips, Lua);
a call with no edit reads the skin.

## Atlases

A `.spriteatlas` packs textures, `.aseprite` files and folders of them into a few shared pages,
lossless for pixel art. Sprites keep referencing their source (`sheet: assets/items/sword.png`):
once an atlas in use packs it, they draw it from the atlas page, with the same frame names, order,
sizes and pivots. Key clips on the source sheet, not the atlas. Load an atlas by path in Lua:
`SpriteSheet.load("ui/icons.spriteatlas"):getFrame("sword")`.

1. `edit_sprite_atlas {path, create: true, add: ["assets/items", "assets/sprites/hero.aseprite"]}`
   without `output`: a pack in memory (pages, frames, usage, duplicates, warnings, page images
   unless `include_pages: false`). Nothing is written.
2. The same arguments with `output: true`: the file is written (one project undo step) and built.
3. `get_sprite_atlas {path}` reads the build: pages (size, frames, `used_percent`, VRAM), frames
   (`search` by name, `member:<path>`, `page:<n>`; `limit`, `page`), warnings, `build_state`. A
   texture or `.aseprite` path gives the atlas that packs it and its placements.

`remove` drops a member, or excludes a file inside a folder member. `settings` (partial; with
`platform` only that family's `max_size`): `max_size` 32-8192 (2048), `padding` 0-16 (1),
`extrude` 0-4 (1), `trim` (true; bordered frames never), `keep_members_together` (true),
`power_of_two`, `square` (false), `compression` `auto` (lossless when a member is an `.aseprite`
file, a lossless or Sprite-Mode texture) / `lossless` / `platform_default`, `filter` `auto` /
`point` / `bilinear` (bilinear extrudes at least 2), `include_in_build` (true).

Reading waste: `usage_percent` is the trimmed frame area over the page area; `worst_members` lists
the members with the most transparent pixels trimmed away; a page far below the others is a
member that would fit elsewhere with a larger `max_size` or `keep_members_together: false`.

Project setting `sprite_atlas.mode` (Project Settings > 2D): `enabled` (the editor, Play and
builds draw from atlases), `enabled_for_builds` (only builds), `disabled`. Exports build each atlas
for their platform family (`max_size` overrides) and leave out a packed texture that only sprites
read.

## Flip and Size

`sprite.flipX` mirrors the quad about its pivot (with Sprite Batch, Dynamic Batching and Sliced
too). `sprite.mirrorY` (Lua `sprite.flipY`, Unity's Flip Y) draws the image upside down in its quad,
against the camera's orientation; `flipY` / `automaticFlipY` are that orientation (true on a world
camera, set from it while automatic). `sprite.size` ([x, y], world units, Unity's
`SpriteRenderer.size`) sets the quad's size in every draw mode, Sliced corners unscaled; an axis at 0
keeps `width`/`height` over Pixels Per Unit.
Lua: `sprite.flipX`, `sprite.flipY`, `sprite.size = Vector2(1, 1)`, `go:setScale(x, y, z)`.

## Shared materials

One `.material` file (`link_material`) serves sprites and tilemaps of different textures and atlas
frames: each keeps its own texture, the file brings the rest (a sprite without a texture takes the
file's base colour texture).

## Legacy inline frames

`jasperengine-editor check --project P --sprites` lists the sprites that still carry inline
frames and the atlas problems (exit 1 on an atlas error). Convert them with
`set_sprite_frames {entity, convert: true, all_users: true}`, the Inspector's **Convert to Sprite
Sheet** or **Assets > Convert Inline Sprite Frames...**.

## Drawing

`create_sprite`, `get_sprite`, `read_sprite_pixels`, `edit_sprite`, `render_sprite` and
`diff_sprite` (group `sprites`) edit `.aseprite` / `.ase` files (and plain `.png` files) directly.
They need no open step: the project file is the document. A person's copy in Aseprite is the same
file, so never fight a person's save: when `edit_sprite` says `sprite_changed`, read again.

**Frames are numbered from 1, as Aseprite shows them. Layers are a name, a group path
(`"Body/Arm"`) or an index from 0 at the bottom.** A frame is an integer, a list, a tag name or
`"all"`. Colours are a palette index, `"#rrggbb"`, `"#rrggbbaa"` or `"transparent"`. On an indexed
sprite a hex colour must be in the palette exactly (the error names the nearest index and the
`palette` op that adds it). Index 0 of an indexed sprite is its transparent index.

### The loop

1. `get_sprite` for the structure, no pixels.
2. `render_sprite` to look (a 32 x 32 at 8x costs about 90 tokens, its full grid about 450).
3. `read_sprite_pixels {rect}` on the part to change.
4. `edit_sprite` with a batch of ops and `lint: true`; the reply echoes what changed.
5. `render_sprite {highlight: "last_edit"}` to see the edit.
6. Fix the worst lint spot (a spot's `[frame, x, y]` goes straight into a `pixel` op), and repeat.

`expect_revision` on every call when a person may be editing. `undo {scope: "timeline",
expect_top_id: <the result's undo id>}` takes back only your own step. A person's Ctrl+Z undoes
agent steps too; a step refused because the file changed outside the editor stays in the history.
Render size: `max_width` caps the image; a single small sprite with the default 1,024 is costly,
pass 256. A file a person edits in Aseprite should be reopened there after an agent edit.

### Grids

`read_sprite_pixels`, the `edit_sprite` echo and `diff_sprite` return rows:

- `chars` (palettes up to 62 entries): `.` = 0, `1`-`9` = 1-9, `a`-`z` = 10-35, `A`-`Z` = 36-61.
  `5` is index 5, `b` is 11, `0` also reads as 0.
- `hex2` (larger palettes): `00`-`ff` per pixel.
- `legend` (RGBA): characters assigned in order of first appearance, with `legend: {"1":
  "#rrggbbaa"}`; `.` is alpha 0.
- `hex8` (RGBA, past 61 colours in a region): `rrggbbaa` per pixel.

`paste` takes the same rows. `-` and space keep the pixel (`--` in `hex2`, `--------` in `hex8`);
every other character writes, `.` included. `blend: "over"` also keeps index 0 / alpha 0. A
`diff_sprite` frame's `rows` and `encoding` paste back as a patch at `bbox`'s `[x, y]`.

### edit_sprite

`{sprite, ops: [...], frame, layer, symmetry: {x, y, diagonal}, echo, echo_max, image, lint,
expect_revision}`. `frame` and `layer` are defaults for ops that name none (frame 1, the topmost
visible pixel layer). Ops run in order on a copy; any failure leaves the file as it was and names
`op_index`. Field mistakes fail before any op runs (`bad_op_field` lists the op's fields).

Every pixel op takes `frame`, `layer` and `ignore_selection`. `points` are `[[x, y], ...]`, `rect`
is `[x, y, w, h]`, ops outside the canvas are clipped, and an op that changes nothing warns
`nothing_drawn`.

| op | fields |
|---|---|
| `pixel` | `points`, `color` |
| `line` | `points` (2 or more), `color`, `thickness` 1-16, `pixel_perfect` (default true, removes L-corners) |
| `rect` | `rect`, `color`, `fill`, `thickness`, `radius` 0-64 |
| `ellipse` | `rect` (the box it fits), `color`, `fill`, `thickness` |
| `polygon` | `points` (3 or more), `color`, `fill` (even-odd) |
| `paste` | `rows`, `at`, `encoding` auto\|chars\|hex2\|legend\|hex8, `legend`, `blend` replace\|over |
| `fill` | `at`, `color`, `tolerance` 0-255, `contiguous` (default true), `connectivity` 4\|8, `sample` layer\|composite |
| `replace` | `from`, `to`, `tolerance`, `rect` |
| `dither` | `colors` [a, b], `pattern` bayer2\|bayer4\|bayer8\|bayer16\|checker, `level` 0-1 or `gradient` {`from`, `to`, `kind` linear\|radial}, `rect` |
| `clear` | `rect` (else the selection, else the cel) |
| `outline`, `inline` | `color`, `width` 1-10, `shape` diamond\|circle\|square |
| `shade` | `mode` simple\|hue_shift\|ramp, `direction` lighten\|darken, `amount` 0-100, `hue`, `saturation`, `value`, `ramp` [indices] or `ramp_name` (a palette's ramp), `points`, `rect`, `match` (a colour), `palette_mode` snap\|add |
| `shift` | `by` [dx, dy], `wrap`, `rect` |
| `flip` | `axis` x\|y, `rect` |
| `rotate` | `angle` (clockwise degrees), `method` auto\|cleanedge\|rotxel\|omniscale\|nearest, `pivot` [x, y] (halves allowed), `rect` |
| `scale` | `factor` 2-4, `method` nearest\|scale2x\|scale3x, `tolerance`, `rect` |
| `mirror` | `axis` x\|y, `from_side` left\|right\|top\|bottom, `at` (the axis), `rect` |
| `copy` | `source` {`frame`, `layer`, `rect`}, `at`, `to_frame`, `to_layer`, `blend`, `cut` |
| `select` | `shape` rect\|ellipse\|polygon\|color\|all\|none\|invert, `select_mode` replace\|add\|subtract\|intersect, `rect`, `points`, `at`, `tolerance`, `contiguous` |
| `layer` | `action` add\|remove\|rename\|move\|set, `name` (or `index`), `new_name`, `at` (position in its group, 0 is the bottom), `visible`, `opacity`, `blend_mode`, `group` |
| `frame` | `action` add\|remove\|move\|duplicate\|set, `at`, `count`, `copy`, `link`, `duration_ms`, `from`, `to` |
| `tag` | `action` set\|remove, `name`, `new_name`, `from`, `to`, `direction`, `repeat`, `color` |
| `slice` | `action` set\|remove, `name`, `new_name`, `rect`, `pivot`, `center` |
| `cel` | `action` link\|unlink\|clear\|set, `frame`, `layer`, `from` (the frame linked to), `opacity`, `z_index` |
| `palette` | `action` set\|add\|replace\|load, `colors`, `index`, `color`, `asset` (a `.palette`), `remap` keep_indices\|nearest |
| `canvas` | `action` resize\|crop\|convert, `size` [w, h], `anchor`, `rect`, `mode` indexed\|rgba, `snap` |

A `select` holds for the rest of the batch: paint ops change only selected pixels unless
`ignore_selection` is set, and the next call starts with none. Transforms and `copy` take the selected
pixels (`copy` when `source.rect` is absent) and place them where the op says, inside the selection or
not. Transforms act on `rect`, else the selection's bounds, else the whole canvas.

`get_sprite` lists `frames` as runs of one duration: `{"frame": 1, "to": 4, "duration_ms": 100}` is
frames 1 to 4 at 100 ms (`to` is left out for a single frame). Empty lists and defaults (`transparent_index`
0, a cel's `layer` 0) are left out.

`symmetry` mirrors `pixel`, `line`, `rect`, `ellipse`, `polygon`, `fill` seeds, `paste` and `shade`
points: `x: true` about the canvas centre, `x: 15.5` about an axis in pixels, `diagonal: "xy"`,
`"x_minus_y"` or `"both"`.

Plain PNG sprites take the pixel ops and `palette` / `canvas`; other structure ops fail with
`png_structure`, whose fix is `create_sprite {from: <the png>}`.

### Animations

`frame {action: "add"}` copies the previous frame's cels (`link: true` links them, `copy: false`
leaves it empty). Build a walk with `frame add` + `copy` + small edits, then `tag {action: "set",
name: "walk", from, to}`. Prefer shading with a ramp (`shade {mode: "ramp"}`) to new colours.

### Lints

`edit_sprite {lint: true}` runs every applicable lint of `jasper://docs/pixel-art` on the touched
frames; a list of ids runs those. The result lists only what did not pass, and lints never block a
write.
