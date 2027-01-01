# Roadmap

Work in small, verifiable milestones. Each milestone must produce a runnable artifact or a tested subsystem; do not replace missing functionality with decorative buttons.

## M0 — Repository and toolchain

- [x] Clear the previous tracked project files from the current `main` tree.
- [x] Pin Blood 0.0.28.
- [x] Verify Android ARM64 target and `ui.android` host documentation.
- [ ] Add a reproducible CI toolchain setup.
- [ ] Compile a minimal Blood Android shared library.
- [ ] Package it into an APK and verify the APK installs.

**Exit condition:** an APK launches on Android 10 ARM64 and displays a real Blood-rendered screen.

## M1 — Android app foundation

- [ ] Touch-first shell, portrait and landscape.
- [ ] Correct insets, keyboard and text input.
- [ ] SAF open/save in Documents, including persistent tree permissions.
- [ ] Project create/open/recent list.
- [ ] Save/reopen a versioned empty scene document.

**Exit condition:** create a project, close the app, reopen it and continue editing the same project.

## M2 — Real 3D viewport

- [ ] Select and integrate a renderer that builds for Android ARM64.
- [ ] Load a sample GLB with meshes, materials and embedded textures.
- [ ] Orbit/pan/zoom using touch.
- [ ] Show hierarchy and object selection.
- [ ] Add transform controls and save scene changes.

**Exit condition:** import a real GLB, move/rotate/scale an object, save and reopen it.

## M3 — Modeling and materials

- [ ] Procedural primitives and editable mesh data.
- [ ] Mesh operations: select, move, rotate, scale, duplicate, delete.
- [ ] Material inspector and texture assignment.
- [ ] GLB/glTF import/export with round-trip tests.

**Exit condition:** edit an imported model and export a GLB that opens in Godot.

## M4 — Character tools

- [ ] Skeleton hierarchy and bone display.
- [ ] Skinning/weight data model.
- [ ] Animation timeline and keyframes.
- [ ] Play, pause, scrub and export animation clips.

**Exit condition:** import or create a rigged character, edit an animation and export a working GLB.

## M5 — AI model generation

- [ ] Define a versioned remote job API.
- [ ] Implement a worker adapter around a verified generation pipeline.
- [ ] Upload reference image or text prompt.
- [ ] Show progress and allow cancellation/retry.
- [ ] Import returned GLB as an editable local asset.

**Exit condition:** a completed generation job returns a valid GLB which can be edited and exported without an account/provider lock-in in the editor itself.

## M6 — Performance and release

- [ ] Profile on the actual Android 10 / Adreno 512 target.
- [ ] Memory and texture budgets.
- [ ] Crash recovery and autosave.
- [ ] Build signed/release APK and verify installation.
- [ ] Publish exact build instructions and known limitations.

## Rules

- Never mark a feature complete until its actual behavior is implemented and tested.
- Never claim an APK exists before a successful build artifact is available.
- Do not make the user compile the project on their phone.
- Prefer existing compatible open-source components over rewriting mature subsystems.
- Keep the app usable without an AI generation connection.
