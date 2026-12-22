# Notice

JasperEngine is a fork of [Doriax](https://github.com/doriaxengine/doriax) by Eduardo Doria and contributors, released under the MIT License.

- Fork point: Doriax `main` at commit `29348d7b4d9b03ee1f29dc184f9863f36dc12c2d` (2026-09-29), tagged `doriax-base` in this repository. `git diff doriax-base` shows every change made since.
- The full Doriax history is preserved in this repository.
- The Doriax name was replaced with JasperEngine by `tools/rebrand.py`. Per-file copyright headers (`(c) Eduardo Doria and contributors`) are kept as they were.
- Doriax's copyright notice is retained in [LICENSE](LICENSE), as the MIT License requires.

Bundled third-party libraries under `libs/`, `engine/libs/`, and `engine/libs/shadercompiler/libs/` keep their own licenses. Every one of them has a row below and a licence file in its directory; `tools/ci/check-notices.py` checks both in CI. The editor install carries this file, `LICENSE` and a `licenses/` folder with each shipped library's licence file (`<library>-LICENSE`); exported games get theirs from the export pipeline (S30).

The Windows editor also ships Microsoft's Visual C++ runtime DLLs (`msvcp140*.dll`, `vcruntime140*.dll`, `concrt140.dll`, from Visual Studio's `VC\Redist\MSVC`) beside its executables, as the Visual Studio license allows for its redistributable code.

Libraries of the engine, the editor and the tools:

