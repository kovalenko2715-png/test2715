# OpenEngine port — feature specs

Each `SNN-*.md` file here specifies one work stream of the OpenEngine-inspired upgrade of
JasperEngine. The comparison that motivated them is in `docs/openengine-analysis/` (00-SUMMARY.md
plus ten domain reports). OpenEngine's source is available read-only at
`/var/lib/orquester/workspaces/jaspersito/JasperEngine-2/external/OpenEngine`. It is reference material: copy or adapt code where it is good, write better code where
we can. Specs describe WHAT and the acceptance bar, not a step-by-step implementation plan.

## Global decisions (apply to every spec)

- **C++20** is the engine/editor/project standard (S01 lands first). Use C++20 freely (concepts,
  `std::span`, designated initializers, `<bit>`, ranges where they compile on all our toolchains:
  GCC 11 (the Ubuntu 22.04 container), Clang/Xcode, MSVC, Android NDK, Emscripten).
- **Platforms are non-negotiable.** Everything that runs in a game must work on all our graphics
  backends (GL 4.1 core, GLES3/WebGL2, Metal, D3D11, Vulkan via sokol-gfx) and all export targets
  (Windows, Linux, macOS, Android, iOS, HTML5). No feature may *require* compute shaders, SSBOs,
  bindless, indirect draws or 64-bit atomics. A desktop-only fast path is allowed only with a
  working fallback that produces equivalent results.
- **Mobile/web first cost model.** Every effect costs zero when disabled; state per-feature GPU/CPU
  budgets; prefer fragment-shader and CPU (job-system) solutions.
- **Do NOT copy (even if a spec seems to ask for it):** their render graph, GPU-driven culling,
  DDGI, ray-traced shadows, froxel volumetric fog, CBT terrain, GPU grass, FFT ocean as primary
  paths; the C#/CoreCLR runtime; their ECS core (POD-only, memcpy); their Yoga/CSS UI core,
  docking and editor UI toolkit; vcpkg, the WebGPU editor and the npm package; the Unity importer
  DLL; their gameplay visual-scripting prototype; their 10k-line C++ header parser.
  Consequences decided here:
  - "Volumetric fog" = our own fragment-shader raymarch (reduced resolution + temporal-free
    upsample), not froxels. Height fog is analytic. Clouds are a fragment raymarch.
  - "Render-graph viewer" = a *frame pass viewer* over our existing sokol pass list (no render
    graph is introduced).
  - ECS improvements are done to OUR ECS (non-POD components stay supported).
  - Game/editor UI stays on our RmlUi fork + ImGui editor.
  - Vector text: avoid the Slug technique unless its patent status is verified clear; default to
    exact-scale re-rasterization and/or MSDF.
- **Humans and agents.** Every user-facing feature needs: editor UI (ImGui, Unity-like naming and
  behaviour, undoable edits), a Lua API where it is runtime functionality, and MCP tools /
  resources (editor/mcp) so agents can drive and verify it. Update `docs/` and the MCP agent guide.
- **Serialization compatibility.** Old projects must load. New fields get defaults; format changes
  bump the scene/asset version (S03) with a migration.
- **Testing is part of done.** Unit tests (gtest, see S02), MCP tests (`tools/mcp/tests`), golden
  images where rendering changes, and `tools/smoke-test.sh` must stay green.

## Spec template (every spec uses these sections)

1. **Goal** — the outcome in 2–4 sentences, and why.
2. **Scope** — in scope / out of scope (cite the do-not-copy list where relevant).
3. **Current state** — what JasperEngine has today, with file paths; what is wrong with it.
4. **Reference** — the OpenEngine files to study/copy (exact paths), what to take, what to
   improve on.
5. **Requirements** — numbered `R1…Rn`, each testable. Group as Functional / Platform & backends /
   Performance (concrete budgets) / Editor UX (human) / Agent UX (MCP tools, Lua API, CLI) /
   Data & compatibility (formats, versioning, migration).
6. **Design constraints & decisions** — architecture choices made now so implementers don't
   re-litigate them; public API sketches (headers, Lua, MCP tool names + params).
7. **Acceptance criteria** — numbered `AC1…ACn`, each mapped to a concrete verification
   (unit test name, MCP test, golden image, benchmark threshold, manual check described exactly).
8. **Dependencies & conflicts** — specs this depends on / blocks; files likely touched that other
   streams also touch (merge hotspots).
9. **Risks & defaults** — open questions with the default decision taken.

## Index

