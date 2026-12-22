# Scene Check, Presets and build content checks

Editor follow-up. Three editor features that catch or prevent authoring mistakes before a build:
a scene-wide check with fixes (Scene Check), saved component settings (Presets and the Preset
Manager), and a warning in Play when the game loads a file a build would leave out (Check Build
Content in Play). Builds on S106's `check_level` (landed), S42's fix pattern (`check_pixel_art`,
landed), S04's dependency index and missing-asset tracker (landed), S98's Asset Stripping (landed),
`build-profiles.md` (landed) and `build-size-tools.md` (landed). Paths are relative to the repository
root. Every part is genre-agnostic and editor-only: nothing changes in a built game.

## 1. Goal

A designer finds an object pasted twice on the same spot, a scale of zero or a reference to a deleted
object only when the game misbehaves; the Scene Check lists them for the whole scene, the visible part
or the selection, and fixes the ones it can in one undo step. Setting up the same Light or Rigidbody
by hand for every new object is slow and drifts; Presets save a component's settings as an asset,
apply them in one step, and the Preset Manager applies a default preset when a component is added. A
project that strips unreferenced assets from builds only learns that a script builds a path
(`"level" .. n .. ".png"`) the closure cannot see when the build fails on a device; Play now warns the
moment such a file loads, names why the build leaves it out and offers Add to Always Include.

## 2. Scope

**In scope**

- Scene Check: `check_level` keeps its name, moves to the `core` tool group, gains fixing (a fix list
  previewed, then applied with `output: true` as one undo step: by finding id, by rule, or `all`), the
  scopes whole scene, visible only and selection only, and the rules `missing_asset`,
  `stacked_duplicates`, `zero_scale` and the opt-in `empty_objects`. Window > General > Scene Check;
  the Inspector's Check Level opens it filtered.
- Presets: the `.preset` asset, applying with exclusions, the Inspector's Presets button, the Project
  window's preset Inspector and Create > Preset, Project Settings > Preset Manager with default presets
  applied on Add Component (Inspector) and `add_component` (MCP); `copy_component {save_preset}`,
  `paste_component {preset, exclude}`, the `editor.preset_manager` settings key.
- Check Build Content in Play: the stripping plan the exporter would use, cached per dependency-index
  revision, checked against every file the game opens in editor Play; one Console warning per path with
  the reason and the Lua traceback, its Add to Always Include action (undoable); the list in the `play`
  stop result and in `get_build_report {play_loads: true}`.
- Docs: `docs/features.md`, `docs/unity-glossary.md` (Preset row), the MCP guide docs
  (`docs/mcp/guide/editor-tools.md`, `tilemaps.md`, `shipping.md`), `docs/mcp/TOOLS.md` regenerated.

**Out of scope (decisions)**

- **No Lua API.** All three are editor authoring tools: a preset's values are baked into the scene
  when applied, the Scene Check reads and edits the authored scene, and the build content check runs
  only in editor Play (a Development Build already explains a stripped file that fails to open, S98
  REQ-10). The study's `Asset.isInBuild` is dropped: `Asset.exists` already guards optional content.
- **No new Project Setting for the build content check.** It is on whenever the project strips
  anything (R33); a per-user diagnostic is not a shared, undoable project setting.
