# Texture pixel writes from Lua

## 1. Goal

A script can write the pixels of a texture and show them: Unity's `Texture2D.SetPixel`,
`SetPixels`, `GetPixel(s)` and `Apply`. Issue #1059 (Dou-Port): the LautiBarber minigame paints a
haircut mask into a texture at runtime and compares it against a guide texture's red pixels
(`MaskDrawing.cs`: `GetPixels` of a Read/Write guide, `SetPixels(cols)` + `Apply(false)` after
each brush stroke). Lua has no way to do this today, so the port keeps the mask in a Lua table and
draws it as a SpriteBatch writing stencil.

## 2. Scope

**In scope**
- Lua and C++: make a writable RGBA8 texture at runtime; read and write single pixels, a
  rectangle from or to a flat number array, fill a rectangle; `apply()` uploads the changes.
- Imported textures with Read/Write on (the existing import setting) and an uncompressed RGBA8
  cook are writable too; every other texture is refused with an error that names the fix.
- Bind a written texture to a Sprite or a mesh (`Mesh:setTexture(texture)`) and to a UI Image.
- Survives a graphics context loss (Android, WebGL) and a scene change while a holder lives.
- Docs: the Lua guide, the textures guide, the Unity glossary, the Lua stubs.

**Out of scope**
- A sub-rectangle GPU upload: sokol replaces whole mip levels (section 6, D3).
- Mipmaps of a written texture (Unity's `Apply(updateMipmaps: true)`), single-channel, 16-bit,
  float and cube textures, writes into a Render Texture (framebuffer).
- Brush helpers (`drawDisc`, a texture-to-texture copy). A script paints with `fillRect` and
  `setPixel`.
- A new MCP tool: agents run Lua with `eval_lua` and look with `screenshot`.
- Nothing on the do-not-copy list is involved.

## 3. Current state (read 2026-12-12, `main` at 19a53f77d3)

- Lua `Texture` (engine/core/script/binding/CoreClassesLua.cpp:4219-4268) has `setData(id,
  TextureData)`, `getData()` (empty, with a warning naming Read/Write, for a compressed
  texture) and no pixel writer. Lua `TextureData` (4270-4297) has `getColorComponent(x, y, c)`
  (8-bit, top-left origin, no bounds check: TextureData.cpp:1166-1172) and no writer.
- The upload path to reuse, from the terrain map edits (MeshSystemTerrainEdit.cpp:46-90): the first
  upload makes a sokol `stream_update` image in place of the pooled texture
  (`TextureRender::createDynamicMapTexture`, then `noteRebuilt()`), later ones call
  `updateTexture` with the whole image, at most once a frame (SokolTexture.cpp:754-841). Its
  sampler is fixed linear and clamped (SokolTexture.cpp:794-798).
- Every colour texture uploads UNORM; shaders decode sRGB (SokolTexture.cpp:501-502, D7). An RGBA8
  stream image therefore samples like the texture it replaces.
- `sg_update_image` takes whole mip levels: `_sg_validate_update_image` checks the level sizes
  (sokol_gfx.h:24257-24277).
- Non-immutable sokol images keep `SG_NUM_INFLIGHT_FRAMES` (2) slots (sokol_gfx.h:8237-8244).
- A pooled GPU texture made again in place must move `TexturePool`'s rebind epoch, so bindings
  holding its old view bind again (TexturePool.cpp:205-252; RenderSystem.cpp:20140-20143 reads it).
- The Read/Write import setting exists: Texture Importer > Advanced > "Read/Write", key `readable`
  (editor/window/TextureImporterView.cpp:437-440). A cook with it is never block-compressed and
  carries `TEXTURE_FLAG_CPU_READABLE` (TextureCooker.cpp:324-325, 456-458; TextureData.h:26). A
  texture prepared from its source file in the editor gets no such flag
  (TextureDataPool.cpp:537-541).
- A texture loaded from a file releases its CPU pixels after its first GPU upload
  (`releaseDataAfterLoad`, true by default: Texture.cpp:42, 691-695), Read/Write or not.
- A view loss clears `TexturePool` and `TextureDataPool` (Engine.cpp:3364-3404, 1895-1922). A
  `Texture` made from `TextureData` keeps its pixels in its own `shared_ptr` and makes its GPU
  texture again from them on its next draw (`GpuContextGpu.WhatLuaHoldsAcrossAViewLossLeavesTheNewContextsObjectsAlone`).
- Bulk Lua APIs pass flat number tables read with `lua_rawgeti`: `Scene:setPositions`,
  `SpriteBatch:setColors`, `Terrain:setHeights` (docs/specs/lua-bulk-transforms.md,
  SortingClassesLua.cpp:183-212, TerrainClassesLua.cpp:171-201). None takes a byte string.
- `Mesh`, `Image`, `Points` and `Polygon` take `setTexture(path)`, `setTexture(id, TextureData)`
  and `setTexture(framebuffer)`, not a `Texture`. Material texture fields take a `Texture`.

## 4. Reference

Unity's `Texture2D` API names and behaviour (coordinates from the bottom-left, `Color` values,
`Apply` as the upload point). No code from any engine.

