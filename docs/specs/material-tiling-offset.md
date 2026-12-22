# Material Tiling and Offset (#592)

Unity's material Tiling and Offset (`_MainTex_ST`) for the built-in Lit: one scale and offset of
a material's maps, so an environment kit tiles textures without baking world-scale UVs.

## Decisions

- **One transform per material, of the first UV set.** `Material::uvTransform`
  (`MaterialUvTransform{scale, offset}`); the maps on the first UV set sample `uv * scale + offset`.
  The second UV set (lightmaps, secondary maps) is not moved, as Unity does not tile lightmap or
  secondary UVs. glTF's per-texture `KHR_texture_transform` is mapped onto it only where it is one
  transform for the material (below).
- **Out of line.** `OutOfLineValue<MaterialUvTransform>`: a material at the defaults allocates
  nothing. Every MeshComponent holds 16 materials inline; the pointer costs 8 bytes each, which
  the owner approved on 2026-12-01: `MaterialPbr.SizeBudget`'s cap rises from PreLobesMaterial + 16
  to + 24 (`sizeof(Material)` 2736 bytes before, 2744 after, x86-64 GCC).
- **Through the submesh's texture rect.** The rect the colour, depth and SSR G-buffer programs
  already apply under `HAS_TEXTURERECT` (a sprite frame) is composed with the material's transform
  (`RenderSystem::getDrawnTextureRect`); `MeshSystem::usesTextureRect` turns the variant on when the
  material leaves the defaults. No new shader input; at the defaults no variant changes. The rect
  now applies to the first UV set only (it did both; sprites, tilemaps and atlas frames have one
  set). The SSR G-buffer takes the rect too (GBUFFER 'Trt'), so reflections weigh the tiled maps.
- **Instancing.** A submesh with a texture rect draws outside GPU instancing batches (its rect is a
  per-draw uniform); the defaults keep batching.
- **Stochastic Tiling.** It stays off through a rect that is a frame (part of the texture: its taps
  would read the neighbours) and stays on through a rect holding only the material's transform.

## Surfaces

Inspector rows Tiling and Offset (undoable property commands); `set_properties`
`submeshes[i].material.uvTransform.scale/.offset`; the material JSON of `create_material` /
`update_material` (`uvTransform: {scale, offset}`); `.material`, scene and prefab files
(`uvTransform`, written only away from the defaults: old files re-save byte for byte); prefab and
model-reload overrides (SubmeshOverride_UvTransform); Lua `Material.uvScale` / `uvOffset`; the
cooked runtime fields.

glTF import: one `KHR_texture_transform` without rotation shared by every texture of the first UV
set, none on the second, float UVs, becomes the material's Tiling and Offset (UVs as authored).
Any other mix (a rotation, different transforms per map, the second set, gltfpack's quantized UVs
whose transform is their dequantization) is baked into the UVs as before.

## Acceptance

A tiled and an offset material sample where expected (GPU, red on main); the second UV set is not
moved; the defaults allocate nothing, keep their variant and batch; a tiled submesh draws outside
batches; Stochastic Tiling stays on through a material rect and off through a frame; old files
re-save byte for byte; the size test at its new cap; the glTF mapping and its baked fallback.
