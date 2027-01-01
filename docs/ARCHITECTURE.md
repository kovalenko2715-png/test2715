# Architecture

## Product boundary

BloodForge 3D is one Android 3D editor. It is not a launcher, an AI model catalogue, a game engine, or a web page pretending to be an editor.

The editor has two independent workloads:

1. **Local editing:** project management, scene hierarchy, mesh transforms, materials, camera navigation, import/export and later rigging/animation. This must work without an AI service.
2. **Remote generation:** optional image/text-to-3D jobs. A job returns a GLB asset that the local editor can inspect and modify.

## Verified platform foundation

The selected upstream language is **Anomaly's Blood** repository, not the unrelated research compiler also named Blood.

The pinned upstream revision is Blood **0.0.28**, commit `c3b7430d145ebedb7248e0b92a86780d14c8c211`.

Verified upstream capabilities:

- Blood supports an `android-arm64` target with Android NDK API 28 or newer.
- Blood's `ui.android` package is a documented Android host. It provides a C23 Android host, Vulkan 1.1 renderer, touch/input routing, text input integration and an Android view host.
- The documented Android host uses the `cdylib` output and links the Blood application with the C host.
- The user's Android 10 device is API 29, so it is above the documented API 28 floor. The app must still be built and tested on a real ARM64 device.

The upstream UI host is a **2D interface renderer**. It is not, by itself, a complete 3D model renderer. The 3D viewport must be implemented and verified as a separate graphics subsystem; we must not pretend that drawing a few UI triangles is a finished 3D editor.

## Planned runtime layers

### 1. Android shell

- Blood application logic and UI.
- Android API 28 minimum; first target API 29 / Android 10.
- ARM64 `arm64-v8a`.
- Touch-first layout; portrait and landscape.
- Correct status/navigation/keyboard insets and native text input.
- Android Storage Access Framework for opening and saving projects in Documents.
- No broad legacy storage permission request. Use SAF document/tree grants and persist access when the user chooses a location.

### 2. Editor core (Blood)

The editor core owns the document model, not the renderer:

- Project metadata and versioned scene document.
- Entity hierarchy and parent/child transforms.
- Mesh, material, texture, camera and light records.
- Selection, undo/redo command history and dirty-state tracking.
- Import/export jobs and validation.
- Renderer-independent viewport camera state.
- Later: skeletons, skin weights, animation clips and keyframes.

The document format must be versioned and recoverable. GLB is the interchange/export format; the editor's project format may additionally preserve editor-only metadata.

### 3. 3D viewport

The viewport must support:

- Real perspective 3D rendering with depth testing.
- Orbit, pan and pinch zoom.
- Object selection and transform gizmos.
- Grid, axes, lighting and material preview.
- GLB/glTF scene loading.
- Touch-friendly selection and editing controls.

The 3D renderer choice is an explicit engineering gate. Blood's Android UI host uses Vulkan 1.1 for its UI, but that does not automatically provide mesh rendering, skinning or a model editor. The first renderer milestone must prove a textured GLB can be loaded and rotated on the target GPU before more editor features are built.

### 4. AI generation service

Bloodlathe is an upstream CLI pipeline that turns multi-view drawings into a rigged GLB. Its published setup requirements include a Linux/macOS development environment, Node/Clang, roughly 8 GB RAM for a quick model and around 5 GB disk. It is therefore **not suitable to run locally on the target phone**.

It is also not an HTTP API. If used, it must run on a separate worker with the required resources and an image-generation agent/provider. BloodForge 3D will communicate with a documented job API:

- submit prompt and/or reference image;
- receive a job ID;
- poll or stream progress;
- download the resulting GLB and preview images;
- import the GLB into the local project.

The editor must still work if the service is unavailable. No AI provider, subscription or regional availability is assumed until tested.

## Licensing and reuse

- Blood is MIT licensed and is pinned as a submodule.
- Bloodlathe declares MIT in its upstream README; its command-line workflow is a candidate for a separate generation worker.
- The inspected Bloodstone 3D engine repository did not declare a license in its repository metadata or root tree. Its source must not be copied into this project unless its author supplies a compatible license.
- Every additional dependency must have its license recorded before its code is vendored.

## Device constraints

The first test target is a 64-bit Android 10 phone with a Snapdragon 660-class GPU (Adreno 512) and approximately 4 GB RAM.

Consequences:

- Keep the editor's baseline memory use low.
- Stream large textures and avoid loading multiple high-detail models at once.
- Use compressed textures where supported and provide a low-memory fallback.
- Make AI generation remote; do not download multi-gigabyte model weights to the phone.
- Build APKs in CI/cloud infrastructure, not by compiling the whole toolchain on the phone.