## 5. Requirements

Functional
- R1 `Texture.create(width, height [, id])` makes a writable RGBA8 texture filled with (0, 0, 0, 0).
  Without an id it gets a unique one (`runtime://texture/<n>`). An id that already names an image
  is an error.
- R2 `setPixel(x, y, color)` and `setPixel(x, y, r, g, b [, a])`; `getPixel(x, y)` returns a
  `Vector4`, `getPixelRGBA(x, y)` returns four numbers and makes no garbage.
- R3 Coordinates are stored texels, (0, 0) the bottom-left one, as in Unity. A single-pixel
  coordinate outside the texture wraps or clamps by the texture's `wrapU` and `wrapV`, as Unity
  does.
- R4 Values are the stored bytes: a channel `v` is stored as `round(clamp(v, 0, 1) * 255)` and read
  back as `byte / 255`. No colour-space conversion (section 6, D5).
- R5 `setPixels(x, y, w, h, values)`: `values` is a flat list of `w * h * 4` numbers, r, g, b, a per
  pixel, rows from the bottom up. `getPixels(x, y, w, h [, out])` returns the same layout; given
  `out`, it is filled and returned. The rectangle must lie inside the texture.
- R6 `fillRect(x, y, w, h, color)` (or `r, g, b [, a]`), clipped to the texture.
- R7 Writes change only the CPU copy. `apply()` asks for one upload. The upload runs once per
  frame before the frame's draw, however many `apply()` calls came before it; a texture written
  and not applied shows its last applied pixels.
- R8 ro `writable`: whether the pixel calls work on this texture.
- R9 Errors name the texture and the fix:
  - block-compressed, or imported without Read/Write: "turn on Read/Write in its import settings,
    or make one with Texture.create";
  - not RGBA8 (single channel, 16-bit, float): the format, and "import it as Default or Sprite";
  - cube map or Render Texture: "draw into a Render Texture with a camera; Texture.create for
    pixels";
  - still loading: "call load() and write once ready";
  - argument shape: the count given and the count the rectangle needs.
- R10 `Mesh:setTexture(texture)` and `Image:setTexture(texture)` show a `Texture` (a written one
  included) as it is when its pixels are writable and loaded (made from TextureData, or a file
  loaded Read/Write): its alpha-border state is pinned, so a Sprite's AUTO fix does not move it to
  another pool entry of the file. Any other file texture goes to the `|alphaborder` entry as before
  (old content draws the same; setTexture loads nothing). A file texture the Sprite shows through
  that entry instead warns at `apply()`, naming `getTexture()`. The entry `getTexture()` gives is
  shared by every Sprite showing the file, and its reads give the border-fixed colours. `Mesh:getTexture()` and `Image:getTexture()` give the texture
  they show, the one a script writes to change what a Sprite or Image showing a file draws (a
  Sprite draws a file through its `|alphaborder` entry: Texture::buildPathTextureId,
  MeshSystem::createSprite). Sprite, Model and Primitive get them through `Mesh`.

Platform and backends
- R11 The upload is a sokol `stream_update` image updated with `sg_update_image`, on GL 4.1,
  GLES3/WebGL2, Metal, D3D11 and Vulkan, on every export target. No compute, SSBO, bindless,
  indirect draw or 64-bit atomic.