| Library | Version | Location | License | Used for |
|---|---|---|---|---|
| [sokol](https://github.com/floooh/sokol) | upstream `master`, with local changes (git history) | `engine/libs/sokol/` (`LICENSE`) | zlib | graphics (sokol_gfx: GL, GLES3/WebGL2, Metal, D3D11, Vulkan), time, logging |
| [Lua](https://www.lua.org) | 5.4.7 | `engine/libs/lua/` (`LICENSE`, from `lua.h`) | MIT | the scripting runtime |
| [LuaBridge3](https://github.com/kunitoki/LuaBridge3) | 3.0.1, with the size changes of docs/specs/S34-player-size.md D6 (marked "JasperEngine (S34") | `engine/libs/luabridge3/` (`LICENSE.txt`) | MIT | the C++ bindings of the Lua API |
| [JSON for Modern C++](https://github.com/nlohmann/json) | 3.11.3 | `engine/libs/json/` (`LICENSE`, from `json.hpp`) | MIT | JSON reading and writing |
| [stb](https://github.com/nothings/stb) | stb_image 2.30, stb_truetype 1.26, stb_image_write, stb_image_resize2, stb_rect_pack | `engine/libs/stb/` (`LICENSE`, from the headers) | MIT or public domain | image decoding and encoding, font rasterisation |
| [SoLoud](https://github.com/jarikomppa/soloud) | 202002 (`SOLOUD_VERSION`) | `engine/libs/soloud/` (`LICENSE`) | zlib/libpng (its bundled parts as listed in `LICENSE`) | audio (Ogg Vorbis through its bundled stb_vorbis 1.22, public domain or MIT as in the file) |
| [tinyobjloader](https://github.com/tinyobjloader/tinyobjloader) | 2.0 | `engine/libs/tinyobjloader/` (`LICENSE`, from `tiny_obj_loader.h`) | MIT | OBJ model loading |
| [tinygltf](https://github.com/syoyo/tinygltf) | 2.x, with the buffer changes of docs/specs/S53-model-import-cook.md R1 (marked "JasperEngine patch") | `engine/libs/tinygltf/` (`LICENSE`, from `tiny_gltf.h`: MIT, plus the bundled base64 (zlib-style) and dlib URI decoding (Boost) code) | MIT | glTF model loading |
| [Transvoxel](https://github.com/EricLengyel/Transvoxel) | `51a494f03c5b` | `engine/libs/transvoxel/` (`LICENSE`; `Transvoxel.cpp` verbatim, included by `engine/core/voxel/TransvoxelTables.cpp`) | MIT | the regular and transition cell tables of the Voxel Volume mesher (left out of a player without the `voxel` module) |
| [TinyXML-2](https://github.com/leethomason/tinyxml2) | 10.0.0 | `engine/libs/tinyxml2/` (`LICENSE.txt`) | zlib | XML (tilemaps, sprite sheets) |
| [Box2D](https://github.com/erincatto/box2d) | 3.1.0 | `engine/libs/box2d/` (`LICENSE`) | MIT | 2D physics |
| [Clipper2](https://github.com/AngusJohnson/Clipper2) (Angus Johnson) | 2.0.1 (`Clipper2_2.0.1`), the C++ library `CPP/Clipper2Lib` only | `engine/libs/clipper2/` (`LICENSE`, `README.jasper.md`) | BSL-1.0 | polygon union of the tilemap colliders; Title Art's polygon offsets and unions of outlines (face weight, plate closing, stroke outlines) |
| [Jolt Physics](https://github.com/jrouwe/JoltPhysics) | 5.2.0 | `engine/libs/joltphysics/` (`LICENSE`) | MIT | 3D physics |
| [HarfBuzz](https://github.com/harfbuzz/harfbuzz) | 14.3.0 | `engine/libs/harfbuzz/` (`COPYING`); its subsetter, editor only: `engine/libs/harfbuzz/subset/` (`COPYING`; upstream's `hb-subset*.cc`, `hb-depend.cc`, `graph/` and the `harfbuzz-subset.cc` amalgamation, unchanged) | Old MIT | text shaping; font subsetting (editor) |
| [SheenBidi](https://github.com/Tehreer/SheenBidi) | 3.0 | `engine/libs/sheenbidi/` (`LICENSE`) | Apache-2.0 | the Unicode bidirectional algorithm |
| [GameActivity](https://developer.android.com/games/agdk/game-activity) (`androidx.games:games-activity`, AGDK) | 3.0.5 (the AAR `engine/workspaces/androidstudio/app/build.gradle` and `editor/export/AndroidNativeBuild.cpp` pin, SHA-256 `619fd47907eb1db4294ee1b770af90181d44a41d54e7a555457e3d92efe3c6cb`) | not vendored: Gradle (players, Android Studio exports) or the editor (Compile builds) downloads the AAR from Google's Maven; its static library and Java classes are in every Android player | Apache-2.0 (the AAR's POM) | the Android activity, input and the native app glue |
| [Android Frame Pacing (Swappy)](https://developer.android.com/games/sdk/frame-pacing) (`androidx.games:games-frame-pacing`, AGDK) | 2.0.0 (pinned as above, SHA-256 `41f6af8ce94e14062e3d7bee5ff368e9fc226629765316d2f66a678c459a0df3`) | not vendored: downloaded like GameActivity; its static library `swappy_static` is in every Android player | Apache-2.0 (the AAR's POM) | frame pacing of Android players (`SwappyGL`) |
| [Android Frame Pacing (Swappy)](https://android.googlesource.com/platform/frameworks/opt/gamesdk) `SwappyDisplayManager.java` | gamesdk `main` at `044fd03c4a7d`, the class `androidx.games:games-frame-pacing:2.0.0` embeds | `engine/platform/android/java/com/google/androidgamesdk/` (`LICENSE`, `README.jasper.md`) | Apache-2.0 | Android players: Swappy's display-mode listener, from the app's own dex (no `E SwappyDisplayManager` line at launch) |
| [Tracy](https://github.com/wolfpld/tracy) | 0.11.1 (the client, `public/`) | `engine/libs/tracy/` (`LICENSE`) | BSD-3-Clause | optional remote profiling of development games (`JASPERENGINE_TRACY`, off by default; never in the editor or release games) |
| [Monocypher](https://monocypher.org) (Loup Vaillant, Michael Savage, Fabio Scotoni) | 4.0.3 (release tarball; `monocypher.c` and the optional Ed25519 file, unchanged) | `engine/libs/monocypher/` (`LICENCE.md`, `PATCHES.md`) | BSD-2-Clause or CC0-1.0 | content bundles: Ed25519 signatures (verification in games, signing in the editor), the XChaCha20 content cipher and keyed BLAKE2b derivations |
| [meshoptimizer](https://github.com/zeux/meshoptimizer) | 1.3 | `engine/libs/meshoptimizer/` (`LICENSE.md`) | MIT | mesh LODs and optimisation |
| [msdfgen](https://github.com/Chlumsky/msdfgen) | 1.13.0 (`master` at `1c106ed81178`), `core/` only; local change: `core/base.h` includes the hand-written `msdfgen-config.h` | `engine/libs/msdfgen/` (`LICENSE.txt`) | MIT | the HTML UI's MTSDF glyph atlas (scaling text, GPU text effects) |
| [recastnavigation](https://github.com/recastnavigation/recastnavigation) (Recast, Detour, DetourCrowd, DetourTileCache, DebugUtils) | 1.6.0 (`v1.6.0`, `6dc1667f5803`) | `engine/libs/recastnavigation/` (`License.txt`, `README.jasper.md`; five local patches (`PATCHES.md`): the crowd's avoidance priority, upstream fixes `9147d09`, `599fd0f`, `9f4ce64`, and the proximity grid's unsigned hash) | zlib | navigation meshes, path queries, crowds and carving obstacles (`engine/core/navigation/`); games built with `JASPERENGINE_NAVIGATION` off leave it out |
| [RmlUi](https://github.com/mikke89/RmlUi) | 6.3 (`ba95ffe8bfb6`), JasperEngine's fork | `engine/libs/rmlui/` (`LICENSE.txt`; Taffy's below, `LICENSE-taffy.txt`) | MIT | the HTML/CSS UI |
| [glslang](https://github.com/KhronosGroup/glslang) | 15.1.0 | `engine/libs/shadercompiler/libs/glslang/` (`LICENSE.txt`) | BSD-3-Clause and the others `LICENSE.txt` lists | GLSL to SPIR-V in the shader compiler |
| [SPIRV-Cross](https://github.com/KhronosGroup/SPIRV-Cross) | vendored (git history) | `engine/libs/shadercompiler/libs/spirv-cross/` (`LICENSE`, `LICENSES/`) | Apache-2.0 | SPIR-V to GLSL, HLSL and MSL in the shader compiler |
| [Dear ImGui](https://github.com/ocornut/imgui) | 1.92.8 | `libs/imgui/` (`LICENSE.txt`) | MIT | the editor's user interface |
| [Native File Dialog Extended](https://github.com/btzy/nativefiledialog-extended) | 1.3.0 | `libs/nfd/` (`LICENSE`) | zlib | the editor's file dialogs |
| [tinyexpr](https://github.com/codeplea/tinyexpr) (Lewis Van Winkle) | upstream `7ab30db449a3` | `libs/tinyexpr/` (`LICENSE`) | zlib | the expressions of the editor's numeric fields |
| [yaml-cpp](https://github.com/jbeder/yaml-cpp) | 0.8.0 | `libs/yaml-cpp/` (`LICENSE`) | MIT | the editor's scene, project and settings files |
| [googletest](https://github.com/google/googletest) | 1.17.0 (googletest and googlemock) | `libs/googletest/` (`LICENSE`, `README.jasper.md`) | BSD-3-Clause | the unit tests only: tests only, never shipped |

`engine/libs/shadercompiler/` itself (`src/`, the CMake build) is JasperEngine's own code (MIT, like the engine). Portions of the build and test tooling are adapted from [OpenEngine](https://github.com/Game-Crafters-Guild/OpenEngine) (MIT, Copyright (c) 2026 Gamecrafters Guild Limited and contributors), with that notice kept in each file: `engine/cmake/JasperSanitizers.cmake` (sanitizer flags, MSVC AddressSanitizer runtime staging), `tools/web/serve.py` and `tools/web/browser_gate.py` (the headless-Chrome web gate). The rounded-rectangle distance, pixel footprint, box-filter coverage, `erf` and Gaussian edge functions of the HTML UI's shaders (`engine/shaderlib/includes/htmlui_sdf.glsl`) are OpenEngine's (`Engine/Modules/Rendering/Shaders/UI/sdf_functions.glsl`), with its notice in that file.

Vector graphics of the HTML/CSS UI (all MIT):

| Library | Version | Location | Used for |
|---|---|---|---|
| [ThorVG](https://github.com/thorvg/thorvg) | 1.2.0 (`caa5af1167d7`) | `engine/libs/thorvg/` (`LICENSE`; one local patch: its global `operator new`/`delete` replacement removed, with the one allocation that relied on it (`rleRender`) made a `new`, noted in `CMakeLists.txt`) | Lottie (`<lottie>`), CPU renderer |
| [LunaSVG](https://github.com/sammycage/lunasvg) | 3.5.0 (`cf3594d5232e`) | `engine/libs/lunasvg/` (`LICENSE`) | SVG (RmlUi's SVG plugin, `.svg` textures) |
| [plutovg](https://github.com/sammycage/plutovg) | 1.3.3 (bundled with LunaSVG) | `engine/libs/lunasvg/plutovg/` (`LICENSE`; its rasteriser derives from FreeType's, `source/FTL.TXT`) | LunaSVG's rasteriser |

Geometry of Title Art (`engine/core/titleart`, `JASPERENGINE_TITLE_ART`; Clipper2 above offsets its outlines and ThorVG above rasterizes its coverage masks):

| Library | Version | Location | License | Used for |
|---|---|---|---|---|
| [earcut.hpp](https://github.com/mapbox/earcut.hpp) (Mapbox) | 2.2.4 (`v2.2.4`) | `engine/libs/earcut/` (`LICENSE`, `README.jasper.md`) | ISC | triangulating the caps, bevel bands and inflate cells of 3D titles (S86) |

HTML parsing of the HTML/CSS UI's compatibility layer:

| Library | Version | Location | Used for |
|---|---|---|---|
| [lexbor](https://github.com/lexbor/lexbor) | 3.1.0 (`master` at `f4cbbcd91359`, no release tag yet) | `engine/libs/lexbor/` (Apache-2.0: `LICENSE`, `NOTICE`; one local patch, `PATCHES.md`) | HTML5 parsing of `.html` documents (`engine/core/htmlui/compat/html/HtmlParser`) |

Video of the HTML/CSS UI (`<video>`: AV1 + Opus in WebM, decoded in software; FFmpeg is never linked or shipped, the editor only runs a user-installed one to convert imports):

| Library | Version | Location | License | Used for |
|---|---|---|---|---|
| [dav1d](https://code.videolan.org/videolan/dav1d) | 1.5.4 | `engine/libs/dav1d/` (`COPYING`; what is vendored: `README.jasper.md`) | BSD-2-Clause | AV1 decoding (`engine/core/media/Av1Decoder`), C and the x86-64/aarch64/armv7 asm |
| [FFmpeg](https://ffmpeg.org) public headers | 4.4.5, 5.1.6, 6.1.2, 7.1.1, 8.0 | `engine/libs/ffmpeg-headers/`, one folder per avcodec major (`COPYING.LGPLv2.1`; what is vendored: `README.jasper.md`) | LGPL-2.1-or-later | declarations only: the Linux video backend, in the Linux editor and every Linux game, is compiled against these headers and loads the system's FFmpeg libraries with `dlopen` (no FFmpeg library is linked or shipped) |
| x86inc.asm ([x264](https://code.videolan.org/videolan/x264), bundled with dav1d) | dav1d 1.5.4's copy | `engine/libs/dav1d/src/ext/x86/x86inc.asm` (licence in its header) | ISC | the macro layer of dav1d's NASM code |
| [libopus](https://opus-codec.org) | 1.6.1 (decoder sources) | `engine/libs/opus/` (`COPYING`, `README.jasper.md`) | BSD-3-Clause (with the codec's patent licences referenced in `COPYING`) | Opus audio of videos (`OpusAudioDecoder`) |
| [libwebm](https://chromium.googlesource.com/webm/libwebm) | 1.0.0.32 (`mkvparser`) | `engine/libs/libwebm/` (`LICENSE.TXT`, `PATENTS.TXT`, `README.jasper.md`) | BSD-3-Clause, plus Google's WebM patent grant | WebM/Matroska demuxing (`VideoDemuxer`) |

The video controls' icons (`engine/core/htmlui/compat/ua/video-{play,pause,volume,muted}.svg`) are [Lucide](https://github.com/lucide-icons/lucide) icons (ISC, see below). The test clips (`engine/tests/htmlui/fixtures/video/`) and the example's `menu-loop.webm` are generated by `tools/htmlui/gen_video_fixtures.py` from FFmpeg's synthetic sources.

Procedural Material nodes of the editor (docs/specs/S90-procedural-material.md; the editor only, never in a game):

| Library | Version | Location | License | Used for |
|---|---|---|---|---|
| [Material Maker](https://github.com/RodZill4/material-maker) node library, as data | `7d6daae`, converted by `tools/procmat/import_mm_nodes.py` | `editor/procmat/nodes/` (`LICENSE`) | MIT (Rodolphe Suescun and contributors), with the notices below | the node definitions of a procedural material: GLSL and metadata, not its code generator or host |

These nodes carry their own notices, listed in each descriptor's `notices` and in that `LICENSE`: `fbm2`, `fbm4`, `sdarrow`, `sdellipse`, `sdstairs`, `sdstar`, `sdtunnel`, `voronoi`, `voronoi2` (Inigo Quilez, MIT); `anisotropic_kuwahara`, `classic_kuwahara`, `generalized_kuwahara` (Garrett Gunnell, MIT); `symmetric_nearest_neighbor` (fiveko.com, MIT); `denoiser` (Michele Morrone, BSD 2-Clause). The nodes' `rand` functions are ours (S90 R10) and use the mixing steps of MurmurHash3 (Austin Appleby, public domain). Nodes whose licence does not allow it are never imported; `tools/procmat/import_mm_nodes.py` holds the list and fails on an attribution comment it does not know.

Layout of the HTML/CSS UI:

| Code | Version | Location | License | Used for |
|---|---|---|---|---|
| [Taffy](https://github.com/DioxusLabs/taffy) (`src/compute/grid` and `src/compute/flexbox.rs`, ported to C++) | `master` at `8409f3f8c6de` | `engine/libs/rmlui/Source/Core/Layout/Grid*`, `engine/libs/rmlui/Source/Core/Layout/FlexFormattingContext.*` (`engine/libs/rmlui/LICENSE-taffy.txt`) | MIT | CSS Grid and flexbox layout in the RmlUi fork |
| [libebur128](https://github.com/jiixyj/libebur128) (the five numeric design constants of the K-weighting filters) | `master` | `engine/core/audio/AudioMeter.cpp` | MIT | BS.1770-4 K-weighting at any sample rate |

Sounds: the editor embeds 40 CC0 clips by Kenney (`editor/resources/sound-library/essentials/`, each pack's licence in `licenses/`) and installs a CC0 starter library of 927 clips by Kenney and Freesound users next to itself (`editor/resources/sound-library/library/`, licences in `licenses/`, per clip author, URL and licence in `manifest.json`). No player carries them: a game holds only the clips a project imported, credited in its `licenses/THIRD-PARTY-AUDIO.txt`. The editor also compiles SoLoud's sfxr (`engine/libs/soloud/src/audiosource/sfxr/`, part of SoLoud, zlib/libpng) for placeholder sounds; players do not.

The layered placeholder presets (`generate_sound`, `editor/audio/SoundDesign.cpp`): idea from earshot (MIT), reimplemented; no code of it is here.

Test data: the html5lib tree-construction tests (MIT, `engine/tests/htmlui/fixtures/compat/html5lib/LICENSE`). Taffy's layout test fixtures (MIT, `engine/tests/htmlui/fixtures/taffy/LICENSE-taffy.txt`). The audio tests' Ogg Vorbis clip is Kenney's "Sci-Fi Sounds" 1.0 (CC0, `engine/tests/core/fixtures/audio/License-kenney.txt`); their FLAC and MP3 sweeps are FFmpeg encodes of a synthetic source (tests only, never shipped).

Icons of the HTML/CSS UI:

| Data | Version | Location | License | Used for |
|---|---|---|---|---|
| [Lucide](https://github.com/lucide-icons/lucide) icons | 1.53.0 (`b56741cf30c0`) | `engine/libs/lucide/` (`lucide.pack`, `LICENSE`, `VERSION`) | ISC; the icons derived from [Feather](https://github.com/feathericons/feather) (listed in `LICENSE`) MIT | built-in `data-lucide` icons of HTML documents |
| [Lucide](https://github.com/lucide-icons/lucide) icons | 1.53.0 | `docs/mcp/guide/html-ui-examples/{inventory,shop}/assets/items/*.svg` (`docs/mcp/guide/html-ui-examples/LICENSE-lucide.txt`) | ISC (as above) | the item pictures of the HTML UI example library (recoloured copies) |

Shader code ported from:

| Code | Version | Location | License | Used for |
|---|---|---|---|---|
| [hextile-demo](https://github.com/mmikk/hextile-demo) (`hextiling.h`, ported to GLSL), the reference code of Morten S. Mikkelsen, "Practical Real-Time Hex-Tiling", JCGT 11(2), 2022 | `master` at `43c3ed7e18e1` | `engine/shaderlib/includes/stochastic.glsl` (`engine/shaderlib/includes/LICENSE.hextiling.txt`) | MIT | Stochastic Tiling of terrain layers and of the library shaders' `STOCHASTIC` feature |
| [spryte](https://github.com/debuffjp/spryte) (the logic of `src/draw.ts` `Math.round` of an unrotated sprite's translation, `src/webgl2.ts` `COPY_VERT` / `EACH_VERT` snapping, `src/panels.ts` `snapEdges`; rewritten in C++ and GLSL, with a tie bias of our own) | the research clone of 2026-11-04 | `engine/core/pixelart/PixelSnap.*`, `engine/shaderlib/includes/pixel_snap.glsl`, the tilemap edges of `engine/core/subsystem/MeshSystem.cpp` (`engine/core/pixelart/LICENSE.spryte.txt`) | MIT | the pixel-snap rule of the Pixel Perfect Camera (S41) |
| [Dynamic Lighting](https://github.com/Henry00IS/DynamicLighting) by Henry de Jongh, © 2022-2024 Henry de Jongh (the light effects of `Scripts/Core/LightEffects/*.cs` and `DynamicLightManager.cs`, rewritten as closed-form functions of time and a seed; the presets' effect, pattern and colour values of `AlpacaIT.DynamicLighting.Editor/Editor/Interface/SpecialLights/*.cs`; the light pattern math of `Shaders/DynamicLighting.cginc`) | `e2a51ad` | `engine/core/lighting/LightEffects.cpp`, `engine/core/lighting/LightPresets.cpp`, `engine/core/lighting/LightPatterns.cpp` (`engine/core/lighting/LICENSE.dynamiclighting.txt`), `engine/shaderlib/includes/light_patterns.glsl` (`engine/shaderlib/includes/LICENSE.dynamiclighting.txt`) | MIT | light effects, light presets and light patterns (S105); every export links them and ships `licenses/dynamiclighting-LICENSE.txt` |

UI effects of the HTML/CSS UI: the effects of `engine/shaderlib/effects/` marked `@source shaders.com <Name>` and the include library `engine/shaderlib/effects/lib/` are GLSL ports of [shaders.com](https://shaders.com/) effects and kit functions (MIT, Copyright (c) 2026 Shader Effects Inc.). The notice and the list of ported effects are in `engine/shaderlib/effects/LICENSE.shaders-com.txt` (generated by `tools/htmlui/gen_effects_docs.py`); exports that ship such an effect copy it to `licenses/shaders.com-LICENSE.txt`. Title Art's blend modes (`engine/shaderlib/titleart/blend.glsl`) adapt the separable formulas of its `fam_sim_blend.glsl` under the same notice.

Fluid simulation: the FluidSimulation component and the HTML UI `fluid` effect port [WebGL-Fluid-Simulation](https://github.com/PavelDoGreat/WebGL-Fluid-Simulation) by Pavel Dobryakov (MIT, Copyright (c) 2017 Pavel Dobryakov): his solver and look kernels (`engine/shaderlib/effects/lib/fam_fluid_solver.glsl`, `engine/shaderlib/effects/lib/fam_fluid_look.glsl`; these two are his, not shaders.com's), the native passes on them (`engine/shaderlib/fluid.vert`, `engine/shaderlib/fluid.frag`) and his simulation loop, defaults and splats (`engine/core/fluid/`). His blue-noise dithering texture (`LDR_LLL1_0.png`, whose licence is not stated) was not copied: the dither is procedural. The notice is `engine/shaderlib/effects/LICENSE.webgl-fluid-simulation.txt`; exports that run the fluid (a FluidSimulation component in an exported scene or prefab, or the `fluid` effect) copy it to `licenses/webgl-fluid-simulation-LICENSE.txt`.

Texture synthesis and sprite normal maps of the editor (editor-only: never part of an exported game):

| Code | Version | Location | License | Used for |
|---|---|---|---|---|
| [texture-synthesis](https://github.com/EmbarkStudios/texture-synthesis) by Embark Studios (`lib/src`, ported to C++) | 0.8.2 (`22825ec4ad25`) | `editor/texsynth/` (`editor/texsynth/LICENSE-texture-synthesis.txt`) | MIT OR Apache-2.0 (used under MIT) | `jasperengine-editor synthesize-texture`: new, tileable, inpainted and guided textures from examples |
| [spritefusion-sprite-normals](https://github.com/Hugo-Dz/spritefusion-sprite-normals) by Hugo Duprez (`src`, ported to C++) | 0.1.0 (`d14b067`) | `editor/spritenormals/` (`editor/spritenormals/LICENSE-spritefusion-sprite-normals.txt`; C++ port of the normal-map generator) | MIT | Window > Sprite Normal Map, `jasperengine-editor generate-sprite-normals` and the `generate_sprite_normals` MCP tool: normal maps for 2D sprites, sheets, animations and tilesets |

Aseprite import of the editor (S44, [docs/aseprite.md](docs/aseprite.md); editor-only: an exported game ships the import's sheet, pages and clips, never the `.aseprite` codec):

| Code | Version | Location | License | Used for |
|---|---|---|---|---|
| [Aseprite](https://github.com/aseprite/aseprite) Document Library (`src/doc/blend_funcs.cpp`, `src/doc/render_plan.cpp`, `src/doc/blend_internals.h`), Render Library (`src/render/render.cpp`) and Document IO Library (`src/dio/aseprite_decoder.cpp`, `aseprite_encoder.cpp`: the chunk walk, chunk order and user data ownership), ported to C++ | `main` (v1.3.x) | `editor/pixelart/aseprite/AsepriteBlend.*`, `AsepriteRender.cpp`, `AsepriteRead.cpp`, `AsepriteWrite.cpp` (`editor/pixelart/aseprite/LICENSE-aseprite-libraries.txt`) | MIT | the blend modes and the composition of a frame as Aseprite draws it; reading and writing `.aseprite` files |
| [RectangleBinPack](https://github.com/juj/RectangleBinPack) by Jukka Jylänki (`MaxRectsBinPack`, ported to C++, rotation removed) | `master` | `editor/sprite/SpritePacker.cpp` (licence in its header) | public domain | packing sprite frames into pages |

Test data of the Aseprite import (tests only, never shipped): the sprites of Aseprite's `tests/sprites` (MIT, `editor/tests/fixtures/aseprite/aseprite-tests/LICENSE.txt`, `UPSTREAM-README.md`), the test files of [asefile](https://github.com/alpine-alpaca/asefile) (MIT, `editor/tests/fixtures/aseprite/asefile/LICENSE`) with their Aseprite PNG exports, and the sprites of [tenten](https://github.com/debuffjp/tenten) by debuff (`b9a57fb01ec3`) (MIT, `editor/tests/fixtures/aseprite/tenten/LICENSE`), whose `src/aseprite.ts` was also read for the chunk walk and palette precedence (no code copied). `editor/tests/fixtures/aseprite/README.md` lists every file and what it covers.

FBX import of the editor (editor-only: an exported game ships the converted `.glb`, never ufbx):

| Library | Version | Location | License | Used for |
|---|---|---|---|---|
| [ufbx](https://github.com/ufbx/ufbx) | 0.23.1 (as vendored by Doriax `8e8dde5d6`) | `libs/ufbx/` (`LICENSE`) | MIT OR Unlicense (public domain), used under MIT | reading `.fbx` files, converted to `.glb` by `editor/util/FbxImporter` and `GlbBuilder` |

Lightmap UV unwrapping of the editor (editor-only: an exported game ships the UV set the model cook wrote, never xatlas):

| Library | Version | Location | License | Used for |
|---|---|---|---|---|
| [xatlas](https://github.com/jpcy/xatlas) (Jonathan Young; contains code derived from [thekla_atlas](https://github.com/Thekla/thekla_atlas) and [Fast-BVH](https://github.com/brandonpelfrey/Fast-BVH), both MIT, noted in `xatlas.cpp`) | `master` at `f700c7790aaa`, `xatlas.h` and `xatlas.cpp` unchanged (`PATCHES.md`) | `libs/xatlas/` (`LICENSE`) | MIT | Generate Lightmap UVs of the model cook (`editor/model/LightmapUnwrap`, docs/specs/S105-baked-dynamic-lighting.md R15) |

EXR reading of the editor (editor-only: the Vertex Animation importers re-pack EXR textures into `.vat.glb` payloads, exported games never read EXR):

| Library | Version | Location | License | Used for |
|---|---|---|---|---|
| [tinyexr](https://github.com/syoyo/tinyexr) (v1: `tinyexr.h` with the two headers it includes, `exr_reader.hh` and `streamreader.hh`; it contains OpenEXR-derived code under the same BSD-3-Clause terms, noted in its header) | v3.2.0 release (`6f470c9ab24b`); local patch: the Huffman encoder's bit buffer (`outputBits`, `outputCode`, `sendCode`, `hufPackEncTable`, `hufEncode`) is `unsigned long long` as in OpenEXR (signed, its shifts past the top bit were undefined behaviour) | `libs/tinyexr/` (`LICENSE`; configured in `CMakeLists.txt`: deflate through the engine's stb_image/stb_image_write zlib, not miniz or zlib) | BSD-3-Clause | reading and writing `.exr` images (`editor/util/FloatImage`) |

Vertex Animation (`.vat`, [docs/vertex-animation.md](docs/vertex-animation.md)): no third-party code is copied. The formats and formulas below were reimplemented from their sources and are credited here:

| Source | License | What was taken | Where |
|---|---|---|---|
| [SideFX Labs](https://github.com/sideeffects/SideFXLabs): the Houdini Vertex Animation Textures ROP 3.0 and its Unity Shader Graphs (`VAT_SoftBodyDeformation`, `VAT_RigidBodyDynamics`, `VAT_DynamicRemeshing`) | BSD | the VAT 3 format and its decoding: the flags in the bounds' digits, texel addressing, LDR remaps, Two Position Textures, smallest-three rigid quaternions, the precomputed-angle slerp, smooth trajectories, compressed spheremap normals, the fluid lookup table; also the quaternion tangent frame | the Houdini importer (`editor/vat/import/HoudiniVat3.cpp`, decoded on the CPU at import) |
| [Terrain3D](https://github.com/TokisanGames/Terrain3D) (Copyright (c) 2023-2026 Cory Petkovsek, Roope Palmroos, and Contributors) | MIT | the height blend formula | `engine/shaderlib/includes/terrain_height_blend.glsl` |
| G4ND44/Godot_VAT3 (GitHub) | MIT | a second reference for the VAT 3 decoding | `editor/vat/import/HoudiniVat3.cpp` |
| OpenVAT's engine decoders (OpenVAT-Engine_Tools) | MIT | the OpenVAT file layout (per-channel remap, packed normals, `remap_info.json` animations); the A/B crossfade computed on the GPU from one clock | `editor/vat/import/OpenVat.cpp`, `engine/shaderlib/includes/vat.glsl`. The OpenVAT Blender add-on (GPL) is not used |
| keijiro/HdrpVatExample (GitHub) | Unlicense | integer-addressed `texelFetch` decoding; the shrinking of rigid pieces that lerped matrices cause, which Bones mode avoids (quaternion nlerp) | `engine/shaderlib/includes/vat.glsl` |
| maxartz15/VertexAnimation (GitHub) | MIT | a per-vertex index attribute that survives reordering and is shared by LODs (`_VAT_INDEX`); mesh bounds over every frame | the baker (`editor/vat/`), `engine/core/animation/VertexAnimation` |
| fuqunaga/VatBaker (GitHub) | MIT | frame timing: loop clips sampled without a duplicate end frame and interpolated from the last frame back to the first | the baker, `engine/core/animation/VertexAnimation` |
| sandwichpuissant/Unity-VAT (GitHub) | Unlicense | positions stored as offsets from the rest pose | the baker, `engine/shaderlib/includes/vat.glsl` |
| sugi-cho/Animation-Texture-Baker (GitHub) | MIT | a random start time per instance | `engine/core/subsystem/VertexAnimatorSystem` |

Bonjour-Interactive-Lab/Unity3D-VATUtils was read as a VAT 3 decoding reference only (its repository licence is GPL-3.0 while its `package.json` says MIT): none of its code is copied, and the math it implements is SideFX Labs'. The SideFX "VAT in Unity" tutorial exports used by the importer tests are not in the repository: the tests read them from outside it when present and skip otherwise.

Convex decomposition of Physics Placement (edit-time placement in the Scene view and for agents):

| Library | Version | Location | License | Used for |
|---|---|---|---|---|
| [V-HACD](https://github.com/kmammou/v-hacd) by Khaled Mamou (version 4 by John W. Ratcliff) | 4.1.0 (`master` at `f900e4236149`, the single header `include/VHACD.h`) | `engine/libs/vhacd/` (`LICENSE`, `README.jasper.md`; three local fixes for its multithreaded mode, `jasper.patch`) | BSD-3-Clause | splitting concave meshes into convex hulls (`engine/core/physics/ConvexDecomposition`), the editor on desktop only, never exported games (`JASPERENGINE_CONVEX_DECOMPOSITION`) |

Texture compression (cooked KTX2 textures, spec S14, `docs/textures.md`). Games link only Zstandard's decoder, bcdec and, on the web, the Basis Universal transcoder; the encoders are in the editor alone:

| Library | Version | Location | License | Used for |
|---|---|---|---|---|
| [Zstandard](https://github.com/facebook/zstd) | 1.5.7 | `engine/libs/zstd/` (`LICENSE`, `README.jasper.md`) | BSD-3-Clause | the supercompression of cooked KTX2 textures: the decoder in games, the encoder in the editor's cook |
| [xxHash](https://github.com/Cyan4973/xxHash) | 0.8.2 (Zstandard 1.5.7's copy) | `engine/libs/xxhash/` (`LICENSE`, `README.jasper.md`; local change: Zstandard's prelude removed) | BSD (dual BSD / GPLv2) | content hashes of shared GPU buffers and mesh LOD keys (XXH3) |
| [bcdec](https://github.com/iOrange/bcdec) | `main` at `80859ed3b7af` | `engine/libs/bcdec/` (`LICENSE`, `README.jasper.md`) | MIT or Unlicense | BC1-BC7 CPU decoding: the fallback when a GPU cannot sample a cooked BC format, editor previews |
| [Basis Universal](https://github.com/BinomialLLC/basis_universal) | 2.50 (`v2_50`) | `engine/libs/basisu/` (`LICENSE`, `NOTICE`, `LICENSES/`, `README.jasper.md`; local change: `zstd/zstd.h` forwards to the engine's Zstandard) | Apache-2.0; its encoder's bundled tinyexr BSD-3-Clause, qoi and tinydds MIT, miniz MIT, jpgd public domain (`LICENSES/`) | ETC1S / UASTC / UASTC HDR encoding of web textures, UASTC to ETC2/EAC, `.exr` reading (editor); the transcoder of web textures (web games, editor) |
| [astc-encoder](https://github.com/ARM-software/astc-encoder) | 5.7.0 | `engine/libs/astcenc/` (`LICENSE.txt`, `README.jasper.md`) | Apache-2.0 | ASTC 4x4-12x12 encoding and decoding of mobile textures (editor only) |
| [bc7enc_rdo](https://github.com/richgel999/bc7enc_rdo) | `master` at `b9438627eef7` | `engine/libs/bc7enc_rdo/` (`LICENSE`, `README.jasper.md`) | MIT or Unlicense | BC1/BC3/BC4/BC5/BC7 encoding with rate-distortion optimisation of desktop textures (editor only) |

Audio export cook of the editor (editor-only: games decode the Ogg Vorbis it writes with SoLoud's stb_vorbis, never link these):

| Library | Version | Location | License | Used for |
|---|---|---|---|---|
| [libvorbis](https://xiph.org/vorbis/) | 1.3.7 (`libvorbis-1.3.7.tar.xz`), the `vorbis` and `vorbisenc` sources (no `vorbisfile`, tools or tests), unchanged | `libs/vorbis/` (`COPYING`, `AUTHORS`, `README.jasper.md`) | BSD-3-Clause | encoding clips as Ogg Vorbis when their Compression Format is Vorbis (`editor/audio/AudioCook`) |
| [libogg](https://xiph.org/ogg/) | 1.3.6 (`libogg-1.3.6.tar.xz`), `bitwise.c`, `framing.c` and their headers; local file: a hand-written `config_types.h` | `libs/ogg/` (`COPYING`, `AUTHORS`, `README.jasper.md`) | BSD-3-Clause | the Ogg pages of those files |

Shipping of the editor (S30, `docs/shipping.md`; editor-only: never part of a game):

| Library | Version | Location | License | Used for |
|---|---|---|---|---|
| [miniz](https://github.com/richgel999/miniz) | 3.0.2 | `libs/miniz/` (`LICENSE`, `README.jasper.md`) | MIT | zip reading and writing: player runtime archives, APK and AAB assembly, the Project Hub's zip import (S27); the zlib tables of `.woff` fonts the Title Designer imports (S82) and the editor's HTML UI opens |
| [Brotli](https://github.com/google/brotli) | 1.2.1 (`v1.2.1`), the decoder only (`c/common`, `c/dec`, `c/include`) | `libs/brotli/` (`LICENSE`, `README.jasper.md`) | MIT | the Brotli streams of `.woff2` fonts the Title Designer imports (S82, `editor/titleart/fonts/WebFontDecode`), the HTML UI opens in the editor and the export ships decoded |
| [woff2](https://github.com/google/woff2) | 1.0.2 (`v1.0.2`), the decoder only (`woff2_dec.cc`, `woff2_common.cc`, `table_tags.cc`, `variable_length.cc`, `woff2_out.cc` and their headers) | `libs/woff2/` (`LICENSE`, `README.jasper.md`; one local patch: upstream's `23a34adec39d`, byte loads and stores instead of unaligned word casts) | MIT | `.woff2` to TrueType/OpenType: the glyf/loca and hmtx transforms reversed, when the Title Designer imports a web font (S82), the editor's HTML UI opens one, or the export ships one decoded |
| [bundletool](https://github.com/google/bundletool) | 1.17.2 (`bundletool-all-1.17.2.jar`, SHA-256 `2d4ad908faea64047c1cc9cb747e6aa667c6ab192e09607bd16b67246a8cd6ae`) | not vendored: downloaded by the editor into its cache on the first Android App Bundle build (`editor/platform/AndroidTools.cpp`) and checked against that hash | Apache-2.0 | building `.aab` files from a prebuilt Android player |

The code editor's line diff (`editor/util/LineDiff.cpp`, from Doriax) follows the clean-up passes of [Visual Studio Code](https://github.com/microsoft/vscode)'s line diff (`defaultLinesDiffComputer`: joining and sliding changes over repeated lines, better boundaries, joining across short matches; MIT, Copyright (c) Microsoft Corporation), so its change markers land where VS Code's do; the file names that origin.

Code from [OpenEngine](https://github.com/Game-Crafters-Guild/OpenEngine) (MIT, Copyright (c) 2026 Gamecrafters Guild Limited and contributors), used by the OpenEngine port (`docs/specs/`). Each adapted file names its source in its header.

| Code | Location | Used for |
|---|---|---|
| `Apps/Editor/Source/Diagnostics/MainThreadHangWatchdog.{h,cpp}` (the heartbeat armed by the first beat, the poll, the re-report interval, the "recovered after" line, the shutdown window, the job-occupancy section; adapted) and `Tests/Editor/MainThreadHangWatchdogTests.cpp` (ported cases) | `engine/core/diag/HangWatchdog.*`, `engine/tests/core/diag/HangWatchdogTest.cpp` | the main-thread hang watchdog (S28) |
| `Engine/Modules/Types/Include/Types/NearestName.h` (copied, namespace changed; our `NearestIdentifier` added at its end) | `engine/core/util/NearestName.h` | "did you mean" suggestions of the scene load report (S03), graph issues, particle effect patches (BF23) and MCP errors (S99) |
| `Engine/Modules/NativeScripting/Include/NativeScripting/NativeScriptingABI.h` (the `GE_ToolchainFingerprint` fill, adapted and extended) | `engine/core/script/ToolchainFingerprint.h` | the toolchain fingerprint of C++ script libraries (S23) |
| `Apps/Editor/Source/ScriptEditor/SourceLocation.cpp` (the path-start scan and the `:L:C` / `(L,C)` readers, adapted and extended) | `editor/util/SourceLocation.*` | the Console's source-location parser (S23) |
| `Engine/Modules/FileWatcher` (FileWatcher, FileIdentity), `Engine/Include/Assets/ExpectedWriteLedger.h` (+ its tests), `Engine/Modules/AssetCore/.../SharedFileRead.*` (adapted, headers kept) | `engine/core/io/watch/`, `engine/tests/core/io/watch/ExpectedWriteLedgerTest.cpp` | the file watcher's rename pairing and delete hold, file identities, the self-write ledger, share-delete reads on Windows (S05) |
| `Tools/Scripts/publish_game.py` (`validate_payload`, `binary_target`, `tree_manifest`, `vdf_string`, the SteamPipe scripts, `prepare`/`verify_release`, the Deck deploy's verify-then-swap; adapted, rewritten in C++) and `Tools/Web/export_web_player.py` (the player manifest idea) | `editor/publish/` (`Publishing`, `PayloadValidator`, `BinaryInfo`, `TreeManifest`) | releases, Steam and Steam Deck publishing (S30) |
| `Engine/Modules/AssetCore/Source/GUID.cpp`: `GUID::Derive`, `FnvHash`, `SplitMix64` (adapted) | `engine/core/asset/Guid.cpp` (`Guid::derive`) | deterministic sub-asset GUIDs (asset identity, S04) |
| `Modules/Memory` (`Arena`, `ScratchScope`, `ObjectPool`, `RangeAllocator`, `SerialUseCheck`, `AddressSanitizer`), adapted | `engine/core/memory/` | the allocators, adapted to our naming and stats registry (S06) |
| `Modules/JobSystem` (`ParallelForCore`, `ParallelAlgorithms`, `JobCounter`, `JobChannel`, the `WorkStealingThreadPool` lane contracts), adapted | `engine/core/jobs/` | parallelFor, counters, blocking channels; the scheduler itself is our own (S06) |
| `AssetDecodeGate`, `AssetIOService`, adapted | `engine/core/jobs/BackgroundGate.*`, `engine/core/io/AssetIOService.*` | frame protection and the asset readers (S06) |
| Tests (`ParallelAlgorithmsTests`, `AssetDecodeGateTests`, `AssetIOServiceTests`, Memory tests, `MemoryBench`), ported | `engine/tests/core/` | test cases and benchmark loops (tests only, never shipped) |
| `Engine/Modules/Rendering/Shaders/Includes/specular_aa.glsl`, adapted | `engine/shaderlib/includes/specular_aa.glsl` | geometric specular anti-aliasing of the High Lit Quality (S11) |
| `Engine/Modules/Rendering/Shaders/Includes/iridescence.glsl`, adapted | `engine/shaderlib/includes/iridescence.glsl` | the thin-film Fresnel of KHR_materials_iridescence (S11) |
| `Engine/Modules/Rendering/Shaders/Includes/terrain_material_albedo.glsl` (the colour-slotted hex lattice), adapted with an integer hash | `engine/shaderlib/includes/hex_tiling.glsl` | hex tiling of materials and terrain layers (S11) |
| `Engine/Modules/Rendering/Shaders/Includes/standard_pbr.glsl` (anisotropic GGX, Charlie visibility, the sheen albedo fit), adapted | `engine/shaderlib/includes/pbr_ext.glsl` | the extended lobes of the built-in Lit (S11) |
| `Engine/Include/Components/Rendering/LightPhotometry.h` (black body fit, lumen to candela), adapted | `engine/core/util/LightPhotometry.h` | photometric light units and colour temperature (S11) |
| `Engine/Modules/Rendering/Source/Common/CubeLutFileParser.cpp`, `CubeLutColorDomain.cpp` and the curves and gamut matrices of `Shaders/Includes/cube_lut.glsl` (ported to C++) | `engine/core/util/CubeLut.*` | `.cube` LUT parsing, the input encoding proposal and the scene-stage colour maths (S13) |
| `Engine/Modules/Pathfinding/Source/` (`DetourNavMap.cpp`: the Recast config derived from one cell size, tile validation before `addTile`; `ObstacleAvoidance.cpp`: the dtCrowd setup and avoidance presets; `GridMap.cpp`, `HexGridHelpers.cpp`, `AStarSolver.cpp`, `AStarSolverPool.cpp`, `PathSmoother.cpp`: flat grid cells, hex neighbour tables, generation-stamped A* scratch, the solver pool, line-of-sight smoothing), `Engine/Modules/PathfindingECS/Source/NavigationSourceCollector.cpp` (what a bake collects) and `NavigationMeshBake.cpp` (tile jobs owning their input), adapted | `engine/core/navigation/` | navmesh bakes, crowds and grid A* (S19); the hex point lookup is exact cube rounding instead of theirs |
| `Engine/Source/Engine/Rendering/DynamicResolutionController.cpp` and its header (adapted) | `engine/core/render/DynamicResolutionController.*` | the GPU law of dynamic resolution (S13) |
| `Engine/Modules/Spline` (SplineTypes, SplineData, SplineEvaluator, SplineUtility), `Engine/Modules/SplineGeometry` (SplineStation, SplineVertex, SplineProfile, SplineStripBuilder, SplineCorner, SplineEndTaper, SplineStep, SplineFillField, SplineFillMesher), `Engine/Modules/SplineLayout` (TileLayout, FenceLayout, SpanMitre, CenterlineSampling, PieceBasis, PieceAxis), `Engine/Include/Components/Spline/SplineStationJitter.h`, `Engine/Modules/TerrainECS/.../TerrainRoutePolyline.*` and the stroke algorithms of `Apps/Editor/Source/SceneView/SplineTool.cpp`, adapted to our math and right-handed frame, with their tests ported; the field names and defaults of `Engine/Include/Components/Spline/{SplineExtrude,SplineWall,SplinePlacement,SplineFence}.h` | `engine/core/spline/`, `engine/tests/core/spline/`, `engine/core/component/Spline*Component.h`, `editor/util/TerrainSplineBake.*`, `editor/spline/` | splines and what is built on them (S18); every export links them and ships `licenses/OpenEngine-LICENSE.txt` (`engine/core/spline/LICENSE.OpenEngine.txt`) |
| `Engine/Modules/Rendering/Shaders/vhs.frag`, `vhs_interference.frag`, `vhs_signal_glitches.frag` (adapted, with the punikonta notice below) | `engine/shaderlib/includes/post_vhs.glsl` | the uber pass's VHS tape (S13) |
| `CubeLutFileParserTests.cpp` and `Tests/Fixtures/CubeLut/*.cube`, `DynamicResolutionControllerTests.cpp` (ported) | `engine/tests/core/util/CubeLutTest.cpp`, `engine/tests/core/fixtures/cubelut/`, `engine/tests/core/render/DynamicResolutionControllerTest.cpp` | test cases and fixtures (tests only, never shipped) |
| `Source/Engine/Rendering/ShadowMapRenderFeature.cpp` (`SliceBoundingSphereRadius`, `CascadeLightUp`, `GetCascadeFitTuning`), adapted | `engine/core/render/shadow/CascadeFit.*` | the cascades' bounding-sphere fit, the near-vertical light basis and the fit freeze bands (S10) |
| `PointShadowAtlasPlanner` (importance ranking, sticky slots, challenge margin and cooldown), adapted | `engine/core/render/shadow/ShadowSlotPlanner.cpp` | shadow slots by importance (S10) |
| Shader includes `shadow_receiver_plane.glsl`, `shadow_filter.glsl` (`GE_VogelDisk`), `shadow_sampling.glsl` (`GE_PoissonRotation`), `shadow_cascade_blend.glsl`, `shadow_distance_fade.glsl`, `shadow_pcss_decisions.glsl`, adapted with every depth comparison inverted | `engine/shaderlib/includes/shadow_sampling.glsl`, `engine/shaderlib/includes/shadow_pcss_decisions.glsl` | the receiver-plane bias, the Vogel filter, the cascade blend and fade, PCSS (S10) |
| `ShadowPcssDecisionTests`, ported | `engine/tests/core/render/PcssDecisionTest.cpp` | the PCSS decision tests (tests only, never shipped) |
| `Engine/Modules/Rendering/Shaders/Includes/height_fog_term.glsl` (closed-form height fog optical depth, after [SanielX/Height-Fog](https://github.com/SanielX/Height-Fog), MIT, commit `ab6f8278`), rewritten | `engine/shaderlib/includes/height_fog.glsl`, `engine/core/render/AtmosphereMath.cpp` | the height fog (S12) |
| `Apps/Editor/Source/UI/UniversalSearchProvider.cpp` (`NormalizeForSearch`, `DamerauDistance`, `SubsequenceScore`, `FuzzyScore` tiers, `KindPriority`, `ParseQuery`), ported | `editor/search/SearchScorer.*`, `editor/search/SearchEngine.*` | the one fuzzy scorer and the Search palette's ranking and prefixes (S25) |
| `Apps/Editor/Source/Search/UniversalSearchController.cpp` (snapshot on open, scoring off the main thread with a version counter), adapted | `editor/search/SearchPalette.*` | the Search palette (Ctrl+K) (S25) |
| `Apps/Editor/Include/Editor/Shortcuts/EditorShortcuts.h` (the catalog's columns, `FindShortcutConflict`, the capture latch `SetShortcutCaptureActive` / `NoteShortcutCaptureConsumedKey`), adapted | `editor/shortcuts/CommandCatalog.*`, `editor/shortcuts/ShortcutDispatcher.*` | the command catalog, conflicts and rebinding capture (S25) |
| `EditorApplication_LayoutPresets.cpp` (unique names on import, the prompt before leaving a modified layout), UX rules | `editor/layout/` | window layout presets (S25) |
| `Apps/Editor/Source/Editor/Settings/EditorSettingsRegistry.cpp` (`RegisterCategory`'s refusal of unwired rows) | `editor/settings/SettingsRegistry.*` | the settings registry (S25) |
| `Source/UI/EditorTags.cpp` (the nine tag colours) | `editor/organisation/AssetLabels.cpp` | the default asset label colours (S25) |
| `Include/UI/SmartFolder/SmartFolder.h` (filter kinds, AND/OR) | `editor/organisation/SavedSearchRows.*` | the structured editor of saved searches (S25) |
| `BookmarksPanel` (kinds, drag in, reorder, drop to navigate), layout | `editor/window/BookmarksWindow.*` | the Bookmarks window (S25) |
| `Apps/Editor/Source/Panels/AssetsPanel.cpp` (type-ahead: 750 ms repeat window, A-Z/0-9; 16 px Ctrl+wheel size steps) | `editor/window/ProjectWindowSearch.cpp` | the Project window's type-ahead and item sizes (S25) |
| `Engine/Modules/HeightFog/Source/HeightFogEffectPresets.cpp` (looks re-derived) | `engine/core/render/AtmospherePresets.cpp` | the Fog presets (S12) |
| `Engine/Modules/VolumetricClouds/Shaders/volumetric_clouds_march.frag` and `volumetric_clouds_worley.glsl` / `_noise.comp` (after [SebLague/Clouds](https://github.com/SebLague/Clouds), MIT, Copyright (c) 2019 Sebastian Lague), ported and extended | `engine/shaderlib/volumetric_clouds.frag`, `engine/core/render/AtmosphereNoise.cpp` | the volumetric clouds' march and CPU noise bake (S12) |
| `Engine/Modules/UI/Include/UI/Controls/VirtualWindowCore.h` (and the update reasons of `VirtualizationCoordinator.h`), copied, namespace and naming changed; its unit tests (ported) | `engine/core/htmlui/widgets/VirtualWindowCore.*`, `engine/tests/htmlui/widgets/VirtualWindowCoreTest.cpp` | the visible window, overscan and anchoring of the HTML UI's list, grid, tree and table views (S17) |
| `ListView`'s row height index (a Fenwick tree), rewritten | `engine/core/htmlui/widgets/HeightIndex.h` | variable row heights of the views (S17) |
| `Engine/Modules/UI/Source/Parsers/` (`MarkdownParser`, `MarkdownInlineParser`, `MarkdownDocument.h`, `MarkdownSyntax.h`), copied and adapted (nested lists, link and image URL hooks); `Tests/MarkdownParserTests.cpp` (ported) | `engine/core/htmlui/widgets/Markdown/`, `engine/tests/htmlui/widgets/MarkdownParserTest.cpp` | the `<markdown>` element and `data-markdown` (S17) |
| `Engine/Modules/UI`: `Interaction/TooltipOverlay` (delay, hop window, hide triggers), `Layout/DropdownPopupPlacement` and `Tests/TooltipPlacementTests.cpp`, `Interaction/DragDropManager` (typed payloads, accepted operations), `UIHotReload` matching and `Tests/UIHotReloadTests.cpp`: rules re-implemented, test cases ported | `engine/core/htmlui/widgets/{TooltipManager,PopupPlacement,DragDropSession}.*`, `engine/core/htmlui/compat/TreeReconcile.*`, `engine/tests/htmlui/widgets/{PopupPlacementTest,TreeReconcileTest}.cpp` | tooltips, popup placement, HTML5 drag and drop and the in-place hot reload of HTML documents (S17) |
| `Engine/Modules/MeshPicking/Source/MeshBvh.cpp` and `Include/MeshPicking/{MeshBvh.h,PickTypes.h}` (binned-SAH build, the CWBVH8 collapse with 8-bit quantized child boxes, the AVX2/NEON/scalar 8-child slab test, Möller-Trumbore, brute force below 256 triangles, serialization), adapted: runtime SIMD dispatch, culled faces, all-hits, refit | `engine/core/picking/MeshBvh.*`, `engine/core/picking/MeshBvhSimd*`, `engine/core/picking/PickTypes.h` | triangle-exact picking and MeshRaycast (S26) |
| `Engine/Modules/SceneBvh/{Include/SceneBvh/BinnedSahSplit.h,Source/BinnedSahSplit.cpp}`, adapted (the three axes binned in one pass) | `engine/core/picking/BinnedSah.*` | the SAH split of both BVHs (S26) |
| `Engine/Modules/Scene/Source/{TlasBuilder,TlasRefit,TlasTraverse}.cpp` (the binned build, bottom-up refit and ray/frustum traversal over entity bounds), adapted without sectors or async requests; `Apps/Editor/Source/Picking/MeshBvhCache.cpp` (coalescing, invalidation, the pending policy) and `MeshBvhDiskFormat` (the header checks), adapted | `engine/core/picking/{SceneBvh,PickCache}.*`, `editor/picking/BvhDiskCache.*` | the scene's pick BVH, the shared mesh trees and their disk cache (S26) |
| `Apps/Editor/Source/SceneViewController.cpp` (`PickViaClickThrough`, Ctrl+wheel depth cycling, the drop order of `SceneView/SceneViewDropPlacement.cpp`), `Picking/PickRootResolver.cpp` (the candidate list), the behaviour and constants of `UI/Controls/Widgets/CameraBookmarksWidget.cpp`, `Panels/SceneCameraSettingsPopup.cpp`, `UI/Controls/Widgets/SceneViewRulerOverlay.cpp` (the 1-2-5 major step), `Panels/HierarchyPanel.cpp` (the lock toggle): rules re-implemented on ImGui | `editor/picking/ScenePicker.*`, `editor/picking/IconPicker.*`, `editor/sceneview/`, `editor/window/HierarchyVisibilityGutter.cpp` | the Scene view's click flow, camera bookmarks, Scene Camera settings, rulers, hide and pick lock (S26) |
| `Tests/MeshBvhTests.cpp`, `Tests/SceneTlasTests.cpp` (cases ported) | `engine/tests/core/picking/` | test cases (tests only, never shipped) |
| `Engine/Modules/Noise/Include/Noise/GradientCurl3D.h` (copied, vector type and namespace changed) and its 4-wide port; `Tests/GradientCurl3DTests.cpp` (reference samples, ported) | `engine/core/math/noise/GradientCurl3D.h`, `GradientCurl3DSimd.h`, `CurlNoiseBatch.*`, `engine/tests/core/particles/CurlNoiseTest.cpp` | the particle Noise module's curl noise (S20) |
| `Engine/Modules/Rendering/Shaders/Includes/particle_six_way.glsl` (the three map layouts and the squared-direction response), adapted | `engine/shaderlib/includes/particles_fs.glsl` | six-way smoke lighting (S20) |
| `Engine/Modules/Particles` (`ParticleChannels`, `ParticleRuntime`, `ParticleStackCompiler` with `ContinuousEmissionPeak` and the structure comparison, `ParticleStackValidation`, `ParticleValue` with `RemapParticleInput`, the processors, `ParticleTrailStore`, `ParticleExtraction`): designs and rules followed, rewritten for SoA SIMD kernels | `engine/core/particles/` | the particle system (S20); each file names what it follows |
| `Engine/Source/Assets/Textures/BC7TransparentEndpointRepair.cpp`, `Engine/Include/Assets/Textures/BC7TransparentEndpointRepair.h` (copied, namespace and integer types changed); `Engine/Tests/BC7TransparentEndpointRepairTests.cpp` (ported) | `editor/texture/BC7TransparentEndpointRepair.*`, `editor/tests/texture/BC7TransparentEndpointRepairTest.cpp` | transparent texels of BC7 cooks stay at alpha 0 (S14) |
| `Engine/Modules/VCSIntegration`: `VCSCommandExecutor.cpp` (argument quoting on Windows, the concurrent pipe drain, kill on timeout), `VCSStatusPoller` (the cooldown and wake coalescing), `VCSPathKey.h` (lexical repository-relative keys), adapted; `Tests/VCSCommandExecutorTests.cpp`, `VCSStatusPollerTests.cpp` (cases ported) | `editor/vcs/ProcessExec.*`, `editor/vcs/VcsStatusPoller.*`, `editor/vcs/VcsPathKey.h`, `editor/tests/vcs/ProcessExecTest.cpp`, `editor/tests/vcs/VcsStatusPollerTest.cpp` | the version control process runner, status poller and path keys (S29) |
| `Packages/git-vcs/Editor/GitIntegration.cpp`, `Packages/svn-vcs/Editor/SVNIntegration.cpp` (the command sets), followed and rewritten (argv only, porcelain v2, XML) | `editor/vcs/GitProvider.*`, `editor/vcs/SvnProvider.*` | the Git (with LFS locks) and Subversion providers (S29) |
| `Apps/Editor/Source/VersionControl/`: `SceneDiff` (the result model), `SceneDiffVcs` (the baseline memo), `InspectorVcsController` (the baseline tooltip and revert items), `Ui/VcsCommitDialog`, `Ui/VcsLogViewer` (layouts), and `Apps/Editor/Include/UndoRedo/VcsRevertCommand.h`, followed and rewritten for our YAML, commands and ImGui; `Tests/Editor/SceneDiffTests.cpp` (cases ported to our YAML) | `editor/vcs/scene/SceneDiff.*`, `editor/vcs/SceneDiffTracker.*`, `editor/window/InspectorVcs.cpp`, `editor/command/type/RevertFilesCmd.*`, `editor/command/type/RevertToBaselineCmd.*`, `editor/window/vcs/VcsCommitWindow.*`, `editor/window/vcs/VcsHistoryWindow.*`, `editor/tests/vcs/SceneDiffTest.cpp` | the semantic scene diff, Revert to Baseline, the undoable revert and the Commit and History windows (S29) |
| `Apps/Editor/Source/Projects/ProjectCatalog.cpp` (`IsValidCatalogId`, `IsSafeRelativePath`, copied with its notice) and the template manifest's fields (`Apps/Editor/ProjectTemplates/manifest.json`: id, name, description, category, order, accentColor, thumbnail, startScene) | `editor/hub/HubPaths.*`, `editor/hub/TemplateCatalog.*` | the Project Hub's ids, safe paths and project templates (S27) |
| `Apps/Editor/Source/Projects/ProjectAcquisition.cpp` (the Git lookup, the argv-only shallow clone and its progress) and `ZipArchive` (the entry checks before extraction), adapted | `editor/hub/ProjectImporter.*` | importing a project from a zip or a Git URL (S27) |
| `Apps/Editor/Source/Panels/ColorPicker.cpp` (the callback triad, the palette model: rows of 19, at most 4 rows, a spectrum row), `Apps/Editor/Source/UI/Controls/CurveField.cpp` (opening on click) and `CurvePresets.cpp` (presets fitted to the range, "My Preset N"), followed | `editor/widget/ColorPickerWindow.*`, `editor/widget/SwatchLibrary.*`, `editor/widget/CurveField.*`, `editor/widget/CurvePresets.*` | the Color window, swatches, curve fields and presets (S27) |
| `Engine/Modules/Platform/Source/Window.cpp` (the screen reads of the colour sampler: `XGetImage`, `BitBlt` of the desktop DC, `CGWindowListCreateImage`), adapted to one 9x9 block per frame (`NSColorSampler` on macOS) | `editor/platform/ScreenColor*` | the eyedropper outside the editor's views (S27) |
| `Apps/Editor/Source/MovieRecorderController.cpp` (resolution and bitrate presets), `GameViewMovieCapture.cpp` (the bounded frame queues) and `VideoWriterFFmpeg.cpp` (the H.264 encoder preference list, the raw-RGBA pipe), adapted | `editor/recorder/` | the Recorder (S27); FFmpeg itself is the user's program, never linked or shipped |

Code from [Pachislop](https://github.com/SafEight/pachislop) by SafEight, used with the author's permission, ported to C++ by the Title Art program (`docs/specs/S80-title-art-core.md`..`S87`). Each ported file names its source in its header; its third-party parts keep their own notices (Patchy warp, MIT; the three.js tone maps, MIT).

The renderer's 2D title shading hashes its procedural textures with Dave Hoskins' "Hash without Sine" (MIT, Copyright (c) 2014 David Hoskins, https://www.shadertoy.com/view/4djSRW), credited in `engine/shaderlib/titleart/render/noise.glsl`. S83's effects (`engine/shaderlib/titleart/fx/`) draw their noise from the same file; Drips' cone is Inigo Quilez's `sdRoundCone` (MIT, from his published distance-function article, not from Pachislop). The generators (S83) hash with the same function (`engine/shaderlib/titleart/gen/tfx_noise.glsl`), seed their CPU streams with mulberry32 (Tommy Ettinger, public domain; `engine/core/titleart/generators/TitleGen.cpp`), and draw the particle star and heart with Inigo Quilez's `sdStar5` and `sdHeart` distance functions (MIT, Copyright (c) Inigo Quilez, https://iquilezles.org/articles/distfunctions2d/), credited where they are used. The renderer's blend modes (`engine/shaderlib/titleart/render/blend.glsl`) adapt the formulas of `engine/shaderlib/effects/lib/fam_sim_blend.glsl` (shaders.com's kit, MIT, `engine/shaderlib/effects/LICENSE.shaders-com.txt`).

| Code | Location | Used for |
|---|---|---|
| `src/engine/compositor.ts`, `effectsRun.ts`, `layerSource.ts` (pass order, clip groups, part runs, adjustment layers, ink vs light, layer sources), `masks.ts` (layer masks), `adjustments.ts` (the adjustment layers' mix), `shaders.ts` (`blendMaterial`, `adjustMaterial`, `outputMaterial`) | `engine/core/titleart/render/Compositor.cpp`, `Masks.cpp`, `LayerSources.cpp`, `engine/shaderlib/titleart_render.frag`, `engine/shaderlib/titleart/render/passes.glsl` | the Title Art renderer's compositing (S80) |
| `src/engine/layer2d/Title2DRenderer.ts`, `materialPass.ts`, `shaders.ts` (frames, coverage, かすれ, jump-flood distance fields, Fit cover, heights, satin, spans, element shading, knockout, placement), `contours.ts`, `reflectionMaps.ts`, `src/effects/lib.ts` (the pyramid blur, the alpha distance field, the noise), `src/model/gradient.ts` (gradient baking, OKLCH `vivid`) | `engine/core/titleart/render/Title2DPass.cpp`, `FieldPasses.cpp`, `TitleLuts.cpp`, `TitleContent.cpp`, `engine/shaderlib/titleart/render/fields.glsl`, `element.glsl`, `noise.glsl` | the 2D title passes (S80) |
| `src/engine/drawTree.ts` (the visibility rule and clip groups) | `engine/core/titleart/render/DrawTree.cpp` | what a title render draws (S80) |
| `src/effects/globalLight.ts` (`angleFromGlobal`: the from, away and floor relations) | `engine/core/titleart/TitleEffectRegistry.cpp` | Use Global Light (S80) |
| `src/model/defaults.ts`, `types.ts` (the defaults of the 2D materials, rims and text, renamed snake_case) | `engine/core/titleart/TitleArtSchema.cpp` | the `.titleart` document's defaults (S80) |
| `src/effects/lib.ts` (blur, the jump-flood distance field, the bounds reduction), `a/util.ts`, `a/blur.ts` (gauss), `src/model/gradient.ts` (ramps, OKLCH blend) | `engine/core/titleart/effects/TitleFx.cpp`, `engine/shaderlib/titleart/effects.glsl` | the effect library (S80) |
| `src/effects/a/glow.ts` (`outerGlow`, `innerGlow`), `shadow.ts` (`dropShadow`, `innerShadow`), `finish.ts` (`keyline`), `stylize.ts` (`gradientOverlay`), `blur.ts` (`gaussianBlur`), `color.ts` (`adjust`) | `engine/core/titleart/effects/*Effects.cpp`, `engine/shaderlib/titleart/effects.glsl` | the ten core effects (S80) |
| `src/engine/adjustments.ts` (the fourteen adjustments, tone lookups) | `engine/core/titleart/effects/TitleAdjust.cpp`, `engine/shaderlib/titleart/adjust.glsl` | the Adjust effect and adjustment layers (S80) |
| `src/engine/patterns.ts` (`PATTERN_GLSL`, the motif map), `src/generators/pattern.ts` (`patternFill`), `src/engine/layer2d/shaders.ts` (`FILL_GLSL`) | `engine/shaderlib/titleart/patterns.glsl`, `engine/core/titleart/effects/TextureEffects.cpp`, `engine/core/titleart/generators/FillGenerators.cpp` | Pattern Overlay, Fill and Pattern Fill (S80) |
| `tests/golden/refs/effect/*.png`, `refs/generator/patternFill-*.png`, `refs/scene/*.png` (the 2D scenes; reference images, unchanged) | `engine/tests/core/golden/titleart/pachislop/` | the parity tests (S80 AC12; never shipped) |
| `src/text/layout.ts` (proportional spacing, vertical cells, tate-chu-yoko, line and column pitch, per-character transforms, the frame; shaping by HarfBuzz instead of one glyph per code point) | `engine/core/titleart/text/TitleTextLayout.cpp` | text layout (S80) |
| `src/text/warp.ts` (Photoshop Warp Text; its mesh constructions are [Patchy](https://github.com/shabanmohd/patchy)'s, MIT, Copyright (c) 2026 Seth A. Robinson, notice kept in the file), `remap.ts`, `distort.ts` | `engine/core/titleart/geometry/Warp.cpp`, `Remap.cpp`, `Distort.cpp`; the reference transcription `tools/titleart/gen_warp_refs.py` | warp, free distort and curve refit of outlines (S80) |
| `src/text/offset.ts`, `plate.ts`, `shapes.ts`, `trace.ts`, `ink.ts`, `src/engine/layer2d/outline2d.ts` (fill groups, SVG fitting, image hulls), `Title2DRenderer.ts` (element specs, the mask recipe, the counter flood) | `engine/core/titleart/geometry/Offset.cpp`, `Plate.cpp`, `Shapes.cpp`, `Trace.cpp`, `TitleGeometry.cpp`, `MaskRaster.cpp` | weight, plates, the eleven shapes, image traces, elements and coverage masks (S80) |
| `src/effects/a/lightGlow.ts`, `glow.ts` (`deepGlow`, `contourLines`) | `engine/core/titleart/effects/LightEffects.cpp`, `engine/shaderlib/titleart/fx/light.glsl` | Light Glow, Contour Lines and Neon Tube's glow (S83) |
| `src/effects/a/blur.ts` (`motionBlur`, `lensBlur`, `tiltShift`), `distort.ts` (`radialBlur`, `wave`, `chromaticAberration`), `finish.ts` (`glitch`, `grain`), `stylize.ts` (`extrude2d`, `motionTrail`, `halftone`), `shadow.ts` (`perspectiveShadow`, `floorReflection`) | `engine/core/titleart/effects/CatalogueBlurEffects.cpp`, `DistortEffects.cpp`, `DepthEffects.cpp`, `StylizeEffects.cpp`, `engine/shaderlib/titleart/fx/blur.glsl`, `distort.glsl`, `shadow.glsl`, `stylize.glsl` | the blurs, distortions, shadows, Extrude, Motion Trail, Halftone and Grain (S83) |
| `src/effects/b/material.ts`, `src/engine/layer2d/shaders.ts` (the element's fill, bevel light, gloss contours, textures, satin, sheen, inner glow, gloss cap), `src/effects/b/shatter.ts` (the partitions and the pieces' motion) | `engine/core/titleart/effects/MaterialEffect.cpp`, `ShatterEffect.cpp`, `engine/shaderlib/titleart/fx/material.glsl`, `shatter.glsl` | Material and Shatter (S83) |
| `src/engine/layer2d/Title2DRenderer.ts` (the かすれ dry brush, through S80's `fields.glsl`), `src/effects/b/common.ts` (light encoding) | `engine/shaderlib/titleart/fx/texture.glsl`, `tfx_common.glsl` | Distress's dry brush, the light helpers (S83) |
| `src/effects/a/recipes.ts` (`glintOverlay`, `rainbowOverlay`, `hueWheel`, `longShadowExtrude`); the effect presets' values | `editor/titleart/fx/FxRecipes.cpp`, `editor/resources/titleart/fx-presets/*.yaml` | S83's recipes and presets |
| `src/generators/common.ts` (seeded streams, follow offset, light glow, instanced quads, `GLINT_STAR_GLSL`, `ANAMORPHIC_GLSL`), `src/effects/b/common.ts` (`readGrid`, `gridDistance`, `rng`, `hash`), `src/effects/lib.ts` (`NOISE_GLSL`) | `engine/core/titleart/generators/TitleGen.cpp`, `engine/core/titleart/gpu/QuadBatch.cpp`, `engine/core/titleart/analysis/ReadGrid.cpp`, `engine/shaderlib/titleart_gen.frag`, `titleart_gen.vert`, `engine/shaderlib/titleart/gen/` | the generator library (S83) |
| `src/generators/particles.ts`, `inkSplatter.ts`, `lines/*.ts`, `rings/*.ts`, `glints.ts`, `light/*.ts`, `energy/*.ts` (the fifteen generators and their presets) | `engine/core/titleart/generators/*Generators.cpp`, `engine/core/titleart/analysis/`, `engine/shaderlib/titleart/gen/`, `editor/resources/titleart/fx-presets/` | the generator catalogue (S83) |
| `tests/golden/refs/generator/*.png` (reference images, unchanged) | `engine/tests/core/golden/titleart/pachislop/generator/` | the generator parity tests (S83 AC4; never shipped) |
| `src/generators/**` (the generator presets' params and the param keys, transcribed unchanged) | `editor/tests/titleart/fixtures/pachislop-generator-presets.json` | the id map's conversion test (S83 AC23; never shipped) |
| `src/io/project.ts` (`parseProjectFile`, `migrateProject` and its fills, `migrateDeepGlow`, `safeFileName`), `src/io/migrate/{generatorParams,effectDedupe,materialEffects,contentEffects,bands}.ts`, `src/io/migrateText.ts`, the defaults they fill (`src/model/defaults.ts`, `bands.ts`, `companions.ts` `placeCompanions`, `src/generators/fromEffect.ts`, `src/effects/a/recipes.ts`), the builtin font table of `src/assets/registry.ts` (ids and family names only); `tests/unit/{project,effectDedupe,generatorParams,materialEffects,contentEffects}.test.ts` (the cases) | `editor/titleart/interchange/pachislop/`, `editor/titleart/interchange/TitleImport.cpp` (`titleSafeFileName`), `editor/tests/titleart/PachislopMigrationTest.cpp` | the Pachislop project import (S87) |
| `src/ui/viewport/Gizmo3D.tsx`, `gizmoEdit.ts`, `rotation3d.ts`, `Handle.tsx` (commit `ecaa136`: the fixed screen-space schematic, its hit rules and drag mapping), `tests/unit/rotation3d.test.ts`; `gradient.ts`, `shapeHandles.ts`, `ParamHandles.tsx`, `DistortHandles.tsx`, `LightDial.tsx`, `src/ui/LightSphere.tsx` (the gradient line, shape and warp handles, distort points, the light dial and sphere) | `editor/titleart/designer/TitleGizmo3D.*`, `TitleHandles.*`, `editor/tests/titleart/designer/TitleGizmo3DTest.cpp` | the Title Designer's 3D gizmo and canvas handles (S82) |
| `src/ui/properties/searchIndex.ts` (the synonym groups, the match quality, the query's per-word synonyms and phrase, rankHit's tiers) | `editor/titleart/designer/TitlePropertyIndex.cpp`, `editor/resources/titleart/search-terms.json` | the Title Designer's property search (S82) |
| `src/presets/factory.ts`, `factory3dMore.ts`, `factory3dSetA.ts`, `factory3dSetB.ts` (the 104 looks), `colourways.ts` (the 11 colourways, the role classification, paint mapping, light ramps), `templates.ts` (the 37 templates), evaluated by `tools/titleart/pachislop-port/dump.mjs` into `tools/titleart/pachislop-port/dump/pachislop-1c32502.json` and mapped by `editor/titleart/library/PachislopPort.cpp`; renamed without franchise, brand or creator names | `editor/resources/titleart/looks/`, `color-schemes/`, `templates/` (Pachislop provenance in `editor/resources/titleart/provenance/pachislop.json`) | the Title Library's ported Looks, Color Schemes and Templates (S84) |
| `src/presets/colourways.ts` (`applyColourway`: roles, `paint2D`, `paint3D`, `keepAlpha`, `onRamp`, `spectrum`, `tintOrb`, `recolorLight`) | `engine/core/titleart/ColorSchemeApply.cpp` | the recolouring of Color Schemes (S84; ships in players with the Title Art module) |
| `src/presets/apply.ts` (`applyPreset`, `placeLook`, `transferEffects`, `presetFromLayer`) | `editor/titleart/library/TitleLibraryApply.cpp` | apply_look and Save As Look (S84) |
| `src/presets/lint.ts` (the style lint's rules and thresholds; rule texts rewritten) | `editor/titleart/library/StyleLint.cpp` | check_title's `style_lint` (S84) |
| `src/model/gradient.ts` (sampleGradientRgba, midpointBlend, the OKLCH `vivid` blend), `src/ui/GradientEditor.tsx` (the gradient bar's gestures, reverse with mirrored midpoints) | `editor/widget/RampField.cpp` | the Title Designer's gradient row (S82) |
| `src/ui/controls.tsx` (`NumberField`, `ScrubLabel`: the scrub slop, modifier steps and logarithmic sliders), `src/ui/properties/AppearanceRow.tsx`, `GroupTitle` (part rows and section summaries), `PropertySearch.tsx` and `Findable` (live results, landing, flash) | `editor/widget/DocRow.cpp`, `editor/titleart/designer/TitlePages.cpp`, `editor/window/TitleDesignerProperties.cpp` | the Title Designer's Properties rows and search (S82) |
| `src/ui/layers/LayersPanel.tsx`, `LayerRow.tsx`, `rows.ts`, `dnd.ts` (the drop zones), `src/ui/properties/AddEffectMenu.tsx` (the category rail, hover and arrow preview), `src/ui/library/LibraryPanel.tsx`, `src/store/store.ts` (`previewOverride`, hover intent), `src/ui/FontBrowser.tsx`, `src/ui/Viewport.tsx`, `viewport/drag.ts`, `pick.ts` (auto select, snapping, the full-frame generator pick) | `editor/window/TitleDesignerLayers.cpp`, `TitleDesignerAdd.cpp`, `TitleDesignerLibrary.cpp`, `TitleDesignerFonts.cpp`, `TitleDesignerCanvas.cpp` | the Title Designer's panels and canvas (S82) |
| `src/ui/properties/AddEffectMenu.tsx` (categories, counts, the generator section inside Add Effect); `src/ui/properties/style/Lighting3D.tsx` and the 3D material pickers | `editor/titleart/designer/TitleAddCatalog.*`, `editor/titleart/three_d/Title3DDesigner.*` | the Add palette's entries (S83 §6.10) and the Designer's 3D rows and pickers (S86, W2) |
| `src/engine/three/outline.ts`, `bevel.ts`, `extrude.ts`, `inflate.ts`, `title.ts` (outline normalisation, bevel profiles, the ring-stack extruder and its clamps, outward bevels, band stacks, inflate, the orb) | `engine/core/titleart/three_d/mesher/TitleOutline3D.cpp`, `RingExtruder.cpp`, `InflateMesher.cpp`, `TitleSolids.cpp`, `engine/core/titleart/three_d/BevelProfile.cpp` | the 3D title mesher (S86) |
| `src/engine/three/materials.ts` (ramp, bend, glass depth, surfaces, flakes, gems, env lock, blur and repeat, the output rule; its iridescence is three.js's thin film, MIT, taken from three.js), `src/model/defaults.ts`, `types.ts`, `lighting.ts` (the 22 material presets and their ramps, the 3D defaults, lighting inheritance) | `engine/shaderlib/titleart/title_lit.frag`, `title_ramp.glsl`, `title_surface.glsl`, `title_gem.glsl`, `title_env.glsl`, `title_iridescence.glsl`, `engine/core/titleart/three_d/Title3DStyle.cpp`, `Title3DSchema.cpp` | Title Lit and the 3D document members (S86) |
| `src/engine/three/environment.ts` (the preset scenes, the key softbox, the grade) | `engine/core/titleart/three_d/TitleEnvironment.cpp`, `engine/shaderlib/titleart/title_env.frag` | the title environments (S86) |
| `src/engine/three/tonemap.ts` (Punch; its ACES Filmic and AgX are three.js's, MIT, taken from three.js), `hdrResolve.ts` (the shoulder and its inverse), `resample.ts` (Mitchell), `Layer3DRenderer.ts` (the pass order) | `engine/shaderlib/titleart/title_tonemap.glsl`, `hdr_compress.glsl`, `title3d_post.frag`, `engine/core/titleart/three_d/Title3DRenderer.cpp` | the 3D post (S86) |
| `src/io/psStyle.ts` (the Photoshop style mapping, `colorHex`, `mixHex`, the EN/JA gloss and pattern name tables, the stroke reach order, `aslStyles`' style blocks), `src/io/psd.ts` (the PSD layer plan the writer serves) | `editor/titleart/interchange/psd/PsStyleConvert.cpp`, `PsColor.cpp`, `AslReader.cpp`, `PsdWriter.cpp` | Photoshop style import and the layered PSD export (S87); the PSD and ASL parsers themselves are written from the Adobe Photoshop File Formats Specification |

The extended lobes' formulas (`engine/shaderlib/includes/pbr_ext.glsl`) follow the [Khronos glTF-Sample-Renderer](https://github.com/KhronosGroup/glTF-Sample-Renderer) shaders (Apache-2.0, Copyright The Khronos Group Inc.), as `includes/pbr.glsl`, `brdf.glsl` and `ibl.glsl` already do.

Test assets (never shipped: `engine/tests/` stays out of the editor install and of exports): the [Khronos glTF Sample Assets](https://github.com/KhronosGroup/glTF-Sample-Assets) models of `engine/tests/render/assets/khronos/`, each with its `LICENSE.md` and `metadata.json`. The CC-BY-4.0 ones are credited here:

| Model | Location | License | Credit |
|---|---|---|---|
| ClearCoatTest | `engine/tests/render/assets/khronos/ClearCoatTest/` (a copy in the test fixture `tools/fixtures/pbr-extended-export/assets/models/ClearCoatTest/`) | CC-BY-4.0 | Ed Mackey, © 2020 Analytical Graphics, Inc. |
| AnisotropyRotationTest | `engine/tests/render/assets/khronos/AnisotropyRotationTest/` | CC-BY-4.0 | Ed Mackey, © 2023 Analytical Graphics, Inc. |
| TransmissionRoughnessTest | `engine/tests/render/assets/khronos/TransmissionRoughnessTest/` | CC-BY-4.0 | Ed Mackey, © 2021 Analytical Graphics, Inc. |
| AttenuationTest | `engine/tests/render/assets/khronos/AttenuationTest/` | CC-BY-4.0 | Ed Mackey, © 2021 Analytical Graphics, Inc. |
| SpecularTest | `engine/tests/render/assets/khronos/SpecularTest/` | CC-BY-4.0 | Ed Mackey, © 2021 Analytical Graphics, Inc. |
| EmissiveStrengthTest | `engine/tests/render/assets/khronos/EmissiveStrengthTest/` | CC-BY-4.0 | Ed Mackey, © 2022 AGI |
| SheenTestGrid, AnisotropyStrengthTest, IridescenceDielectricSpheres, IridescenceMetallicSpheres, TransmissionTest, IORTestGrid, MetalRoughSpheresNoTextures | `engine/tests/render/assets/khronos/` | CC0-1.0 | Eric Chadwick, Ed Mackey, Khronos, UX3D, Adobe, Krill Gavrilov (their `metadata.json`) |

The 3D titles' environment HDRIs (`editor/resources/titleart/hdri/`, staged beside the editor, never in a player) are Poly Haven's Studio Small 09, Autumn Road, Potsdamer Platz and Derelict Highway Midday (2k Radiance files, CC0 1.0, https://polyhaven.com/license), downloaded from Poly Haven by `tools/titleart/fetch_hdris.py`; `manifest.json` there lists each file's source URL and SHA-256.

S84's photo environments for the Title Art library (the same folder and fetcher, set `s84` in `manifest.json`), and the editor's material preview environment:

| Environment | Poly Haven asset | Location | License | Author |
|---|---|---|---|---|
| `night_city` | Shanghai Bund (`shanghai_bund_2k.hdr`, https://polyhaven.com/a/shanghai_bund) | `editor/resources/titleart/hdri/` | CC0-1.0 | Greg Zaal |
| `night_dark` | Moonless Golf (`moonless_golf_2k.hdr`, https://polyhaven.com/a/moonless_golf) | `editor/resources/titleart/hdri/` | CC0-1.0 | Greg Zaal |
| `sunset_harbour` | Venice Sunset (`venice_sunset_2k.hdr`, https://polyhaven.com/a/venice_sunset) | `editor/resources/titleart/hdri/` | CC0-1.0 | Greg Zaal |
| `warehouse` | Empty Warehouse 01 (`empty_warehouse_01_2k.hdr`, https://polyhaven.com/a/empty_warehouse_01) | `editor/resources/titleart/hdri/` | CC0-1.0 | Sergej Majboroda |
| material previews | Lythwood Room (`lythwood_room`, https://polyhaven.com/a/lythwood_room), tone-mapped to six JPEG cubemap faces embedded in the editor | `editor/render/preview/PreviewEnvironment.h` | CC0-1.0 | Greg Zaal |

Fonts of the Title Art library (editor install; copied into a project when a document uses them), fetched from [google/fonts](https://github.com/google/fonts)' `ofl/` tree by `tools/titleart/fetch_fonts.py`, byte-identical to upstream (each directory's `SOURCE.json` holds the upstream path and SHA-256, `fonts.json` the manifest). Where the Licence column names a Reserved Font Name (its `OFL.txt`), a modified version (such as a subset) may not carry that name:

| Font | Version | Location | Licence | Used for |
|---|---|---|---|---|
| Dela Gothic One (`DelaGothicOne-Regular.ttf`) | google/fonts `2fe1e8c6b137`, 1.005 | `editor/resources/titleart/fonts/dela-gothic-one/` with `OFL.txt` | OFL-1.1 | Title Art looks and templates: casino, anime, elements |
| M PLUS 1p Black (`MPLUS1p-Black.ttf`) | google/fonts `2fe1e8c6b137`, 1.062 | `editor/resources/titleart/fonts/mplus1p-black/` with `OFL.txt` | OFL-1.1 | Title Art looks and templates: minimal, anime |
| Zen Kaku Gothic New Black (`ZenKakuGothicNew-Black.ttf`) | google/fonts `2fe1e8c6b137`, 1.002 | `editor/resources/titleart/fonts/zen-kaku-gothic-new-black/` with `OFL.txt` | OFL-1.1 | Title Art looks and templates: metal, sports, minimal |
| Zen Old Mincho Black (`ZenOldMincho-Black.ttf`) | google/fonts `2fe1e8c6b137`, 1.500 | `editor/resources/titleart/fonts/zen-old-mincho-black/` with `OFL.txt` | OFL-1.1 | Title Art looks and templates: casino, wa, fantasy, gems |
| Yuji Syuku (`YujiSyuku-Regular.ttf`) | google/fonts `2fe1e8c6b137`, 3.002 | `editor/resources/titleart/fonts/yuji-syuku/` with `OFL.txt` | OFL-1.1 | Title Art looks and templates: wa, horror |
| Reggae One (`ReggaeOne-Regular.ttf`) | google/fonts `2fe1e8c6b137`, 1.100 | `editor/resources/titleart/fonts/reggae-one/` with `OFL.txt` | OFL-1.1 | Title Art looks and templates: anime |
| RocknRoll One (`RocknRollOne-Regular.ttf`) | google/fonts `2fe1e8c6b137`, 1.100 | `editor/resources/titleart/fonts/rocknroll-one/` with `OFL.txt` | OFL-1.1 | Title Art looks and templates: neon |
| Rampart One (`RampartOne-Regular.ttf`) | google/fonts `2fe1e8c6b137`, 1.100 | `editor/resources/titleart/fonts/rampart-one/` with `OFL.txt` | OFL-1.1 | Title Art looks and templates: retro |
| Train One (`TrainOne-Regular.ttf`) | google/fonts `2fe1e8c6b137`, 1.100 | `editor/resources/titleart/fonts/train-one/` with `OFL.txt` | OFL-1.1 | Title Art looks and templates: scifi, retro |
| Potta One (`PottaOne-Regular.ttf`) | google/fonts `2fe1e8c6b137`, 1.000 | `editor/resources/titleart/fonts/potta-one/` with `OFL.txt` | OFL-1.1 | Title Art looks and templates: cartoon |
| Mochiy Pop One (`MochiyPopOne-Regular.ttf`) | google/fonts `2fe1e8c6b137`, 2.000 | `editor/resources/titleart/fonts/mochiy-pop-one/` with `OFL.txt` | OFL-1.1 | Title Art looks and templates: cartoon, anime |
| Playfair Italic, variable `opsz`, `wdth`, `wght` (`Playfair-Italic[opsz,wdth,wght].ttf`) | google/fonts `2fe1e8c6b137`, 2.203 | `editor/resources/titleart/fonts/playfair-black-italic/` with `OFL.txt` | OFL-1.1 | Title Art looks and templates: casino, gems |
| Anton (`Anton-Regular.ttf`) | google/fonts `2fe1e8c6b137`, 2.116 | `editor/resources/titleart/fonts/anton/` with `OFL.txt` | OFL-1.1 | Title Art looks and templates: metal, sports |
| Russo One (`RussoOne-Regular.ttf`) | google/fonts `2fe1e8c6b137`, 1.001 | `editor/resources/titleart/fonts/russo-one/` with `OFL.txt` | OFL-1.1, Reserved Font Name "Russo" | Title Art looks and templates: metal, scifi, anime |
| Bungee (`Bungee-Regular.ttf`) | google/fonts `2fe1e8c6b137`, 2.000 | `editor/resources/titleart/fonts/bungee/` with `OFL.txt` | OFL-1.1 | Title Art looks and templates: casino, retro |
| Monoton (`Monoton-Regular.ttf`) | google/fonts `2fe1e8c6b137`, 1.000 | `editor/resources/titleart/fonts/monoton/` with `OFL.txt` | OFL-1.1, Reserved Font Name "Monoton" | Title Art looks and templates: neon |
| Tilt Neon, variable `XROT`, `YROT` (`TiltNeon[XROT,YROT].ttf`) | google/fonts `2fe1e8c6b137`, 1.000 | `editor/resources/titleart/fonts/tilt-neon/` with `OFL.txt` | OFL-1.1 | Title Art looks and templates: neon |
| Cinzel Decorative Black (`CinzelDecorative-Black.ttf`) | google/fonts `2fe1e8c6b137`, 1.002 | `editor/resources/titleart/fonts/cinzel-decorative-black/` with `OFL.txt` | OFL-1.1, Reserved Font Name "Cinzel" | Title Art looks and templates: fantasy, horror |
| MedievalSharp (`MedievalSharp.ttf`) | google/fonts `2fe1e8c6b137`, 1.0 | `editor/resources/titleart/fonts/medievalsharp/` with `OFL.txt` | OFL-1.1, Reserved Font Name "MedievalSharp" | Title Art looks and templates: fantasy |
| Orbitron, variable `wght` (`Orbitron[wght].ttf`) | google/fonts `2fe1e8c6b137`, 2.001 | `editor/resources/titleart/fonts/orbitron/` with `OFL.txt` | OFL-1.1, Reserved Font Name "Orbitron" | Title Art looks and templates: scifi |
| Audiowide (`Audiowide-Regular.ttf`) | google/fonts `2fe1e8c6b137`, 1.003 | `editor/resources/titleart/fonts/audiowide/` with `OFL.txt` | OFL-1.1, Reserved Font Name "Audiowide" | Title Art looks and templates: scifi, neon, retro |
| Creepster (`Creepster-Regular.ttf`) | google/fonts `2fe1e8c6b137`, 1.002 | `editor/resources/titleart/fonts/creepster/` with `OFL.txt` | OFL-1.1, Reserved Font Name "Creepster" | Title Art looks and templates: horror |
| Nosifer (`Nosifer-Regular.ttf`) | google/fonts `2fe1e8c6b137`, 001.002 | `editor/resources/titleart/fonts/nosifer/` with `OFL.txt` | OFL-1.1, Reserved Font Name "Nosifer" | Title Art looks and templates: horror |
| Bangers (`Bangers-Regular.ttf`) | google/fonts `2fe1e8c6b137`, 2.100 | `editor/resources/titleart/fonts/bangers/` with `OFL.txt` | OFL-1.1 | Title Art looks and templates: cartoon |
| Lilita One (`LilitaOne-Regular.ttf`) | google/fonts `2fe1e8c6b137`, 1.002 | `editor/resources/titleart/fonts/lilita-one/` with `OFL.txt` | OFL-1.1, Reserved Font Name "Lilita" | Title Art looks and templates: cartoon |
| Titan One (`TitanOne-Regular.ttf`) | google/fonts `2fe1e8c6b137`, 1.001 | `editor/resources/titleart/fonts/titan-one/` with `OFL.txt` | OFL-1.1, Reserved Font Name "Titan" | Title Art looks and templates: cartoon, casino |
| Press Start 2P (`PressStart2P-Regular.ttf`) | google/fonts `2fe1e8c6b137`, 3.000 | `editor/resources/titleart/fonts/press-start-2p/` with `OFL.txt` | OFL-1.1, Reserved Font Name "Press Start 2P" | Title Art looks and templates: retro |
| Silkscreen Regular, Bold (`Silkscreen-Regular.ttf`, `Silkscreen-Bold.ttf`) | google/fonts `2fe1e8c6b137`, 1.001 | `editor/resources/titleart/fonts/silkscreen/` with `OFL.txt` | OFL-1.1 | Title Art looks and templates: retro |
| Teko, variable `wght` (`Teko[wght].ttf`) | google/fonts `2fe1e8c6b137`, 2.000 | `editor/resources/titleart/fonts/teko/` with `OFL.txt` | OFL-1.1 | Title Art looks and templates: sports |
| Black Ops One (`BlackOpsOne-Regular.ttf`) | google/fonts `2fe1e8c6b137`, 1.004 | `editor/resources/titleart/fonts/black-ops-one/` with `OFL.txt` | OFL-1.1 | Title Art looks and templates: sports, horror |
| Inter, variable `opsz`, `wght` (`Inter[opsz,wght].ttf`) | google/fonts `2fe1e8c6b137`, 4.001 | `editor/resources/titleart/fonts/inter/` with `OFL.txt` | OFL-1.1 | Title Art looks and templates: minimal |
| Archivo Black (`ArchivoBlack-Regular.ttf`) | google/fonts `2fe1e8c6b137`, 1.006 | `editor/resources/titleart/fonts/archivo-black/` with `OFL.txt` | OFL-1.1 | Title Art looks and templates: sports, minimal |

Test fonts of Title Art (`engine/tests/core/titleart/fonts/`, each with its licence file beside it; never shipped), downloaded from their original sources, none copied out of the Pachislop repository:

| Font | Source | License | Credit |
|---|---|---|---|
| Dela Gothic One Regular (`DelaGothicOne-Regular.ttf`) | [google/fonts](https://github.com/google/fonts) `ofl/delagothicone` (`c78f24ab5a95`) | OFL-1.1 (`DelaGothicOne-OFL.txt`) | The Dela Gothic Project Authors |
| Stick Regular (`Stick-Regular.ttf`) | google/fonts `ofl/stick` (`74eda7af4dd3`) | OFL-1.1 (`Stick-OFL.txt`) | The Stick Project Authors |
| Oswald, variable `wght` (`Oswald-wght.ttf`, upstream `Oswald[wght].ttf`) | google/fonts `ofl/oswald` (`b6f0fe174057`) | OFL-1.1 (`Oswald-OFL.txt`) | The Oswald Project Authors |
| Source Sans 3 Regular (CFF) and Source Sans 3 VF Upright (CFF2) (`SourceSans3-Regular.otf`, `SourceSans3VF-Upright.otf`) | [adobe-fonts/source-sans](https://github.com/adobe-fonts/source-sans) release `3.052R` | OFL-1.1 (`SourceSans3-LICENSE.md`) | Adobe, with Reserved Font Name 'Source' |
| Zen Old Mincho Black and Zen Kaku Gothic New Black (`ZenOldMincho-Black.ttf`, `ZenKakuGothicNew-Black.ttf`; S83's Magic Circle library fonts) | google/fonts `ofl/zenoldmincho`, `ofl/zenkakugothicnew` (main, 2026-11-07) | OFL-1.1 (`ZenOldMincho-OFL.txt`, `ZenKakuGothicNew-OFL.txt`) | The Zen Old Mincho Project Authors; the Zen Kaku Gothic Project Authors |

The Title Designer's web font fixtures (`editor/tests/fixtures/titleart/fonts/`, never shipped): `Oswald-wght.woff` and `Oswald-wght.woff2`, the Oswald test font above re-encoded unchanged as WOFF and WOFF2 by fontTools 4.68.0, OFL-1.1 (`Oswald-OFL.txt` beside them), The Oswald Project Authors.

The VHS tape of the uber pass (`engine/shaderlib/includes/post_vhs.glsl`, S13) is adapted from
OpenEngine's port of punikonta's Godot VHS shader ([godot-shader-crt-vhs](https://github.com/punikonta/godot-shader-crt-vhs),
revision `6ba87f95c152ec023fc07c4f77e87bdd70783afa`, `shaders/vhs.gdshader`):

```
MIT License

Copyright (c) Marcel Jovic <punikonta@protonmail.com>

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

The Lens and Filmic film grain and the film damage of the uber pass (`engine/shaderlib/includes/post_film.glsl`,
S13) are adapted from OpenEngine's film-simulation package (`Packages/film-simulation/Assets/Shaders/
film_simulation_grain.frag` and `film_simulation_artifacts.frag`); nothing else of that package is used (it holds
no film-stock colour data). Its licence, reproduced as it is, includes AMD's notice for the FidelityFX Lens 1.1
(SDK v1.1.3) derived grain:

```
MIT License

Copyright (c) 2026 GameEngine contributors

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

FidelityFX Lens-derived film grain
----------------------------------

Copyright (C) 2024 Advanced Micro Devices, Inc.

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## Built-in palettes of the editor (S43)

The editor's built-in palettes (`editor/resources/palettes/*.palette`, editor-only templates: a game
holds only the copies a project makes of them) are colour data, credited here and in each file's
`author` and `source` fields:

| Palette | Author | Source | Licence or terms |
|---|---|---|---|
| The 27 ramps `fire` … `night` (`src/core/color.js` `PAL`), and `pixelfx-effects`, which holds them all | pixelfx | [pixelfx](https://github.com/patch-gg/pixelfx) 0.3.0 (`a84159688af3`) | MIT, Copyright (c) 2026 Patch |
| The `hot`, `fire_cooling` and `smoke_thin` ramps of `pixelfx-effects` (`src/core/sim.js:13-16`) | pixelfx, adapted from Sprite Fusion's pixel art VFX | [pixelfx](https://github.com/patch-gg/pixelfx) 0.3.0 | MIT, Copyright (c) 2026 Patch and Copyright (c) 2026 Hugo Duprez |
| `game-boy` (Game Boy (DMG)) | Nintendo (hardware) | [Lospec: Original Gameboy](https://lospec.com/palette-list/original-gameboy) | hardware colours; free to use, credited |
| `pico-8` | Lexaloffle Games | [Lospec: PICO-8](https://lospec.com/palette-list/pico-8) | free to use, credited |
| `cga` | IBM (hardware) | [Lospec: Color Graphics Adapter](https://lospec.com/palette-list/color-graphics-adapter) | hardware colours; free to use, credited |
| `ega` | IBM (hardware) | [Lospec: Enhanced Graphics Adapter](https://lospec.com/palette-list/enhanced-graphics-adapter) | hardware colours; free to use, credited |
| `commodore-64` (Pepto) | Philip "Pepto" Timmermann | [Commodore VIC-II Color Analysis (2001)](https://www.pepto.de/projects/colorvic/2001/) | free to use, credited |
| `zx-spectrum` | Sinclair Research (hardware) | [Lospec: ZX Spectrum](https://lospec.com/palette-list/zx-spectrum) | hardware colours; free to use, credited |
| `sweetie-16` | GrafxKid | [Lospec: Sweetie 16](https://lospec.com/palette-list/sweetie-16) | free to use, credited |
| `endesga-32` | ENDESGA | [Lospec: Endesga 32](https://lospec.com/palette-list/endesga-32) | free to use, credited |
| `resurrect-64` | Kerrie Lake | [Lospec: Resurrect 64](https://lospec.com/palette-list/resurrect-64) | free to use, credited |
| `aap-64` | Adigun A. Polack | [Lospec: AAP-64](https://lospec.com/palette-list/aap-64) | free to use, credited |

The agent sprite drawing tools (`editor/pixelart/draw/`, docs/specs/S47-agent-sprite-drawing.md) take their design from
[tenten](https://github.com/debuffjp/tenten) by debuff (MIT) and port these algorithms, keeping the headers in the sources:
[Pixelorama](https://github.com/Orama-Interactive/Pixelorama) (MIT, Copyright (c) 2019-present Orama Interactive and contributors): the
pixel-perfect line (`src/Classes/Drawers.gd`), the scanline flood fill (`src/Classes/FloodFillObject.gd`, from Allegro 4.2.1's `flood.c` by
Shawn Hargreaves), Zingl's ellipse and rounded rectangles (`src/Autoload/DrawingAlgos.gd`), the outline neighbourhoods
(`src/Shaders/Effects/OutlineInline.gdshaderinc`), hue-shift shading (`src/Tools/DesignTools/Shading.gd`) and the rotxel and nearest
rotations; [cleanEdge](https://torcado.com/cleanEdge/) by torcado (MIT, Copyright (c) 2022 torcado) and
[OmniScale](https://github.com/libretro/glsl-shaders) by Lior Halphon (MIT, Copyright (c) 2015-2016 Lior Halphon, no-AA version by deakcor),
ported to the CPU as the rotations of `edit_sprite`.

Test data: the Endesga 32 files under `editor/tests/fixtures/palettes/` (`lospec-endesga-32.*`) and
the recorded Lospec answers under `tools/mcp/tests/fixtures/lospec-mirror/` are Lospec's own
downloads of the palettes above. The palette importers follow GIMP's `gimppalette-load.c` layout as
[Pixelorama](https://github.com/Orama-Interactive/Pixelorama) reads it (`src/Autoload/Palettes.gd`),
and the ramp generator's Hue Shift mode ports Pixelorama's `src/Tools/DesignTools/Shading.gd`
(MIT, Copyright (c) 2019-present Orama Interactive and contributors) with Godot's `Color` semantics
(MIT, Copyright (c) 2014-present Godot Engine contributors).

## Pixel-art colour code of the engine and editor (S43)

Ported, each file keeping the original notice next to ours:

| Code | Taken from | Licence |
|---|---|---|
| OKLab conversions (`engine/core/pixelart/PixelColor.cpp`, `engine/shaderlib/includes/palette.glsl`) | Björn Ottosson, [A perceptual color space for image processing](https://bottosson.github.io/posts/oklab/) (2020), his reference matrices | public domain / MIT |
| CIELAB D65, CIEDE2000 and the cached nearest-colour matcher (`engine/core/pixelart/PixelColor.cpp`); Apply Palette's lost-colour groups (`editor/pixelart/ApplyPalette.cpp`) | [ritmo](https://github.com/typeonce-dev/ritmo) `packages/tools/src/pixel/core/color.ts`, `lost.ts` | MIT, Copyright (c) 2026 Sandro Maglione |
| `fitRamp` and `rampAt` (`engine/core/pixelart/PixelColor.cpp`) | [pixelfx](https://github.com/patch-gg/pixelfx) `src/core/color.js` `fit` and `at` | MIT, Copyright (c) 2026 Patch |
| The ordered pair-mix dither (`PaletteMatcher::ditherPair`, Palette Quantize's table) | Joel Yliluoma, "Arbitrary-palette positional dithering algorithm" (the algorithm, no code) | — |
| S48's screen transitions (`engine/core/pixelart/ScreenTransition.cpp`, `engine/shaderlib/transition.frag`: the cover/hold/reveal structure, the kinds, the field rule for constant-width rims) and their default ember ramp; the Glitch burst structure (`engine/core/pixelart/Glitch.cpp`) | [pixelfx](https://github.com/patch-gg/pixelfx) `src/fx/transitions/` (`_lib.js` `field`, `iris.js`, `crt-off.js`, `pixel-dissolve.js`, `burn-away.js`), `src/core/color.js` `PAL.ember`, `src/fx/scifi/glitch.js` (the techniques, written fresh; no Sprite Fusion particle code) | MIT, Copyright (c) 2026 Patch |

The CIEDE2000 test pairs (`engine/tests/core/pixelart/PixelColorTest.cpp`) are Sharma, Wu and Dalal's
published data (2005).

## Pixel FX game feel (S48)

Ported, each function keeping the original notice next to ours:

| Code | Taken from | Licence |
|---|---|---|
| The kick shake (`camera::kickOffset`, `engine/core/camera/ShakeInstance.cpp`) and the held-pose time (`anim::holdPoseTime`, `engine/core/animation/KeyframeSampling.cpp`) | [pixelfx](https://github.com/patch-gg/pixelfx) `src/core/act.js` (`get shake()`, `poseAt`), which credits Hollow Crown's skills for the freeze, the shake and the 12 fps held poses | MIT, Copyright (c) 2026 Patch; Copyright (c) 2026 rehan-remade (Hollow Crown) |

## Pixel FX contact sheets and effect lints (S48)

| Code | Taken from | Licence |
|---|---|---|
| The contact sheet's backdrops (`editor/pixelart/fx/ContactSheet.cpp`: dark, ground, sky, light, black and their colours) and its grid | [pixelfx](https://github.com/patch-gg/pixelfx) 0.3.0 `src/core/scene.js` `backdrop`, `tools/lib/fxlib.mjs` `contactSheet` | MIT, Copyright (c) 2026 Patch |
| The spill, one-shot end, loop seam, determinism and slow-frame rules (`editor/pixelart/lint/EffectLints.cpp`) | [pixelfx](https://github.com/patch-gg/pixelfx) 0.3.0 `tools/check.mjs` | MIT, Copyright (c) 2026 Patch |

## Pixel particles (S49)

Ported or copied, each file keeping the original notices next to ours:

| Code or data | Taken from | Licence |
|---|---|---|
| The pixel shapes (Cross, Streak, Puff, Shard, Chunk, Glow: `engine/core/particles/ParticlePixel.cpp`, `engine/shaderlib/includes/particles_pixel.glsl`), the dithered fade, the presets' constants (`editor/pixelart/particles/*.particles`), and the closed-form flight and seamless cycle of Analytic particles (`engine/core/particles/AnalyticParticles.cpp`, `engine/shaderlib/includes/particles_analytic_vs.glsl`) | [pixelfx](https://github.com/patch-gg/pixelfx) 0.3.0 `src/core/sim.js`, `painter.js`, `particles.js`; `sim.js` adapts Sprite Fusion's [pixel art VFX](https://www.spritefusion.com/pixel-art-vfx) | MIT, Copyright (c) 2026 Patch and Copyright (c) 2026 Hugo Duprez |

## Pixel Art Cleanup (S46)

Ported, each file keeping the original notice next to ours:

| Code | Taken from | Licence |
|---|---|---|
| The pixel fixer (`editor/pixelart/cleanup/Cleanup{Grid,Sample,Palette,Specks,Outline,Reduce,Lost,Background,Edits,Pipeline,Sheet,Animation,SheetOutput,Recipe,Report,Synthetic}.*`) and its ported tests (`editor/tests/pixelart/Cleanup*Test.cpp`) | [ritmo](https://github.com/typeonce-dev/ritmo) `103c46b11218`, `packages/tools/src/pixel/core/` and `packages/tools/test/` | MIT, Copyright (c) 2026 Sandro Maglione |
| The outline repair and stroke-preserving shrink within that port (`CleanupOutline.*`, `CleanupReduce.*`) | ritmo's `outline.ts` and `reduce.ts`, which follow [ToPixel](https://github.com/daisuqe/ToPixel) | MIT, Copyright (c) 2026 Sandro Maglione; ToPixel as its authors publish it |
| The craft and rule lints (`editor/pixelart/lint/CraftLints.*`) | ritmo `packages/tools/src/pixel/core/lint.ts`, `packages/tools/src/fx/core/craft.ts`, `check.ts` | MIT, Copyright (c) 2026 Sandro Maglione |
## Grid tilemaps (S50)

Ported or copied, each file keeping the original notice next to ours:

| Code or data | Taken from | Licence |
|---|---|---|
| The best-match scoring and the blob corner filter (`engine/core/tilemap/TerrainSolver.cpp`) | [Pixelorama](https://github.com/Orama-Interactive/Pixelorama) `src/Classes/Cels/CelTileMap.gd` (`autotile_find_best_tile`, `autotile_score_tile`, `autotile_filter_corners`) | MIT, Copyright (c) 2019-present Orama Interactive and contributors |
| The `dual_grid_4x4` template: `frameByMask`, the mask bit order, frame 12 as the second surface (`engine/core/tilemap/TerrainTemplates.cpp`) | [SpriteCook skills](https://github.com/spritecook/skills) `skills/spritecook-use-dual-grid-tilesets/SKILL.md` | MIT, Copyright (c) 2025 SpriteCook |

The `blob_47` sheet layout follows cr31's "Blob" Wang tileset page (minimum 7x7 packing, found by Caeles at OpenGameArt.org), and `blob_47_godot` follows the layout of Godot's "3x3 minimal" autotile template; both are layouts of index numbers, no code or image from them ships here. `tileset::cellHash` uses the block step and finaliser of MurmurHash3 (Austin Appleby, public domain).

## Area Lights' LTC tables (S99)

`engine/core/render/LtcLut.h` holds the fitted GGX tables `fit/results/ltc_1.dds` and `ltc_2.dds` of
[selfshadow/ltc_code](https://github.com/selfshadow/ltc_code) at `31e5e96b54f98f33098f8503003119ba2231a1c6`,
converted bit for bit by `tools/gen_ltc_lut.py`, for the High Lit Quality's Area Lights. The shading code
(`engine/shaderlib/includes/area_lights.glsl`, `engine/core/render/AreaLightMath.cpp`) is ours, after the paper:
Real-Time Polygonal-Light Shading with Linearly Transformed Cosines. Eric Heitz, Jonathan Dupuy, Stephen Hill and
David Neubelt. ACM Transactions on Graphics (Proceedings of ACM SIGGRAPH 2016) 35(4), 2016. The tables' licence
(BSD-2-Clause with a request to cite the paper):

```
Copyright (c) 2017, Eric Heitz, Jonathan Dupuy, Stephen Hill and David Neubelt.
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

* If you use (or adapt) the source code in your own work, please include a 
  reference to the paper:

  Real-Time Polygonal-Light Shading with Linearly Transformed Cosines.
  Eric Heitz, Jonathan Dupuy, Stephen Hill and David Neubelt.
  ACM Transactions on Graphics (Proceedings of ACM SIGGRAPH 2016) 35(4), 2016.
  Project page: https://eheitzresearch.wordpress.com/415-2/

* Redistributions of source code must retain the above copyright notice, this
  list of conditions and the following disclaimer.

* Redistributions in binary form must reproduce the above copyright notice,
  this list of conditions and the following disclaimer in the documentation
  and/or other materials provided with the distribution.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

## Screen Space Ambient Occlusion

[CORTAO 1.0.3](https://github.com/theagentd/CORTAO/tree/420b168d88dd6f9276077ba62f3711cac9d7b46c),
MIT, Copyright (c) 2026 Daniel Isheden. The full notice is in
[`engine/shaderlib/LICENSE.CORTAO.txt`](engine/shaderlib/LICENSE.CORTAO.txt).
Every player links the occluder table, including builds that omit the CORTAO shaders.
Games and downloadable player and engine library archives carry `licenses/CORTAO-LICENSE.txt`.

- `engine/shaderlib/cortao.frag` adapts the sampling spiral, projection and radius calculations,
  slope correction, circular occluder masks and bent directions from `src/CORTAOParameters.h`
  and `src/shaders/CORTAOMainPass.h` to a fragment shader with JasperEngine's depth and normal inputs.
- `tools/gen_cortao_lut.py` converts `tables/occluder/24x24x16x16_R16_UINT.bin` from that
  revision to `engine/core/render/CortaoLut.h`. It preserves all 9,216 little-endian 16-ray
  masks in table order. The GPU texture stores each mask's low byte in red and high byte in green.

## Visual Effects

Ported or copied, each file keeping the original notice next to ours (the JSON and `.vfx` data, which
have no comments, in their `provenance` member). The shaders' notice with the licence text is
`engine/shaderlib/library/LICENSE.vfx-lab.txt`; a game whose shaders include a `library:vfx_*` program or
the `vfx_screen` pass ships it as `licenses/vfx-lab-LICENSE.txt`.

| Code or data | Taken from | Licence |
|---|---|---|
| The surface model (pattern erosion, gradient map, edge boost, core, bands, premultiplied additive output), the ribbon's cross-section and tail erosion, the mesh's fades, fresnel, twist and wobble, the card and its luma and chroma keys (`engine/shaderlib/library/vfx_surface.glsl`, `vfx_surface.frag`, `vfx_surface.vert`, `vfx_ribbon.frag`, `vfx_card.frag`), the tone mapper's hue-keeping roll-off and white-hot fade, run per layer (`vfx_rolloff.glsl`), and the surface, overlay and card models as `engine/core/vfx/VfxFrame.h` documents them | [VFX.LAB](https://github.com/spellbound-labs/vfx.lab) `336b3a5`, `js/engine.js` (G_SURF, R_FS, M_VS, M_FS, CARD_FS, G_KEY, MANGA_FS, COMP_FS) | MIT, Copyright (c) 2026 Spellbound Labs |
| The geometry and per-frame maths: the eases and the path tables' normal transport (`engine/core/vfx/VfxCompiled.*`); the mesh, spike and occluder shapes and the ribbon's per-vertex maths (`engine/core/vfx/VfxGeometry.*`); the ribbon window, placement, flash and shake, overlay, lettering jitter, occluder and media frames (`engine/core/vfx/VfxEvaluator.cpp`) | [VFX.LAB](https://github.com/spellbound-labs/vfx.lab) `336b3a5`, `js/engine.js` (EASE, PathData, surfGeo, spikesGeo, primGeometry, occGeo, R_VS, RibbonFX, MeshFX, ScreenFX, placeObj, MangaFX, TextFX, OccluderFX, MediaFX) | MIT, Copyright (c) 2026 Spellbound Labs |
| The overlay maths: focus lines, speed lines, sunburst, screentone and the two-tone impact frame (`engine/shaderlib/vfx_screen.frag`) | [VFX.LAB](https://github.com/spellbound-labs/vfx.lab) `336b3a5`, `js/engine.js` (MANGA_FS, LOOK_FS) | MIT, Copyright (c) 2026 Spellbound Labs |
| The halftone pass's grid constants and its dot radius and brightness (`engine/shaderlib/library/halftone.frag`) | [VFX.LAB](https://github.com/spellbound-labs/vfx.lab) `336b3a5`, `js/engine.js` (LOOK_FS `grade()`) | MIT, Copyright (c) 2026 Spellbound Labs |
| The layer field tables: defaults, ranges, variation amounts and the monotone curve tangents (`engine/core/vfx/VfxLayerFields.*`) | [VFX.LAB](https://github.com/spellbound-labs/vfx.lab) `336b3a5`, `js/presets.js` (DEFAULTS, SURF, CURVES), `js/engine.js` (evalCurve), `js/editor.js` (the field ranges, shuffleVariation's amounts) | MIT, Copyright (c) 2026 Spellbound Labs |
| The path templates line, arc, circle, rise and helix (`engine/core/vfx/VfxPaths.cpp`); the stroke-to-path rules and the drawing planes (`editor/vfx/VfxStroke.cpp`); the Designer's drawing plane, vertical-only drag and knot-inserting midpoint (`editor/vfx/designer/VfxViewportMath.*`) and its draw and knot tools (`editor/vfx/designer/VfxViewportTools.cpp`) | [VFX.LAB](https://github.com/spellbound-labs/vfx.lab) `336b3a5`, `js/presets.js` (TEMPLATES), `js/editor.js` (finishStroke, drawPlane, addDraft, ptDrag, rebuildHandles, setTool) | MIT, Copyright (c) 2026 Spellbound Labs |
| The recolour's dominant hue, rigid hue rotation and nearly-grey rule (`editor/vfx/VfxColorScheme.*`); the Variation jitter and particle amounts (`editor/vfx/VfxVariations.cpp`); the new-layer defaults and unique names (`editor/vfx/VfxOps.cpp`) | [VFX.LAB](https://github.com/spellbound-labs/vfx.lab) `336b3a5`, `js/editor.js` (recolor, shuffleVariation, addLayer, uniqueName) | MIT, Copyright (c) 2026 Spellbound Labs |
| The "Visual Effects" curve presets (`editor/widget/CurvePresets.cpp`) | [VFX.LAB](https://github.com/spellbound-labs/vfx.lab) `336b3a5`, `js/presets.js` (CURVES and the most repeated inline curves) | MIT, Copyright (c) 2026 Spellbound Labs |
| The constants of the built-in library, each file naming its source in `provenance`: Layer Presets (`editor/resources/vfx/layer-presets/*.json`), Surface Styles (`surface-styles/*.json`), element gradients (`gradients/*.json`), Color Schemes (`color-schemes/*.json`), Kits (`kits/*.vfx`) and the 26 Starters, renamed (`starters/*/*.vfx`); the reference slash and blast (`tools/fixtures/vfx/reference_slash.vfx`, `reference_blast.vfx`), which carry no member for it | [VFX.LAB](https://github.com/spellbound-labs/vfx.lab) `336b3a5`, `js/presets.js` (PRESETS, STYLES, PALETTES, its gradients, "Crescent Slash", "Toon Blast") | MIT, Copyright (c) 2026 Spellbound Labs |
| The values of the 16 Looks, mapped onto this engine's post-processing (`editor/resources/vfx/looks/*.json`, in `provenance`) | [VFX.LAB](https://github.com/spellbound-labs/vfx.lab) `336b3a5`, `js/presets.js` (LOOKS) | MIT, Copyright (c) 2026 Spellbound Labs |
| The pattern and sprite shape functions: the hash, value noise and fbm, the clouds, flames, streaks, waves and dots patterns, and the sprites' distance functions (`tools/vfx/gen_patterns.py`), and the images it writes (`editor/resources/vfx/patterns/*.png`, `editor/resources/vfx/sprites/*.png`) | [VFX.LAB](https://github.com/spellbound-labs/vfx.lab) `336b3a5`, `js/engine.js` (h21, G_NOISE vnP and fbmP, pattern(), P_FS) | MIT, Copyright (c) 2026 Spellbound Labs |
| The per-letter scatter of the `sfx` title templates: tilt, scale and rise at chaos 1 (`editor/titleart/library/TitleSfx.cpp`) | [VFX.LAB](https://github.com/spellbound-labs/vfx.lab) `336b3a5`, `js/engine.js` (TextFX.draw) | MIT, Copyright (c) 2026 Spellbound Labs |

## Ideas re-implemented, no code copied

[ozz-animation](https://github.com/guillaumeblanc/ozz-animation) (MIT, 0.17.0 `744eb9d`, (c) Guillaume Blanc): `editor/animation/ClipReduction.*` re-implements the idea of its `AnimationOptimizer` and `decimate.h` (a hierarchical error metric and Ramer-Douglas-Peucker decimation), with the changes of `docs/specs/S77-clip-quality.md` D5. No ozz source ships here.

Kevin Iglesias' [Spine Proxy](https://www.keviniglesias.com/spine-proxy.html) for Unity (`SpineProxy.cs`, and its Godot port `spine_proxy.gd` by hlarsen; neither states a licence) and Unreal Engine's Layered Blend Per Bone option "Mesh Space Rotation Blend", read for the idea only: an upper-body layer's torso keeps its rotation relative to the character, not to the base layer's hips. `engine/core/animation/AnimatorPose.*`, `AnimatorInstance.*`, `AvatarMaskWeights.*` and `engine/core/subsystem/ActionSystemLayers.cpp` implement it as a layer's Mesh Space Rotation, with no proxy bone, per `docs/specs/mesh-space-rotation.md`. None of their code is here.

[VFX.LAB](https://github.com/spellbound-labs/vfx.lab) (MIT, `336b3a5`, Copyright (c) 2026 Spellbound Labs), read for its ideas beyond the files the "Visual Effects" section lists: the effect model of timed layers on a path, each a function of time (`engine/core/vfx/`); the closed-form particle motion along a path, written fresh as the Path shape and Follow Path module (`engine/core/particles/ParticlePath.*`); and its authoring ideas, implemented in the Visual Effect Designer (`editor/window/VisualEffectDesigner*`, `editor/vfx/designer/`, `editor/widget/TimelineBars*`): a stroke becomes a path the selected layer follows at once, one undo step per gesture, curve shape chips, the particle-lifetime tail on a timeline bar, warnings that name the fix, and starting from an effect that already plays. Its renderer, file format and editor are not here, per `docs/specs/VFX-visual-effects.md` §4.
