# Scene Check, Presets and Check Build Content in Play

Three editor tools that catch authoring mistakes before a build (spec:
[scene-check-presets-build-content](../specs/scene-check-presets-build-content.md)). None of them
changes what a built game does.

## Scene Check

**Window > General > Scene Check** checks the selected scene. **Check** (F5 while the window has
focus) runs it again.

- **Scope**: Scene (every GameObject), Visible Only (active GameObjects the Scene view's camera
  sees), Selection Only (the selected GameObjects and their children).
- **Rules**: dead and unset script references, script fields out of range, a missing asset per
  GameObject, stacked duplicates (a later copy with the same components, values, children and
  transform),
  a zero scale on something that draws, collides or has children, and the tilemap and level rules
  (bounds, coverage, collision, seams, limits). **Empty Objects** (a childless GameObject with only
  a Transform that nothing references) runs only when ticked in Rules.
- Each finding shows **Fix** when the check can fix it (a dead reference cleared, a number clamped,
  a later copy or empty object deleted, a zero scale axis set to 1), else **Can't Fix** with what
  to do in its tooltip: a copy something references, or one inside a prefab instance, is never
  deleted by a fix. **Fix All of Kind** fixes every finding of a rule, **Fix All** every
  fixable finding. Each is one undo step; fixed findings show as **Fixed** until the next Check.
- **Double-click** a finding to select its GameObject and frame it (or its cells) in the Scene
  view.

The **Check Level** button of a Level, Level World or Grid opens the window on that GameObject;
the scope button in the toolbar goes back to the whole scene. Agents use `check_level` (`fix`,
then `output: true`); see `jasper://docs/tilemaps`.

## Presets

A **Preset** (`.preset`) holds one component's values and the properties it leaves alone.

- The **Presets** button (slider icon) of every component header lists the project's presets of
  that component: a click applies one to the selected GameObjects as one undo step. **Save
  Current To...** saves the component's values as `Presets/<name>.preset`. The star adds a preset
  to the Preset Manager.
- A preset keeps asset references (by GUID, so a moved asset still resolves); references to
  GameObjects of a scene are left out, and applying keeps each GameObject's own.
- Select a `.preset` in the Project window to see its component and its properties: untick
  **Include** to leave a property alone when it applies (one undo step). **Apply To...** applies it
  to a GameObject of the open scene, **Update From...** takes a GameObject's values, **Set as
  Default** adds it to the Preset Manager.
- **Project Settings > Preset Manager** lists default presets: a component type's first row whose
  **Filter** (a name glob, `*` and `?`, empty for all) matches the GameObject applies when Add
  Component, GameObject > Create or an agent adds that component, in the same undo step; what the
  created GameObject's type sets itself (a Point Light's type) stays.
- Presets are editor-only: no build ships them, nor what they reference. A Prefab link cannot be a preset; a Model
  preset sets its file and import flags (exclude **Filename** to keep each GameObject's file).

## Check Build Content in Play

When a project strips assets from builds (Asset Stripping: Referenced Only, an Exclude From Build
glob, or the active Build Profile's exclusions), Play uses the plan an export would and warns the
moment the game loads a file a build would leave out:

    Check Build Content: assets/levels/level2.png is not in builds (unreferenced): change Always
    Include (player.always_include: add it). Scene "Main"; loaded by Lua: <traceback>

One warning per file per Play. The warning's Console menu and details pane offer **Add to Always
Include** (one undo step) for a file stripping leaves out, and **Show Exclude From Build** for an
excluded one. The plan is kept while the project's references, sources and settings stay the same,
so Play starts as fast as before; a project that ships everything and excludes nothing pays
nothing. Agents read the list from the `play` stop result (`content_loads`) and from
`get_build_report {play_loads: true}`.
