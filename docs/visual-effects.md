# Visual Effects

A **Visual Effect** (`.vfx`) is one asset holding a short clip of timed layers on embedded paths: a
slash, a projectile, an impact, an aura. Every frame is a function of time, so any moment can be
previewed, scrubbed or captured. It is a timeline of layers, not a graph. Spec:
[specs/VFX-visual-effects.md](specs/VFX-visual-effects.md).

| Page | What it covers |
|---|---|
| [editor/visual-effect-designer.md](editor/visual-effect-designer.md) | Authoring: the Visual Effect Designer window, its timeline, Properties, Library, Bake and Record |
| [visual-effect.md](visual-effect.md) | Playing: the Visual Effect component, spawn handles, Lua `VisualEffect`, players |
| [mcp/guide/vfx.md](mcp/guide/vfx.md) | Agents: the `vfx` tool group, its ops, the checks and recipes |
| [perf/vfx.md](perf/vfx.md) | The `vfx_ref_20` benchmark |
| [../editor/resources/vfx/README.md](../editor/resources/vfx/README.md) | The file formats of the built-in library |

## The file

A `.vfx` is canonical JSON: two-space indent, members in a fixed order, and only the values that
differ from a default. The reader keeps members it does not know and writes them back. A file of a
newer `version` opens read-only and is never overwritten.

| Member | What it holds |
|---|---|
| `format`, `version` | `"jasperengine.vfx"` and the format version (1) |
| `guid` | the asset's GUID, in the file |
| `duration` | the clip's length in seconds |
| `loop` | the clip wraps at `duration` |
| `seed` | the seed every random value hashes with |
| `fromStarter` | the Starter id the effect was made from, when it was |
| `markers` | named times: `"impact": 0.12`, or `{"time", "sound"}` naming a `.soundevent` |
| `paths` | paths by id: a `template` (`line`, `arc`, `circle`, `rise`, `wave`, `spiral`, `helix`) with its parameters, or `knots` with `type` and `closed` |
| `gradients` | colour **roles** by id (`main`, `accent`, `smoke`) that layers name |
| `exposed` | parameters a game overrides per instance: `float`, `color` or `gradient`, with a default, a range and the fields they drive |
| `layers` | layers by id, each with `name`, `type`, `order` (0 at the back), `enabled`, `start`, `duration` and its kind's fields |
| `preview` | what only previews use: `camera`, `background`, `figure`, `look`, `backdrop`, `foreground` |
| `library` | on library items only: id, names, tags, synonyms, `provenance` |

A layer's `start` is seconds, or `{"at": "<marker>", "offset": <seconds>}`, which moves with the
marker. Its curves run over its own life `u = (t - start) / duration`, 0 to 1; a Ribbon's Width
Curve runs over its length instead. World layers have a `placement`: a fixed `position` and
`rotation`, a point on a path (`path`, `at`), or a path travelled over the layer's life (`from`,
`to`, `ease`), with `align` None, Path or Camera.

### Layer kinds

| Kind | `type` | What it draws |
|---|---|---|
| Particles | `particles` | one emitter, `inline` (the `.particles` form) or a referenced `effect`; it can emit along a path (the Path shape) and move particles along it (Follow Path) |
| Ribbon | `ribbon` | a strip along a path between a moving head and tail, with strands, helix and jitter |
| Mesh | `mesh` | a generated shape: Ring, Disc, Cylinder, Sphere, Dome, Torus, Plane, Spikes, Spike Burst |
| Screen | `screen` | a full-screen Flash and a camera Shake |
| Lettering | `lettering` | a `.titleart` word, in the world or on the screen |
| Overlay | `overlay` | Focus Lines, Speed Lines, Sunburst, Screentone or an Impact Frame over the screen |
| Occluder | `occluder` | an invisible shape that hides the effect behind it |
| Media | `media` | a card showing an image or a video, with an optional luma or chroma key |

