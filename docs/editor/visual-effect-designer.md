# The Visual Effect Designer

**Window > Visual Effects > Visual Effect Designer** is where you author a Visual Effect (`.vfx`): a
short clip of timed layers on a path, such as a slash, a projectile, an impact or an aura. You draw a
path, stack layers on a timeline and restyle the result. Every frame is a function of time, so you can
scrub to any moment. Spec: `docs/specs/VFX-visual-effects.md` (R62 to R89). Unity users know the name
from VFX Graph, but this is a timeline of layers, not a graph.

## Opening it

- **Double-click a `.vfx` file** in the Project window, or use **Open in Visual Effect Designer** on the
  Inspector's asset page. Assets > Create > Visual Effect makes a new one.
- **Window > Visual Effects > Visual Effect Designer**, the search palette, or a layout preset that
  holds it. It docks beside the Scene and Game views, and reopens on the last effect it showed.
- Agents: `focus_window {window: "vfx_designer", vfx_designer: {...}}` opens it and drives it (see
  [Agents](#agents)). `editor_status` reports it under `ui.vfx_designer`, and `screenshot {view:
  "vfx_designer"}` captures it.

A closed Designer costs nothing: it holds no preview, thumbnail or render target, and runs no job.

## Regions

One window with internal regions. Drag the gaps between them to resize; the chevrons collapse them.
Below 960 px wide they become tabs (Viewport, Properties, Timeline, Library, Checks).

- **Toolbar**: the effect's name (a lock when it is read-only), the viewport tools (Orbit, Draw Path and
  its plane), **Add Layer**, **Variations**, **Save To Library**, **Bake**, **Record**, **In Context**
  and **Checks**.
- **Library** (left): Starters, Kits, Layer Presets, Color Schemes, Looks and Paths. Hovering a scheme,
  a style or a Look previews it; a click applies it as one undo step.
- **Viewport** (centre): a private preview with its own clock and seed. Orbit, pan and zoom; **Reframe**;
  the view toggles **Paths**, **Grid**, **Figure** (a 1.75 m dummy) and **Bloom**; the background; and
  **Reroll**, which changes the preview seed only (the effect's own Seed is a field). The statistics
  line shows particles, draws and live layers. An edit keeps the time and the seed.
- **Properties** (right): the selected layers' fields, or the effect's own fields when nothing is
  selected, or a path's.
- **Timeline** (bottom): one row per layer, the markers lane and the transport.

## Timeline

Rows are listed front first: the top row draws in front. Each row has a preview-only **eye** and
**solo**, a type colour, the name (double-click renames it) and a bar. A Particles bar has a thin tail
for how long its particles outlive it. A disabled layer is dimmed. The eye and solo change only the
preview: they write nothing and are not undo steps.

- Drag a bar to move it, an edge to retime it. Bars snap to the playhead, markers, other bars' edges,
  zero, the end and the ruler's ticks; hold **Ctrl** for no snapping. **Shift** and **Ctrl** add to the
  selection, and a marquee selects many; a drag moves the selection together.
- A bar that follows a marker shows a link and moves with the marker; dragging it changes its offset.
  **Alt**-drag detaches it.
- Drag a row's header to reorder the layers.
- The **markers lane** adds (right-click or **M**), moves, renames and deletes markers.
- Wheel to zoom the time axis, middle-drag to pan it.
- **Esc** during a drag puts everything back and leaves no undo step. A whole drag is one undo step.

The transport has Home, previous frame (**,**), Play/Pause (**Space**), next frame (**.**), End, the
preview's Loop, the speed, a loop **Range** (the selected layer's bar), the time in seconds and the
effect's **Duration**. Shortening Duration pulls the bars that would run past it inside, in the same
undo step. Scrub on the ruler or on empty track space.

## Properties

The rows come from the layer's field table, grouped as it groups them: **Layer** (Name, Enabled, Start,
Duration), **Placement**, then the kind's own groups (for a Ribbon: Ribbon, Strands, Jitter, Surface).

- Drag a row's label to scrub it (Shift x10, Alt x0.1), or click it to type.
- A value that differs from its default has a reset arrow. Right-click a group's header for **Reset**,
  **Copy** and **Paste** of the whole group.
- The search box filters the rows by name or group.
- A field shows only when it applies: Spike Count appears once a Mesh's Shape has spikes.
- With several layers selected, the rows are the fields they share, and an edit changes them all.
- Warnings at the top name their fix, such as "A Ribbon needs a path. Pick one under Placement, or use
  Draw Path."
- Start shows the marker a layer follows, with **Detach**, or **Attach to Marker**.
- A curve field opens the shared Curve window, which shows the playhead in the layer's life. The chips
  under it set a shape in one click: Flat, Rise, Fall, Bell, Fade, Sustain, Flash Out, Expand, Pop,
  Contract and Pulse. They are the built-in **Visual Effects** curve presets, also listed in the Curve
  window.
- A gradient field offers the effect's gradient roles first, then **Custom** (its own ramp), then the
  element gradients (Fire, Ice, Holy and the others).
- A Particles layer shows when and where it plays, and **Open in Particle Effect**, which opens its
  emitter in the [Particle Effect window](particle-effect.md). A referenced `.particles` opens as the
  file. An inline emitter opens as part of this effect: each edit there is one undo step of the Visual
  Effect.

With nothing selected, Properties shows the effect: Duration, Loop and Seed; the markers; the gradient
roles (add, rename, delete); the exposed parameters with their default, range and targets (fields marked
Exposable); and the paths. A path's rows show its template (one click changes it) with its parameters,
or its knots and Closed. They also list the layers it **drives**, and **Attach a layer** puts another
layer on it.

## Adding layers

**Add Layer** lists the eight kinds (Particles, Ribbon, Mesh, Screen, Lettering, Overlay, Occluder,
Media) and the **Layer Presets**. A new layer is visible at once:

- it attaches to the active path;
- a Ribbon with no path adds an Arc;
- Overlay and Lettering layers start at the playhead;
- the playhead moves when the new layer would not show there.

**Lettering** can start from text and an sfx title template (Impact, Rumble, Bang, Slash, Pop, Emote).
The `.titleart` it writes beside the effect is part of the same undo step.

## Layers and keys

While the Designer has focus its keys are its own (context **Visual Effect Designer** in Edit >
Shortcuts):

| Key | Command |
|---|---|
| Space | Play / Pause |
| V | Orbit Tool |
| D | Draw Path Tool |
| , and . | Previous and Next Frame |
| Home, End | Go to Start, Go to End |
| M | Add Marker |
| Delete, Backspace | Delete (a knot, a marker, or the layers) |
| Ctrl+D | Duplicate Layers |
| Ctrl+C, Ctrl+V | Copy and Paste Layers (also between effects) |
| Ctrl+A | Select All Layers |
| F | Frame Selection |

Edit > Delete, Duplicate, Copy, Paste, Select All and Frame Selected act on the Designer while it has
focus, never on the scene. Copied layers are text on the clipboard (`add_layer` ops), so they paste
into another effect. A start on a marker the other effect lacks becomes seconds, and a missing path is
left out.

Every edit is one named step on the project's undo history. A drag is one step; an edit that changes
nothing makes none. Selection, the eye, solo, the clock and the view are not undo steps.

## Filmstrip and Checks

**Checks** opens the region under Properties. **Run Checks** renders the same filmstrip and the same
check rows as `preview_vfx`, from the same request builder; Frames 0 gives the report alone. A row with
a **Fix** applies that single edit as one undo step. Cost figures are estimates, not measurements on a
device, and no metric can judge the look: look at the filmstrip.

## In Context

**In Context** plays the effect over the open scene, at the selected GameObject whose Visual Effect plays
this file, with the scene's post-processing. The Scene view shows it, and it follows the Designer's
clock. Turning it off puts the scene back exactly as it was; nothing is saved and nothing is an undo step.

## Bake and Record

**Bake** and **Record** open their options as panels inside the window: a sprite sheet, a PNG
sequence, a still or the Baked data for low-end devices; or a video of the preview through FFmpeg.

## Agents

`focus_window {window: "vfx_designer", vfx_designer: {...}}` applies its keys in this order, each one
through the window's scripted API (what its buttons and keys call):

`path`, `select` (layer names or ids), `select_path`, `search`, `tool` (`orbit`, `draw_path`), `hide`
(`{layer, hidden}`), `solo`, `duration`, `reorder` (front first), `add_layer` (`{type | preset, text?,
template?}`), `drag` (`{layer, by, edge?: body | start | end, cancel?, detach?}`), `drag_marker`
(`{marker, by, cancel?}`), `set` (`{field, value}`, null resets), `curve_chip` (`{field, chip}`),
`reset_group`, `open_particles`, `in_context`, `checks` (`{frames}`), `fix`, `command` (a
`vfxDesigner.*` id), `play`, `time`, `step`.

An unknown key fails, listing the valid ones. The result's `state` (also `editor_status.ui.vfx_designer`)
has the effect, its rev, the clock, the rows front first, the markers, the selection, the Properties
rows the search leaves, the warnings, In Context and the last check rows. Edits by agents go through
`edit_vfx` (group `vfx`); this window is for seeing and driving what a person does.

The Designer's per-user view state (region sizes, toggles, the Library's favourites and recents) is
kept in `.jasperengine/user/visual-effect-designer.yaml`, which is not committed.