- **Presets for importers** (Unity's texture or model importer presets) and for whole GameObjects:
  presets hold one component. Import settings have their own per-type defaults already.
- **A full component editor for a preset file.** The preset Inspector edits each property's Include
  box and its value where the value is a number, a vector, a flag or a text (R24); a nested value
  (a list, a struct) is taken from a GameObject with Update From.
- **Check on Save** (the study's Hammer-style toggle): not asked for; the Scene Check runs on demand.
- **Reversal recorded.** S106 R123 put `check_level` in the `tilemaps` group; it moves to `core`
  (S106 Deviations names this spec). Core is trimmed by the same characters (`core_trades`, R18).

## 3. Current state

Read from the code at the branch base (origin/main 6c6a4a6423), not run:

- **Level checks.** `editor/tilemap/LevelCheck.h` runs eight rules (references, fields, bounds,
  coverage, collision, seams, limits, opt-in reachable) on a scene or a Level World, Level or Grid.
  Findings carry a stable id (`<rule>/<kind>/<path>…`), PASS/WARN/FAIL and a fix as text; the run is
  read-only (`LevelCheck.cpp:1098-1180`). `references` and `fields` already work scene-wide on Script
  properties (`checkScripts`, `LevelCheck.cpp:271-338`).
- **check_level** (`editor/mcp/tools/LevelCheckTools.cpp`) is in the `tilemaps` group (S106 R123),
  read-only, with `next` naming the worst finding; `tools/mcp/budget.json` caps it at 900 characters.
- **Inspector Check Level** (`editor/window/InspectorLevelCheck.cpp`) on Level, Level World and Grid
  writes findings to the Console; a click selects and frames (`ConsoleWindow::setMessageAction`).
- **The fix pattern.** `check_pixel_art` (`editor/mcp/tools/PixelArtTools.cpp:121-345`) takes
  `fix: [key|rule|"all"]`, previews a plan, and applies with `output: true` as one undo step;
  `PixelArtCheckWindow` (`editor/window/PixelArtCheckWindow.h`) is the matching window.
- **Missing assets.** `MissingAssetTracker` (`editor/asset/MissingAssetTracker.h`) groups every
  unresolved reference of the project by GUID with each referrer's owner file, GameObject, component
  and field (`Referrer::entity`, `entityPath`); `list_missing_assets` lists them.
- **Component values.** `ComponentValuesCmd` (`editor/command/type/ComponentValuesCmd.h`) overwrites
  one component of several GameObjects in one undo step (Paste Component Values, Reset), keeping each
  GameObject's own structure; `EntityClipboard::encodeComponent`/`applyComponentValue`
  (`editor/util/EntityClipboard.h`) are the full encode and its exact apply. `copy_component` and
  `paste_component` (`editor/mcp/tools/ComponentTools.cpp:1203-1265`) use the system clipboard only.
  There is no generic preset: presets exist per feature (post-processing, light, atmosphere, Title Art
  Looks); `docs/unity-glossary.md:21` maps Unity's Preset to a Title Art Look.
- **Add Component.** `InspectorWindow::addComponents` (`editor/window/InspectorWindow.cpp:2002`) and
  `add_component` (`ComponentTools.cpp:918`) push `AddComponentCmd`s; nothing applies defaults.
- **Asset Stripping.** `AssetStrippingPlan::make` (`editor/export/AssetStripping.cpp:85`) builds the
  Referenced Only closure on the main thread; `leftOutReason(path)` answers `"unreferenced"`,
  `"excluded: <glob>"` or `""`. Ship All with exclusions runs no closure (S98 REQ-43). The exporter
  also leaves out what the active Build Profile excludes (`BuildContentFilter`,
  `editor/buildprofile/BuildProfile.h:178-200`; `Exporter.cpp:4519`).
- **Stripped files at run time.** `StrippedAssets` (`engine/core/io/StrippedAssets.h`) explains a file
  that fails to open in a Development Build (`File::open`, `engine/core/io/File.cpp:97`); only players
  set its list (`engine/player/PlayerMain.cpp:264`, `engine/core/player/GameRunner.cpp:208`). Editor
  Play never compares loads with the plan, so a computed path is found only on the device.
- **Async reads** go through `AssetIOService::submitRead` (textures, sounds, models, terrain, foliage),
  every synchronous read through `File::open` (`Data::open`, `FileData`).
- **Always Include** toggles (Project window) use `withBuildGlob` and `AssetStrippingSettingsCmd` on
  the project history (`editor/window/ProjectWindow.cpp:6585-6601`).
- **get_build_report** (`editor/mcp/tools/BuildTools.cpp:1958`, group `shipping`) reads export
  reports only. The `play` stop result (`editor/mcp/tools/PlayTools.cpp:1742-1770`) lists the
  session's problems.

## 4. Reference

Public concepts only; no other engine's code is copied.

- Unity Manual, "Presets" and "Preset Manager": a Preset asset holds one object's property values; the
  Inspector's preset selector (the slider icon in a component's header) applies one or saves the
  current values; Exclude Property; default presets with a filter, applied when a component is added.
- Valve Developer Community, "Hammer Check for Problems": a typed list of map problems with Fix, Fix
  All (of the same type), Go To and a visible-only toggle; an idea, adapted to our findings.
- Valve Developer Community, "Command Line Options" (`-makereslists`): recording the files a play
  session opened to find content a ship list misses; adapted as a check against our stripping plan.
- JasperEngine code it builds on: §3.

## 5. Requirements

### Functional: Scene Check

- **R1 Scene-wide rules.** `levelcheck::run` keeps its eight rules and adds, in this run order after
  `limits` and before `reachable`:
  - `missing_asset` (FAIL): a GameObject of the scene that holds a reference the missing-asset tracker
    reports unresolved; one finding per GameObject and missing target (id
    `missing_asset/<kind>/<path>.<component>.<field>`), message naming the last path or GUID. Built on
    `MissingAssetTracker` groups whose referrer owner is the scene's file (an unsaved scene: its
    in-memory edges, through the same tracker update).
  - `stacked_duplicates` (WARN): two or more GameObjects with the same parent whose whole subtrees
    match (D2): the same components and values, children that match one by one in order (a childless
    GameObject with only a Transform, a marker, is never a candidate; a Transform-only group with
    children is), and a transform within `epsilon` (position per axis in world units, rotation as the angle between the
    quaternions in degrees times 0.01, scale per axis). One finding per later copy, hierarchy order:
    the first stays.
  - `zero_scale` (FAIL): a GameObject whose local scale has an axis with |s| < 1e-6 and that has a
    renderer (Mesh, Sprite, model, UI) or a collider, or children; id `zero_scale/axis/<path>`.
  - `empty_objects` (WARN, only when named in `rules`): a GameObject with only a Transform, no
    children, and no reference to it in the scene: every reference the reflection tables name
    (fields, lists and structs, a particle system's collision planes) and every script property,
    lists included.
- **R2 Fixes.** Each finding is fixable or not, and says why not:
  - `references/destroyed_reference`: clears the dead reference (the property or list element to
    None).
  - `fields/out_of_range`: clamps the number into min/max.
  - `stacked_duplicates`: deletes the later copy (with its children), unless anything references the
    copy or a GameObject under it (`cant_fix` names the referrer: point it at the original first) or
    the copy is a member of a prefab instance (`cant_fix`: delete it in the prefab, prefab_mode).
  - `zero_scale`: sets each zero axis of the local scale to 1.
  - `empty_objects`: deletes the GameObject, unless it is a member of a prefab instance (`cant_fix`).
  - Every other finding is not fixable; its `cant_fix` names what a person must do (from its `fix`).
- **R3 Applying.** A fix request lists finding ids, rule ids or `"all"`. The plan is computed on a
  fresh run of the same options; ids not in it fail the request naming the ids of this run (at most
  10). Applying runs every planned fix through the editor's undoable commands (`DeleteEntityCmd`,
  `PropertyCmd`/`MultiPropertyCmd`, the script property commands) as **one** step on the scene's
  history named "Scene Check: Fix N problems" (or "Fix <kind>" for one), then checks again.
