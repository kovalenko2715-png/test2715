# S107 — Text Mesh: text placed, sized and drawn in the 3D world

Issue #1065. **Status:** PR 1, the layout in a box (#1345), PR 2a, the component in the
transparent queue (#1367), and PR 2b, the fog and the post-processing colour (#1391), are merged.
PR 3 (editor) adds the saved fields, reflection, the 3D Object > Text menu, Add Component, the
Inspector section and the Scene view box. PR 4 adds the MCP `text_3d` kind, the reworded hint, the
sizes and the readability `next`, the UI-tool refusals (T15), the Lua `TextMesh` (T9), the guide and
the eval cases. PR 3b adds the D1a rows T10-T13, and PR 5 the animation tracks of the `textmesh`
fields (R23's engine binding). The owner decided D3 (approved) and D7 (not changed).

## 1. Goal

A **Text Mesh** component puts text in the world. The text sits at its GameObject. It is measured
in metres, depth tested against the scene and sorted with the transparent objects. It is fogged
and colour graded like the meshes around it, and it stays sharp at any distance. It is Unity's
TextMesh Pro 3D object (`TextMeshPro`, beside the UI's `TextMeshProUGUI`), built on the Text the
engine already has: same fonts, layout, outline, shadow, Text Effects and localization.

Why: a 3D game needs signs, labels, price tags and recipe cards. Today, `create_entity type=text`
in a 3D scene makes a UI element laid out in canvas pixels (#1065). The only route to world text is
a World Space UI Document, which costs an HTML context and a render target per label. The reporter
pre-rendered one textured quad per recipe instead.

## 2. Scope

**In scope**
- `TextMeshComponent` (Inspector "Text Mesh", key `textmesh`). It renders a `TextComponent` in
  world units on a GameObject that has no RectTransform.
- The text layout taking a box (width, height) in place of a `RectTransformComponent`, so the UI
  Text and the Text Mesh share one layout path.
- A world raster policy: a signed-distance atlas that does not depend on the Canvas Scaler, shared
  across font sizes.
- Rendering:
  - in the sorted transparent queue, depth tested, both faces;
  - frustum culled on its bounds;
  - fogged, with the post-processing colour;
  - unlit;
  - billboard through the Transform's existing Billboard.
- Two UI shader properties: World (`Wld`) and Post Color (`Pcl`), on all five backends.
- Editor:
  - GameObject > 3D Object > Text;
  - the Text Mesh Inspector section;
  - a Scene view box gizmo and picking;
  - undo through the existing commands.
- Lua `TextMesh`.
- MCP:
  - a `text_3d` kind for `create_entity` (its route to a Text Mesh);
  - `text` keeps making UI text everywhere (D7); its 3D-scene `next` names `text_3d`;
  - a `ui_text` kind that always makes UI text;
  - the guide, the glossary row and an eval case.
- Tests at every layer, and export builds (web, Android).

**Out of scope (follow-ups)**
- Lit text (TMP's "Distance Field (Surface)"), shadow casting and shadow receiving.
- MSDF glyphs. msdfgen lives in the optional HTML UI module (`engine/CMakeLists.txt:1212`), and
  core text must not depend on it.
- World Space canvases of other UI widgets (Image, Button). The World Space UI Document covers
  interactive world UI.
- Pointer input on a Text Mesh.
- Sorting Layers (S52) for a Text Mesh in a 2D pass. It draws in hierarchy order there, as a World
  Space UI Document does.
- Text on a curve or spline, and per-glyph 3D extrusion. 3D extruded titles are S86's.
- An "Offset Z" depth bias.

**Anti-goals** (a failure even if it "works")
- Text whose pixel size depends on the Canvas Scaler or the Game view resolution.
- A glyph box that hides objects behind it: transparent pixels writing depth.
- Text that pops in front of, or behind, a transparent object it does not overlap in depth.
- Any cost at all in a scene without a Text Mesh: no variant, no draw, no pass, no allocation, no
  per-frame loop over UI text.
- Changing how an existing UI Text in a 3D scene draws (old projects).

## 3. Current state (read 2026-12-18, `main` at 422ba577b9)

- **Text is a UI element.**
  - The GameObject has Transform, RectTransform, UIComponent and TextComponent
    (`editor/command/type/CreateEntityCmd.cpp`, `EntityCreationType::TEXT`).
  - The Lua `Text` derives `RectTransform` (`engine/core/object/ui/Text.h:19`).
  - `UISystem`'s signature is the RectTransform (`engine/core/subsystem/UISystem.cpp:52`).
  - A root RectTransform is laid out against the canvas rect, in canvas pixels
    (`UISystem.cpp:2455-2462`), in a 3D scene too. A Text made there sits at canvas-pixel
    coordinates of the world: Font Size 20 is 20 m tall.
- **The layout needs only a box.**
  - `UISystem::createText` reads only `layout.width` and `layout.height` of the RectTransform
    (`UISystem.cpp:555-730`).
  - The box placement is already TextMesh-like: `TextComponent` has Unity TextMesh's Anchor
    (S94 F24, `engine/core/component/TextComponent.h:28-48`), Alignment, Auto Size and Em size.
  - `getTextOptions(text, canvasScale)` (`UISystem.cpp:264`) takes the raster scale as an argument.
- **Glyphs.**
  - STBText rasterizes a bitmap coverage atlas. A Text with an outline or a shadow gets a
    signed-distance atlas (`sdfPadding > 0`, raster at least 32 px).
  - `ui.frag` antialiases the SDF with `fwidth` over a screen pixel and draws it in one or two
    layers (`textParams.shadowUV.z`).
  - Bitmap fonts (S51) draw nearest-filtered quads.
- **Drawing.**
  - A UIComponent draws in the camera's colour pass in hierarchy order (`RenderSystem.cpp:24573`,
    `submitUI`), with the camera's MVP. It is not in the transparent queue and not frustum culled.
  - Its default state is alpha blend with depth write on (`UIComponent.h`, `MaterialDepthWrite::AUTO`).
  - `ui.frag` always writes `linearTosRGB`. It has no fog and no post-processing colour
    (`USE_POST_COLOR`), so in a graded 3D camera its colours do not match the meshes around it.
    World shaders finalise through `includes/output.glsl`, or `postColorEncodeBlended` as
    `lines.frag` does.
- **Precedents to reuse.**
  - World Space UI Document (S93 R36, `UIDocumentComponent.h`,
    `engine/core/subsystem/UIDocumentSystemWorld.cpp`):
    - `pixelsPerUnit` (default 100) and `billboard`;
    - its quad queued as `TransparentRenderType::UI_DOCUMENT`
      (`RenderSystem.h:869-879`, `RenderSystem.cpp:24500`, `:24797`);
    - drawn in place in a pass that does not sort by distance;
    - both faces show.
  - The Transform's Billboard (`Transform.h`, reflected in `TransformPhysicsReflect.cpp:37-38`, Lua
    `GameObject.billboard`) turns any GameObject to the camera in `RenderSystem::updateMVP`
    (`RenderSystem.cpp:20974`).
- **What #1065 already got.** Commit 68e28a18b4 added:
  - a `next` on `create_entity type=text` in a 3D scene, naming the World Space UI Document
    (`editor/mcp/tools/EntityTools.cpp:874-879`);
  - the "Text in the 3D world" guide section (`docs/mcp/guide/ui.md:386`);
  - the glossary row (`docs/unity-glossary.md:279`);
  - the test `test_text_alignment.py::test_text_in_a_3d_scene_names_world_text`.

  These document the workaround. This spec replaces them.
- **2D scenes are fine today.** Under a 2D orthographic camera, canvas pixels are world pixels, and
  a Text is used as world text (S51 AC8 `test_world_snap`). This spec does not change 2D scenes.

## 4. Reference (naming only, nothing copied)

- **Unity.**
  - GameObject > 3D Object > Text - TextMeshPro makes a `TextMeshPro` component (Inspector
    "TextMeshPro - Text") with a MeshRenderer.
  - GameObject > UI > Text - TextMeshPro makes a `TextMeshProUGUI` ("TextMeshPro - Text (UI)") with
    a CanvasRenderer.
  - The legacy 3D Object > Legacy > 3D Text makes a "Text Mesh" with a MeshRenderer.
  - We take the split: shared typography, a different renderer. We take the names "Text Mesh" and
    3D Object > Text.
  - Unity's TMP 3D keeps a RectTransform as its text container. We keep the box on the Text Mesh
    instead, so that no "is it a UI element?" check has to learn about it.
- **The engine's own World Space UI Document** (S93 R36) gives the pattern for the transparent
  queue, Pixels Per Unit, both faces and the billboard.
- **Do-not-copy list** (`docs/specs/README.md`): nothing applies. No Slug technique: the glyphs are
  the existing STBText SDF.

## 5. Requirements

### Functional

- **R1. Composition.** A Text Mesh GameObject is Transform + UIComponent + TextComponent +
  TextMeshComponent, with **no** RectTransform.
  - UIComponent stays the renderer state: color, atlas texture, shader, blend and depth-write
    overrides, custom shader, and the Text Effect's vertex colours.
  - TextComponent stays the typography: every field and its meaning unchanged, its units being
    "text units".
  - A TextMeshComponent on a GameObject that has a RectTransform is refused by `add_component` and
    by the Inspector's Add Component, with an error naming the fix ("remove the RectTransform, or
    use a UI Text").
- **R2. Fields** (all optional, with defaults; no version bump):

  | Field | Type | Default | Meaning |
  |---|---|---|---|
  | `pixelsPerUnit` | float > 0 | 100 | text units per world unit. Font Size 20 is 0.2 m. An invalid value reads as 100, as `UIDocumentSystemWorld.cpp`'s does |
  | `width` | float ≥ 0 | 200 | the box width in text units, used when Text's `fixedWidth` is set (wrapping, alignment, Auto Size, clipping) |
  | `height` | float ≥ 0 | 50 | the box height, used when `fixedHeight` is set |
  | `sortPriority` | int, -100..100 | 0 | moves it within the transparent queue (lines' and points' `sortPriority`): a higher value draws later |
  | `receiveFog` | bool | true | the scene fog applies |
  | `enabled` | bool | true | the component checkbox |

  Runtime only, never saved: `size` (the laid-out box when it is not fixed), `worldAABB`,
  `rasterSize`, `queued`.
- **R3. Layout.**
  - The UI Text and the Text Mesh call one layout function that takes a box, not a
    `RectTransformComponent`.
  - A UI Text's glyph buffer is byte-identical before and after the refactor.
  - Text Mesh glyphs are laid out y-up whatever the camera is (`UIComponent::flipY` on, as a world
    camera sets it for a Text; `automaticFlipY` off).
  - They are scaled by `1 / pixelsPerUnit` in the object matrix, never in the vertices, so a
    `pixelsPerUnit` change does not re-lay the text out. The vertices stay in text units because a
    Text Effect offsets them in text units (em fractions).
  - `UIComponent::aabb` of a Text Mesh is stored already scaled to local world units, so every
    reader of the bounds (`worldAABB = modelMatrix * aabb`, the pick BVH, the selection box,
    Frame Selected) is right without learning about Text Mesh (D1 audit, rows B1-B4).
  - The Anchor places the box on the GameObject's origin.
- **R4. World raster policy.**
  - A Text Mesh with a vector font always uses the signed-distance atlas.
  - It rasterizes at a fixed **48 px** pixel height with padding ≥ 6, rounded to the existing 4 px
    steps.
  - The raster does not depend on Font Size, the Canvas Scaler, the view or the camera distance.
  - Every Text Mesh with the same font chain and padding class shares one atlas, whatever its Font
    Size.
  - Outline and shadow sizes are text units scaled to atlas pixels, as today.
  - A bitmap font (S51) keeps its nearest-filtered quads and its own pixel scale. The world
    origin-snap applies only under a Pixel Perfect Camera, as today.
- **R5. Queue and sorting.**
  - In a pass that sorts by distance, each visible Text Mesh enters `transparentRenders` as a new
    `TransparentRenderType::TEXT`.
  - Its distance is from its world-bounds centre, and its priority is `sortPriority`.
  - It draws in queue order with the other transparents, never in the hierarchy-ordered UI loop and
    never in a UI batch (`uiBatchForm`).
  - In a pass that does not sort (a 2D pass), it draws in place, as the World Space UI Document does.
  - With OIT on (S57), it stays in the sorted queue, as UI_DOCUMENT does.
- **R6. Depth.**
  - Depth test on.
  - Depth write off by default. The UIComponent's existing `depthWrite` override can turn it on;
    AUTO means off for a Text Mesh.
  - Both faces draw. From behind, the text reads mirrored, as in Unity.
- **R7. Culling and bounds.**
  - `worldAABB` is the laid-out glyph box, outline and shadow reach included, through the object
    matrix (with the `1 / pixelsPerUnit` scale).
  - A Text Mesh outside the camera frustum or outside the camera's culling mask queues nothing.
  - The bounds feed the pick BVH (`markPickDirty`) and the Scene view's Frame Selected.
- **R8. Colour.**
  - Unlit.
  - The colour is linear `ui.color` (Text Effect vertex colours included). It goes through
    `includes/output.glsl`'s `finalizeStraightColor`: scene fog when `receiveFog`, then the display
    encoding, with exposure, tone mapping and grade under `USE_POST_COLOR`.
  - A white Text Mesh and an Unlit white quad beside it give the same pixel colour through every
    post-processing preset.
- **R9. Billboard.**
  - The Transform's Billboard (and Cylindrical Billboard) turns a Text Mesh to the camera.
  - The Text Mesh adds no billboard field.
  - The bounds follow the turned matrix.
- **R10. Text features keep working on a Text Mesh:**
  - fallback fonts and the project Default Font;
  - Localization Key and `setLocalized`;
  - Auto Size (in the Text Mesh box);
  - Alignment, Anchor, Em size, multiline, `visibleCharacters`;
  - outline and shadow (the two-layer draw);
  - Text Effect component;
  - custom UI shaders (a fork gets the World define);
  - `ui.color` animation tracks.
- **R11. Not a UI element.**
  - A Text Mesh takes no pointer events and is not navigable.
  - Canvas Groups, Layout Groups, Safe Area, scissors and the Canvas Scaler do not affect it.
  - It is invisible to `create_ui`, `set_rect_layout` and `inspect_ui`, which report it as "not a
    UI element (a Text Mesh)".
- **R12. `create_entity` kinds** (D7, decided: no behaviour change).
  - `text` makes a UI Text everywhere, as today, in a 3D scene too.
  - In a 3D scene its result keeps the existing `next` (`EntityTools.cpp:874-879`), reworded to
    name `text_3d` first and the World Space UI Document second (for clickable or rich-layout
    world UI).
  - `text_3d` makes a Text Mesh, with the aliases `world_text`, `text_mesh`, `textmesh` and
    `3d_text`.
  - `ui_text` (today an alias of `text`) stays, and still makes a UI Text.
  - The CLI's create mapping (`editor/cli/CommandLine.cpp:1129`) gets `text_3d`.
- **R13. Creation defaults** (GameObject > 3D Object > Text, `text_3d`). These are TextComponent
  values set at creation; the TextComponent defaults themselves do not change:
  - text "Text";
  - Anchor Center / Middle;
  - Alignment Center;
  - Font Size 20 (0.2 m);
  - placed 1 m in front of the Scene view camera, as other 3D objects are.

### Platform & backends

- **R14.** The UI shader gets two properties: bit 6 `Wld` (World Fog) and bit 7 `Pcl` (Post Color,
  `getPostColorProperty(ShaderType::UI)`). `getShaderPropertyCount(UI)` goes from 6 to 8.
  - `Wld` defines `HAS_FOG` and `HAS_HEIGHT_FOG`. A Text Mesh takes it while it receives a fog the
    scene has (Deviations, 2b).
  - `Pcl` defines `USE_POST_COLOR`. A Text Mesh takes it while the post-processing colour is in
    the shaders.
  - It finalises through `includes/output.glsl`, its fog and post colour read from blocks of their
    own (Deviations, 2b).
  - `ui.vert` is unchanged: the MVP carries the scale and the billboard, and the Vulkan clip-space
    fixup is already there.
- **R15.** It is GLSL 450 through the existing cross-compiler, on GL 4.1 core, GLES3/WebGL2,
  Metal, D3D11 and Vulkan.
  - `fwidth` is core on GLES3.
  - The SDF distance and the UV are computed at `highp` on GLES (mediump banding at large
    magnification).
  - No new texture format: the atlas stays R8, linear filtered, without mips.
  - No compute, SSBO, bindless or indirect draw.
- **R16.** Pipeline state per backend: cull none, depth test LESS_EQUAL as the transparent meshes
  use, depth write per R6, blending per UIComponent's blend mode. It works in a flipped
  (render-to-texture) pass and in an MSAA pass.
- **R17.** Export:
  - `ShaderVariantCollector` adds the `Wld` (+ `Pcl`, `Sdf`, `Vc4`) variants only for scenes with
    a Text Mesh, and the variant list stays closed (S64).
  - A Text Mesh needs no optional player module: STBText and UISystem are core.

### Performance (budgets)

Mobile and web first. The low tier is a mid-range Android phone (Mali-G52 / Adreno 610 class,
GLES3) and WebGL2 in a browser. Desktop is the CI reference machine.

| State | Cost |
|---|---|
| No Text Mesh in the scene | Nothing: no variant in exports, no draw, no allocation. UISystem's Text Mesh loop runs over an empty component array. RenderSystem tests one signature bit already loaded for the entity. |
| Per visible Text Mesh | 1 draw (2 with outline or shadow, the existing two-layer SDF), 4 vertices and 6 indices per glyph, one transparent-queue entry |
| Per frame, static text | No re-layout, no buffer upload. Only the frustum test and the queue entry |
| Text change | One re-layout and one buffer upload of that Text Mesh, as a UI Text pays |

- **CPU, cull and queue** (main thread, 200 static Text Meshes of 30 glyphs, nothing re-laid out):

  | Target | Budget | How it is checked |
  |---|---|---|
  | Desktop (CI runner) | ≤ 0.15 ms | `TextMeshBench`, enforced by the benchmark run with `perfSlack()` |
  | Android mid-range (GLES3) | ≤ 0.5 ms | the S15 profiler markers on a device in PR 2, reported in the PR; not gated |
  | WebGL2 (wasm) | ≤ 0.6 ms | the same markers in a web build in PR 2; not gated |

- **Draw-call cost on GLES3 with 200 texts.** v1 neither batches nor instances.
  - 200 Text Meshes are 200 draws, or 400 when each has an outline or a shadow.
  - Each draw is one pipeline apply (the same pipeline, so sokol's state cache keeps GL changes
    small), one bindings apply (vertex buffer, index buffer, atlas), two uniform blocks (MVP 64 B,
    colour 16 B; plus 64 B of text parameters with SDF) and one `glDrawElements`.
  - At an estimated 10-20 µs CPU per draw on a mid-range Android GLES3 driver, 200 texts cost
    about 2-4 ms of render-thread CPU. WebGL2's validation makes it about 25-40 µs per draw:
    5-8 ms. These are estimates (assumed, not measured); PR 2 measures them with the profiler.
  - The guide advises at most **50 visible Text Meshes on low-tier mobile and web** (about 1 ms).
  - Merging Text Meshes that share an atlas and state into one draw is the first follow-up when
    a measured scene needs it.
- **Atlas memory on web.**
  - A Latin font chain at the 48 px SDF raster fits one R8 page of 512 × 512 (256 KiB). It grows to
    1024 × 1024 (1 MiB) past about 100 distinct glyphs (STBText starts at 512² and doubles,
    `STBText.cpp:455`, `:201`; limit 4096²).
  - On web, the page exists twice: the GPU texture (R8, 1 byte per texel) and the CPU copy STBText
    keeps for repacking. A Latin chain is 0.5-2 MiB of the page's memory in total.
  - All Text Meshes of one chain share that page, whatever their Font Size (R4).
  - A CJK text grows the page as UI text does, up to 16 MiB × 2 at the limit. The guide says so,
    and S16's per-platform text budget applies.
- There are no device-tier knobs: the cost scales with what the author places.

### Editor UX (human)

- **R18.** GameObject > 3D Object > **Text** (Hierarchy create menu, `HierarchyWindow.cpp` 3D Object
  rows, `CREATE_IN_3D`, icon `ICON_FA_FONT`) makes a Text Mesh named "Text". One undo step
  (`CreateEntityCmd`, new `EntityCreationType::TEXT_3D`).
- **R19. Inspector.**
  - The existing **Text** drawer (`InspectorWindow::drawTextComponent`) with the same rows.
    Rows that need a RectTransform (Set Native Size, Rect-tool hints) are hidden. Auto Size's hint
    names the Text Mesh box.
  - A **Text Mesh** section with these rows: Pixels Per Unit, Width, Height (enabled by Fixed
    Width / Fixed Height), Sort Priority, Receive Fog, and a read-only World Size ("1.20 x 0.20 m").
  - Tooltips give the units.
  - Every edit goes through the reflection rows' `PropertyCmd`: one undo step per edit, one per
    slider drag. Multi-edit works.
- **R20. Scene view.**
  - The selected Text Mesh draws its box as a wire rectangle (the fixed box, else the laid-out size).
  - Move, Rotate and Scale gizmos act on the Transform.
  - Clicking a glyph box picks the GameObject (pick BVH).
  - The Rect tool does nothing on a Text Mesh.
- **R21.** Add Component lists "Text Mesh" under Rendering. Adding it to a GameObject without a
  TextComponent adds the TextComponent and the UIComponent too, in one undo step. Removing it
  leaves them, and they draw nothing without a RectTransform or a Text Mesh.
- **R22.** Prefabs, duplicate (Ctrl+D), copy/paste component and scene save/reload keep every
  field (`EntityCloner`, `Stream`).

### Agent UX (MCP, Lua, CLI)

- **R23. MCP, no new tool** (conventions checklist step 1):
  - `create_entity` gets the kind `text_3d` (R12); `text` and `ui_text` are unchanged. The
    description gains at most one clause ("text_3d: text in the world").
  - `add_component`, `set_properties`, `get_entity`, `reset_component`, `copy_component` /
    `paste_component` and animation property tracks get `textmesh` through reflection.
  - `screenshot` works unchanged; `get_entity` reports the runtime `world_size`.
  - The `create_entity` result for a Text Mesh carries `world_size` [w, h] in metres (D3), and a `next`
    when the text would be unreadable from the main camera: a cap height under 2 px at the
    camera's distance, or a text 50 m or more tall.
- **R24. The hint and the guide.**
  - Reword the #1065 `next` in `EntityTools.cpp:874-879`: it names `text_3d` first. The test
    pinning it (`test_text_in_a_3d_scene_names_world_text`) keeps checking that the hint is there
    and gains a check for `text_3d`; what `text` makes is not changed.
  - Rewrite `docs/mcp/guide/ui.md` "Text in the 3D world" with: Text Mesh first; a World Space UI
    Document for clickable or rich-layout world UI; the units (Pixels Per Unit); billboard through
    the Transform.
  - Add one line to the area digest in `docs/mcp/guide/README.md`.
  - Change the glossary row `docs/unity-glossary.md:279` to: `TextMesh`, `TextMeshPro` (3D) →
    Text Mesh.
- **R25. Eval.**
  - A case in `tools/mcp/eval/cases.py`, prompt: "Add a floating recipe card reading 'Margherita:
    tomato, mozzarella, basil' above the counter in my 3D pizzeria scene".
  - The check: `create_entity` with `type` `text_3d` (or an alias) and the card in world units
    near the counter. A plain `text` fails the case: it makes UI text.
  - It must not call `create_ui_document`, `synthesize_texture` or texture-writing tools.
  - It passes with the change and fails without it: on today's `main` no `text_3d` exists, and the
    agent follows the World Space document hint.
  - The eval runs on Orquester-managed accounts.
  - `tool_budget.py --check` passes. Lower `budget.json` if the hint text shrinks.
- **R26. Lua.**
  - `TextMesh(scene)` and `TextMesh(scene, entity)` (derives `GameObject`, not `RectTransform`).
  - Every Text property and method documented in `ui.md` works with the same name and meaning
    (`text`, `font`, `fontSize`, `color`, `anchorHorizontal`, `anchorVertical`, alignment, Auto
    Size, outline, shadow, `visibleCharacters`, `setLocalized`, `updateLayout`).
  - Plus `pixelsPerUnit`, `boxWidth`, `boxHeight`, `sortPriority`, `receiveFog`, `worldSize` and
    `getWorldAABB()`.
  - `width` and `height` read the laid-out size in text units, as on Text.
  - `object(name, 'TextMesh')` finds one.
  - `Text(scene, entity)` on a Text Mesh fails, naming `TextMesh`.
  - A stub fragment goes in `engine/core/script/binding/stubs/`. `tools/lua_api` regenerates the
    rest at build time.

### Data & compatibility

- **R27.**
  - New component key `textmesh`, with every field optional and defaulted (AGENTS.md: no version
    bump).
  - No stored key is renamed, moved or re-typed. No value changes meaning.
  - `ReflectParity` frozen data and `catalog_snapshot.json` gain the rows.
  - `check_stream_keys.py` passes.
- **R28.**
  - Old scenes load and draw byte-for-byte as before. A UI Text in a 3D scene stays a UI Text: no
    migration, no automatic conversion.
  - An older editor opening a scene with a Text Mesh keeps the unknown component (S03's unknown-data
    preservation) and draws the Text as nothing (no RectTransform).

## 6. Design constraints & decisions

- **D1. Reuse UIComponent as the renderer; do not give the Text Mesh its own render state.**
  - The atlas, the colour (and its animation tracks), the Text Effect's vertex colours, the custom
    UI shaders, the outline and shadow parameters and the two-layer SDF draw all key on
    UIComponent.
  - A separate render state would duplicate `loadUI`/`drawUI` (about 250 lines) and split every
    text feature in two.
  - The cost of this choice: every place where "has a UIComponent" is taken to mean "is UI" must
    exclude a Text Mesh. The audit below (D1a) lists them. It stays at the threshold, so D1 stands;
    the reasoning follows the table.
  - All the exclusions test one predicate, the TextMeshComponent signature bit
    (`isTextMesh(signature)`), so a later site that forgets it fails AC9's checks.

- **D1a. Audit of "has a UIComponent ⇒ is UI"** (read 2026-12-18 on `main` at 422ba577b9; method:
  grep of `getComponentId<UIComponent>`, `findComponent<UIComponent>`, `getComponentArray<UIComponent>`,
  `ComponentType::UIComponent` and `uiId` in `engine/core` and `editor`, outside tests, about
  200 hits in 55 files, each read in context).

  **Sites a Text Mesh would trip. Each one changes in PR 2 or 3 and gets a test.**

  | # | Area | Site | Today | For a Text Mesh | Test that proves it |
  |---|---|---|---|---|---|
  | T1 | Canvas/draw pass | `RenderSystem.cpp:24573` (hierarchy loop, `submitUI`) | every UIComponent draws in hierarchy order | queued as `TransparentRenderType::TEXT` (R5), never drawn here | `RenderQueueOrderTest.TextMeshSortsWithTransparents`; `TextMeshGpu.DepthAndSorting` |
  | T2 | Canvas/draw pass | `RenderSystem.cpp:24518` (`uiElement` picks `uiCullingMask`) | a UI element is culled by the UI layer mask | the camera's world `cullingMask` | `FrustumCullTest.TextMeshUsesTheWorldCullingMask` |
  | T3 | Canvas/draw pass | `RenderSystem.cpp:24482` (near-plane videos and screen fluids flush before the first UI element) | the first UIComponent flushes them | not a UI element: no flush | `RenderQueueOrderTest.TextMeshDoesNotFlushScreenOverlays` |
  | T4 | Canvas/draw pass | `RenderSystemBatch.cpp:435` (`uiBatchForm`) | UI elements batch with their neighbours | never joins a UI batch | `DrawBatcherTest.TextMeshNeverJoinsAUIBatch` |
  | T5 | Canvas/layout | `RenderSystem.cpp:25206` (`drawsInLayer`, FLATTEN layers), `UISystem.cpp:4730`, `:4848` (Canvas Group full and reset passes over every UIComponent) | a Canvas Group fades and layers every UIComponent below it | ignored, as Unity's CanvasGroup ignores MeshRenderers | `CanvasGroupTest.TextMeshIgnoresCanvasGroups` (editor/tests/CanvasGroupTest.cpp) |
  | T6 | Save/export variants | `RenderSystem.cpp:4743` (prewarm: "as loadUI picks them") | predicts the UI variant from the UIComponent | predicts `Wld`/`Pcl` | `AsyncCreateTest.TextMeshPrewarmsItsWorldVariant` (no stand-in frame) |
  | T7 | Save/export variants | `editor/shader/ShaderVariantCollector.cpp:874`, `collectUI` `:1362` (closed scenes, exports) | collects UI variants per UIComponent | adds the `Wld`, `Pcl`, `Sdf`, `Vc4` combinations | `ShaderVariantTest.TextMeshCollectsWorldVariants` (editor/tests/shader); `ShaderZeroCostTest` |
  | T8 | Gameplay systems | `CameraControlSystem.cpp:303`, `:602`, `:699`, `:764` (Camera Follow avoidance, shake mode, preset units, pixel size) | UIComponent or RectTransform ⇒ a 2D element in canvas units | a 3D object in world units | `CameraShakeTest.TextMeshShakesInWorldUnits` |
  | T9 | Lua typing | `editor/util/ProjectUtils.cpp:2193-2198` (`objectClass`: TextComponent ⇒ `Text`, UIComponent ⇒ `RectTransform`) | script properties and completion type the GameObject as a Text | `TextMesh` | `ProjectUtilsTest.TextMeshObjectClass` (new file beside `ProjectUtilsTileTest.cpp`) |
  | T10 | Editor UI paths | `editor/PrefabStage.cpp:411` (a root with RectTransform or UIComponent opens in a UI stage) | a UI prefab stage (canvas, 2D) | a 3D stage | `PrefabStageTest.TextMeshRootOpensIn3D` |
  | T11 | Input/event routing | `AudioSystem.cpp:3261` (`syncUiTriggers` hooks UI Click/Press/Hover sounds on any UIComponent), `InspectorSoundEvent.cpp:658` (warns only without a UIComponent) | a UI sound trigger hooks the UI signals | the hook is not made, and the Inspector warns "a Text Mesh gets no pointer events" | `SoundDropTest`'s file gains `TextMeshGetsNoUiSoundTrigger` |
  | T12 | Editor UI paths | `SceneWindow.cpp:833`, `:960` (an image dropped on a selected UI element becomes its `ui.texture`) | replaces the texture | not a texture target (it would replace the font atlas): the drop makes a Sprite as on empty space. The same quirk on a UI Text is left as it is (out of scope) | `SceneDropTest.ImageOnTextMeshMakesASprite` (new) |
  | T13 | Editor UI paths | `editor/pixelart/PixelPerfectEditor.cpp:214` (warns "UI in this scene" when any UIComponent exists and Pixels Per Unit > 1) | false warning | counts only UIComponents with a RectTransform | `PixelPerfectStreamTest` gains `TextMeshIsNotUI` |
  | T14 | Editor UI paths | `InspectorDefault.cpp:585`, `UIReflect.cpp:609` (the UIComponent is shown as "Canvas Renderer") | a "Canvas Renderer" header | its rows (Color, Shader, Blend, Depth Write) drawn inside the Text Mesh section, no "Canvas Renderer" header | `TextMeshInspectorUndoTest.NoCanvasRendererHeader` |
  | T15 | MCP UI tools | `WorldTools.cpp:5074` (`set_rect_layout`), `inspect_ui`, `create_ui {parent}` | "has no RectTransform (not a UI element)" | the error names the Text Mesh and its fix (`set_properties {textmesh}`) | `test_text_alignment.py::test_text_mesh_is_not_a_ui_element` |

  **Sites read and left unchanged** (benign, or what a Text Mesh wants). Their tests already exist,
  or AC9's MCP test covers them:
  - B1-B4, bounds and picking: `RenderSystem.cpp:21549`, `:22424` (`worldAABB = modelMatrix * aabb`),
    `SceneBvh.cpp:467`, `:698`, `:1008`, `editor/Project.cpp:10082`, `:10205` (selection bounds),
    `SceneRender.cpp:285`, `:500` (gizmo box), `ScenePicker.cpp:74`. They are right because R3
    stores the aabb in world units.
  - Renderer lifecycle (the reuse D1 wants): `RenderSystem.cpp:1196`, `:1539`, `:19619`, `:19749`,
    `:20013`, `:20051`, `:20472`, `:25537`; `editor/Project.cpp:5203` (shader keys from the loaded
    properties: `Wld` comes with them); `Catalog.cpp` (uniforms, reload); `ProjectChecks.cpp:1375`,
    `:1439`; `ShaderGlobalsUsage.cpp`; `EntityClipboard.cpp:430`; `ComponentValuesCmd.cpp:147`;
    `McpValues.cpp:388`.
  - Pointer input and navigation: `UISystemPointer.cpp` (hit candidates come from the
    RectTransform array, `:124`; `:579` requires a RectTransform) and `UISystemNavigation.cpp`
    (Buttons, Input Fields). A Text Mesh has neither, so it is never hit or focused.
  - The Button and colour rules: `ActionSystem.cpp:1660`, `:1690` (Color and Alpha Tweens write
    `ui.color`, as a Text Mesh wants), `PlayTools.cpp:3470` and `McpValues.cpp:5023` (only with a
    ButtonComponent), `TitleArtSystem.cpp:330-947` (only with an ImageComponent),
    `VideoPlayerSystem.cpp`, `FluidSystem.cpp` (a texture target the author names).
  - Editor: `HierarchyWindow.cpp:1451` (TextComponent ⇒ the font icon, before the UIComponent
    row), `PrefabRender.cpp:77` (thumbnails drawn front-on), `AddComponentCmd.cpp:96` (walks
    RectTransform parents), `PixelArtInput.cpp`/`PixelArtAssign.cpp`/`PixelArtFix.cpp` (Image
    only), `InspectorAnimation.cpp`, `InspectorVideo.cpp`, `VertexColorScene.cpp:412` (a label).
  - **HTML UI importers** (`editor/htmlui/**`): no UIComponent use (grep: none). They produce
    HTML documents, not component UI.
  - **Editor UI menus and creation**: GameObject > UI > * makes `EntityCreationType` rows with a
    RectTransform (`CreateEntityCmd.cpp`), and `create_ui` builds only RectTransform nodes. Neither
    reads a UIComponent to decide, so neither can make or mistake a Text Mesh. 3D Object > Text is
    the new row (R18).

  **Why D1 stands at 15 sites.** The threshold was "past about 15". 15 sites trip, and 6 of them
  (T1-T6) are branches of the one draw path PR 2 rewrites anyway. A dedicated renderer component
  would clear T1-T6, T9, T12 and T14. It would leave T7, T8, T10, T11, T13 and T15, which key on
  "is it a renderer of any kind". It would add duplicates of `loadUI`, `drawUI`, the SDF parameter
  upload, the Text Effect colour path, the `ui.color` animation bindings (`PropertyBindings.cpp`),
  the colour and alpha tweens, the custom-shader plumbing (Catalog, ProjectChecks,
  ShaderGlobalsUsage) and their tests: more code and more places to drift than 15 predicates
  behind one helper. Reconsider if PR 2 finds more than 3 more sites.

- **D2. No RectTransform.** The box lives on the Text Mesh, so the many RectTransform-keyed systems
  (UISystem signature, pointer input, layout, scissor, Canvas Group, Safe Area, MCP UI tools) need
  no change. UISystem gets a second, separate loop over `TextMeshComponent`.
- **D3. Text units plus Pixels Per Unit**, not metres in every field. **Decided: approved by the
  owner.**
  - Font Size, the outline, the shadow offset and the box all stay in the units Text already uses,
    so every Text field, tool and doc applies unchanged.
  - One scale converts to the world, as the World Space UI Document's `pixelsPerUnit` does (same
    name, same default).
  - The Inspector and the MCP result show the world size.
- **D4. A fixed 48 px SDF raster** (R4), shared across sizes. The perspective camera magnifies and
  minifies freely, and only a distance field stays sharp at both ends.
- **D5. Billboard is the Transform's.** It exists, is serialized and has Lua and Inspector rows. A
  second flag would fight it.
- **D6. Unlit in v1.** It matches TMP's default shader and the World Space document. Lit text is a
  follow-up.
- **D7. `create_entity type=text` keeps making UI text** (R12). **Decided by the owner: not
  changed.** A Text Mesh is made only explicitly (`text_3d`, 3D Object > Text, `add_component`,
  Lua `TextMesh`). The test pinning today's behaviour stays as it is; the 3D-scene `next` names
  `text_3d`. The editor's GameObject > UI > Text menu keeps making UI Text.
- **API sketch:**

```cpp
// engine/core/component/TextMeshComponent.h
struct JASPERENGINE_API TextMeshComponent{
    bool enabled = true;
    float pixelsPerUnit = 100.0f;   // text units per world unit
    float width = 200.0f;           // the box, text units (TextComponent::fixedWidth)
    float height = 50.0f;           // (TextComponent::fixedHeight)
    int sortPriority = 0;           // -100..100, within the transparent queue
    bool receiveFog = true;
    // runtime, never saved
    Vector2 size = Vector2(0.0f, 0.0f);   // laid-out box when not fixed
    AABB worldAABB;
};
// UISystem: one layout entry for both
struct TextBox{ unsigned int width = 0; unsigned int height = 0; };   // in and out (PR 1)
bool createOrUpdateText(TextComponent&, UIComponent&, TextBox&);
```

```lua
local card = TextMesh(scene)
card.text = "Margherita: tomato, mozzarella, basil"
card.fontSize = 12            -- 0.12 m at pixelsPerUnit 100
card.anchorHorizontal = TextAnchor.Center
card.billboard = true         -- GameObject's (Transform) billboard
card.position = Vector3(0, 1.6, -2)
```

```json
{"tool": "create_entity", "args": {"type": "text_3d", "name": "Recipe", "position": [0, 1.6, -2],
  "values": {"text": {"text": "Margherita", "fontSize": 12}, "textmesh": {"pixelsPerUnit": 100}}}}
```

## 7. Acceptance criteria

| AC | Req | Verification |
|---|---|---|
| AC1 | R3 | `TextLayoutTest.BoxLayoutMatchesRectTransformLayout`: 11 cases (anchors and alignments, wrap, clip, Auto Size, Em, outline and shadow SDF, visible characters, Text Effect colours, two bitmap-font cases, Edit mode's localized message; world and UI cameras), each laid out and then edited. Through a RectTransform and through a bare `TextBox`, the quads, indices, caret data, glyph infos, box, atlas options, shader parameters and bounds are equal byte for byte. Behaviour unchanged: FNV-64 fingerprints of the RectTransform path for the same 22 layouts are identical on the merge base and on the branch (evidence run, not committed). |
| AC2 | R2, R3 | `TextMeshTest.WorldSizeIsBoxOverPixelsPerUnit`: Font Size 20 at PPU 100 gives a cap height of 0.2 × capHeight/(asc − desc) m ± 1%; PPU 50 doubles it without re-layout (`buildCount` unchanged). |
| AC3 | R4 | `TextMeshTest.RasterIgnoresCanvasScaleAndFontSize`: one font id and one atlas for Text Meshes of size 12 and 96 at Canvas Scaler scale 1 and 2.5. Red: a UI-path raster gives four. |
| AC4 | R5, R6 | `TextMeshGpu.DepthAndSorting` (glcore golden, then `GRAPHIC_BACKEND=vulkan`): text behind an opaque cube is hidden; text between two transparent quads draws in the right order from both sides; glyph-box gaps show the object behind (depth write off). Red: today's UI Text in a 3D scene (hierarchy order, depth write on) fails the gaps and the order. |
| AC5 | R8 | `TextMeshGpu.FogAndPostColor`: in exponential fog, then with ACES, exposure and a grade, then in Height fog, a white Text Mesh and an Unlit white quad at the same depth differ by ≤ 2/255. Red: `ui.frag`'s plain `linearTosRGB`. |
| AC6 | R4, R15 | `TextMeshGpu.SharpAtAnyDistance`: "Ag" at 0.5 m, 5 m and 50 m, and an outline + shadow case. Goldens, plus an edge-width check: the 10–90% edge ramp is ≤ 1.5 px at every distance. |
| AC7 | R9 | `TextMeshGpu.Billboard`: the camera at three yaws sees the same glyph image (golden ± tolerance); the bounds follow. |
| AC8 | R7 | `FrustumCullTest.TextMeshOutsideQueuesNothing` and `RenderQueueOrderTest.TextMeshSortsWithTransparents` (CPU): the queue holds a `TEXT` entry at the bounds-centre distance with `sortPriority`. |
| AC9 | R11, D1a | One test per D1a row T1-T15, as named in the table, plus `UIComponentsTest.TextMeshIsNotAUIElement` (no pointer hit, no navigation, no layout or scissor). Red: each test fails with the `isTextMesh` predicate removed from its site. |
| AC10 | R14, R17 | `ShaderZeroCost.UIVariantsUnchanged` (every canvas UI variant preprocesses as before), `ShaderZeroCost.TextMeshBitsOnlyWithTextMesh` and `ShaderZeroCost.TextMeshVariantsCompileForEveryBackend`: the `Wld` and `Pcl` variants are absent without a Text Mesh, present with one, and build for every backend. `ShaderVariantTest.UIKeysUnchangedWithoutTextMesh` (the UI keys a scene without a Text Mesh exports are main's) and `ShaderVariantTest.TextMeshCollectsWorldVariants`: `ShaderVariantCollector` lists them for a scene with a Text Mesh only. |
| AC11 | Perf "No Text Mesh" | `get_render_stats` (draws, passes) for the `AllComponents` fixture minus Text Mesh equal `main`'s. |
| AC12 | Perf budget | `TextMeshBench` (CPU, enforced by the benchmark run): 200 static Text Meshes ≤ 0.15 ms × `perfSlack()` of cull + queue on the CI runner; no buffer upload on a static frame. PR 2 reports the Android mid-range and WebGL2 measurements against 0.5 and 0.6 ms, and the GLES3 draw cost of 200 texts. |
| AC13 | R18–R22 | Editor unit: `CreateEntityCmdTest.Text3DIsOneUndoStep`; `TextMeshInspectorUndoTest` (each row one step, a slider drag one step, multi-edit); `StreamComponentTest.TextMeshRoundTrips` (defaults omitted, a non-default kept); `AllComponentsFixtureTest` and `ReflectParity` updated; prefab and duplicate keep the fields. |
| AC14 | R12, R23 | Extend `tools/mcp/tests/test_text_alignment.py` (no new MCP file). `test_text_in_a_3d_scene_names_world_text` stays as it is, plus one assertion that its `next` names `text_3d`. A new `test_text_3d_makes_a_text_mesh`: `text_3d` → `textmesh`, no `recttransform`, `world_size` in metres; `text` and `ui_text` in the same 3D scene → UI Text (unchanged). A screenshot finds text pixels at the projected world position. `set_properties {textmesh}` survives `save_scene` and a reload. Red: on `main` the kind `text_3d` is refused. |
| AC15 | R26 | In the same file: `eval_lua` in Play (`TextMesh(scene)`, the text set, `worldSize`, `getWorldAABB()`), and `Text(scene, e)` on it gives the naming error. `tools/lua_api` tests pass. |
| AC16 | R25 | The eval case passes 3 of 4 samples with the change and ≤ 1 of 4 on `main`. `tool_budget.py --check` passes. `docs/mcp/TOOLS.md` is regenerated. |
| AC17 | R28 | `StreamMigrationsTest`-style load of a committed 3D scene fixture with a UI Text: its components and its pixels (existing golden) are unchanged. |
| AC18 | R15–R17 | `tools/build.sh web` and `tools/build.sh android` build. `SMOKE_METHOD=compile tools/smoke-test.sh` on a scratch project with a Text Mesh passes, and its screenshot shows the text. |

The GPU suites run on glcore with `JASPER_TEST_UPDATE_GOLDEN=1` for the first write, and every
changed image is looked at. Vulkan runs with `GRAPHIC_BACKEND=vulkan`. Metal runs on the macOS lane
of CI. D3D11 is covered in two ways:
- the Windows lane of CI compiles the shaders and the build;
- a manual screenshot of the AC4/AC5 scene, taken on a Namespace Windows instance from a scratch
  project, uploaded with `tools/ci/pr-evidence.sh` and attached to PR 2.

## 8. Dependencies & conflicts

- Builds on S94 F24–F26 (Anchor, size before draw, Em), S93 R37 (Alignment, Auto Size), the
  two-layer SDF text (ui-scaling-text) and S51 (bitmap fonts).
- Merge hotspots:
  - `RenderSystem.cpp`: the hierarchy loop UI branch and the transparent queue (also touched by VFX
    and S57);
  - `UISystem.cpp`: the text layout entry (busy: 661 lines changed in the last 4.5k commits);
  - `ShaderPool.cpp`: UI property bits;
  - `EntityTools.cpp`: kinds and the `next`;
  - `HierarchyWindow.cpp`;
  - `Stream.cpp`, `Catalog.cpp`, `EntityRegistry`.
- S64 (shader lists): the variant collector must see the new bits.
- S34 (player modules): no new module (core).
- The World Space UI Document stays the route for interactive world UI. The two guides cross-link.

## 9. Risks & defaults

- **Agents asking for "text" in a 3D scene keep getting UI text** (D7, decided). The `next` on
  that result names `text_3d`, and the eval case checks that agents asked for world text find it.
- **The "UIComponent means UI" audit** (D1) may miss a check. AC9 lists the known ones, and a grep
  of `getComponentId<UIComponent>` in `RenderSystem*.cpp`, `UISystem*.cpp` and `editor/mcp` is
  part of the PR review.
- **SDF corners round** at very large magnification (a 2 m letter filling the screen). This is
  accepted for v1; MSDF is a follow-up when msdfgen can live in core.
- **Minification shimmer** at grazing angles and far distances, because the atlas has no mips. The
  `fwidth` antialiasing widens and blurs rather than aliasing. Default: accept, and the guide
  advises a larger Font Size or a closer placement for far labels.
- **Real billboard** rewrites the Transform rotation per camera. With several cameras the last one
  wins, as for every billboard today. Default: accept.
- **Z-fighting** on a wall: the guide says to place the text 1 mm in front. An "Offset Z" is a
  follow-up.
- **Defaults** taken: PPU 100, raster 48 px, box 200 × 50, Sort Priority 0, Receive Fog on, depth
  write off.

## 10. Implementation plan (PR-sized steps)

| PR | Content | Size |
|---|---|---|
| 1 `ui: lay text out in a box, not a RectTransform` | The `TextBox` entry in UISystem; the UI Text calls it; no behaviour change. AC1, with the existing `TextLayoutTest` and pixel-font goldens green. **Merged** (#1345). | S (≈300 lines) |
| 2 `render: Text Mesh, world text in the transparent queue` (D3 and D7 decided; split in 2a, merged as #1367, and 2b) | `TextMeshComponent`, EntityRegistry/Cloner/ComponentEvents registration, the UISystem Text Mesh loop with the R4 raster, RenderSystem `TEXT` queue + cull + bounds, UI `Wld`/`Pcl` variants, the collector, the zero-cost test, the GPU goldens (glcore + Vulkan), the D3D11 screenshot from a Namespace Windows slot, web and Android builds, D1a rows T1-T8. AC2–AC8, AC10–AC12, AC18. | L (≈1500 lines incl. tests and goldens) |
| 3 `editor: Text Mesh in the 3D Object menu, Inspector, gizmo and save` | Stream, Catalog, reflection rows, Inspector section, Hierarchy menu, `TEXT_3D` command, box gizmo, picking, Add Component, ReflectParity and catalog snapshot, glossary row. AC9 (editor part), AC13, AC17. | M (≈800 lines) |
| 4 `mcp, lua: create_entity text_3d and TextMesh in Lua` | The `text_3d` kind (MCP and CLI) and the reworded 3D-scene `next`, result `world_size` and the readability `next`, UI-tool refusals, the Lua class and stub, the guide and digest, the eval case, regenerated TOOLS.md, the budget check. AC9 (MCP part), AC14–AC16. | M (≈600 lines) |

PR 1 can land alone. PR 2 depends on PR 1. PRs 3 and 4 depend on PR 2 and can run in parallel. If
the team wants one user-visible PR, merge 3 and 4. Each PR passes `tools/check-changed` and
carries its red control: AC1's test without the box entry; the PR 2 goldens against today's UI
Text in 3D; AC14's `text_3d` test against `main`.

## Deviations (implementation)

- **R4, atlas sharing (PR 2a).** A Text Mesh's atlas is rastered at 48 px whatever its Font Size and
  the Canvas Scaler, but STBText lays out at one font size per atlas, so two Font Sizes of one font
  are two atlases (both at 48 px). Sharing one atlas across sizes needs STBText to lay out from a
  raster of another size; it is a follow-up. The web budget counts a page per (font chain, size).
- **R2, box fields.** `width` and `height` are whole text units (`unsigned int`), as RectTransform's
  and the layout's `TextBox` are.
- **R2, `receiveFog`** arrives with the fog itself (PR 2b), so PR 2a stores no field it cannot use.
- **R3, y up.** A Text Mesh lays out with `UIComponent::flipY` on, which is y up (a world camera's
  setting for a Text); `TextMeshGpu.UprightInTheWorld` pins it.
- **`GameObject::setBillboard`** does not mark the Transform for update (existing behaviour, every
  object): a billboard set while nothing moves turns on the next move. Left as found; to be filed.
- **AC12, the bench.** Culling and queueing a Text Mesh happen inside the camera pass and cannot be
  timed apart from its draw. `TextMeshBenchGpu.TwoHundredStatic` gates the per-frame UI update that
  keeps 200 static Text Meshes (≤ 0.15 ms × `perfSlack()`), and prints the whole frame with and
  without them and the draw count.
- **PR 2 split.** PR 2a (#1367): the component, the layout loop, the transparent queue, culling,
  bounds, the D1a exclusions T1-T8, the prediction fixes T6 and T7 for the existing UI variants, CPU
  and GPU tests with goldens (glcore, Vulkan, GLES3), web and Android builds. PR 2b: the `Wld`/`Pcl`
  shader bits (fog and post colour in `ui.frag`), `receiveFog`, their variant collection and
  zero-cost tests, the fog and post-colour golden, the D3D11 screenshot, web and Android builds
  again. 2a colours the text as a UI Text is coloured (no fog, no post-processing colour).
- **R14, when `Wld` is set (PR 2b).** A Text Mesh takes `Wld` only while it receives a fog the
  scene has, not always. A fogless scene keeps the plain variant and pays no fog maths per
  fragment, and `receiveFog` needs no uniform. A Fog that only a script adds in an exported game
  finds no `Wld` variant in the build: the Text Mesh then draws unfogged, never not at all.
- **R14, Receive Fog switched in an export (#1421, PR #1422).** Fixed, both ways: the variant
  collector took a Text Mesh's saved Receive Fog, so in a scene with fog one saved with it off
  exported without its `Wld` variants, and one saved with it on without its unfogged variants. A
  clip's `textmesh.receiveFog` track or Lua `TextMesh.receiveFog` switching it drew the text unfogged
  in the first case (R14's fallback) and could draw nothing in the second (the fallback only drops
  bits).
  The collector now takes every Text Mesh's keys with and without `Wld` in a scene with fog,
  whatever its saved Receive Fog: one more variant per key, only in a scene with both a Text Mesh
  and fog (`ShaderVariantTest.TextMeshCollectsWorldVariants`).
- **R14, the blocks (PR 2b).** The fog comes from the 32-byte `u_fs_fog` and the post colour from
  `u_fs_postColor`, not from the frame block (`includes/frame.glsl`).
  - The frame block's post colour is always the "own colour" encoding. `u_fs_postColor` is bound
    per blend mode (`postColorBlendOf`), so an additive or premultiplied Text Mesh encodes as the
    built-in Unlit does under that blend.
  - About 64 bytes per draw are uploaded instead of about 416. That matters at the 200-text budget
    on GLES3 and WebGL2.
  - The library UI shaders (`ui_fx`, `title_fx`, `frosted_panel`) declare no frame block and
    already finish through `output.glsl`, so on a Text Mesh they are fogged and graded through the
    same two blocks with no change of their own.
- **R8, the encoding (PR 2b).** `ui.frag` mixes the fog in with `output.glsl`'s `applyFog` and
  encodes with `postColorEncodeBlended`, exactly as the built-in Unlit (`mesh.frag`) does. With
  no `BLEND_*` define in the built-in shader, `finalizeStraightColor` would give the alpha
  blend's encoding under every blend.
- **AC5, "Filmic preset" (PR 2b).** The engine has no Filmic preset. The test grades through ACES
  with exposure and saturation, and runs once in exponential fog and once in Height fog.
- **R15, highp on GLES (PR 2b).** No precision statement is added. The shaders declare no
  `mediump`, and SPIRV-Cross then writes `highp` on every value of the fragment stage that it does
  not relax. `ShaderZeroCost.TextMeshVariantsCompileForEveryBackend` checks the GLES3 output for
  any `mediump` value. A precision statement would have changed every UI variant's GLES output.
- **D3D11 screenshot (PR 2b).** The GPU suites have no D3D11 headless device. The screenshot comes
  from a scratch project built for D3D11 on a Namespace Windows instance, attached to the PR when
  the instance can open a device (the PR says so otherwise).
- **R13, placement (PR 3).** 3D Object > Text makes its GameObject where 3D Object > Cube and the
  other 3D objects make theirs: at the origin, or under the chosen parent. They are not placed in
  front of the Scene view camera, so the Text Mesh is not either.
- **AC13, test names (PR 3).** No new `TextMeshInspectorUndoTest` file: the Inspector rows' undo,
  the multi-edit and the save and reload are in `UIInspectorUndoTest` (`TextMesh*`), the creation,
  Add Component, refusal, box and header cases in `CreateEntityCmdTest`, and the field round trip in
  `StreamComponent.TextMeshRoundTrips`, as AGENTS.md asks (extend a test file before adding one).
- **R27, ReflectParity (PR 3).** `ReflectParity`'s frozen data holds what the hand-written codecs
  wrote before reflection; components added since (Outline, Slider) have no sample, and one for
  `textmesh` would freeze the generic codec against itself. Its coverage is the AllComponents
  fixture and its re-save goldens, `catalog_snapshot.json` and `RuntimeFields.gen.inc`.
- **R19, Canvas Renderer rows (PR 3).** On a Text Mesh the renderer's Color, Shader, Blend and Depth
  Write rows are under a "Rendering" heading of the Text Mesh section. Its Texture row is hidden:
  it is the font atlas.
- **R20, the box (PR 3).** The selection outline and Frame Selected of a Text Mesh are its box (the
  fixed box, else the laid-out size) instead of its glyph bounds; picking stays on the glyph bounds
  (B1-B4), `TextMeshGpu.PickedByItsGlyphBounds`.
- **R23, D3, the sizes (PR 4).** `create_entity` and `get_entity` give the laid-out box as `text_size`
  (text units) and `world_size` (metres), the box over Pixels Per Unit before the Transform's scale;
  Lua `worldSize` and the Inspector's World Size are the same. The readability `next` takes a capital
  letter as 0.7 of the font size, scaled by the Transform's world scale.
- **R12, R18, the name (PR 4).** `text_3d` names its GameObject "Text", as 3D Object > Text does; its
  result summary says "Text Mesh" so it is not read as UI text.
- **R26, the class (PR 4).** `TextMesh` runs the Text's typography and renderer members through a
  Text handle on its entity (only the Text's layout members read a RectTransform, `Text.h` says so);
  it does not bind `flipY` (a Text Mesh is always y up) or the deprecated pivots. `getComponent('Text')`
  does not find a Text Mesh; `getComponent('TextMesh')` does.
- **R25, the eval (PR 4).** The case lives in `tools/mcp/eval/case_areas/core_gameobjects_cases.py`
  (the area of its first required tool, `create_entity`), with two guards for the new texts: the
  Text Mesh error of the UI tools (`core_components_cases.py`) and the readability `next`.
- **R25, the budget (PR 4).** `text_3d` in the kind list costs the core listing 10 characters;
  `create_entity`'s description drops the parameter names its schema lists (-38), and its limit in
  `budget.json` follows.
- **AC9, test names (PR 3b).** Each row's decision is a function a unit test calls, and the tests
  extend existing files, as AGENTS.md asks:
  - T10: `prefabRootIsUI` (`editor/PrefabStage.h`), tested by
    `CreateEntityCmdTest.TextMeshPrefabRootOpensIn3D`.
  - T11: `InspectorWindow::uiTriggerWarning` and `AudioSystem::syncUiTriggers`, tested by
    `SoundEventTriggerTest.TextMeshGetsNoUiSoundTrigger` in `SoundEventRuntimeTest.cpp`, the file
    that tests the UI trigger hooks (`SoundDropTest` tests the drop of a sound, not the hooks).
  - T12: `SceneWindow::imageDropEntity` and `SceneWindow::createDroppedImage`, tested by
    `CreateEntityCmdTest.ImageOnTextMeshMakesASprite`.
  - T13: `pixelart::pixelPerfectWarnings`, tested by `PixelPerfectStream.TextMeshIsNotUI`.
- **T11, the Button (PR 3b).** Only the UIComponent's Click and Hover hooks are left out on a Text
  Mesh. A Button's Press hook is kept: a Button on a Text Mesh gets no pointer events, so the hook
  never fires. The Inspector warns of any UI trigger on a Text Mesh.
- **T12, what `main` did (PR 3b).** An image dropped over a Text Mesh did not replace its font atlas:
  a GameObject with a Text took the drop for its font and did nothing with an image. Now the image
  drops as on empty space: a Sprite in a 2D scene, an Image in a UI scene. In a 3D scene, empty space
  takes no image, so nothing happens there, as before. A UI Text still swallows the drop.
- **T12, the Sprite's image (PR 3b).** On `main` the Sprite an image dropped on empty space made had
  no texture: `CreateEntityCmd` set `submeshes[0].material.baseColorTexture` before the new Sprite
  stored its first submesh, and the write was refused. A `CreateEntityCmd` property now writes an
  index one past the end of an array that grows by index, as `set_properties` does.
- **R23, the animation tracks (PR 5).** `textmesh.pixelsPerUnit`, `width`, `height`, `sortPriority`
  and `receiveFog` are rows of the engine's property registry, so the Animation window, the MCP clip
  tools, Record and Lua's clips find them as any component's. A write only stores the value:
  UISystem lays out again and rescales the bounds, and RenderSystem picks the fog variant, when they
  see it on the main thread. So the first four run in the Animator's wave, as the RectTransform's
  size rows do. `receiveFog` waits for the main thread (S77 R8), since what it changes is a shader
  variant. `width` and `height` interpolate and round; `sortPriority` steps and is clamped to
  -100..100, as the Inspector and Lua clamp it.
- **R23, Receive Fog keyed in an export (PR 5).** The variant collector took a Text Mesh's saved
  Receive Fog. A Text Mesh saved with it off, in a scene with fog, exported without its `Wld` variants,
  and a clip (or Lua) that turned it on drew the text unfogged there (R14's fallback, never nothing).
  Fixed by #1422 (#1421), with the reverse case: see "R14, Receive Fog switched in an export".
