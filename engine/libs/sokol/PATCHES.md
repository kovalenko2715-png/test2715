# Local changes to sokol_gfx.h and sokol_app.h

`sokol_gfx.h` is vendored from upstream `master` with local changes. Every changed line carries
a `// JasperEngine:` comment; the git history has the full diffs. This file lists the changes
that add API, so an update of sokol knows what to carry over and what upstream should get.

## Compressed and packed texture formats (spec S14 R14)

Cooked textures (`docs/textures.md`) need ASTC block sizes beyond 4x4 on mobile and the web, and
16-bit formats for the low-memory fallback on GL-family backends.

- `sg_pixel_format` gains `SG_PIXELFORMAT_ASTC_{5x5,6x6,8x8,10x10,12x12}_{RGBA,SRGBA}`, after
  `SG_PIXELFORMAT_ASTC_4x4_SRGBA`, and `SG_PIXELFORMAT_RGB565` / `SG_PIXELFORMAT_RGBA4`, before
  `SG_PIXELFORMAT_DEPTH` (the compressed formats stay at the end of the enum).
- `_sg_is_compressed_pixel_format` and `_sg_block_bytesize` know the new ASTC formats (16-byte
  blocks); `_sg_block_dim` returns their block size (5, 6, 8, 10, 12), so `_sg_row_pitch`,
  `_sg_num_rows` and the upload paths that use them (GL, D3D11, Metal, Vulkan staging) handle
  them. `_sg_pixelformat_bytesize` returns 2 for RGB565 and RGBA4. The WebGPU upload rounds a
  compressed mip to the format's block size instead of 4. Only square ASTC sizes are added: the
  pitch helpers take one block dimension.
- GL / GLES3 / WebGL2: the `GL_COMPRESSED_{RGBA,SRGB8_ALPHA8}_ASTC_NxN_KHR` enums (with
  `#ifndef` fallbacks), enabled with ASTC 4x4 by `KHR_texture_compression_astc_ldr` /
  `WEBGL_compressed_texture_astc` (`_sg_gl_init_pixelformats_astc`). RGB565 uploads as
  `GL_RGB` / `GL_UNSIGNED_SHORT_5_6_5` into `GL_RGB565` (`GL_RGB5` on GL 3.3 core, which has no
  `GL_RGB565` before 4.1), RGBA4 as `GL_RGBA` / `GL_UNSIGNED_SHORT_4_4_4_4` into `GL_RGBA4`;
  both are core formats, sampled and filtered. GL 3.3 core does not report RGB565 as supported:
  a driver may keep `GL_RGB5` at 5 bits of green, which no longer matches the data (the engine's
  texture format test samples it), so desktop GL takes RGBA8 where GLES and WebGL2 take RGB565.
- Metal: the `MTLPixelFormatASTC_NxN_{LDR,sRGB}` mappings, enabled on iOS with ASTC 4x4.
- Vulkan: the `VK_FORMAT_ASTC_NxN_{UNORM,SRGB}_BLOCK` mappings; support is queried per format with
  `vkGetPhysicalDeviceFormatProperties` like every other format.
- WebGPU: the `WGPUTextureFormat_ASTCNxN*` mappings, enabled by `texture-compression-astc`.
- RGB565 and RGBA4 have no mapping on D3D11, Metal, Vulkan and WebGPU, which report them
  unsupported (`sg_query_pixelformat`), as the engine expects (it picks them only where they sample).

Status: to be offered upstream (floooh/sokol) as one pull request with the diff of the lines marked
`(PATCHES.md)`; until it merges, every sokol update re-applies it.

## Asynchronous creation (spec S32)

Shaders and pipelines whose driver work runs off the render thread. The backend code is not in
`sokol_gfx.h`: `sokol_async.h` / `sokol_async_impl.h` (included by `sokol.cpp` after
`sokol_gfx.h`) split creation where sokol's own `_sg_init_shader` / `_sg_init_pipeline` already
split it (defaults and validation, `_sg_create_*`, the slot state). Every changed line in
`sokol_gfx.h` carries `JasperEngine: async creation` (`SokolPatchMarkers.AsyncCreationHooks`
counts them):

- GL `_sg_gl_create_shader`: a program already in `shd->gl.prog` (compiled and linked by
  sokol_async on the render context, with `KHR_parallel_shader_compile` or a deferred status read)
  is adopted. Its compile and link are skipped, and the link status and the uniform resolution
  run as before. Upstream asserts the field is 0.