| ID | Stream | Wave |
|---|---|---|
| S01 | C++20 migration (all targets, exported project templates) | 0 |
| S02 | Build, CI & tests: presets, sanitizers, unity build, Werror, unit-test framework + core tests, CI runs tests, web browser gate | 0/1 |
| S03 | Data safety: atomic writes + retry, file locks, autosave & crash recovery, scene versioning, unknown-data preservation, refuse lossy saves | 1 |
| S04 | Asset identity: GUIDs for every asset, redirects, sub-asset GUIDs, typed dependency graph, missing-asset tracker | 1 |
| S05 | File watcher & external hot reload (textures, models, materials, shaders) with self-write suppression | 1 |
| S06 | Job system & memory: work stealing, priorities, background lane, nested-safe ParallelFor, I/O service, allocators | 1 |
| S07 | ECS performance & features: O(1) add/remove, dense metadata, >64 types, change tracking, parallel scheduler, command buffers | 1 |
| S08 | Reflection tables driving serialization, inspector (generic + multi-edit), MCP and hot-reload | 2 |
| S09 | Core utilities: async multi-sink logger, RAII event subscriptions, tick scheduler with cancel tokens | 1 |
| S10 | Shadows: stable CSM, cascade blend/fade, receiver-plane bias, PCSS soft shadows, static shadow caching | 2 |
| S11 | Materials & lighting: extended PBR lobes + glTF extensions, specular AA, photometric units, hex tiling for terrain | 2 |
| S12 | Atmosphere: height fog, volumetric fog (fragment raymarch), volumetric clouds | 2 |
| S13 | Post FX: VHS, film simulation, halation, .cube LUT import, dynamic resolution | 2 |
| `scene-rendering-controls.md` | Scene rendering controls: Post-processing Volumes with `.postprofile` override ticks and a throttled LUT rebake, render-texture camera Update Mode (When Visible, Interval, Via Scripting) and Render Shadows, material channel Draw Modes (Unlit, Albedo, Normals, Roughness, Metallic, Ambient Occlusion, Emission, Mipmaps, Validate Albedo), runtime decals (`Decals.spawn`, pool, terrain receivers, fade), `edit_post_processing_profile`, `edit_decals` | Scene rendering (spec-first) |
| S14 | Texture compression pipeline: KTX2/Basis, per-platform ASTC/ETC2/BC formats, cooked cache, import settings | 2 |
| S15 | Profiling & render diagnostics: GPU pass timings, VRAM panel, frame pass viewer, CPU profiler, MCP render stats | 2 |
| [profiler-attribution](profiler-attribution.md) | Profiler attribution: GC Alloc per CPU scope (`get_cpu_profile` sort and `worst_alloc`, `frameStats().gcAllocBytes`), Render Cost per GameObject (`top_objects`, Render Cost Draw Mode, select from Frame Debugger and Rendering Objects), Late Loads (`get_frame_times asset_loads`), Load Profiler (`capture_profile load`, `Profiler.lastLoadTiming()`), the Asset Loading module | follow-ups (spec-first) |
| S16 | UI rendering cost & text sharpness (draw batching, exact-scale/SDF glyphs) | 2 |
| S17 | HTML UI widgets: virtualized list/grid/tree/table, tooltips, typed drag-and-drop, Markdown, live tree patch hot reload | 2 |
| S18 | Splines and everything on them: core, editor tool, extrude/roads, placement, walls/fences, terrain flatten/paint, water fill | 3 |
| S19 | Navigation: Recast/Detour tiled threaded bakes, crowds, agents, grid/hex A*, nav-grid brush | 3 |
| S20 | Particles: processor stack, forces, collisions, trails, sub-emitters, render modes, fixed tick, prewarm, scrub; high performance | 2 |
| S21 | Animation: blend spaces, state machine, layers/masks/additive, montages, IK, root motion, events, retargeting, curve editor | 2 |
| S22 | Gameplay: Jolt character controller, buoyancy + CPU waves, input edge queries & action maps | 2 |
| [physics-gameplay-volumes](physics-gameplay-volumes.md) | Physics gameplay volumes and surfaces: launch solver and `predictTrajectory`, Launch Pad (2D, 3D), Area and Surface Effectors (2D, 3D) with Affected By Effectors on controllers, per-part physics materials (Mesh Collider slots, Terrain Layers) in casts and contacts, debug view by material, `query_physics` trajectory | Physics gameplay (spec-first) |
| S23 | Scripting: Lua hot reload in Play, native toolchain fingerprint, compile status, script editor menus, graph data model, numeric expressions, console click-to-source, single JSON API description | 2 |
| S24 | Undo: names, depth cap, Esc-cancel, selection undo, one timeline, history panel, play-mode change review | 1 |
| S25 | Editor search & organisation: command palette, layout presets, asset filters/labels, smart folders, settings search, bookmarks, rebindable shortcuts | 3 |
| [scene-check-presets-build-content](scene-check-presets-build-content.md) | Scene Check, Presets and build content checks: `check_level` in core with fixes (by id, rule or all; one undo step), visible-only and selection scopes, missing asset, stacked duplicates, zero scale and empty objects rules, Scene Check window; `.preset` assets, Inspector Presets button, Preset Manager defaults on Add Component, `copy_component {save_preset}`, `paste_component {preset}`; editor Play warns when the game loads a file a build would strip, Add to Always Include, `get_build_report {play_loads}` | follow-ups (spec-first) |
| S26 | Scene view: triangle picking (BVH), root-then-drill, click cycling, surface drop, camera bookmarks, ortho toggle, quad views, measure/rulers, layer filter, camera popup | 3 |
| S27 | Editor tools: colour picker (eyedropper, swatches), curve editor widget, project hub & templates, movie recorder | 3 |
| S28 | Robustness: hang watchdog, Windows minidumps, crash handler in shipped games | 3 |
| S29 | Version control: Git (+LFS locks), SVN, status overlays, commit dialog, semantic scene diff | 3 |
| S30 | Shipping: prebuilt-player export (no compiler), headless player flags, publish/verify pipeline | 3 |
| S31 | Agent tooling: `jasperengine-editor call <tool>` CLI, contributor AGENTS.md/CLAUDE.md | 3 |
| [script-debugging](script-debugging.md) | Script debugging: Lua `Debug` draw API (lines, rays, wire boxes and spheres, text) on a capped per-scene ring with the Game view Gizmos toggle and `list_debug_draws`; the opt-in `events` log category tracing Event dispatches, Console Events filter and event lines; one Lua hook multiplexer, `Debug.breakPlay()`, gutter breakpoints and logpoints with snapshots, `edit_breakpoints` | follow-ups (spec-first) |
| S32 | Asynchronous shader and pipeline creation: GL worker context + warm draws, KHR_parallel_shader_compile, Vulkan pipeline cache, Metal/D3D11 async, stand-ins, warm-up list | 3 |
| S34 | Player size: per-project engine modules (prebuilt variants, Compile switches, Strip Engine Code), smaller Lua bindings, Linux LTO, measured -Os/-Oz | 4 |
| S35 | Agent audio: deterministic game-time audio driver, Play capture, `audio_session` report and sound-QA checks, Recorder on one tap | 4A (sound; spec-first) |
| S36 | Sound library and generator: `analyze_audio`, `generate_sound`, 40-clip essentials, 927-clip CC0 starter library (editor only), audio import settings and provenance in `.meta`, export credits, `search_sounds` | 4A (sound; spec-first) |
| S37 | Sound Events (`.soundevent`, GUID in `.meta`), gameplay triggers, Lua `Audio` API and `SoundHandle`, Sound Browser, `edit_sound_event` | 4A (sound; spec-first) |
| [ambience-zones](ambience-zones.md) | Ambience Zones: a `scatter` block on Sound Events (one-shots at random times and places round the listener, 2D in XY), the Ambience Zone component (sphere or box, priority, line of sight, events, snapshot, fade) with crossfades that keep shared events, Lua `Audio.setAmbience`/`getAmbience`, zone gizmos with handles (Reverb Zones too), `get_play_state` `audio.ambience`, scattered starts in `audio_session` checks | Sound follow-up (spec-first) |
| S38 | Loudness: `AudioMeter` (LUFS, true peak), true-peak lookahead `limiter`, new-project mixer and audio defaults | 4A (sound; M1 first) |
| S39 | Music system: tracks and playlists, tempo, bars and beats, quantized transitions with snapshots, stingers, tempo detection | 4B (sound; spec-first) |
| S40 | Timeline audio: audio cues on animation clips for the Animation Player, Animator and montages | 4B (sound; spec-first) |
| S41 | Pixel Perfect Camera: integer scaling with letterbox or expand, project Pixels Per Unit, one pixel-snap rule on CPU and GPU, 90° steps or Rotate On Grid, sub-pixel smoothing, Scene/Game view pixel zoom | 5A (pixel art) |
| S42 | Pixel Art Mode and validator: Pixel Art preset, 2D Pixel Art template, pixel-art texture import (nearest, lossless, alpha clip), `check_pixel_art` with fixes and verdicts, `check --pixel-art` | 5B (pixel art) |
| S43 | Palettes: `.palette` asset, import/export of every common format, Lospec fetch, Palette window and ramp generator, OKLab/CIEDE2000 maths, Palette Swap and Cycling, Palette Quantize, Apply Palette / Reduce Colours | 5A (pixel art) |
| S44 | Aseprite import: lossless `.aseprite` reader and writer, AsepriteSprite assets (sheets, tag clips, slices, user data), the sprite-sheet runtime (`SpriteSheetPool`, frame references, packer), live reimport, Sprite Preview | 5A (pixel art) |
| S45 | Sprite Atlas: texture sprite sheets (Sprite Mode, `name@WxH`, Slicer), Sliced draw mode, `.spriteatlas` lossless packing, incremental builds, legacy inline-frame migration | 5B (pixel art) |
| S46 | Pixel art cleanup: grid recovery, palette snapping, sheet slicing (port of ritmo), craft lints, verdicts and recipes, `fix_pixel_art`/`lint_pixel_art` | 5C (pixel art) |
| S47 | Agent sprite drawing: MCP tools that read, draw, render and diff `.aseprite` sprites, with undoable, conflict-safe edits | 5C (pixel art) |
| S48 | Pixel FX: dither fade, dissolve, ramp recolour, pixel outline and drop shadow, screen transitions, glitch, hit-stop, pixel shake, held poses, contact sheets and effect lints | 5B (pixel art) |
| S49 | Pixel particles: Pixel Art module and Pixel render mode, palette-ramp colour, dithered fade, pixelfx presets, Analytic (closed-form) simulation | 5B (pixel art) |
| S50 | Grid tilemap: Grid and Tilemap Layers, Tileset assets, terrain autotiling, tile colliders, Tile Palette and brushes, Tiled/LDtk import | 5C (pixel art) |
| S51 | Pixel fonts: Bitmap Font asset from grid sheets, BMFont and pixel TTFs, integer scale on the pixel grid, pixel outline and shadow, HTML UI faces, built-in pixel font | 5B (pixel art) |
| S52 | Sprite instancing: one instance format, batched sprites, Sorting Layers and Sorting Groups, Sprite Batch, batch statistics | 5A (pixel art) |
| S53 | Model import and cook: meshopt/quantized/Draco/WebP/Basis glTF, Model Importer (.meta, per platform), lossless and lossy Mesh Compression, baked LODs, Read/Write, Audit window, Build Report, `meshes` MCP group | 5 |
| S54 | LOD and cross-fade: LOD on by default, fixed selection, baked levels, dithered cross-fade, shadow LOD, culled level, instanced LOD, Scene view Draw Modes, Stats, `capture_model_lods` | 5 |
| S55 | Draw submission: automatic GPU instancing (beside the Doriax draw-perf and sprite-batching), constants once per pass, visible lists on jobs, shadow geometry, stream-budget fix, mesh benchmark gate | 5 |
| S56 | Device tiers (GPU database after The Forge), tier overrides and Game view simulation, thermal and memory response, upload pacing | 5 |
| S57 | Lighting after The Forge: screen-tile light lists, capsule shadows, contact shadows, weighted blended OIT, hair lobe | 5 |
| S61 | Window-scoped commands: a key acts on the focused panel; curve and colour keys rebindable | follow-ups |
| S62 | Recorder integrity: no false success, no stand-in frames | follow-ups |
| S63 | Saved files do not depend on what was drawn or loaded (sprite frames, weather map, guard test) | follow-ups |
| S64 | Shader lists complete for closed scenes (`generate_shaders`, `get_build_info`, Play) | follow-ups |
| S65 | Models load whole: no primitive or material dropped, same on the loading thread | follow-ups |
| S66 | Crash leftovers clean themselves up (imports, template copies) | follow-ups |
| S67 | Android and iOS packaging tested end to end, bundletool download | follow-ups |
| S68 | Linked folders: exports ship them, one file one GUID | follow-ups |
| S69 | Every modal dialog can be seen and answered by an agent (`EditorModal`) | follow-ups |
| S70 | Auto-sync settles before the reply; racy stamps verified | follow-ups |
| S71 | Cheap Mesh update flags (measure first) | follow-ups |
| S72 | Build hygiene: header fan-out, sanitizer builds install | follow-ups |
| S73 | Code cleanups: generated AssetRefSchema, frozen parity data, dead code, shader counter | follow-ups |
| S74 | Navigation fixes: upstream Recast/Detour patches, bake failure feedback, crowd path status without a synchronous search, link auto update, carving obstacle registry and count budget, Recast diagnostics, height range guard, editor/MCP defects | 5 (navigation) |
| S75 | Navigation diagnostics: path failure reasons, islands and coverage, locate, walkability probe, one findings list (window, CLI, export, MCP), bake report, Path Tester, diagnostic overlays | 5 (navigation) |
| S76 | Navigation gameplay API: random points, wall distance, move along surface, path cost and area crossings, per-query and per-agent area costs, runtime area overrides (doors, bridges), link activated/occupied, agent path/root-motion/stuck API, Lua handles for obstacles, links and modifiers | 5 (navigation) |
| S77 | Clip quality: clip memory and stats, Animator property-write race, tiered slerp, key reduction with a measured bound, `check_animation` and `optimize_animation`, model clip settings, IK accuracy and debug (ideas after ozz-animation, nothing vendored) | follow-ups |
| [skeleton-sharing-spring-bones-variations](skeleton-sharing-spring-bones-variations.md) | Skeleton sharing, Spring Bones and state variations: a Model's Root Bone Source wears another model's skeleton (one evaluation moves the character and every outfit), the Spring Bones component (chains, colliders, one late pass, deterministic sub-steps, Device Tier row, `simulate_seconds`), and weighted, seeded clip Variations on Animator states | follow-ups |
| [mesh-space-rotation](mesh-space-rotation.md) | Mesh Space Rotation for animation layers: boundary bones of a masked Override layer keep their rotation relative to the character (the Spine Proxy problem, solved natively), `B-` humanoid rigs, warning and Fix, Torso Direction gizmo, `check_animation layer_blend`, Animator then Animation Player (idea from Spine Proxy and Unreal, no code copied) | follow-ups |
| S80 | Title Art core: `.titleart` document v1, member schema, shared renderer (2D) with RGBA8 fallback, text and fonts core, layers, compositor and 18 blend modes, core effects and the effect/generator registry, bake with sidecar and stale detection, float readback, `title_art` MCP group and `diff_images`, the program's hooks, module and budget rules | 6 (title art) |
| S81 | Title Art runtime: Title Art Renderer component, Render Mode Baked / Realtime / Glyph Atlas, time-sliced scheduler, live layers (`library:title_fx`), Lua `TitleArt`, clip rows and events, `titleart` module wiring and sub-options, export (font subsetting, Characters, embedding, credits) | 6B (title art) |
| S82 | Title Designer: the window, Layers, Properties with live search, canvas and 2D/3D gizmos, text editing with IME, Library panel UI, History, style lint UI, font picker (Google Fonts, system fonts, `.woff`/`.woff2`) | 6B (title art) |
| S83 | Title effects and generators: the full Pachislop catalogue plus genre effects, presets and recipes, cost classes and model, 8-bit fallback classes, live variants, Glyph Atlas safety, `Glint3D` | 6B (title art) |
| S84 | Title Library: Looks, Color Schemes, Templates, the keep-and-replace contract, the Pachislop port with renames and denied terms, user library, OFL font pack, thumbnails and previews, style lint and calibrated checks | 6C (title art) |
| S85 | Title animation: named animations in `.titleart`, field classes per Render Mode, Animation Presets, flipbooks, Lua play API, clips and the Animation panel | 6C (title art) |
| S86 | 3D titles: extrude, inflate, bevels and bands, Title Lit materials (chrome, gold, glass, gems), HDR title environments, 3D glints and AO, Baked image/GLB and Realtime 3D quality tiers | 6B (title art) |
| S87 | Title localisation and interchange: languages, translations, fit and per-language bakes; Pachislop, Photoshop style/PSD and SVG import; PNG, PSD, SVG, sheet, atlas and KTX2 export | 6C (title art) |
| BF23 | Fixes from the authoring audit: sub-emitter drawing, silent agent failures in the graph and particle tools, Animator window bugs, doc drift; lands before S90 and S91 | Authoring (fixes first) |
| S90 | Procedural Material: `.procmat` node graphs baked in the editor to 8-bit textures and a `.material`, evaluated on GPU, then software renderer, then a CPU SPIR-V interpreter; node library ported as data from Material Maker behind a licence deny-list | Authoring (spec-first) |
| S91 | Effect authoring on S20: Particle Effect window, timing bars, `preview_particle_effect` filmstrip and checks, sub-emitter drawing, distortion, ring renderer, triggers, dynamic parameters, sprite-sheet bake; ideas only from Effekseer | Authoring (spec-first) |
| [particle-limits-paths-skinned-shape](particle-limits-paths-skinned-shape.md) | Particle limits, paths and skinned emission on S20/S91: per-effect Max Instances with When Limited (Skip, Steal Oldest, Use Fallback) and fallback chains, the Visual Effect path binding on the Particle System (Endpoints that follow GameObjects, Spline) with a Distance to Path End driver, and a Skinned Mesh Renderer shape with Follow Bone (Simulated only) | Authoring (spec-first) |
| S99 | Agent feedback loop and lights: "did you mean" and fault advice in MCP errors, screenshot findings, build sizes and download budget, job estimates and reports, MCP call log, check-changed summaries and `--red-control`, Extract Sun and Gradient ambient, Area Lights (Rectangle, Disc) and IES profiles | follow-ups |
| S100 | Cavity: Blender-viewport-style ridge and valley shading (Screen, World, Both) as one multiply draw in the colour pass after the opaque queue, pre-pass normals, settings rows, Lua, MCP, device-tier sample caps | Rendering (spec-first) |
| [cortao](cortao.md) | Screen Space Ambient Occlusion with CORTAO, Classic compatibility, portable shader experiments, motion checks and per-view diagnostics for the Inspector and MCP | Rendering proposal |
| S101 | Fog Profiles (Vapor ideas): `.fogprofile` assets with per-field overrides linked from Fog, camera-blended Fog Zones, `blendTo`, Lit colour mode, fog lights on every tier with shadows, softer shafts, particle height fog, atmosphere diagnostics and opacity estimates | Atmosphere follow-up (spec-first) |
| S102 | Prebuilt engine library for C++-script games: exact pins (NDK r28c, emsdk 6.0.10, our own Linux Clang toolchain and glibc 2.35 sysroot, with the Linux players moved to it) and floors (MSVC 14.44 with a one-click Visual Studio update, Xcode 26.1.1), archives beside the players in every nightly and release, fingerprint, local compile as an explicit opt-in, CI lanes; supersedes S33 D6 (proposal) | follow-ups (spec-first) |
| S103 | Android builds from the editor for every project (editor-installed pinned SDK, NDK, JDK and Gradle; a Gradle-free fast route; SDK projects build a cached project template only when their dependency set changes, then repack it; Export as project kept), and drop-in native plugins: `plugins/native/<Name>/plugin.yaml` with Android and Apple dependencies, entries and per-project values, merged at build time with conflict errors; SDK bridges out of scope (proposal) | follow-ups (spec-first) |
| S104 | Audio Listener component, Audio Reverb Zones driving a mixer group's Reverb, and ray occlusion of Audio Sources through a Low Pass effect | Audio follow-up (spec-first) |
| S105 | Baked dynamic lighting (Dynamic Lighting ideas): light effects and presets on any light, Mixed point and spot lights with shadows from a CPU-baked shadow mask atlas in a `.lightbake` asset, Contribute Baked Lighting and Generate Lightmap UVs, depth tiles for moving objects, light patterns, one baked bounce per light, a Lighting window, the `lighting` MCP group with staleness findings | Rendering (spec-first) |
| [baked-probes-and-indirect](baked-probes-and-indirect.md) | Baked probes and indirect lighting: Baked Indirect (sky visibility, Emission Global Illumination, coloured multi-bounce in extra layers of the S105 array), Light Probes (auto-placed, dropped inside geometry, pruned, Light Probe Group, per-object SH blended on the CPU when a renderer moves, Light Probes Draw Mode), Baked Reflection Probes (CPU capture with bounce passes, cube texture with Convolution Type Specular); `bake_lighting` and `get_lighting_info` sampling, Lua `LightProbes` | Rendering (spec-first) |
| S106 | Level design (LDtk ideas on engine concepts): Value layers and `.tilerules` Tile Rules with generated tiles (stacks, offsets, alpha), templates and the Tile Rules window; Object Layers, prefab placement, script-property attributes, enums, per-property overrides and field gizmos; Level and Level World components with neighbours and activation by focus; LDtk entities, levels, values and rules import with identity by `iid`, Tiled objects; faster painting gestures; `edit_tile_rules`, `check_level` | Level design (spec-first) |
| S107 | Text Mesh (#1065): text placed in the world in metres (Pixels Per Unit), sorted with the transparent objects, depth tested, frustum culled, fogged and colour graded like the meshes around it, a fixed 48 px distance-field raster, billboard through the Transform; GameObject > 3D Object > Text, Inspector, `create_entity type=text_3d`, Lua `TextMesh` | Rendering (spec-first) |
| T1 | Terrain operations and authoring: one operation engine and surface query behind brushes, MCP, Lua and bakes; delta undo, spaced stamps; Create Terrain, overlays, Raw import/export; `edit_terrain`, `visualize_terrain`, richer `sample_terrain`; Lua height queries and runtime edits | 5 (terrain; spec-first) |
| T2 | Noise graphs and terrain generation: deterministic noise library (`engine/core/noise`, golden hashes on every target), `.noisegraph` (first real graph kind), compiler with ranges and profile, erosion, `generate_terrain`, `preview_noise_graph`, presets, GraphCanvas pins, Noise Graph window, Lua `Noise`/`NoiseGraph`, player module `JASPERENGINE_NOISE` | 5 (terrain; spec-first) |
| T3 | Terrain materials and holes: Quality tiers (High, Medium, Low with a hard fetch budget), top-N layer cap, macro variation, distance resampling, cliff projection, macro normal map, 12 layers, compressed layer arrays, off-screen shadow casters; holes that agree across rendering, collision, navmesh, picking, foliage and splines | 5 (terrain; spec-first) |
| T4 | Terrain Worlds: `.terrainworld` tile grids past one map, world-spanning CDLOD with a far overview and bounded draws, streaming on jobs round focus points, paged Jolt collision with a no-fall-through guarantee, tiled `TerrainMapStore` with edits across borders, heightmap slicing, Terrain World panel, `edit_terrain_world`, Lua `TerrainWorld`, player module `JASPERENGINE_TERRAIN_WORLD` | 5 (terrain; spec-first) |
| T5 | Foliage upgrade: Details (32-byte instances, per-instance CPU cull into a stream, density falloff, wind) and Trees (`.jetrees` store, cells, mesh LODs, baked impostors, Jolt capsules), placement on jobs with bit-identical hashes, `scatter_by_rules`, re-snap, Lua removal and hit events, nav obstacles, picking, Paint Trees and Paint Details panels,  | 5 (terrain; spec-first) |
| T6 | Voxel Volumes: opt-in `JASPERENGINE_VOXEL` module; bounded volumes of 16³ blocks (16-bit SDF, material channel, uniform collapse, point-decimated LOD levels), Transvoxel clipbox with atomic change sets that never crack, triplanar tiers, Jolt mesh colliders on jobs with tunnelling rescue, deterministic edit API and debris events, Noise Graph, Terrain and mesh generation, automatic terrain holes with a hidden overlap, `.voxelvolume`, group `voxels` | 5 (terrain; spec-first) |
| V1 | Vertex colors: per-object `.vcolors` with per-corner hard edges, one operation engine (brush, selection, generators, MCP, Lua), vertex/face/corner selection and exact apply, Draw Mode Vertex Color, Lit Vertex Color (Tint/Masks/Off) and `library:vertex_blend`, from-texture/AO/curvature bakes, Export as Model, runtime paint with fade | Authoring (spec-first) |
| VFX | Visual Effects: `.vfx` documents of timed layers on embedded paths (Particles, Ribbon, Mesh, Screen, Lettering, Overlay, Occluder, Media) with markers, gradient roles and exposed parameters; the particle Path shape and Follow Path in both simulation modes; `library:vfx_surface`, `vfx_ribbon`, `vfx_card`, the `vfx_screen` pass and pre-generated patterns and sprites; the Visual Effect component, spawn handles, Lua `VisualEffect`, Reduce Flashing and the `vfx` player module; the Visual Effect Designer (timeline, Draw Path, Properties, In Context, Checks); 26 Starters, Kits, Layer Presets, Surface Styles, Color Schemes, Variations and 16 Looks with `library:halftone` and `duotone`; bake to sprite sheet, sequence, still and Baked data with a Baked render mode; MCP group `vfx` (five tools), `check --vfx`; maths and constants ported from VFX.LAB (MIT, NOTICE.md) | Visual Effects (spec-first) |

## Specs from the craftsman-end-motor comparison

These specs are named by feature, without an ID. The ideas came from studying
`/var/lib/orquester/workspaces/jaspersito/craftsman-end-motor`, a Minecraft PE 0.15 port rebuilt
from Mojang's retail binary. That tree is reference material for ideas only: copy no code, data or
assets from it, and no Minecraft-specific mechanics. Each spec's Reference section says what was
studied there. Every feature in these specs must make sense for any game genre.

| Spec | Stream | Wave |
|---|---|---|
| `project-test-runner.md` | Project Test Runner: `Tests/*.test.lua` Edit and Play Mode cases, `Test` API, clean or snapshot Play Data, golden captures, Test Runner window, `run_tests` (group `testing`), CLI `test`, development players `--run-tests`, per-platform last-passed ledger | Craftsman 1 |
| `input-recorder-and-input-scripts.md` | Input Recorder and input scripts: one `.input.json` format in frames, Record Input, divergence checkpoints instead of promised determinism, `send_input {file}`, `record_game` store shots, `run_build {input_script}`, player `--input-script`, Lua `InputRecording` | Craftsman 1 |
| `replay-transport-and-benchmark.md` | Replay transport and replay benchmarks: `play {pause_at, pause_on_divergence}` with the pause reported, Game view replay bar (Pause, Step, Speed, Run To Frame, Pause At Divergence), Fast Forward, recording markers (`InputRecording.marker`), `benchmark --input` segments and worst frames, `--compare`, fixed `perf` budgets on replay test cases | Craftsman 1 |
| `spatial-queries.md` | Spatial queries beside S96's overlaps and casts: their non-allocating Lua forms, bounds and tree overlaps on SceneBvh, brute-force verify (`query_physics` mode verify, dimension drawn), query debug drawing, Queries Hit Triggers in Project Settings | Craftsman 1 |
| `game-ui-localization.md` | Game UI localization: String Tables with ICU messages and CLDR plurals, one game language shared with Title Art, `data-l10n-id` in HTML UI, Text keys, missing and literal text capture, pseudo-locales, Localization Tables window, `edit_string_table`, `assert_ui {languages}` | Craftsman 1 |
| `savegame.md` | Save games: slots and namespaces, binary format with checksums and size caps, versioned migrations, backup generations and recovery, coalesced background writes, web quota errors, Saved Data window, `user_settings {store: "saves"}` | Craftsman 1 |
| `input-device-awareness.md` | Input device awareness: current input scheme and gamepad family with hysteresis, `data-input-scheme`, live hover/pointer queries, `<input-prompt>`, Game view Input Scheme | Craftsman 2 |
| `indicators-camera-avoidance-stick-response.md` | Off-screen indicators, camera obstacle avoidance and stick response: `setWorldAnchor` clamp, range and budgeted occlusion with state for CSS, World Marker component, Camera Follow Obstacle Avoidance, binding outer deadzone, response curves, look acceleration and saved scale/invert overrides | Craftsman 2 |
| `input-device-motion.md` | Input device motion: the accelerometer as Unity's `Input.acceleration` with `compensateSensors` on Android, iOS and the web, free until read, the Game view's Tilt, `send_input {type: "accelerometer"}`, recorded and replayed (#967) | Fix round |
| `text-entry-gamepad-cursor-back-button.md` | Text entry, gamepad cursor and Back: per-field soft keyboards on Android, iOS and web, IME text sync, Gamepad Cursor on UIDocument, one Back path to the top Is Menu document, Pause On Focus Loss | Craftsman 2 |
| `build-and-run-on-device.md` | Build And Run on device: Run Device list (Android, iOS Simulator, browser), install, launch and device log, Patch And Run for Development Builds, `run_build {device}` | Craftsman 2 |
| `build-profiles.md` | Build Profiles: per-platform variants with identity, scenes, defines, exclusions and settings overrides, store limit checks, `edit_build_profile`, `build_project {profile}`, Lua build info | Craftsman 2 |
| `dialogue-graphs.md` | Dialogue graphs: `.dialogue` graph kind, DialogueRunner with prefix-dispatched actions and conditions, variables and save hooks, lint, Preview, `run_dialogue`, player module `JASPERENGINE_DIALOGUE` | Craftsman 2 |
| `dev-console-for-agents.md` | Dev console for agents: registry outside the debug overlay, typed arguments, structured results, completion, cheat flag, release gating, `eval_lua {command}`, player `--command` | Craftsman 2 |
| `console-variables-and-remote-console.md` | Console variables and the remote console: typed runtime variables on the console registry (`find`, `differences`, `reset`, `toggle`, cheat reversion, overlay Variables tab), console lines into a running development build on every Run Device (loopback channel with a per-run token, web command queue), `eval_lua {command, device}`, the Console's device command field | Craftsman 2 |
| `cancellable-prioritised-events.md` | Cancellable, prioritised events: listener priority, `CancellableEvent` with vetoes the emitter must read, monitor listeners, zero-allocation invoke | Craftsman 2 |
| `culling-group-and-simulation-distance.md` | Culling groups and simulation culling: CullingGroup bands and visibility, Simulation Culling component with Full / Reduced / Culled, the unloaded-ground freeze, tier multipliers | Craftsman 2 |
| `shipped-game-diagnostics.md` | Shipped game diagnostics: gameplay Journal in every report, player "Report a Problem", crash grouping by build id, Crash Reports window | Craftsman 2 |
| `ui-nine-slice-and-default-font.md` | Component UI: anchor offsets that hold, Lua whole units from any number, 9-slice Pixels Per Unit Multiplier, Children Inside Margins and Clip Children (Unity's for new Images), Project Settings > UI > Default Font | Fix (Dou port) |
| `release-performance-and-gpu-quirks.md` | Release performance and GPU quirks: gameplay-only frame sampler in Release, main-thread CPU time, `gpu_quirks.json` with overrides and same-image tests | Craftsman 2 |
| `build-size-tools.md` | Build size tools: full build reports with history and comparison, Referenced By chains, size budgets, Force To Mono with a stereo-width measure | Craftsman 2 |

## Specs from issue fixes

Named by feature, without an ID, written while fixing the issue they name.

| Spec | Stream | Wave |
|---|---|---|
| `depth-of-field.md` | Depth of field (#74): the blur chain weighted by each pixel's blur from the scene depth, mixed in by the uber pass; far and near blur; settings rows, Inspector, Lua, MCP keys | Rendering fixes |
| `texture-pixel-writes.md` | Texture pixel writes (#1059): `Texture.create`, `setPixel`/`getPixel`, `setPixels`/`getPixels`, `fillRect` and `apply()` from Lua and C++, bottom-left origin, stored bytes, one whole-image stream upload a frame on every backend, Read/Write imported textures, context-loss survival | Lua fixes |
| `decal-projector.md` | Decal Projector (#584): a mesh decal clipped on the CPU from the surfaces in its box into its GameObject's Mesh, with no depth pre-pass, for every tier; editor, Lua, MCP | Rendering fixes |
| `content-bundles.md` | Content bundles: scene-based bundles exported as signed, compressed `.jbundle` files, mounted by an installed game to add or replace content; newest build wins, private Lua module copies on a detected break, startup protection, `Bundles` Lua API, `build --bundle`, `build_project {bundle}`; Protect Content (encryption, Lua bytecode, hidden key, no symbols, repackaged APK refused) | Content bundles (spec-first) |
| `ui-slider.md` | UI Slider (#1004): Unity's Slider component and its GameObject > UI > Slider children, the value rules of `value` / `setValueWithoutNotify`, the drag on the Scrollbar's per-pointer path; editor, Lua, C++, MCP | Fix (Dou port) |
| `prefab-import-off-main-thread.md` | Prefab import off the main thread (#1371 follow-up): the cook pass's decode of a closed scene, prefab instances included, on a job, from a snapshot of the prefabs it uses; only the publish on the main thread (proposal) | Editor fixes |
