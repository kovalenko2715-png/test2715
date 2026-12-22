# Decal Projector

## 1. Goal

A Decal Projector component that lays a texture on the surfaces inside its box (graffiti, dirt,
signs, cracks) and works on every tier, the Low tier and mobile included: no depth pre-pass, no
scene-depth copy, no extra pass. Issue #584 (IT HEARS THE WATER SPLASH, ledger WS29): the shader
library's projected decal reads the scene depth, which mobile titles keep off, so wall markings
were hand-placed quads with a hand-tuned depth bias and a physical offset against z-fighting.

## 2. Scope

**In scope**
- A mesh decal: the projector's box clips the triangles of the opaque meshes in it on the CPU into
  its GameObject's Mesh, drawn with that Mesh's material as any mesh is (lit, fogged, post-processed,
  batched), on every backend and target.
- Engine-side separation from the surface: an offset along each surface's normal and a polygon
  offset, both settings with defaults that hold from 0.5 m to 60 m.
- Rebuilt when the projector, its settings or a surface in its box change.
- Editor UI (Inspector rows with undo, GameObject > Effects > Decal Projector, a box gizmo, a note
  when the box covers nothing), Lua, MCP (`create_entity type decal_projector`, the generic
  component tools), docs, tests.

**Out of scope (follow-ups)**
- Decals on skinned meshes, terrains, instanced meshes and transparent meshes, and decals that
  follow a surface moving after the build (`rebuild()` builds again).
- A receiving-layer mask, angle and distance fades, normal maps on the decal (no tangents).
- The depth-reading projected decal stays in the shader library for desktop tiers.

## 3. Current state (read 2026-11-29, `main` at 3f86234104)

- No decal or projector component (`engine/core/component`).
- `library:decal` (`engine/shaderlib/library/decal.frag`): a mesh shader for a hand-placed quad,
  with a depth offset. `library:projected_decal` reads the scene depth.
- Generated meshes on a GameObject (Sprite, Tilemap, Mesh Polygon, Spline Extrude) write no
  geometry into scene files (`Stream::isGeneratedMesh`); MeshSystem rebuilds them.
- `util/MeshTriangles` reads the triangles of a mesh through a matrix (Jolt shapes, navmesh bake).

## 4. Reference

Unity's URP Decal Projector (its fields: size, pivot, a material, angle fade) for the names and
behaviour; nothing copied. The mesh-decal technique (clip the receivers' triangles against the
projector's box) is the standard one.

## 5. Requirements

### Functional
- **R1. Box.** Centred on the GameObject, `size` (width x, height y, projection depth z) in its
  local units. It projects along its -Z: a triangle takes the decal when its face normal is within
  `maxAngle` of +Z (world space) and part of it lies in the box.
- **R2. Surfaces.** Every opaque, unskinned MeshComponent with geometry of its own whose world
  bounds meet the box, active in the hierarchy, but terrains, instanced meshes, other projectors and
  the projector itself. A surface whose geometry is still loading defers the build.
- **R3. Mesh.** The clipped polygons (Sutherland-Hodgman against the six faces), lifted
  `surfaceOffset` along their normals, in the projector's local space, with UVs from the box (u along
  +x, v down +y: the image upright seen from +Z), flat normals, white vertex colours; at most 65535
  vertices (more: a warning, the rest dropped). The Mesh casts no shadow and draws with a polygon
  offset of `-depthBias` (slope and constant). With nothing in the box, or disabled, it draws nothing.
- **R4. Rebuild.** When a signature of the projector (settings and world matrix) and of each surface
  in its box (entity, geometry size, world matrix) changes, or `rebuild()` asks. No projector: no work.
- **R5. Material.** The Mesh's: a new projector's is the built-in Lit, alpha blended (the texture's
  alpha cuts the shape), so it takes the scene's lights and shadows. `library:decal` (unlit alpha or
  multiply) works as well.

### Settings (`DecalProjectorComponent`, YAML key `decalprojector`)

| Field | Type | Default | Inspector label |
| --- | --- | --- | --- |
| `enabled` | Bool | true | (the component's checkbox) |
| `size` | Vector3 | (1, 1, 1) | Size |
| `maxAngle` | Float | 80 (0-90) | Max Angle |
| `surfaceOffset` | Float | 0.002 | Surface Offset |
| `depthBias` | Float | 2 | Depth Bias |

### Platform, performance
- All backends and targets: CPU geometry, an ordinary mesh draw.
- Off or absent: nothing. On: one draw per projector (batched as meshes are), the build's CPU work
  only when something changed (a moving projector rebuilds each frame it moves). Each frame per
  projector, a bounds test against the scene's meshes.

### Editor, agents, Lua
- Add Component > Effects > Decal Projector (it brings its Mesh in the same undo step; refused on a
  GameObject whose Mesh has geometry of its own); GameObject > Effects > Decal Projector.
- MCP: `create_entity {type: "decal_projector"}`; `set_properties decalprojector.*`; the decal's
  look through the Mesh's material tools. Guide: `docs/mcp/guide/materials.md`, Decal Projector.
- Lua: `DecalProjector(scene, entity)`: `enabled`, `size`, `maxAngle`, `surfaceOffset`,
  `depthBias`, read-only `triangles`, `setTexture(path)`, `rebuild()`.

### Data & compatibility
- A new component appended to the registry and `ComponentType`: old scenes load unchanged. The
  projector's Mesh saves its material and flags, no geometry. The cooked scene reads the component
  through `RuntimeFields.gen.inc`.

## 6. Design decisions

- **D1. CPU mesh decal, not a depth-reading decal.** It needs no depth pre-pass or scene copy, the
  cost mobile titles keep off; its cost is CPU work when something changes.
- **D2. The Mesh of the projector's GameObject**, as Sprites and Tilemaps generate theirs: every
  material, lighting, fog, batching and export path applies unchanged.
- **D3. Static surfaces.** A rebuild follows the projector and the surfaces' placement and geometry
  size; a skinned or moving surface is not followed.

## 7. Acceptance criteria

1. `DecalGeometry.*`: clipping to the box, the facing and angle rules, the projector's frame.
2. `DecalProjectorGpu.DrawsOnTheWallWithoutZFighting`: at 3 m and 60 m the decal's square is
   wholly the decal's colour, the wall beside it the wall's, and no depth pre-pass runs.
3. `DecalProjectorGpu.FollowsTheProjectorAndCoversNothingOutsideItsBox`.
4. `LuaDecalProjector.*`.
5. MCP: `create_entity decal_projector`, its fields round-trip through `set_properties`, the scene
   file and undo; the saved Mesh holds no geometry (`test_decal_projector.py`).

## 8. Dependencies

- MeshSystem's generated meshes; `util/MeshTriangles`.

## 9. Risks & defaults

- A box over a dense mesh clips many triangles: keep boxes small (a warning past 65535 vertices).
- The polygon offset and the surface offset: defaults chosen for 24-bit depth from 0.5 m to 60 m.

## Deviations (implementation)

- **Terrain receivers and fades exist for runtime decals** (`scene-rendering-controls.md`, the
  owner's request): `Decals.spawn` clips onto Terrain and fades by vertex alpha, reusing
  `DecalGeometry`. The Decal Projector itself keeps this spec's out-of-scope list.
