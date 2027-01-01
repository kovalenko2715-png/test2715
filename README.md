# BloodForge 3D

**Mobile-first 3D model editor for Android, built around the Blood language.**

The target is a real editor, not a launcher or a model-selector shell. It must let a user create and edit 3D assets on a phone, preview them in a real 3D viewport, and export files that can be opened in Godot.

## Target device

- Android 10 / API 29 and ARM64 are the first device target.
- The app must remain usable on a phone with about 4 GB RAM and a mid-range mobile GPU.
- Heavy AI generation is designed as an optional remote job. The editor, project files, scene editing and export must remain usable locally.
- Project import/export must use Android's Storage Access Framework (SAF), including the user's Documents folder.

## Technology

- **Language and app logic:** Blood, pinned to upstream Blood 0.0.28.
- **Android host:** Blood's documented `ui.android` host (Android API 28+).
- **3D editor core:** a Blood-based scene/model layer; the mobile renderer is being validated separately from the 2D UI renderer.
- **Model interchange:** glTF 2.0 / GLB.
- **AI generation:** a remote generation adapter. Bloodlathe is a candidate source pipeline, not an Android library or an HTTP API.

The upstream Blood source is pinned as a Git submodule in `vendor/blood`. Clone with:

```sh
git clone --recurse-submodules https://github.com/kovalenko2715-png/test2715.git
```

If you already cloned without submodules:

```sh
git submodule update --init --recursive
```

## Current status

- [x] Reset the old repository contents on all existing branch heads.
- [x] Pin Blood 0.0.28 as a submodule.
- [x] Verify that Blood documents an Android ARM64 target (API 28+) and an Android UI host.
- [x] Add a Blood Android application package, NativeActivity/Vulkan host sync, and APK packaging workflow.
- [ ] Pass the first cloud build and produce a verified installable APK.
- [ ] Validate launch, touch, text input and rendering on Android 10.
- [ ] Add a public event-routing adapter for the upstream Android surface (the current upstream API exposes frame/present but not a public route method).
- [ ] Implement the actual 3D viewport and GLB import/export. The upstream Android Vulkan renderer currently draws UI primitives, not 3D meshes.
- [ ] Add model editing, materials, rigging and animation tools.
- [ ] Connect a remote AI model-generation worker.

See [Architecture](docs/ARCHITECTURE.md) and [Roadmap](docs/ROADMAP.md).

## Important

This repository is the source project. An APK is not claimed to exist until a reproducible Android build has completed successfully and the artifact has been checked.