- R12 A graphics context loss keeps the CPU copy. The next draw makes the GPU texture from it, with
  every write in it, applied or not.

Performance
- R13 Unused, the feature costs one empty-queue check per scene update and no memory: no field is
  added to `Texture`.
- R14 Memory, written texture of W x H: the CPU copy, W * H * 4 bytes, kept while any `Texture` of
  its id lives; on the GPU, after the first `apply()`, a stream image of 2 * W * H * 4 bytes (two
  in-flight slots), no mips. Example: a 256 x 256 mask is 256 KB on the CPU and 512 KB on the GPU.
- R15 `apply()` uploads W * H * 4 bytes through the frame's stream staging budget; a frame whose
  budget refuses it uploads on the next frame. `setPixel` is one bound call with no allocation;
  `setPixels` and `getPixels` with a reused `out` make no garbage.

Editor UX
- R16 No new UI. The Read/Write tooltip names the pixel calls.

Agent UX
- R17 `docs/mcp/guide/lua-api.md` (Texture), `docs/mcp/guide/textures.md` (Runtime) and
  `docs/unity-glossary.md` (Scripting API) list the calls, the origin, the value rule and the
  memory cost. The Lua stubs describe the lua_CFunctions (`tools/lua_api/parser.py` overrides).
  No MCP tool changes.

Data and compatibility
- R18 Nothing is stored: a runtime texture is never saved. Old projects load unchanged. A
  Read/Write texture keeps its CPU pixels after its first upload, as the setting's tooltip already
  promises (behaviour change: about W * H * 4 bytes more per Read/Write texture in a game).

## 6. Design constraints and decisions

- D1 The pixels are the pooled `TextureData` of the texture's id. Every `Texture` of that id (the
  script's, the Sprite's copy) shares them and the pooled GPU texture, as Unity's one
  `Texture2D` object is shared.
- D2 A pending-upload queue in `TexturePool` (`queuePixelUpload(id)`,
  `flushPixelUploads()`), flushed at the top of `RenderSystem::update`, before the rebind epoch is
  read. For each sampler variant of the id with a created GPU texture: the first upload makes the
  stream image in place, with that variant's filters and wraps (a new sampler argument on
  `createDynamicMapTexture`, defaults unchanged for the terrain), then `noteRebuilt()` and the
  rebind epoch move on; later uploads only `updateTexture`. A refused upload stays queued. An id
  whose pixels were replaced (hot reload) or freed leaves the queue.
- D3 The whole level goes up on every `apply()`. A sub-rectangle needs a patch to sokol's image
  update on five backends; the dirty state is a flag, so an `apply()` with no write since the last
  upload uploads nothing.
- D4 Rows are top-first in `TextureData`; `y` is flipped in one place, the texel address.
- D5 Colour values are the bytes. A colour texture is sampled as sRGB-encoded (D7), so
  `setPixel(x, y, 0.5, 0.5, 0.5)` stores 128 and shows as a PNG pixel of 128 does: about 0.21 in
  linear light, as Unity's `SetPixel` on an sRGB `Texture2D`. A mask or data texture reads back
  exactly what was written. `Color.sRGBToLinear` and `Color.linearTosRGB` convert.
- D6 A texture is writable when it is 2D, not a framebuffer, its CPU pixels are RGBA8 and loaded,
  and it was made from `TextureData` (`Texture.create`, `Texture(id, data)`, `setData`) or its data
  carries `TEXTURE_FLAG_CPU_READABLE`. The first write detaches cooked levels
  (`TextureData::detachLevels`).
- D7 Read/Write means the CPU pixels stay: the deferred release in `Texture::findRender` skips data
  with `TEXTURE_FLAG_CPU_READABLE`, and the editor's source path sets that flag from the setting
  (`keepSourceChannels` of configured settings), so the editor's Play and a game agree.
- D8 The Lua state and the uploads are on the main thread. Pixel calls run in a script's update;
  the flush runs in the render system's update on the same thread.