Ribbons and Meshes share the Surface group: a pattern eroded by a cutoff and mapped through a
gradient, with a core boost, bands, and Additive from 0 (solid) to 1 (additive). One field table
per kind (`engine/core/vfx/VfxLayerFields.cpp`) lists every field with its default and range; the
Designer's Properties show it, and `get_vfx {layer_fields: "<kind>"}` returns it.

## Looks

The sixteen **Looks** (Anime Glow, Cel Shade, Ink And Paper, Ink Negative, Manga Tone, Pixel Art,
Game Boy, Neon Night, Pastel Dream, Comic Pop, Noir, Retro Tape, Hologram, Ember Gold, Frost,
Blueprint) are post-processing presets, ids `look/<slug>`. A Look belongs to a scene, not to an
effect: **Apply To Scene** in the Designer's Looks tab, or the post-processing presets of the
scene, writes its settings and its passes as one undo step. An effect's `preview.look` restyles
only its previews, thumbnails and, with Include Look, its bakes. Two passes serve the Looks,
`library:halftone` and `library:duotone`; a scene that does not list them pays nothing for them.

## Bake and the Baked render mode

**Bake** captures the effect with straight alpha, derived from a black and a white render of each
frame, into one of four outputs, each one undo step whose undo removes the files:

| Output | Files |
|---|---|
| Sprite Sheet | `<name>@<W>x<H>.png`, a plain grid the engine's grid naming slices as it is |
| PNG Sequence | `<name>_0000.png`, `<name>_0001.png`, ... |
| Still | `<name>.png` |
| Baked | `<name>.vfxbake.png` (4 px gutters, identical frames stored once) and `<name>.vfxbake.json` (the frame index, fps, pivot, world size and the recipe hash) |

At most 256 frames and 4,096 px a side. Editing the effect makes its Baked data stale.

A component's **Render Mode** Baked plays the Baked data as one camera-facing quad with frame
blending. Auto picks Baked on the Low device tier when a current bake exists, and Live otherwise.
An export ships the Baked data only while it is current.

**Record** writes an opaque MP4 or MOV of the preview at a fixed time step, through FFmpeg.

## Reduce Flashing

Project Settings > Graphics > Visual Effects > **Reduce Flashing** (`vfx.reduce_flashing`, 0 to 1,
default 1) scales every Flash and Impact Frame in Play and in builds; 0 removes them. A script's
`VisualEffect.reduceFlashing` overrides it at run time, for a game's own accessibility option. A
component's Screen Effects off drops that instance's flashes, shakes and overlays. The
`flash_rate` check warns above 3 flashes a second. These are guards, not a compliance claim.

## Limits

- **8-bit look.** Colour targets are 8-bit: an additive layer saturates at display white instead of
  feeding bloom. The surface shader whitens its own core (Core, Core Threshold, Intensity above 1),
  so the glow does not depend on HDR.
- **What a bake leaves out.** Screen, Overlay and Screen-space Lettering layers stay live and are
  never in a sheet. Soft Intersection is dropped with a warning: a capture has no scene to read.
- **Video is not frame-exact on the web.** A video Media card follows the effect's time exactly
  under a fixed time step wherever the Video Player is frame-exact; on the web source it can drift,
  and the `video_not_exact` check warns.
- **Analytic and Simulated particle layers.** An Analytic emitter is a function of time: seeks are
  exact and loops have no seam. A Simulated emitter keeps state: a backward seek re-simulates from
  zero, and the `simulated_layer` check says so. Analytic emitters have a narrower module set (no
  noise, trails or sub-emitters).
- **Optional player modules.** Lettering needs the `titleart` module, video Media `video`, and marker
  sounds `soundlayer`. A compiled game keeps the ones its effects need; a player without one skips
  that layer or sound and logs it once, and the `module_off` check says so before export.
- **Cost figures are estimates.** The editor's cost numbers come from a bench table, not from a
  device, and no metric judges the look: look at the filmstrip.

The ported maths and library constants, and their licence, are listed in
[NOTICE.md](../NOTICE.md), "Visual Effects".
