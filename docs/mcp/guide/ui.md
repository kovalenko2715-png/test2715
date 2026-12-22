# Native UI (`jasper://docs/ui`)

The component UI (Image, Text, Button, Panel, Scrollbar, Slider, Progressbar, InputField, Layout Group:
Unity's uGUI) built with `create_ui` or GameObject > UI. Layout rules: the `create_ui` and
`set_rect_layout` tool descriptions. Here: Canvas Group, Buttons (states, transitions, keyboard,
gamepad and TV navigation), UI scaling (Canvas Scaler), fitting text to its box, text in the 3D
world, text outline and shadow, text effects, particles in the UI. The HTML/CSS UI is a separate system (`jasper://docs/html-ui`)
that shares the Canvas Scaler and has `text-effect` and `<particle-system>`.

Across scenes (a UI scene over a level, the persistent scene over both) a press and the mouse's
hover go to what is drawn on top: the UI of the later scene layer, documents or component UI.
What blocks them is what blocks them inside a scene and from the game: any active, visible Image
(transparent too) unless it ignores events or a Canvas Group stops raycasts; a GameObject
without an Image lets the press through.

## Canvas Group

Unity's CanvasGroup (component key `canvasgroup`, "Canvas Group"): it affects the GameObject it
is on and every descendant.

| Field | Effect |
|---|---|
| `alpha` (0-1) | multiplied into every UI element's draw alpha; nested groups multiply. The elements' own colours are unchanged (`Image.color` reads back as set) |
| `interactable` | false: Buttons (no press, no click, the disabled look), Input Fields (no focus; a focused one loses it), Scrollbars and Sliders (no drag) and Panels (no move, resize or bring-to-front) stop reacting. Plain pointer callbacks (`ui.onClick` of an Image) still fire, as Unity's EventTrigger |
| `blocksRaycasts` | false: pointers go through the elements below to whatever is behind |
| `ignoreParentGroups` | the groups above stop counting |
| `renderMode` | `PER_ELEMENT` (Unity) or `FLATTEN` (CSS opacity), below |

**The chain rule.** An element's chain is the enabled groups from the element itself up to the
root, stopping after (and including) the first one with `ignoreParentGroups`. Alpha is the
product over the chain, interactable and blocksRaycasts the AND. A disabled group (or one on an
inactive GameObject) does not count. Unlike Unity, a child with `ignoreParentGroups` under a
parent at alpha 0 still shows at its own alpha.

**Hiding a panel like Unity.** Alpha 0 still blocks clicks (Unity, CSS `opacity: 0`): set
`alpha = 0, interactable = false, blocksRaycasts = false` (the game's DelayedUI does it in
`onEnable`). Effective interactability: `rt:isInteractable()` (groups and the widget's own
`disabled`); `rt:getInheritedAlpha()`, `rt:getGroupsAllowInteraction()`,
`rt:getGroupsBlockRaycasts()` walk the chain on demand.

**Drag and drop (Garden inventory).** In `onDragStart` set `group.alpha = 0.6` and
`group.blocksRaycasts = false`: the dragged item keeps receiving `onDrag`/`onDragEnd` (a captured
press continues), and the element under the pointer at the release is the slot behind it.
Restore both on drop.

**Fades.** `CanvasGroup(self.scene, self.entity)` wraps the GameObject's group (adding one when
missing); `self.object:getCanvasGroup()` is nil without one.
```lua
local group = CanvasGroup(self.scene, self.entity)
group:fadeOut(0.25, {deactivate = true})              -- LeanTween.alphaCanvas(cg, 0, .25) + SetActive(false)
group:fadeTo(1, 0.3, {ease = EaseType.QUAD_OUT, unscaled = true, onComplete = function() print("shown") end})
group:stopFade(true)                                  -- jump to the end (completes it)
```
A fade is an AlphaTween on the group (`alphaTarget = CANVAS_GROUP`) from the current alpha; a new
fade stops the group's previous one. On completion the final alpha is written, then `onComplete`
runs (main thread), then the GameObject is deactivated when asked. `unscaled` keeps it running
at time scale 0 (pause menus). The tween goes with the group and with the scene. A plain
`AlphaTween` whose target has an enabled Canvas Group fades the group (`alphaTarget = AUTO`;
`COLOR` forces the colour alpha).