- Vulkan: `static VkPipelineCache _sgj_vk_pipeline_cache` (`VK_NULL_HANDLE` unless sokol_async made
  one) is the cache of `vkCreateGraphicsPipelines` and `vkCreateComputePipelines`. Upstream passes
  `VK_NULL_HANDLE`.
- Metal: three forward-declared hooks (defined in `sokol_async_impl.h`):
  - `_sg_mtl_create_shader_func` takes a library compiled by `newLibraryWithSource:...
    completionHandler:` when there is one;
  - `_sg_mtl_create_pipeline` hands its render pipeline descriptor to sokol_async and returns
    `SG_RESOURCESTATE_ALLOC` in the capture phase, and takes the state the completion handler made
    when it is called again to finish.

  With sokol_async idle the hooks return nil/false and nothing changes.

Status: JasperEngine-specific (upstream has no asynchronous creation API); every sokol update
re-applies the marked lines.

## A lock on the resource pools

A thread with a command queue of its own (`SokolCmdQueue`, the editor's thumbnail strand, a game's
`Engine.startAsyncThread`) allocates the handles of the GPU objects it asks for with `sg_alloc_*`,
when the main thread may be running `sg_make_*` or `sg_destroy_*`: the frames' semaphore keeps it
off the frames, not off what the main thread frees outside one. Upstream's pools are not thread
safe. Every changed line in `sokol_gfx.h` carries `JasperEngine: pool lock`
(`SokolPatchMarkers.PoolLock` counts them):

- `static std::mutex _sgj_pool_mutex`, and `_SGJ_POOL_LOCK()` taking it (`sokol.cpp` includes
  `<mutex>`).
- `_sg_alloc_{buffer,image,sampler,shader,pipeline,view}` and `_sg_dealloc_*` hold it for their whole
  body: a free list's top and queue, a slot's id and state, and the `allocated` and `deallocated`
  counters. A dealloc frees the index before it resets the slot, so a thread allocating has to wait
  for both.
- `_sg_update_stats` and `sg_query_stats` hold it: they read those counters and the free lists' tops.
- `sg_destroy_*` no longer assert the slot's state after the dealloc: from there the slot may be the
  other thread's.

A draw takes no lock: a resource's lookup reads only the slot of a handle the caller owns.

Status: local. Upstream's single-thread contract is intended; nothing to offer.

## Flattened uniform arrays sized as the driver reports them

On GL, GLES3 and WebGL2 the engine declares a uniform block as one array of vec4 (or ivec4) and
uploads it with one `glUniform*v(location, count)` (`SokolShader.cpp`, `glsl_uniforms[0]` with
`array_count = size / 16`). A driver may size that array to the elements the linked program reads
(a variant that leaves the block's tail unused: the built-in Lit's `u_fs_texCoordSets` without a
normal map) or report it as no array; a declared count above that is clamped by some drivers and
rejected with `GL_INVALID_OPERATION` by others, the whole block with it (Doriax `ebd4b64e7`).
Every changed line carries `JasperEngine: flattened uniform arrays` or the comment above it:

- `_sg_gl_create_shader` (uniform resolution): for a uniform of more than one element found in the
  program, `glGetUniformIndices` and `glGetActiveUniformsiv(GL_UNIFORM_SIZE)`; a smaller active size
  becomes the count uploaded. The offsets keep the declared layout. Both functions are in the
  Windows GL loader's list (`_SG_XMACRO`), with `GL_UNIFORM_SIZE` / `GL_INVALID_INDEX` fallbacks.
