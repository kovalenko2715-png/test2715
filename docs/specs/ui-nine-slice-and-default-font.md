# Component UI: 9-slice children and corners, anchor offsets, Default Font

The engine's own UI components (Image, Button, Text, RectTransform), not the HTML UI. Four issues
from the Unity port of a casual UI kit: #981 (sliced corners cannot be scaled), #982 (children of
a 9-patch are padded and clipped by its margins), #983 (anchor offsets reset without Use Anchors;
Lua offsets refuse fractions), #984 (no project-wide default font). Paths are relative to the
repository root.

## Requirements

- **R1 Anchor offsets hold (#983).** A RectTransform without Use Anchors recomputes its anchor
  offsets from its position every layout (`UISystem.cpp`, the `usingAnchors` false branch).
  - `set_properties` and `create_ui`'s `properties` that write `anchorPoint*` or `anchorOffset*`
    turn `usingAnchors` on in the same undo step, written last (`McpValues::withAnchorWrites`).
  - With `usingAnchors: false` in the same call they are refused, and so is a `create_ui` node with
    both `layout` and anchor fields. The error names the fix.
- **R2 Lua whole units take numbers (#983).** RectTransform `setSize`, `width`, `height`,
  `setAnchorOffsets`, `anchorOffsetLeft/Top/Right/Bottom`, Text `width`/`height`, and the same
  fields of `RectTransformComponent`, take any Lua number.
  - They round to the nearest unit, halves away from zero (the MCP layout's `std::lround`). The
    stored fields stay whole: re-typing them would need a format bump.
  - NaN, an infinity or a size below 0 is a Lua error naming the field.
- **R3 Pixels Per Unit Multiplier (#981).** `ImageComponent::pixelsPerUnitMultiplier` (Inspector
  "Pixels Per Unit Multiplier", default 1, at least 0.01; optional field, no version bump).
  - The patch margins cut the texture as they are (UVs unchanged), and draw on screen as
    margin / multiplier UI units.
  - The same drawn margins give the children's box (R4), the clip (R5), and the Panel and Input
    Field areas (rounded to whole units there).
  - At 1 the vertices are the values the unsigned arithmetic gave before.
  - A rect smaller than its two corners draws them overlapping, as before; Unity's border shrink
    is not adopted.
- **R4 Children Inside Margins (#982).** `ImageComponent::childrenInsideMargins`: the anchor
  reference box of an Image's children is its rect inside the drawn margins, as before; false is
  Unity's (the whole rect). A child with Ignore Scissor skips it, as before.
- **R5 Clip Children (#982).** `ImageComponent::clipChildren`: the Image sets the scissor at its
  drawn margins for its children, as before; false sets none of its own (its parent's still
  applies). A Button never clips its children (ui-components decision 14), so its Inspector has no
  Clip Children row.
- **R6 Who starts Unity-like (#982).**
  - Struct default and absent key: true for both, so old scenes, prefabs and Lua-made Images
    (`Image(scene)`) lay out and draw as before, with no migration.
  - An Image or Button made by the editor (GameObject > UI > Image and Button, Add Component
    Image, an Image another component's Add Component brings, `create_entity`, `create_ui`) is
    written with both false (`ProjectUtils::setupNewImage`).
  - Panel, Input Field, Progress Bar, Scrollbar and the on-screen controls keep true.
  - Both fields are written only away from true.
- **R7 Default Font (#984).** Project Settings > UI > Default Font; `project.yaml` optional key
  `uiDefaultFont` (assets-relative, absent: none); MCP `ui.default_font`; Lua `UI.defaultFont`
  (runtime, not saved).
  - A Text whose main font is empty resolves its own font, then the game language's first font
    (game-ui-localization R14), then the Default Font, then the engine font.
  - TrueType or OpenType only.
- **R8 Default Font follows (#984).**
  - A change reaches every Text without a font in every scene, at once and without marking scenes
    modified: `UISystem` keeps a generation that Texts compare, as with the language.
  - A Default Font that cannot be loaded logs one warning, and those Texts use the engine font
    until it is set again.
  - A move in the Project window rewrites the setting.
  - `project.yaml`'s reference makes Referenced Only ship it and Find References list it.
  - Exports carry it in the game config (`ui.defaultFont`).

## Deviations

- The design message said a bitmap font could be the Default Font. It is refused instead: the
  bitmap path reads the Text's own font list in several places, and the request was for one
  TrueType face.
- A single patch margin larger than its rect used to put a vertex about 4e9 units away (unsigned
  wrap-around). It now draws the folded corner. Every margin that fits its rect is unchanged.