**Animation clips.** Property tracks `component: "canvasgroup"`, `property: "alpha"` (Unity
`m_Alpha`), and the bools `interactable`, `blocksRaycasts`, `ignoreParentGroups`, `enabled`
(jasper://docs/animation, Property tracks).

**Render modes.** `PER_ELEMENT` multiplies each element's alpha at no extra draw cost: overlapping
children show through each other (darker overlaps). `FLATTEN` draws the subtree into a layer and
composites it once at the group's alpha, so overlaps look like the front element (CSS `opacity`,
Godot CanvasGroup). Its cost, only while its alpha is strictly between 0 and 1 and the subtree has
two or more UI elements: per camera that draws it, one offscreen pass before the camera's own (a
target the size of the screen, cleared; flattened siblings elsewhere on screen share one) and one
textured quad over the subtree's bounds; the colour pass is not broken. Keep at most two flattened
groups fading at once on mobile. Trade-offs: additive and multiply children blend
against the layer, not the background; `ignoreParentGroups` children inside a flattened group are
still composited at its alpha; UI particles and sprites in the subtree are faded per element and drawn
over the layer; a stencil mask above a flattened group does not clip inside it (put the mask inside
the group, or use a Panel's scissor); at alpha 0 the whole subtree is skipped (masks included); more
than 4 nested layers fall back to Per Element.

**What it does not affect.** HTML UI documents (use CSS `opacity` / `pointer-events`), sprites,
meshes and line renderers (as in Unity, only UI elements). UI particles (Points under a
RectTransform) are faded. A custom UI shader receives the factor in `uiParams.color`; one that
ignores it does not fade, but still hides at alpha 0.

**MCP.** `create_ui` nodes take `canvas_group: true | {alpha, interactable, blocks_raycasts,
ignore_parent_groups, render_mode}`; `add_component canvasgroup` + `set_properties` /
`set_runtime_property canvasgroup.alpha`; `get_entity` and `get_runtime_entity` of an element
under a group return `canvas_group_state {inherited_alpha, interactable, blocks_raycasts,
group}`. Check the look with `screenshot` pixels and clicks with `send_input` + `eval_lua`.

**Behaviour changes in scenes without Canvas Groups** (intended, Unity-like): an InputField whose own
`disabled` is set no longer takes the focus on a press (and typing does not reach it); a Button that
is pressed when it becomes disabled is released (`onRelease`, no click) instead of staying pressed;
new Buttons' `colorDisabled` defaults to Unity's grey (sRGB 200, 200, 200, 128): saved scenes keep
the colour they stored, buttons made from Lua or MCP get the grey (set `colorDisabled` for another
look).

## Buttons: states and transitions

A Button is Unity's Selectable. Its state, in Unity's priority: **Disabled** (`disabled`, or a
non-interactable Canvas Group), **Pressed** (a pointer, or a Submit while held), **Selected** (the
scene's keyboard/gamepad selection), **Highlighted** (hovered), **Normal**.

| Field (Inspector name) | Effect |
|---|---|
| `transition` (Transition) | what the Button writes: `color_tint_and_sprite_swap` (default) the UI colour and texture, `color_tint` the colour, `sprite_swap` the texture, `none` nothing (animate the image yourself) |
| `colorNormal`, `colorHovered`, `colorPressed`, `colorSelected`, `colorDisabled` | the state colours (linear). They replace `ui.color` (Unity multiplies). An unset Selected colour takes Highlighted's |
| `textureNormal`, `textureHovered`, `texturePressed`, `textureSelected`, `textureDisabled` | the state textures; a state without one (or one still loading) shows Normal's |
| `fadeDuration` (Fade Duration) | seconds colour and scale take to change, on the UI clock: pause menus at time scale 0 fade too. 0 (default): at once; Unity's is 0.1 |
| `scaleHovered`, `scalePressed`, `scaleSelected` | the Transform's scale times this in that state (1: none); a scale the game sets meanwhile is kept |

What the transition writes belongs to the Button: the Canvas Renderer's Color and Texture rows are
read-only there, `set_properties`/`set_runtime_property` on `ui.color`/`ui.texture` are refused with
the field to edit, and Lua's `button.color` / `button:setTexture(path)` write Normal. Raw
`UIComponent.color` from a script is overwritten at the next state change.

The click is `onClick` (Lua `button.onClick`, C++ `REGISTER_BUTTON_EVENT(onClick, ...)`): released
over the button, or a Submit while selected. `onPress`/`onRelease` follow the hold; `onRelease`
fires off the button too.

**A 9-patch Button's label** is clipped by the Button's ancestors (a Panel), never by the Button's
own patch margins.

**The label is optional**, as Unity's Text child is: `delete_entities` on a Button's `Label` (an
icon-only On-Screen Button) deletes it alone, one undo step, and the Button keeps no label
(Lua `button.label = "text"` makes a new one).

**Behaviour changes for existing projects** (intended): a pressed, disabled or non-interactable
Button without its own state texture keeps its Normal texture (it drew a flat rectangle); a 9-patch
Button's label is no longer cut to the band between its margins; keys typed into an InputField no
longer reach the game's `onKeyDown`/`onCharInput` (Escape and F1-F25 excepted); `Engine.setCanvasSize`
and `Engine.scalingMode` at runtime update the cameras at once and fire `onCanvasChanged`; Lua's
`button.color` / `button:setTexture` set Normal; a stick held while a menu closes reaches the game;
Android TV's remote centre key arrives as `KEY_ENTER`. Navigation is opt-in: nothing changes until
a Button is selected.

## Sliders and Scrollbars

**Slider** (Unity's UI Slider; component key `slider`; Lua and C++ `Slider`): `create_ui` type `slider`
(`value`, `min`, `max`, `whole_numbers`, `direction`), `create_entity type=slider` or GameObject > UI >
Slider make it with Unity's children: Background, Fill Area > Fill, Handle Slide Area > Handle (plain
Images: restyle or resize them). The Slider writes only the anchors of its `fillRect` and `handleRect`
along `direction` (`left_to_right`, `right_to_left`, `bottom_to_top`, `top_to_bottom`). Make a vertical
slider with its direction (`create_ui`): setting `direction` later does not turn the children.

| Field | Effect |
|---|---|
| `value` | between `minValue` and `maxValue`; `wholeNumbers` rounds it |
| `minValue`, `maxValue` | the range (Lua `normalizedValue` is the value from 0 to 1) |
| `interactable` | false: no drag (a Canvas Group can also turn it off) |

How the value is set, and whether `onValueChanged(value)` fires:
- Lua `slider.value = v`, `slider.normalizedValue`, `slider.minValue` / `maxValue` / `wholeNumbers`:
  clamped at once; `onValueChanged` once when the value changed. A handler that sets the value again
  stops when the value is equal (Unity's rule).
- Lua `slider:setValueWithoutNotify(v)`: clamped, no `onValueChanged`.
- A mouse or finger drag: `onValueChanged` once per change. A press on the track jumps the value
  there; a press on the Handle drags it from where it was taken.
- `set_properties`, `set_runtime_property`, the Inspector, animation clips and `SliderComponent.value`
  from a script: clamped at the next UI update, no `onValueChanged`.

Listen with Lua `slider:getSliderComponent().onValueChanged:add(tag, fn)` or C++
`REGISTER_SLIDER_EVENT(onValueChanged, method)`. The whole Slider rect takes the press: on phones keep
a horizontal slider at least 44 px tall (vertical: 44 px wide); the Handle may be larger than the
track. Not in the Slider: keyboard and gamepad navigation (only Buttons are navigation targets) and
Handle state tints (tint it yourself when `interactable` changes).

**Scrollbar value.** `step` is the bar's position along its track, 0 (top or left) to 1; `barSize` is
the bar's share of the track (0 to 1). Lua `Scrollbar(scene, entity).step = v`,
`ScrollbarComponent.step` and `set_properties` all move the bar at the next UI update:
`needUpdateScrollbar` is internal, never set it. `onChange(step)` fires on a drag, not when a script
or a tool sets `step`. A Progressbar's `value` (0 to 1) works the same way.

## Clipping and anchors

- Two Image fields decide what its 9-patch margins do to its children:
  `image.childrenInsideMargins` (Children Inside Margins) lays them out against the rect inside the
  margins, and `image.clipChildren` (Clip Children) cuts them to it. A Button never cuts its
  children, so it has no Clip Children.
  - An Image or Button made by GameObject > UI, Add Component, `create_entity` or `create_ui` has
    both false, as in Unity: children are laid out against the whole rect and draw past its edge.
  - A Panel, Input Field, Progress Bar or Scrollbar keeps both true (body, text and fill inside
    the frame), and so does every Image a scene or prefab saved before held.
  - An Image made from Lua (`Image(scene)`) also starts with both true, so old scripts lay out as
    before. `image.childrenInsideMargins = false; image.clipChildren = false` makes it Unity's.
  - Turn them off on an existing Image with `set_properties {"image": {"childrenInsideMargins": false,
    "clipChildren": false}}`.
- `recttransform.ignoreScissor: true` (Ignore Scissor) on a child skips its parent Image's margins
  for both its layout and its clip, and it also drops the clip of every ancestor (a scrolled panel
  above). To let one child overflow a 9-patch, prefer turning the Image's two fields off. An
  On-Screen Stick's `Background` and `Handle` have it from GameObject > UI and `create_entity`, so
  the knob at full tilt is whole; a scene or prefab saved before scene format 13 gets it on load.
- `image.pixelsPerUnitMultiplier` (Pixels Per Unit Multiplier, default 1, at least 0.01): the
  patch margins cut the texture as they are and draw on screen divided by it (2 halves the
  corners, 0.5 doubles them). Children's margins and the clip follow the drawn size. A rect
  smaller than its two corners draws them overlapping, as before.
  - A Unity port puts sprite Pixels Per Unit / Canvas Reference Pixels Per Unit x Unity's
    multiplier here. This is derived from Unity's manual (Image.pixelsPerUnitMultiplier;
    CanvasScaler's Reference Pixels Per Unit: a sprite at that PPU draws one pixel per UI unit).
    A sprite at PPU 100 under the default 100 with multiplier 1 is 1.
- A RectTransform with an `anchorPreset` other than `none` places its anchor points and offsets
  itself at every layout. `set_properties` writing `anchorPoint*` or `anchorOffset*` turns the preset
  to `none` in the same undo step, so they hold; with a preset other than `none` in the same call it
  is refused. `set_rect_layout` (anchor, size, position, margins) sets them together.
- Without `usingAnchors` (Use Anchors) a RectTransform recomputes its anchor offsets from its position
  every frame. `set_properties` and `create_ui`'s `properties` writing `anchorPoint*` or
  `anchorOffset*` turn it on in the same step; with `usingAnchors: false` in the same call they are
  refused, and so is a `create_ui` node giving both `layout` and anchor fields. Lua's RectTransform
  sizes and offsets take any number and round it to the nearest whole unit (`100 / 3` is 33).

## Keyboard, gamepad and TV navigation

Each scene has at most one **selected** Button (Unity's EventSystem selection). Nothing is selected
until the game asks: tick **Select On Enable** on a menu's first Button (`select_on_enable` in
`create_ui`; Unity's First Selected, HTML `autofocus`), or call `UI.setSelected(self.scene, obj)` /
`button:select()`. While nothing is selected the game keeps every key and the whole gamepad,
whatever Buttons are visible (a clicked HUD button takes nothing).

| Input | With a selection |
|---|---|
| arrows, d-pad, left stick, TV remote arrows | move it (held directions repeat after 0.4 s, every 0.1 s) |
| Tab / Shift+Tab | the next / previous navigable Button in Hierarchy order (wraps) |
| Enter, keypad Enter, Space, gamepad A, TV remote centre | Submit: `onClick` on the press, Pressed while held |
| Escape, gamepad B, Android Back | Cancel: `onCancel` to the selection and up its parents; the game gets it when no script handles it |

- These are consumed while a Button is selected (also at a menu's edge); Ctrl, Alt or Super held,
  the key is the game's. `Engine.wantsKeyboardNavigation()` / `wantsGamepadNavigation()` tell a
  game that polls `Input`; Input actions that ignore UI input skip those keys meanwhile.
- **Navigation** (per Button): `automatic` (default: the nearest that way, Unity's scoring),
  `horizontal`, `vertical`, `explicit` (`selectOnUp/Down/Left/Right`), `none` (never a target).
  **Wrap Around** goes from the last to the first of the row or column. Disabled, hidden, inactive,
  off-canvas and on-screen Buttons are never targets.
- A pointer press selects a Button only where a selection exists (a press elsewhere deselects; an
  InputField keeps it).
- A lost selection (deactivated, destroyed, hidden) returns to the latest earlier one still
  navigable: a closed submenu gives it back to its opener. A selection that became non-interactable
  stays (Disabled look, Submit does nothing).
- A field being typed in, in any scene, keeps its keys: navigation waits, and the game's
  `onKeyDown`/`onCharInput` do not see the typing (Escape and F1-F25 excepted).
- A held left stick goes back to the game the frame after no menu wants the pad.
- The HTML UI gets keys and the pad first; a document that does not consume a key leaves it here.

Scripts get Unity's messages: `onSelect(e)`, `onDeselect(e)`, `onMove(e)` (`e.moveDir`
`MoveDirection.UP`..., `e:use()` skips the navigation), `onSubmit(e)` (`e:use()` skips the click),
`onCancel(e)`; C++ `ScriptBase::onSelect(BaseEventData&)`... (lua-api 1.7).

**Editor:** the Button's Navigation **Visualize** draws the arrows in the Scene view; in Play the
Inspector shows the state. **MCP:** `create_ui` button keys `select_on_enable`, `navigation` (a
mode, or `{mode, wrap_around, up, down, left, right}` with node names of the same call),
`transition`, `textures`, `colors.selected`, `scale`, `fade_duration`; `get_entity` of a Button
returns `selectable.navigation` (where each way and Tab lead, without playing);
`get_runtime_entity` adds `state` and `selected`; `get_play_state.input.ui_selected` lists the
selections. Drive it with `send_input` keys (`down`, `tab`, `enter`, `escape`) or gamepad
(`dpad_down`, `a`, `b`).

## UI scaling (Canvas Scaler)

Two settings, as Unity separates camera framing from the CanvasScaler:

- **Scaling mode** (Project Settings > Graphics, `graphics.scaling_mode`, Lua `Engine.scalingMode`):
  the **game canvas**: 2D cameras, input coordinates (`Input.getMousePosition`, touches), the world.
- **UI Scale** (Project Settings > Graphics > UI Scale, `graphics.ui_scale`): the **Canvas Scaler**,
  the UI's own space: the native UI of UI scenes (their camera is a UI camera) and the screen HTML
  UI documents of every scene. A scene can override it (Inspector of the scene > Canvas Scaler,
  "Use Project Default" off; MCP scene setting `canvas_scaler`; Lua `scene:getCanvasScaler()`).

Modes (Unity's formulas; W, H = the game's view in pixels, Rw, Rh = the reference resolution):

| Mode (`mode`) | UI units | Use |
|---|---|---|
| Follow Game Canvas (`follow_game_canvas`, default) | the game canvas, as before the Canvas Scaler existed | old projects; UI in canvas pixels |
| Constant Pixel Size (`constant_pixel_size`) | one unit = `scale_factor` screen pixels | desktop tools |
| Scale With Screen Size (`scale_with_screen_size`) | designed at `reference` [w, h], scaled to the screen | **mobile games** |
| Constant Physical Size (`constant_physical_size`) | a physical length (`physical_unit`, points by default) at `Screen.dpi` (`fallback_dpi` when unknown) | touch targets of a real size |

Scale With Screen Size has three `match_mode`s: `match_width_or_height` (`match` 0 = by the width,
1 = by the height, between them a log-space blend: `s = 2^lerp(log2(W/Rw), log2(H/Rh), match)`),
`expand` (`s = min(W/Rw, H/Rh)`: the UI is never smaller than the reference in either axis, a
wider or taller screen adds room) and `shrink` (`s = max(...)`: never larger, part may be cut).
The UI size is `W / s` x `H / s` (fractional sizes are fine). Unity's `CanvasScaleAdjuster`
pattern (match 0 on 4:3, 1 on 20:9) is exactly `expand`.

```json
{"tool": "set_project_settings", "values": {"graphics.ui_scale": {"mode": "scale_with_screen_size", "reference": [1920, 1080], "match_mode": "expand"}}}
{"tool": "set_scene_settings", "settings": {"canvas_scaler": {"mode": "constant_pixel_size", "scale_factor": 2}}}
```

Setting fields on a scene that used the project default makes it override, starting from that
default (`use_project_default: true` goes back). Lua does the same:

```lua
local scaler = scene:getCanvasScaler()
scaler.uiScaleMode = UIScaleMode.ScaleWithScreenSize
scaler.referenceResolution = Vector2(1920, 1080)
scaler.screenMatchMode = ScreenMatchMode.Expand
-- next frame: scaler.canvasSize is the UI size (1920 x 1440 on a 4:3 screen), scaler.appliedScaleFactor the scale
```

Rules: RectTransform sizes, positions and anchors are UI units; the hit tests and the legacy `(x, y)` callbacks are in UI units, `PointerEventData`'s
`position`/`delta` in canvas px and its `uiPosition`/`uiDelta` in UI units (`UI.canvasToUI(scene, point)` / `UI.uiToCanvas(scene, point)` convert game canvas pixels,
e.g. `Input.getMousePosition()`, to and from a scene's UI units); `Engine.onViewChanged` fires
after the new scale is computed (rotation, resize); safe-area insets do not change the scale
(Unity); the scale comes from the game's view rect (letterbox bars excluded). Text is rasterized
at the scale (crisp when the UI is scaled up). Under Follow Game Canvas nothing changes.

**Preview**: the Game view's resolution menu has fixed resolutions (1920x1080, 2400x1080 at 400 dpi,
2732x2048 at 264 dpi and their portrait sizes, "Add custom..." with a dpi); the game renders at that
size, fitted to the view, and `Screen.dpi` is the preset's. Agents: `configure_game_view
{resolution: "2400x1080"}` (or `"WxH@dpi"`, `{width, height, dpi, name}`; `"free"` back to the aspect),
then `screenshot`. The Scene view lays a UI scene out at the UI size of the Game view's resolution.

## The Game view (configure_game_view)

`configure_game_view` (group editor_ux) with no arguments reads the Game view toolbar; its
arguments change it. They are editor preferences, not undoable, and not saved with the project:
- `aspect` (`project` = the canvas size, a project setting) and `scale` (1-5); the game renders
  at `render_size`. `resolution`: `"1920x1080"`, `"WxH@dpi"`, a name from the resolutions menu,
  `free` (back to the aspect) or `{width, height, dpi, name}` (a name saves it); the game and
  screenshots render at it and its dpi is `Screen.dpi`.
- `device` (an id of the devices list, `custom` or `none`), `orientation`, `language` (`es-MX`...,
  or `system`), `device_overlay`, `safe_area_outline`, `custom_device` `{width, height, insets
  {top, right, bottom, left}, corner_radius}` in pixels with `dpi`: a simulated phone and system
  language, editor only; `safe_area` in the reply is `Screen.safeArea` (jasper://docs/safe-area).
  `language: "en-XA"` (accented, longer) or `"ar-XB"` (right to left) is a pseudo-locale of the
  String Tables; translating a UI is jasper://docs/localization.
- `simulate_touch`: the mouse is one finger (not while playing); `simulate_textures`: every view
  shows the cooked textures of `desktop`, `mobile`, `android_etc2` or `web`.
- `atmosphere_quality`: the preview's Atmosphere Quality (`project` = the project's desktop tier;
  jasper://docs/atmosphere); `physics_debug` (collider and joint wireframes in Play) and
  `physics_debug_contacts` (jasper://docs/physics); `network: "offline"` makes Http to any host
  but localhost fail with `offline`, also while playing (jasper://docs/networking);
  `maximize_on_play`, `show_stats`.

## Which canvas a UI number is for

Outside Play the Game view lays UI out at its own canvas (a simulated 1280x590 phone under Fit
Width), but a UI element's values are its layout at the project canvas: what the scene saves.
Tools that read or write values (`get_entity`, `set_properties`, `set_transform`, `create_ui`,
`set_rect_layout`) use that layout and return `layout_canvas`; tools about what is on screen
(`screenshot`, `inspect_ui`, `assert_ui`) use the view's and return its `canvas` or `viewport`.

## Default font

Project Settings > UI > Default Font (`set_project_settings {"values": {"ui.default_font":
"fonts/Title.ttf"}}`, assets-relative; `""` the engine font) is the font of every Text whose
`font` is empty. The order is the Text's own font, then the game language's font
(Localization), then the Default Font, then the engine font. Every open scene follows a change
at once, without becoming modified, and builds ship the file even when no Text names it.

- It takes a TrueType or OpenType font; a bitmap font is named on each Text.
- A Default Font that cannot be loaded (deleted outside the editor) logs one warning, and Texts
  use the engine font.
- A move in the Project window updates the setting.
- Lua `UI.defaultFont` reads it and changes it for the running game (not saved).
- HTML UI documents keep their CSS `font-family`.

## Input Field text in any language

An Input Field takes any character, emoji and other characters beyond U+FFFF included, on every
platform: Windows and Android type those as two UTF-16 halves, which the engine joins before the
field sees them (one character, one backspace to erase). `maxTextSize` counts characters. Whether
a character shows is up to the Text's font: the default font has Latin and Arabic; a game that
shows Chinese, Japanese, Korean or emoji gives the Text a font with those glyphs. Check typing as
Windows delivers it with `send_input {type:"text", text:"a😀", per_unit:true}` (`jasper://docs/input`).

## Text anchor and size

A Text's `anchorHorizontal` (`left`, `center`, `right`) and `anchorVertical` (`top`,
`middle`, `bottom`, `baseline`, `capline`, `midline`) pick the point of its box that sits on its
origin, Unity TextMesh's Anchor (Inspector: Text > Anchor buttons). The box is the fixed
width/height when set, else the text; the anchor moves the box, not the lines inside it.
Baseline puts the first line's baseline on the origin; Capline the middle of its capitals, Midline
of its lowercase letters (the font's cap and x heights). To centre a number on a plaque, use
`center` + `capline`. Bottom (the default) puts the box above the origin in a world view; a UI
camera draws y down, so there Top and Bottom swap on screen. `fontSizeUnit: em` measures
`fontSize` as the em square (CSS, TMP: about 10% larger glyphs than the default `pixel_height`).
In Lua, `text.width` and `text.height` are final right after `text.text = ...`.

## Fit text to its box (Best Fit, Auto Size)

When a title or label is cut off, or changes with the language: Auto Size, Unity's Best Fit and
TMP's Auto Size. The Text draws at the largest whole font size from `fontSizeMin` to `fontSizeMax`
that fits its fixed box. Give it the box with `set_rect_layout {size}` (it fixes the Text's Width
and Height), then `set_properties {text: {autoSize: true, fontSizeMin: 18, fontSizeMax: 72}}`.
Inspector: Text > Auto Size; Lua `text.autoSize`, `text.effectiveFontSize` the size it fitted.

## Text in the 3D world

A Text is a UI element laid out in canvas pixels, in a 3D scene too. Text placed and sized in the
world (signs, labels, price tags; Unity's TextMesh and TextMesh Pro 3D) is a Text Mesh:
`create_entity {type: "text_3d"}`, Lua `TextMesh(scene)`. Its Text fields keep their names and
their text units; `textmesh.pixelsPerUnit` (100) turns them into metres, so Font Size 20 is 0.2 m.
`textmesh.width` and `height` are the box that `fixedWidth` and `fixedHeight` use; `create_entity`
and `get_entity` give the laid-out box as `text_size` (text units) and `world_size` (metres, before
the Transform's scale). The Transform's
`billboard` turns it to the camera. It draws unlit with the transparent objects, fogged, and takes
no pointer events: clickable or rich-layout world UI is a UI Document with `render_mode: "world"`
(`jasper://docs/html-ui`, World Space documents). On low-tier mobile and web keep at most 50 in view
(one draw each, two with an outline or a shadow).

## Text outline and shadow

`Text` (TMP's outline and underlay): `outlineWidth` (UI units outside the glyph edge), `outlineColor`,
`shadowEnabled`, `shadowColor`, `shadowOffset` (UI units, right and down: (2, 2)), `shadowSoftness`
(blur radius), `shadowDilate` (the shadow grows). Either one draws the text from a signed-distance
atlas in two draws over the whole string, its shadows and outlines, then its faces (TMP's order: no
glyph's outline or shadow covers its neighbour's face); outline and shadow reach at most 128 atlas
pixels past the glyph (about 128 UI units at 32 px and more); plain texts keep their bitmap atlas. Inspector: Text > Outline and Shadow foldouts. Lua `text.outlineWidth = 3`, colours sRGB as
`text.color`; MCP `create_ui` text props `outline: {width, color}` and `shadow: {offset, color,
softness, dilate}` (colours linear like every MCP colour), or `set_properties` on TextComponent.
`visibleCharacters` (TMP `maxVisibleCharacters`, -1 all) draws only the first N characters, the
rest keeping their place.

## Text effects

The **Text Effect** component (Add Component > UI > Text Effect; MCP `add_component TextEffect`)
animates the Text on its GameObject per character: up to 4 layers applied in order (positions add
up, colours compose). Types and their fields:

| Type | Fields | |
|---|---|---|
| Wave | amplitude (em), duration (period, s), phaseStep (rad per character) | looping |
| Bounce | amplitude (em), duration, spread | looping hop |
| Shake | amplitude (em), frequency (Hz) | looping jitter |
| Pulse | amplitude (scale change), duration, spread | looping |
| Typewriter | charactersPerSecond (0: the whole text over duration), fadeTime | one-shot, `onCharacterRevealed(index)` |
| FadeIn | duration, spread (0 one after the other, 1 all at once) | one-shot |
| Grow, Unfold | duration, spread, amplitude (TMP's Amplitude: 1, the default, is the whole change; above overshoots) | one-shot (Grow from the bottom edge, Unfold from the middle line, as TMP Effect) |
| Rainbow | duration, phaseStep, saturation, lightness, mix | looping colour |
| Gradient | duration, spread, gradient stops (sRGB), mix (multiply, add, replace) | looping colour |

Component fields: `autoPlay` (starts when shown), `loop` (one-shot layers start again once they all
finished; `onComplete` fires at each end), `useUnscaledTime` (default true: runs at
`Engine.timeScale = 0`, pause menus), `startIndex` / `length` (characters, -1 to the end) or
`forWords` (whole words, space separated). One-shot timing is TMP Effect's: the stagger counts the
characters with their spaces. `UI.reducedMotion = true` skips the motion types and keeps colour and
reveal ones (an effect of only motion one-shots ends at once). Changing a layer's type moves an
amplitude left at the old type's default to the new one's (0.15 em, 1 for Grow and Unfold). The
Inspector's Preview plays it in edit mode.

```lua
local fx = TextEffect(scene, title.entity)        -- adds the component when missing
fx:setLayer(1, {type = TextEffectType.Wave, amplitude = 0.06, duration = 1.5})
fx:setLayer(2, {type = TextEffectType.Gradient, mix = TextEffectMix.Add,
    gradient = {{color = Vector4(1, 0.8, 0.2, 1), position = 0}, {color = Vector4(1, 1, 1, 1), position = 1}}})
fx:getLayer(1).amplitude = 0.1                     -- a layer's fields change the running effect
local typing = TextEffect(scene, dialog.entity)
typing:setLayer(1, {type = TextEffectType.Typewriter, charactersPerSecond = 40})
typing.onCharacterRevealed = function(index) clickSound:play() end
typing.onComplete = function() showContinueArrow() end
typing:restart()                                   -- also play(), stop() (plain text), finish(), isFinished()
```

TextMesh Pro Effect: Waves with `Amplitude A`, `DurationInSeconds T`, `CharacterDurationRatio r` and a
gradient with Mix Add is a Wave layer (amplitude `0.3 x A` em, duration T, phaseStep 0.3) and a
Gradient layer (duration T, spread r, mix add, its stops); Grow and Unfold map one to one (duration,
spread = ratio, amplitude A); Sketch is Shake (amplitude `0.1 x A`); Repeat is `loop`, AutoPlay `autoPlay`, ForWords
`forWords`. TMP Effect runs on unscaled time, as the default here.

## World Marker (objective markers, nameplates, pings)

A World Marker (component `worldmarker`, GameObject > UI > World Marker, `create_ui` type
`world_marker` with `marker {target, target_point, world_offset, camera, offscreen, padding,
fade_by_distance, fade_start, fade_end, lifetime}`) keeps its Rect Transform's pivot over a world
target, each frame of Play after the cameras moved. It goes in a UI scene (a HUD scene attached to
the gameplay scene): the world is the target's scene, or the main scene for a point. Off screen or
behind the camera, Off-screen **Hide** hides it (nameplates, health bars); **Clamp to Edge** and **Clamp
to Ellipse** keep it on the Safe Area's edge less Padding (UI units), on the side the target is, with
its **Arrow** child turned toward the target (shown only while clamped; its art points up). **Fade By
Distance** drives the GameObject's Canvas Group alpha from 1 at Fade Start to 0 at Fade End (world
units). **Lifetime** (game seconds) destroys it: a ping. While enabled it owns its Transform's x and y
(its anchors are turned off). In a scene drawn through a perspective camera it holds and warns once.

A scene file can name a Target of its own scene only; a HUD scene's marker gets a gameplay object
from Lua: `marker.target = enemy` (any scene). `get_runtime_entity` shows `worldmarker.runtime`
{on_screen, clamped, behind, screen_position (canvas px), arrow_angle (degrees clockwise from up),
distance, alpha, age}; move the camera (`set_runtime_property`) and read it to check a marker.

```lua
local marker = self.object:getWorldMarker()
marker.target = enemy                       -- a GameObject of the gameplay scene
if marker.isClamped then print(marker.arrowAngle) end
-- a 3-second ping at a point of the main scene, copied from a hidden template marker
WorldMarker.spawn(pingTemplate, hitPoint, {lifetime = 3})
```

## Particles in the UI

A Particle System under a UI element of a UI scene draws in Hierarchy order (between its siblings),
in UI units (scaling with the canvas), clipped by the nearest Panel or scissor above it, never hit
by pointer events, hidden with a hidden or inactive ancestor. Create one with GameObject > UI >
Particle System (one GameObject: unscaled time, local space, the soft round image, a sparkle in UI
units) or `create_particles {parent: "<UI element>"}` in a UI scene (presets in UI units, turned y
down, local space, unscaled time, the soft image; its reply says `ui: true`). `useUnscaledTime`
(Inspector "Unscaled Time", Lua `ps.useUnscaledTime`; the effect's own Unscaled Time does the same)
plays it while the game is paused (`Engine.timeScale = 0`). A Canvas Group's alpha does not fade a
Particle System (it fades points). Unity's Coffee UIParticle is this: a Particle System under the
element, no extra component.