- `sgj_query_gl_uniform_count(shader, ub_slot, u_index)`: the count a GL backend uploads, -1 on the
  other backends (the engine's test `SokolGlUniformArray` reads it).

Status: to be offered upstream (the clamp; the query is for the tests).

## Invariant positions on Metal

The engine's vertex shaders declare `invariant gl_Position` so a depth pre-pass, the shadow passes
and the colour pass put a vertex at the same depth, and SPIRV-Cross writes it as
`[[position, invariant]]`. Metal honours that only in a library compiled with
`MTLCompileOptions.preserveInvariance`; with `options:nil` an instanced batch (its matrices read from
a vertex buffer) and the same draw alone (from a uniform block) reached different depths in 11,436
pixels of `InstancingGoldenGpu.ShadowAndDepthPassesBatch`, none with it.

- `_sg_mtl_compile_options()` (once, never released) sets `preserveInvariance`; `_sg_mtl_compile_library`
  and sokol_async's `newLibraryWithSource:options:completionHandler:` pass it instead of `nil`. Fast math
  stays on. Marked `JasperEngine: invariant position`.

Status: to be offered upstream (any sokol user with `invariant` positions has the same problem).

## GL 1.1 calls for the Jasper add-ons on Windows

`sokol_gpu_timer_impl.h` and `sokol_async_impl.h` call `glFlush` and `glGetString(GL_RENDERER /
GL_VERSION)`. On Windows with `SOKOL_GLCORE`, sokol_gfx declares GL through its own loader
(`_SOKOL_USE_WIN32_GL_LOADER`), which knows only the functions and enums sokol_gfx itself uses, so
the add-ons did not compile with MSVC.

- The loader's X-macro list gains `glFlush` and `glGetString`; both are GL 1.1, so
  `_sg_gl_getprocaddr` finds them through its `GetProcAddress(opengl32.dll)` fallback.
- The loader's enum block gains `GL_VERSION` and `GL_RENDERER`.

Status: local; upstream has no use for them. Every sokol update re-applies it.

## GPU quirks: the driver's version and compile threads off again (release-performance-and-gpu-quirks R16, R18)

The GPU quirk rules match a driver version (`docs/device-tiers.md`, "GPU quirks"), and the tests
force the `gl_no_compile_threads` lever both ways in one process. Both are changes to our add-ons,
not to `sokol_gfx.h`; they are listed here so an update of sokol knows what the add-ons read of it.

- `sokol_gpu_timer.h` / `sokol_gpu_timer_impl.h`: `sgj_driver_version()`. GL and GLES return
  `GL_VERSION`; Vulkan calls `vkGetPhysicalDeviceProperties2` with a `VkPhysicalDeviceDriverProperties`
  in the chain when `_sg.vk.dev_props.properties.apiVersion` is 1.2 or later and returns
  `driverName + " " + driverInfo`, else decodes `driverVersion` (NVIDIA's 10.8.8.6 bits, others
  `VK_VERSION_*`); D3D11 asks `IDXGIAdapter::CheckInterfaceSupport(__uuidof(IDXGIDevice))` for the
  user-mode driver version and prints it as `a.b.c.d`; Metal returns the OS version (the driver ships
  with it); WebGL returns `""`. It reads `_sg.vk.phys_dev`, `_sg.vk.dev_props` and `_sg.d3d11.dev`.
- `sokol_async.h` / `sokol_async_impl.h`: `sgj_gl_disable_compile_threads()`,
  `glMaxShaderCompilerThreadsKHR/ARB(0)` on the current context (KHR_parallel_shader_compile: the
  compiler spawns no threads), through the same proc lookup as `sgj_gl_enable_compile_threads`; a
  no-op on WebGL and without the extension. `SokolAsyncCreate` calls it only on a context where an
  earlier setup enabled the threads.

Status: local; upstream has no use for them. Every sokol update keeps the fields they read.

## One mutated framebuffer per MSAA sample count on GL

Upstream's GL backend mutates one framebuffer object (`_sg.gl.fb`) for every offscreen pass. The
Android emulator's guest GLES encoder answers `glCheckFramebufferStatus` from its own tracking, and
that tracking keeps a renderbuffer in the depth slot after the app detaches it (renderbuffer 0) and
attaches a texture at `GL_DEPTH_STENCIL_ATTACHMENT`. On GLES3 a multisampled attachment is a
renderbuffer, so after the first 4-sample HTML UI pass every single-sampled pass (the scene camera's
target) was `GL_FRAMEBUFFER_INCOMPLETE_MULTISAMPLE` and was skipped. A framebuffer made fresh for the
same attachments was complete.

- `_sg_gl_t` gains `msaa_fb[4]` (2, 4, 8 and 16 samples, made at the first pass of that count and
  deleted in `_sg_gl_discard_backend`) and `cur_fb`.
- `_sg_gl_pass_framebuffer` picks the framebuffer by the pass's sample count (its first colour view,
  else its depth-stencil view): `fb` for single-sampled passes. `_sg_gl_begin_pass` binds it and keeps
  it in `cur_fb`; `_sg_gl_end_render_pass` reads the MSAA resolve from `cur_fb` and binds it again
  before the invalidate. A framebuffer then only ever holds attachments of one sample count, so a
  stale slot cannot mix counts.
- Marked `JasperEngine: msaa framebuffers`.

