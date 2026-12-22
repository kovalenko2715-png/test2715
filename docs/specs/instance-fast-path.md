# Instance fast path

Issue #104 (10,000 moving GameObjects from Lua). The first two rounds removed the Lua-side and
per-event costs. The profile of the issue's scene on an RTX 3080 Ti (`tools/mcp/tests/test_many_moving_objects.py`)
leaves the per-draw path as the largest render cost: about 2.6 us of `drawMesh` per visible coin in the colour
pass (20 ms at 5,800 visible coins, moving or not), and the shadow cascades again when the casters move (23 to
27 ms). S55's automatic instancing then merges those draws into one instanced draw, because the render layer
finds their bytes equal.

## 1. Goal

Draws that S55 would merge anyway skip the per-draw work. A repeat of the previous draw in a pass's opaque
queue appends its instance data (its object block) to the open batch. It does not set up and apply every
uniform block, texture and binding again only for the batch to compare them. The frame is the same, byte for
byte.

## 2. Scope

In scope:
- The colour pass's opaque queue and the depth passes that draw through `SystemRender::beginDrawBatch`
  (depth pre-pass, shadow cascades and atlas slots), with GPU Instancing on.

Out of scope:
- Transparent queues (their order is per draw), dynamic batching (S52), `InstancedMeshComponent`
  (already one draw), and changes to the culling or the queue order.

## 3. Current state

- `renderCameraPass` walks the opaque queue (built and sorted by `buildVisibleQueue`). Each entry goes
  through `submitMesh` / `drawMesh`, which binds textures and applies every uniform block (frame, fog,
  lights, shadows, material, custom, object).
- `SokolDrawBatch` holds the draw and compares it with the open batch's first draw (pipeline, bindings,
  elements, every uniform byte but the object block). Equal: the object block becomes an instance.
- Measured per drawn coin: uniform applies 1.0 us, texture refresh and `beginDraw` 0.67 us, batch offer and
  draw 0.52 us, culling, selection and matrices 0.39 us.

## 5. Requirements

- R1 A repeat is an entry whose draw would be equal to the previous entry's draw in everything but the
  object block, decided from a repeat key before any per-draw work. The key covers:
  - the submesh's GPU buffers and element range (LOD level);
  - its shader variant and pipeline type;
  - its material bytes and bound textures;
  - the mesh's light picks (MeshLights), the selected reflection probe, the mirroring flag;
  - every per-draw input `drawMesh` reads.
- R2 A repeat appends its object block (`objectMatrices`, the same `Matrix4`s the full path applies) to
  the batch the previous entry opened. Everything else is skipped.
- R3 What qualifies: one-submesh meshes and the submeshes of a split mesh, with:
  - no extra pass, lattice, Vertex Animation, skinning, morph targets, terrain, tilemap, sprite
    instances, Render On Top or texture rect;
  - detail levels allowed when the repeat draws the run's level and does not fade. Its level is
    `selectMeshDraw`'s (a fading view's plan is made once a frame, so the full path reads the same
    plan), and its fade variant is asked for as `drawMesh` asks for it;
  - no editor per-pass override (Draw Mode, Scene view visibility, mirror view);
  - no IBL, unless its probe selection is in the key.
  Anything else, and the first entry of a run, takes today's path.
- R4 The output is unchanged: the same instanced draws, instance bytes, sort order, culling and stats.
  A verification mode (`JASPER_INSTANCE_FAST_PATH_VERIFY=1`, tests) runs the full path for every repeat
  too and fails on any difference in the held draw's bytes.
- R5 GPU Instancing off, a non-batching backend state, or a queue of one: nothing changes, and the key is
  not computed.
- R6 All five backends (the change is above sokol), no compute, SSBO or indirect draws.

## 6. Design constraints

- The repeat key is computed from state `drawMesh` already has at hand, cached per submesh with the
  revisions that invalidate it (material, textures, shader variant, light pick epoch).
- `SokolDrawBatch::appendInstance(object block)` is the only new render-layer entry point. It appends to the
  open batch, and refuses (the caller takes the full path) when no batch is open or the stream is full.

## 7. Acceptance criteria

- AC1 (R4) `InstancingGoldenGpu` and the batching and instancing unit tests stay green. A new GPU test draws
  2,000 copies of a mesh, moving and still, with shadows, with the fast path on and off, and compares the
  images pixel for pixel.
- AC2 (R1, R3) A unit test per disqualifier: a copy that differs in it is not taken as a repeat
  (the verification mode reports no difference).
- AC3 `test_many_moving_objects.py` on the RTX: Render Opaque Draws and Render Shadow Maps before and after.
- AC4 (R5) GPU Instancing off: draw counts and images as before.

## Deviations

- The shadow passes (cascades, atlas slots, point faces) take repeats in a second change, with a key over
  `drawMeshDepth`'s inputs (`isRepeatDepthDraw`): the buffers and the index buffer the draw binds (the
  shadow indices, shared by geometry), the depth variant, the alpha-cutoff material block, the level and
  the mirroring. A billboard caster, alpha-clip or depth library textures, custom, sprite or fade blocks,
  skinning, morphs, a lattice or Vertex Animation take the full path. The camera's depth pre-pass keeps
  the full path: its draws carry the colour draw's MVP (invariant `gl_Position`).
- The verification mode is a switch of the fast path (`JASPER_INSTANCE_FAST_PATH=verify`,
  `RenderSystem::setInstanceFastPathVerifying`), not a byte comparison: every repeat is predicted, drawn
  the full way, and counted as mispredicted when the held draw does not join the open batch, or joins
  after another draw (`DrawBatchStats::mispredictedRepeats`, logged once). The tests require 0.

## Results

`tools/mcp/tests/test_many_moving_objects.py`, RTX 3080 Ti, the median frame, fast path off and on in
the same run (ms):

| | off | on |
|---|---:|---:|
| Render Opaque Draws, per-object scripts + shadows | 17.4 | 6.3 |
| Render Opaque Draws, static, no shadows | 15.2 | 5.6 |
| main-thread CPU, per-object scripts + shadows | 125.9 | 112.9 |
| main-thread CPU, bulk + shadows | 80.3 | 70.2 |
| main-thread CPU, static, no shadows | 40.1 | 31.9 |

The shadow passes' repeats, the same benchmark (per-object scripts + shadows; the median frame redraws
one to four of the sun's cascade slots, so the scopes are per slot drawn):

| | off | on |
|---|---:|---:|
| Render Shadow Depth Draws, per slot | 11.1 | 1.5 |
| Render Shadow Visible Queue (culling and sort), per slot | 6.7 | 4.2 |

The whole frame's CPU time moved within the shared machine's run-to-run noise (147 and 149 ms, bulk 105
and 104 ms): culling and sorting each slot's casters (Render Shadow Visible Queue) and the per-object
update (Render Objects) are now the larger costs.