- D9 Lua functions are lua_CFunctions on `Texture` in `CoreClassesLua.cpp`. Their work runs in a
  helper that raises no Lua error while a C++ object is alive (Lua is built as C: `luaL_error`
  longjmps).
- D10 C++ API, on `Texture`: `static Texture create(int width, int height, const std::string& id = "")`,
  `bool isWritable(std::string* reason = nullptr) const`, `setPixel`, `getPixel`, `setPixels`,
  `getPixels`, `fillRect` (each returns false with the reason), `void apply()`.

Lua sketch

```lua
local mask = Texture.create(128, 128)               -- (0, 0, 0, 0) everywhere
sprite:setTexture(mask)
mask:fillRect(0, 0, 128, 128, Vector4(1, 1, 1, 0))  -- ClearMask
mask:setPixel(64, 64, 1, 1, 1, 1)
mask:apply()                                        -- shows this frame

local guide = Texture("textures/guide.png")         -- Read/Write on in its import settings
guide:load()
local cols = guide:getPixels(0, 0, guide.width, guide.height)
```

## 7. Acceptance criteria

- AC1 (R1-R6, R8, R9) `LuaTexturePixels.*` (engine/tests/core/script/LuaTexturePixelsTest.cpp, Lua
  through `luaL_loadstring`): round trips, bottom-left origin, byte rounding and clamping, wrap and
  clamp outside, `setPixels`/`getPixels` layout, `fillRect` clipping, every error text, and no
  garbage over 1,000 calls with the collector stopped.
- AC2 (R7, R10, R11) `TexturePixelsGpu.WrittenPixelsShowAfterApply`
  (engine/tests/core/render/TexturePixelsGpuTest.cpp): a Sprite drawn with a created texture; the
  frame target read back shows the old pixels after a write and the new ones after `apply()`, a
  nearest-filtered texture keeps its filter, two `apply()` in one frame upload once.
- AC3 (R12) `GpuContextGpu.AWrittenTextureKeepsItsPixelsAcrossAViewLoss`: after a write, apply and
  `loseTheView()`, the texture's GPU image reads back the written pixels.
- AC4 (D6, D7, R18) an imported Read/Write texture is writable and keeps its pixels after its first
  draw; one without Read/Write is refused with the R9 text (`TexturePixelsGpu`, a cooked RGBA8
  KTX2 with and without the cpu flag).
- AC5 (D7) the editor source path sets `TEXTURE_FLAG_CPU_READABLE` from Read/Write
  (editor/tests/texture, beside `TextureCookTest`).
- AC6 (R17) `tools/lua_api/tests/test_lua_api.py` and its doc test pass on the guide's Lua blocks;
  `ShaderNeutralApi.*` and `ModuleUsage*` pass (their reviewed hash updated if `Texture` is on
  their lists).
- The GPU cases run on GL core and Vulkan (`GRAPHIC_BACKEND=vulkan`); macOS runs them on Metal in
  the merge queue.

## 8. Dependencies and conflicts

- Files every Lua API change touches: CoreClassesLua.cpp, GameObjectClassesLua.cpp,
  tools/lua_api/parser.py, docs/mcp/guide/lua-api.md.
- SokolTexture.cpp and MeshSystemTerrainEdit.cpp share `createDynamicMapTexture`; the terrain keeps
  its sampler through the defaults.

## 9. Risks and defaults

- A GPU texture made on the async loading thread (`Engine.startAsyncThread`) is queued
  (`SokolCmdQueue`) and may read the pooled pixels when the queue runs. Default: `TexturePool::get`
  hands the queue its own copy of the level bytes for a writable id, so a write on the main thread
  never races that read (to be checked against TexturePool.cpp:150-230 before coding).
- A written imported texture loses its mips (stream image, level 0); a minified 3D use aliases.
  Default: documented; Unity's `updateMipmaps` is a follow-up.
- A hot reload or reimport of a written imported texture replaces the written pixels with the
  file's, as a reimport does in Unity.
- `setPixels` of a large rectangle every frame is slow in Lua (four `lua_rawgeti` a pixel, and a
  Lua array of 16 bytes a number): the guide steers per-frame painting to `setPixel` and
  `fillRect` over the touched pixels.