Status: local (works around a driver's state tracking); upstream may still want it, as any sokol
user mixing MSAA and single-sampled passes on that emulator hits it.

## sokol_app.h: _NET_WM_PID on the X11 window

The editor finds the window of a player it launched (run_build's `input`, Build And Run's
Screenshot) by the EWMH `_NET_WM_PID` property; upstream sets none, so the editor had to guess
"a new window", and a guess can be the editor's own window (#989).

- `_sapp_x11_t` gains `NET_WM_PID`, interned in `_sapp_x11_init_extensions`;
  `_sapp_x11_create_window` sets it to `getpid()` (`XA_CARDINAL`, 32 bits) after
  `XSetWMProtocols`. The Linux includes gain `<unistd.h>`.
- X11 only: Wayland, Windows, macOS and the other platforms are unchanged.
- Marked `JasperEngine: ... (PATCHES.md)`.

Status: to be offered upstream (GLFW and SDL set it too).

## A mid-frame flush (sg_flush) for readbacks

A synchronous readback in the middle of a frame (the Title Art generators' analysis grids,
`engine/core/titleart/analysis/ReadGrid.cpp`) must see what the frame drew so far. Upstream records a
frame into one command buffer that `sg_commit` submits, so such a read could not:

- On Metal, `_sg_mtl_begin_pass` enqueues the frame's command buffer at its first pass. The reader's
  blit command buffer, committed and waited for before `sg_commit`, sits behind it in the queue, and the
  wait never returns. A Realtime title with an analysing generator froze a macOS/iOS game.
- On Vulkan, the read copied the target as it was before the frame.

The patch:

- `bool sg_flush(void)` submits what the frame recorded so far, outside a pass, without ending the
  frame. It returns false inside a pass, and after a swapchain pass of the frame, whose submission
  presents (Metal's `presentDrawable`, Vulkan's present semaphores). It never presents.
- Metal: `_sg_mtl_flush` commits `cmd_buffer` and clears it.
  - The next pass opens another one exactly as the frame's first did: it takes one count of the
    in-flight semaphore and gives it back from its own completion handler. Every command buffer
    holds one count, so at most `SG_NUM_INFLIGHT_FRAMES` command buffers are in flight, never more
    than before.
  - The queue runs them in order. So when a frame's first command buffer gets its count, every
    command buffer of the frame two back has completed, its last included. Its uniform buffer
    (`uniform_buffers[cur_frame_rotate_index]`) and the resources `_sg_mtl_garbage_collect`
    releases are then free, as without a flush.
  - The frame's uniform buffer, `cur_ub_offset` and `cur_ub_base_ptr` are not reset: the draws
    after the flush write past the ones before it. Rotation, garbage collection and `frame_index`
    still change only in `sg_commit`.
  - No encoder is open (outside a pass) and the drawable is untouched.
  - `_sg_mtl_backend_t` gains `cmd_buffer_presents`, set where `_sg_mtl_end_pass` presents and
    cleared at commit.
- Vulkan: `_sg_vk_flush` calls `_sg_vk_submit_frame_command_buffers` with the current slot's fence
  and no present semaphores. The next pass acquires the next frame slot as at a frame start: it
  waits for that slot's fence, then resets its command buffers, uniform, bind (descriptor) and
  staging-stream buffers and collects its delete queue. Each submission owns its slot's buffers and
  fence, so one or N flushes in a frame use slots exactly as one or N frames would; `frame_index`
  changes only in `sg_commit`.
- GL, D3D11 and WebGPU submit in order already: `sg_flush` returns true without doing anything there
  (and false inside a pass, as everywhere).
- `sg_commit` and frames without a flush are unchanged. With a flush, the GPU timer's Metal frame
  time covers the frame's last command buffer only (its completion handler is added at the commit).
- Marked `JasperEngine: mid-frame flush (PATCHES.md)`.

Status: local; upstream may want it (any sokol user reading back before `sg_commit` on Metal
deadlocks). Every sokol update re-applies it.

## A frame holds an in-flight count on Metal

The hazard:

- On Metal, a frame takes one count of the in-flight semaphore when its first pass opens a command buffer.
- `sg_commit` rotates the frame's uniform buffer slot and garbage-collects by frame count, whether or not the frame
  took a count.
- So after a frame without a pass, the next frame's first pass waits only for the frame two back. It writes the
  uniform buffer slot, and frees what the frame before it released, while that frame's command buffer may still be
  reading them on the GPU. Its passes then draw with another frame's uniforms.

On a paravirtual macOS device, a Title Art job blocked for one frame on a shader being created left exactly such a
frame. Whole renders came out blank or as another render, about a hundred times a run.

The patch:

- Every `sg_commit` holds one count. A frame that opened no command buffer commits an empty one, taking the count
  through the semaphore and giving it back from its completion handler, as its first pass would have.
- So the uniform buffer slot and the deferred releases of frame F are never reused while a command buffer of F is in
  flight.
- `_sg_mtl_backend_t` gains `frame_holds_count`: set where `_sg_mtl_begin_pass` opens a command buffer, and cleared at
  the commit.

How it composes with the mid-frame flush (above):

- A frame that flushed already holds a count from each command buffer it opened, so it commits no empty one, even
  when `sg_flush` left `cmd_buffer` nil and no pass came after.
- The rotation and the collection still run once per `sg_commit`.

Cost:

- Nothing for a frame with a pass.
- A frame without a pass pays one empty command buffer. It waits only while two command buffers are in flight,
  which is the wait the frame needs.

Upstream:

- Upstream asserted that a frame has a command buffer (`_sg_mtl_commit`) until the version vendored on 2026-06-11
  (376a32706f). That version commits a frame without one, but still rotates and collects. The hazard is upstream's
  too.
- The engine guarded only the release half, and only for a hidden window: `Engine::systemUpdate` waits for the GPU
  (`jasperengine_sg_wait_gpu_idle`, `sokol.cpp`). That wait is now redundant and is left for a follow-up.

Marked `JasperEngine: a frame holds an in-flight count (PATCHES.md)`.

Status: local; upstream may want it (any sokol user that commits a frame without a pass on Metal).
Every sokol update re-applies it.

## An exit without sg_shutdown on Metal

The hazard:

- `_sg` is a static. Under ARC its destructor, run by `exit()`, releases the Metal objects it holds, the in-flight
  semaphore among them.
- A process that exits through `exit()` with command buffers still on the GPU, without `sg_shutdown`, released
  the semaphore while counts were taken. libdispatch traps on a semaphore disposed below its initial value
  (EXC_BREAKPOINT in `_dispatch_semaphore_dispose`).
- The completion handlers that would give those counts back reached the semaphore through `_sg`, which was gone
  by then.

Reported by an iOS game's XCTest host: it exits through `exit()` after its tests while the game is still rendering.
`sg_shutdown` was never at fault: `_sg_mtl_discard_backend` takes every count back before it releases anything.

The patch:

- `_sg_mtl_setup_backend` takes one more reference to the semaphore, kept in a plain pointer that no destructor
  drops. `_sg_mtl_discard_backend` drops it once every count is back.
- So the semaphore is never disposed with counts taken. Without `sg_shutdown` it is not disposed at all: one object
  a process, at exit.
- Every completion handler that signals it (the frame's command buffer; the empty command buffer of "A frame holds
  an in-flight count on Metal") captures the semaphore itself, so a handler that runs after `_sg`'s destructor
  signals a live semaphore.

Not changed:

- `exit()` still does not wait for the GPU, and nothing blocks at exit.
- The device, queue and uniform buffers `_sg`'s destructor releases are not touched by any handler.
- The frame's command buffers hold the queue they run on.

Marked `JasperEngine: an exit without sg_shutdown (PATCHES.md)`.

Status: local; upstream may want it (any sokol user whose process exits without `sg_shutdown` while
rendering on Metal). Every sokol update re-applies it.

## Program binaries (the compiled-shader cache, spec S32 deviation 10)

The engine keeps what a GL driver compiled (a program binary) in its cache directory and loads it at
the next launch instead of compiling. The work is in our add-on, not in `sokol_gfx.h`'s creation: a
program made by `sokol_async_impl.h` with `glProgramBinary` is adopted by the async-creation hook of
`_sg_gl_create_shader` (above), so sokol's link-status read, uniform resolution and sampler set-up run
on it unchanged.

- `sokol_async.h` / `sokol_async_impl.h`: `sgj_gl_program_binary_formats`, `sgj_gl_issue_retrievable`
  (`GL_PROGRAM_BINARY_RETRIEVABLE_HINT` before the link), `sgj_gl_load_binary`, `sgj_gl_get_binary`,
  `sgj_gl_slot_program`, `sgj_gl_binary_get_count` (tests). WebGL2 has none of it (0 formats).
- `sokol_gfx.h`: the Windows GL loader's X-macro list gains `glProgramBinary`, `glGetProgramBinary`
  and `glProgramParameteri`, and its enum block `GL_NUM_PROGRAM_BINARY_FORMATS`,
  `GL_PROGRAM_BINARY_LENGTH` and `GL_PROGRAM_BINARY_RETRIEVABLE_HINT` (GL 4.1 core). Marked
  `JasperEngine: program binaries`.

Status: local; upstream has no use for them. Every sokol update re-applies the loader names.