- **R4 Scopes.** Options gain `only`: `Scene` (default), `Visible` (GameObjects active in the hierarchy
  whose world bounds, or position without bounds, intersect the Scene view camera's frustum of that
  scene; without a Scene view camera: active ones), `Selection` (the selected GameObjects and their
  children). `only` narrows the findings of every rule to GameObjects in it; a whole-scene relation
  (a seam, a duplicate) is reported when its finding's GameObject is in it. `only` combines with the
  existing `entity` scope (both narrow).
- **R5 Determinism.** Ids and order stay as S106 R129 states for the new rules; the same scene gives
  the same findings run after run.

### Functional: Presets

- **R6 The `.preset` asset.** YAML, a `.meta` sidecar GUID (`AssetType::Preset = 46`, assets folder):
  ```yaml
  preset:
    component: light          # the component key (reflect ComponentDesc::key)
    excluded: [intensity]     # property names (FieldDesc::name), default []
    values: { ... }           # the component's full encode (EntityClipboard::encodeComponent)
  ```
  An unknown key is kept on save; a missing `excluded` is `[]`. A file naming an unknown component
  reads as an error naming it.
- **R7 References.** Asset references in `values` stay as the encode writes them (GUID with path hint),
  so a moved asset still resolves. Scene object references are dropped on save: every field the
  reflection tables give the kind Entity or EntityReference, or an array of them, at any depth of
  structs and arrays of structs (a particle system's collision planes), is removed from `values`, and
  every Script property of type EntityReference or a List of them has its value removed; applying
  keeps the target's own value for every dropped field.
- **R8 Saving.** Saving a preset from a GameObject's component writes a new file (or overwrites the
  named one) as one undo step of the project history (`WriteFilesCmd`); a preset of a component a
  Paste Component Values could not take (`PrefabComponent`) is refused with the reason. A Model preset
  applies through Paste Component Values' Model path (its file and import flags; an excluded
  `filename` keeps each GameObject's file).
- **R9 Applying.** Applying a preset to GameObjects overwrites their component of its type with its
  values except its excluded properties and the caller's extra exclusions (those keep each target's
  value), as one undo step on the scene history named "Apply Preset <name> (<objects>)"
  (`ComponentValuesCmd` with kept keys). A target without that component fails, naming the preset's
  component type and the GameObject. Applying to a prefab instance records overrides as Paste
  Component Values does.
- **R10 Preset Manager.** Project Settings > Preset Manager lists default presets: rows of component
  type, preset (by GUID, path hint) and an optional filter (a glob with `*` and `?` over the
  GameObject's name, case-insensitive; empty matches all). `project.yaml` `presetManager:` holds
  `[{component, preset: {guid, path}, filter}]`; absent means none.
- **R11 Defaults on add.** When the Inspector's Add Component (and the Component menu), `add_component`,
  GameObject > Create (the Hierarchy and main menus) or `create_entity` (its type and its
  `components`) adds a component, the first Preset Manager row of that component type whose filter
  matches the GameObject's name is applied in the same undo step (`AddComponentCmd` and
  `CreateEntityCmd` carry the preset's values: undo removes the component, redo adds it with the
  same values). A creation's own settings win (a Point Light stays a point light: the properties it
  set away from their defaults are left out of the apply); `values` passed to `add_component` or
  `create_entity` apply after it. A default whose file is missing or of another type is skipped with
  one Console warning per row and project. Paste Component As New carries the copied values and
  applies no default; internal adds (importers, other tools' commands) apply none.

### Functional: Check Build Content in Play

- **R12 When it is on.** At Play start the check is on when the project's Asset Stripping is Referenced
  Only, or Exclude From Build has a glob, or the active Build Profile excludes paths or labels.
  Otherwise nothing is set up and no hook does more than one relaxed atomic load per file open.
- **R13 The plan.** The check asks `AssetStrippingPlan` (the exporter's) for each loaded asset's
  `leftOutReason`, then the active Build Profile's `BuildContentFilter` (`"profile: <name> (<why>)"`).
  The plan is cached by a key of the dependency index version, the asset database version, the
  in-memory edges of unsaved documents (a hash), the size and time of the sources the plan reads
  from disk (Lua, C++, JSON, project.yaml), the stripping settings, the scenes in build and the
  active profile's revision; a Play start with an unchanged key reuses it. An unsaved scene in the
  build is planned from memory and never cached.
- **R14 What is checked.** Every file the game reads while it plays: a synchronous open (`File::open`)
  or an asynchronous read request (`AssetIOService::submitRead`) made on a thread inside the game's
  frame (drawn or not: a hidden window and `play {render: false}` run frames without drawing), its
  input callbacks, `eval_lua` while playing, or Play's startup (`StrippedAssets::GameScope`), and the cached loads of the texture, sound
  and model pools (a pool hit is a load the build must serve too). Reads the editor makes for its own
  windows are outside the scope and are not checked.
- **R15 The warning.** The first load of each left-out path in a Play session logs one Console warning:
  `Check Build Content: <asset path> is not in builds (<reason>)` with the Lua traceback of the load
  when Lua code made it (else "loaded by the engine"), the scene that played, and the setting to
  change (`Always Include`, or the Exclude From Build glob, or the profile).
- **R16 Add to Always Include.** The warning's Console row menu and details pane offer **Add to Always
  Include** for an `unreferenced` row: one `AssetStrippingSettingsCmd` step "Always Include in Build"
  on the project history adding the project-relative path. Excluded rows offer **Show Exclude From
  Build** (opens Project Settings > Player > Build) instead.
- **R17 The session's list.** The session keeps every left-out load: `{path, reason, scene,
  traceback}`, in first-load order, at most 500 (the count keeps counting). It is reset at Play start and
  kept after Stop until the next Play.

### Agent UX (MCP)

- **R18 `check_level` in core.** Group `core`; description names fixing and scopes; new parameters
  `only` (`scene|visible|selection`, default `scene`), `epsilon` (number, default 0.001), `fix`
  (array of strings), `output` (boolean); `rules` lists the new rule ids. Each listed finding gains
  `fixable` and, when not fixable, `cant_fix`. With `fix`: `fix_plan` (`[{id, action}]`),
  `not_fixable` (`[{id, reason}]`) and, with `output`, `applied: {undo_step, fixed}` and the check
  after. `next` names `fix: ["all"]` when anything is fixable and the worst unfixable finding
  otherwise. `output` while playing fails with "stop play first". The tool's budget exception rises to
  its measured size; core gives up at least as many characters elsewhere (`core_trades`).
- **R19 `copy_component {save_preset, exclude}`.** `save_preset` (a path ending `.preset`, relative to
  the assets folder or the project) saves the component as a preset instead of copying it; `exclude`
  (property names) is stored in it. Result: `preset {path, guid, component, excluded}`; an unknown
  property name fails listing the component's properties.
- **R20 `paste_component {preset, exclude}`.** `preset` applies a preset (R9) instead of the clipboard;
  `exclude` adds exclusions to a preset or a clipboard paste. A type mismatch fails with "<path> is a
  <Component> preset: \"<GameObject>\" has no <Component> (add_component first, or pick a <their
  types> preset)". Result: `component`, `changed` (property names whose value changed), `undo`.
- **R21 Preset Manager key.** `get_project_settings`/`set_project_settings` key `editor.preset_manager`
  (type list): `[{component, preset, filter}]` with `preset` a path; set validates each row (known
  component, readable preset of that type, valid filter) and names the bad row.
- **R22 Play loads.** The `play` stop result carries `content_loads` (the session's list, at most 50
  rows, `content_loads_count`) when the check ran; `get_build_report {play_loads: true}` returns the
  last session's list (all rows, R17's cap) without needing an export report, and fails with "No Play
  session checked build content: it runs only when the project strips assets (player.asset_stripping
  referenced_only or player.exclude_from_build); play the game first" otherwise. Each row is `{path,
  reason, scene, traceback}`; `next` names `set_project_settings {"values":
  {"player.always_include": [...current..., "<path>"]}}` for unreferenced rows and the exclude glob or
  profile for the others.

### Editor UX (human)

- **R23 Scene Check window.** Window > General > Scene Check: a toolbar with Check (F5 when focused),
  the scope (Scene, Visible Only, Selection Only), a Rules filter (with Empty Objects opt-in) and the
  verdict; a list grouped by rule, each row showing status, the GameObject, the message and a state
  (Fix / Can't Fix with its reason as tooltip / Fixed); **Fix** on a row, **Fix All of Kind** on a
  group, **Fix All**; double-click selects the GameObject and frames it in the Scene view; the list
  checks again after each fix. Every fix is one undo step (R3).
- **R24 Inspector.** The Level, Level World and Grid Inspectors' **Check Level** opens the Scene Check
  window scoped to that GameObject (its `entity`), instead of writing the Console. Every component
  header gets a **Presets** button (slider icon) opening a popup: the project's presets of that
  component type (select applies, R9), **Save Current To...** (a file name field; saves under
  `assets/Presets/`), and **Add to Default** of the selected preset. The `.preset` Inspector shows the
  component type, each property with an Include checkbox and its value (numbers, vectors, flags and
  texts edit in place; each change is one undo step rewriting the file), **Apply To...** and
  **Update From...** (pickers over the open scene's GameObjects with that component) and **Set as
  Default**; Project window
  Create > Preset is not offered (a preset is saved from a component).
- **R25 Preset Manager page.** A table with Component, Preset (an asset field filtered to presets of
  that component) and Filter, add and remove rows; each change is one undo step of the project
  history (`PresetManagerCmd`, which keeps both row lists whole so undo and redo need no preset file).
- **R26 Console.** R15's warnings and R16's actions; the details pane shows the traceback.

### Platform & backends

- **R27** Editor-only on all three: the editor runs on Linux, Windows and macOS with every graphics
  backend it supports; nothing reaches a player. The engine hook (R14) compiles into players and costs
  one relaxed atomic load per file open while unset (players never set it). No GPU feature is used.

### Performance

- **R28** Scene Check of a 5,000-GameObject scene (50 of them stacked copies) with every default rule:
  at most 100 ms on the build server (desktop), measured by a unit test reporting through
  `perfSlack()`. Each copy found costs a comparison of all its components' values (a quarter of the
  scene stacked took about 0.6 s in the slot runs). `stacked_duplicates`
  buckets by parent, component set and quantised position, so it is linear in GameObjects.
- **R29** Play's start only installs the check (at most 2 ms). The key, and the plan when the key
  changed, are prepared on the main thread in slices of `kSliceMs` (2 ms) per editor frame; a slice
  ends after the unit of work that crossed it. Loads made meanwhile are kept with their Lua stack and
  checked once the plan is ready; Stop finishes a preparation still running, so the session's list
  is whole. A start whose key holds keeps every frame within one slice plus one unit; a first start
  keeps every frame under 16 ms. Measured by the opt-in `PlayContentCheckBench.DISABLED_LargeProjectStarts` (20,000
  textures, 2,000 Lua scripts, 200 JSON files) on a 16-vCPU build box: start 0.1 ms; first start 446
  to 459 frames of at most 4.3 to 6.7 ms (about 1 s of slices); cached start 13 frames of at most
  2.3 ms (26 ms in all). Before the slices, the same project spent 990 ms (first) and 29 ms (cached)
  inside Play's start.
- **R30** While the check is on, a file open pays a path normalisation, one hash lookup in the
  session's seen-set and, on a first sight, the plan's lookup; with the check off, one atomic load.
- **R31** Presets and Scene Check cost nothing until used: no per-frame work; the Inspector's
  Presets button draws one small button per component header, its popup lists presets from the asset
  database only while open.

### Data & compatibility

- **R32** Old projects load unchanged: `presetManager` absent means no defaults; no scene or asset
  format changes; `.preset` is a new asset type. No version bump, no migration.
- **R33** `.preset` files are editor-only: no export copies them (either stripping mode), and their
  references are not roots of the Referenced Only closure.
- **R34** The dependency index reads a preset's asset references (so Find References and the missing
  asset tracker see them).

## 6. Design constraints & decisions

- **D1 One check, two names.** The rules stay in `editor/tilemap/LevelCheck.*` (`levelcheck::`); the
  window is the Scene Check, the tool keeps `check_level` (renaming would break S106's callers and the
  CLI). Fix planning lives beside the rules (`levelcheck::planFixes`, `levelcheck::applyFixes`) so the
  window and the tool share it:
  ```cpp
  struct FixAction { std::string id; std::string action; };          // "Delete \"Crate (1)\""
  struct FixPlan { std::vector<FixAction> fixes; std::vector<std::pair<std::string, std::string>> notFixable;
                   std::vector<std::string> unknown; };
  FixPlan planFixes(const Result& result, const std::vector<std::string>& selectors);
  // one undo step on the scene's history; false with error (nothing changed)
  bool applyFixes(Project* project, uint32_t sceneId, const Result& result, const FixPlan& plan,
                  std::string& stepName, std::string& error);
  ```
- **D2 Duplicate definition.** Same parent, the same subtree (the same components, children that
  match one by one in hierarchy order, recursively; a childless Transform-only GameObject is no
  candidate), equal values of every component but the Transform (field by field through the
  reflection table, leaving out runtime and computed fields; the encode for a component with a codec
  of its own), and Transform within `epsilon`. Names are not
  compared ("Crate" and "Crate (1)" are duplicates). The later one in hierarchy order is the copy.
- **D3 Visible Only** uses the Scene view camera of that scene (`SceneRender::getCamera()`), bounds from
  `SceneRender::getEntitiesAABB`, a conservative clip-space test of the eight corners.
- **D4 Preset files** are written with `ProjectFileWrites::writeUndoable` (undoable, atomic) and read
  with yaml-cpp. The component encode is `EntityClipboard::encodeComponent`; apply is
  `ComponentValuesCmd` given a `ComponentClip` built from the preset and a list of kept keys (the
  YAML keys of the excluded fields), so Paste Component Values' structure rules apply unchanged.
- **D5 Defaults on add** ride on `AddComponentCmd` (`setPresetValue`): it applies the resolved encode
  right after adding, on first execute and on redo, so there is no second command and no separate
  undo. `PresetManager::defaultFor(project, scene, entity, type)` resolves the row.
- **D6 First match wins** in the Preset Manager (rows in list order), Unity's filter idea without its
  per-importer forms.
- **D7 Engine hook.** `StrippedAssets` gains a play check: `setCheck(std::shared_ptr<const Checker>)`
  where `Checker::reason(assetRelativePath)` answers the plan, a thread-local `GameScope` RAII guard,
  and `noteLoad(path)` called from `File::open` (success), `AssetIOService::submitRead` and the
  texture, sound and model pools' cache hits; a hit calls the checker's `onLeftOut` once per path.
  The editor implements `Checker` (`editor/export/PlayContentCheck.*`) holding the cached plan, the
  profile filter, the session list and the Lua traceback capture (main thread only, `luaL_traceback`
  on the engine's state when a Lua frame is active).
- **D8 Scope guard placement.** `GameScope` wraps the editor's Play frames (`Engine::systemDraw` in
  `App`'s play paths), `Project::runPlayStartup` and the main-thread task of Play's startup that runs
  the scripts' init. An agent's `eval_lua` while a session plays runs
  game code too and sets the scope around its chunk.
- **D9 MCP schemas** (lean; the handlers validate):
  ```
  check_level: scene, entity, rules[], only: scene|visible|selection, epsilon, fix[], output,
               movement{mode, jump_height, jump_distance}, start, targets
  copy_component: scene, entity, component, save_preset, exclude[]
  paste_component: scene, entity, entities, as_new, preset, exclude[]
  get_build_report: report, compare_to, referenced_by[], play_loads
  ```

## 7. Acceptance criteria

| AC | Requirement | Check |
|---|---|---|
| AC1 | R1, R5 | `editor/tests/tilemap/LevelCheckTest.cpp`: `SceneCheck.StackedDuplicatesFlagTheLaterCopy`, `SceneCheck.DuplicatesCompareWholeSubtrees`, `SceneCheck.ZeroScaleNeedsSomethingToDraw`, `SceneCheck.EmptyObjectsOnlyWhenNamed`, `SceneCheck.EmptyObjectsSeeReferencesInLists`, `SceneCheck.MissingAssetPerGameObject` |
| AC2 | R2, R3 | `LevelCheckTest.cpp`: `SceneCheck.FixAllIsOneUndoStep` (fix, undo restores every change, redo), `SceneCheck.UndoRestoresTheExactScene`, `SceneCheck.ReferencedCopyIsNotFixable`, `SceneCheck.PrefabMemberCopyIsNotFixable`, `SceneCheck.FixByRuleAndById`, `SceneCheck.UnknownFixIdNamesTheIds` |
| AC3 | R4 | `LevelCheckTest.cpp`: `SceneCheck.SelectionOnlyNarrowsFindings`, `SceneCheck.VisibleOnlySkipsInactiveAndOffscreen` (inactive); `test_check_level.py::test_scene_check_fixes_in_one_undo_step` (a GameObject outside the Scene view's camera) |
| AC4 | R18 | `tools/mcp/tests/test_check_level.py` (extended): listed without `tool_groups`; a duplicate, a zero scale and a dead reference found; `fix: ["all"]` previews with nothing changed; `output: true` fixes them in one undo step (`undo` restores); `only: "selection"`; unknown id error; `test_tool_budget.py` passes with the `core_trades` entry |
| AC5 | R23, R24 | `editor/tests/tilemap/LevelCheckTest.cpp`: `SceneCheck.WindowFixAllOfKindFixesOnlyThatRule`, `SceneCheck.WindowOpenForEntityScopesTheCheck`; `tools/mcp/tests/test_level_editor.py::test_inspector_check_level` (Check Level opens the window scoped, a double-click selects and frames); a screenshot of the window from an editor on a scratch project (evidence) |
| AC6 | R6, R7, R8 | `editor/tests/preset/PresetTest.cpp`: `PresetTest.RoundTripKeepsUnknownKeys`, `PresetTest.SaveDropsSceneReferencesKeepsAssetGuids`, `PresetTest.SaveDropsReferenceListsApplyKeepsTheTargets`, `PresetTest.ModelPresetApplies`, `PresetTest.SaveIsOneUndoStep`, `PresetTest.UnknownComponentIsAnError` |
| AC7 | R9 | `PresetTest.cpp`: `PresetTest.ApplyKeepsExcludedProperties`, `PresetTest.ApplyIsOneUndoStep`, `PresetTest.ApplyToWrongTypeNamesThePresetType` |
| AC8 | R10, R11 | `PresetTest.cpp`: `PresetTest.DefaultAppliesOnAddWithFilter` (undo removes, redo re-adds with values), `PresetTest.MissingDefaultWarnsAndAddsPlain`, `PresetTest.DefaultAppliesOnCreate` |
| AC9 | R19, R20, R21 | `tools/mcp/tests/test_scene.py::test_component_presets` (CI): save a Light preset with `exclude`, apply with `paste_component {preset}` to two lights (one undo), mismatch error text names "Light preset", `set_project_settings editor.preset_manager` then `add_component` gets the preset values |
| AC10 | R24, R25 | `PresetTest.cpp`: `PresetTest.IncludeToggleRewritesFileWithUndo`, `PresetTest.PresetManagerRowEditIsUndoable`, `PresetTest.PresetManagerUndoSurvivesADeletedPreset`; screenshots of the Presets popup, the preset Inspector and the Preset Manager page |
| AC11 | R33, R34 | `PresetTest.cpp`: `PresetTest.PresetsNeverShipAndTheirReferencesAreIndexed`; `AssetStrippingTest.cpp`: `AssetStrippingPresetTest.PresetReferencesAreNoRoots` |
| AC12 | R12, R14, R27, R30 | `engine/tests/core/io/StrippedAssetsTest.cpp`: `StrippedAssets.PlayCheckReportsOncePerPathInScope`, `StrippedAssets.PlayCheckIgnoresReadsOutsideTheScope`, `StrippedAssets.NoCheckNoReport` |
| AC13 | R13, R29 | `editor/tests/export/PlayContentCheckTest.cpp`: `PlayContentCheckTest.PlanIsReusedWhileTheKeyHolds`, `PlayContentCheckTest.KeyChangesWithSettingsAndIndex`, `PlayContentCheckTest.OffWhenNothingIsStripped`, `PlayContentCheckTest.ProfileExclusionsAreChecked`, `PlayContentCheckTest.CachedStartIsCheap` (perfSlack, 2 ms), `PlayContentCheckTest.LoadsWhilePreparingAreCheckedWhenReady`, `PlayContentCheckTest.StopFinishesThePreparation`, `PlayContentCheckBench.DISABLED_LargeProjectStarts` (opt-in, perfSlack) |
| AC14 | R15, R16, R17, R26 | `PlayContentCheckTest.cpp`: `PlayContentCheckTest.WarningNamesReasonAndTraceback`, `PlayContentCheckTest.AddToAlwaysIncludeIsOneUndoStep`, `PlayContentCheckTest.ListCapsAt500` |
| AC15 | R22 | `tools/mcp/tests/test_asset_stripping.py` (extended): Referenced Only, a script loading `"textures/computed_" .. n .. ".png"` in Play; the stop result's `content_loads` names it with reason `unreferenced` and a traceback naming the script; `get_build_report {play_loads: true}` returns it with `next` naming `player.always_include`; after adding it, a second Play reports none; under Ship All without exclusions the stop result has no `content_loads`; `test_play_checks_frames_run_without_drawing` (a load in `update` with `render: false`) |
| AC16 | R28 | `LevelCheckTest.cpp`: `SceneCheck.FiveThousandObjectsUnderBudget` (perfSlack, 100 ms) |
| AC17 | R32 | `PresetTest.cpp`: `PresetTest.ProjectWithoutPresetManagerLoads`; the existing project load tests stay green |
| AC18 | MCP text | `tools/mcp/eval/cases.py`: cases for `check_level` fix, `paste_component` preset, `get_build_report` play_loads (run per `tools/mcp/eval/README.md` or reported not run) |

## 8. Dependencies & conflicts

- Builds on S106 (check_level), S42 (fix pattern), S04 (index, tracker), S98 (stripping), Build
  Profiles, build-size-tools (get_build_report).
- Merge hotspots: `editor/mcp/tools/ComponentTools.cpp`, `editor/window/InspectorWindow.cpp`,
  `editor/App.cpp` (menu, windows), `editor/shortcuts/DefaultCommands.cpp` (and the generated
  `docs/editor/keyboard-shortcuts.md`), `editor/settings/SettingsRows.cpp`,
  `editor/window/dialog/ProjectSettingsWindow.cpp`, `editor/Project.h/.cpp`, `tools/mcp/budget.json`,
  `docs/mcp/TOOLS.md` (regenerated), `editor/asset/AssetTypes.*`, `engine/core/io/File.cpp`.

## 9. Risks & defaults

- **A fixer deleting an intended stack.** Default: duplicates are only WARN, the fix is explicit, the
  comparison is strict (D2) and `epsilon` is tunable; undo restores.
- **Pool hits from an earlier session.** A texture still pooled from the last Play is not reread: R14's
  pool-hit notes cover the texture, sound and model pools; other caches (fonts, UI documents) are
  reread per load or noted by `File::open`. Default: those three pools.
- **Loads on worker threads the game did not submit through the I/O service** are outside the scope
  (R14). None are known today; a future loader that reads on its own thread must note its loads.
- **FBX.** S98 REQ-12 already does not import an FBX the build leaves out at Play start, and its import
  lives outside the assets folder. Default: the check reports the paths the game opens; a left-out FBX
  shows as the failed model load S98 already gives, not as a check row.
- **Overrides of Asset Stripping in a Build Profile** (`player.asset_stripping` as a profile
  override): the check uses the project's settings plus the profile's content exclusions; a profile
  that overrides the mode is reported at Play start in one Console line saying the check uses the
  project's mode. Default: project mode.
- **Core budget.** Moving `check_level` (about 1,100 characters with its new parameters) into core
  needs the same characters cut from other core tools; done by shortening descriptions without
  losing a rule an eval case needs.

## Deviations

- **Test files.** The Scene Check window's tests sit in `LevelCheckTest.cpp` (its fixture builds the scenes they need)
  and the preset UI's in `PresetTest.cpp`, rather than new files under `editor/tests/window/` (AGENTS.md: extend an
  existing test file first). The window and Inspector code they drive is the same.
- **R24 (preset Inspector).** Apply To... and Update From... pick a GameObject of the open scene rather than act on the
  selection: selecting a GameObject shows its own Inspector instead of the preset's. Values edit in place for numbers,
  vectors, flags and texts; nested values come from a GameObject (Update From...).
- **R11 (Paste Component As New).** It carries the copied values, so it applies no default preset.
- **R13 (key).** The plan reads Lua, C++ and JSON sources and project.yaml from disk, which the index version does not
  follow; their size and time are part of the key, as is the asset database version.
