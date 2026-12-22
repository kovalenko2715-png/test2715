# Scripting workflow: hot reload, script status, editor scripts, numeric fields, click-to-source

This page covers how scripts behave while you work: list properties and Data Assets, what happens
when you save a script during Play, the script status badge, menus written as editor scripts, maths in number fields, and
jumping from a Console line to the source. The Lua API itself is in
[mcp/guide/lua-api.md](mcp/guide/lua-api.md). C++ scripts are in
[mcp/guide/cpp-scripting.md](mcp/guide/cpp-scripting.md).

## Attaching scripts and their Inspector fields

The Script component's **Add Script** lists the project's scripts: the Lua modules in the Lua
directory and the C++ script classes of the script directories (a C++ subclass of an engine class,
such as `Mesh`, only on GameObjects of that class). Type to filter, pick one, or use **New
Script...** / **Browse...**. Add Component lists them in its Scripts category and its search, as
Unity does, and a script file dragged from the Project window onto the Inspector or onto a
GameObject in the Hierarchy is attached to it. Each is one undo step; a GameObject that already
has the script keeps its entry. A Lua entry's name is its file name (the edit popup shows it as
Module, read-only).

The fields an entry shows are what its file declares:

- a saved Lua file without a `properties` table has none (its old fields go);
- while you edit the file in the code editor, the fields follow the buffer, but a buffer without
  a `properties` table keeps them until you save (cutting the table to paste it elsewhere loses no
  value); a buffer that does not load or run changes nothing;
- a scene or a Prefab Mode stage you open shows the fields its scripts declare now, also when they
  changed while it was closed; that refresh does not mark the scene modified (the next save writes
  it). Each file runs once per refresh, however many GameObjects use it;
- a prefab takes the fields its scripts declare now when it is read and when a script changes, so
  an instance made from it has them, and `set_script_properties` refreshes a GameObject's fields
  first;
- in a running game (a scene loaded with `SceneManager.loadScene` or `Transition.loadScene`, an
  exported build), a declared property the stored scene lacks starts at its declared default.

When a script's code changes a property's default, Project Settings > Scripting > **Changed
Property Defaults** (`scripting.changed_property_defaults`) decides what happens to the values the
scenes and prefabs store:

- **Keep Stored Values** (`keep`): every stored value stays as it is, as in Unity; only a property
  added, or one whose type changed, takes the default. Projects created now use it.
- **Follow New Default** (`follow`): a stored value equal to the old default takes the new one (the
  next save writes it), and the Console lists each change by scene, script and property with the
  number of GameObjects. A project file without the setting (made before it) follows.

The setting is one undo step in the window and saved in `project.yaml` (`changedPropertyDefaults`).

Project Settings > Scripting > **Shared Script Modules** (`scripting.shared_script_modules`) decides
how often an attached script's file runs. Off (every project, unless turned on): each attached
instance runs the file for itself, so a file-level `local hp = 100` is each enemy's own, and
`require` of that file runs it once more as a separate copy (the Console warns once per Play when a
file is both attached and required). On: the file runs once per Play or game;
its file-level locals and its class table's own fields are shared by every instance and every
`require` caller (`require("enemies.Enemy")` returns the class the instances use), while each
instance's `self` fields stay its own. A table-valued class field (`Enemy.cache = {}`) is then one
table for all. The setting is one undo step, saved in `project.yaml` (`sharedScriptModules: true`), and
reaches exported games.

## Lists and Data Assets

A property `type = "list", of = <type>` is Unity's `List<T>`: the Inspector shows its size and one row
per element, with Add (+, a copy of the last), the arrows to reorder and Remove (x); each change is one
undo step. In Lua the field is an array (an unassigned reference in it is `false`, so `#list` stays its
length).

Data Assets are Unity's ScriptableObjects:

- **The class.** A Lua module in the Lua folder whose first lines hold `---@dataasset`. Its
  `properties` (any type but GameObject references) are the fields, its functions the methods of every
  asset. It is never attached to a GameObject.
- **The asset.** Assets > Create > Data Asset > <class> (also the Project window's Create menu) makes
  `New <class>.dataasset` in the assets folder with the class's defaults. It is JSON
  (`{version: 1, class, values}`) with its GUID in its `.meta`, so moving or renaming it keeps every
  reference.
- **The Inspector.** Selecting one shows its fields; every edit is one undo step (a drag one step).
  A value whose field the class no longer has (renamed) stays in the file and is listed, with
  **Remove Unknown Values**.
- **Using one.** A script property typed with the class name (`type = "ItemData"`, or a list of them)
  takes assets of that class: drag one from the Project window or pick it. In Play the script gets the
  asset's table, the same table for every user in the run; `DataAsset.load`, `loadAll` and `create`
  (lua-api 2.4.3) reach them from code. Nothing a game changes is written back.
- **Agents.** MCP `edit_data_asset` (group `scripting`) lists classes, creates, reads and sets values;
  `get_asset_info` shows a file's class and values.
- **Builds.** Every `.dataasset` ships with its references at their current paths, with an index of
  the classes for `loadAll`; a class that is an editor script, or a missing class, is warned about.

## Property attributes, enums and gizmo hints

Besides `name`, `displayName`, `type`, `default`, `of` and `assetType`, an entry of a script's or a
data class's `properties` takes these keys. Each is optional:

| Key | Takes | Applies to | In the Inspector |
|---|---|---|---|
| `min`, `max` | numbers | `int`, `float` and lists of them | a slider when both are set, else a drag that stops at the bound |
| `step` | a number above 0 | `int`, `float` | the drag's increment |
| `tooltip` | a string | any | shown while the label is hovered |
| `header` | a string | any | a bold section title above the property |
| `multiline` | `true` | `string` | a box of several lines |
| `required` | `true` | GameObject references, prefabs, assets, lists of them | an error mark while the value is None (or the list is empty) |
| `options` / `enum` | a list / a module | `type = "enum"`, `of = "enum"` | a dropdown of the names |
| `gizmo`, `unit` | a hint name, `"cells"` | see below | drawn in the Scene view |

```lua run
local Enemy = {
    properties = {
        {name = "speed", type = "float", default = 2, min = 0, max = 10, step = 0.5, tooltip = "Cells per second"},
        {name = "kind", type = "enum", options = {"Grunt", "Archer"}, header = "Behaviour"},
        {name = "drops", type = "list", of = "enum", options = {"Key", "Coin"}},
        {name = "note", type = "string", multiline = true},
        {name = "sight", type = "float", default = 4, gizmo = "radius", unit = "cells"},
        {name = "patrol", type = "list", of = "vec2", gizmo = "path"},
        {name = "door", type = "entity", required = true, gizmo = "link"},
    }
}

function Enemy:init()
    -- an enum value is its name, a string
    if self.kind == "Archer" then
        self.speed = self.speed / 2
    end
end

return Enemy
```

- **Ranges.** An edit is clamped to `min` and `max` (the Inspector and MCP alike). A value stored outside
  the range, written before the range was declared or by hand, is kept as it is and flagged until changed.
  A number without a `default` starts at the nearest value of its range; a `default` outside it is an error
  in the script.
- **Enums.** `type = "enum"` stores the chosen name and gives it to Lua as that string. The names come
  from `options = {...}` or from `enum = "<module>"`: an enum module is a Lua file in the Lua folder whose
  first line is `---@enum` and which returns the list. `enum` names it by file name (`"EnemyKind"`, found
  as data classes are) or by its path in the Lua folder (`"enums/EnemyKind.lua"`). Each name is a string or
  a `{name = ..., color = ...}` table, the colour `"#RRGGBB"`, `"#RRGGBBAA"` or `{r, g, b[, a]}` from 0 to 1:

  ```lua
  ---@enum
  return {
      {name = "Key", color = "#FFCC00"},
      {name = "Coin", color = "#E0A030"},
      "Heart",
  }
  ```

  Without a `default` an enum takes its first name. A stored name the list no longer has (renamed or
  removed in the module) is kept, shown as invalid in the dropdown and flagged; choosing a name fixes it.
- **Gizmo hints.** `gizmo` tells the Scene view how to draw the value: `radius` (an int or float: a circle,
  in world units or, with `unit = "cells"`, cells of the nearest Grid), `area` (a vec2: a rectangle, `unit`
  as for radius), `points`, `path` or `loop` (a list of vec2 or vec3), `link` (a GameObject reference or a
  list of them: an arrow to each), `label` (a bool, number, string or enum: its value as text) and `tint` (a
  colour: the object's frame and gizmos take it). No game code runs to draw them.
- **Points are local.** The values of a `points`, `path` or `loop` property are positions relative to the
  GameObject, so they move with it.
- **Errors.** An unset `required` value, an enum name the list lacks and a number outside its range put a
  red mark on the Inspector row (hover it for the fix); no setting hides it. MCP `list_scripts` and
  `set_script_properties` report the same errors in each property's `issues`, and setting an enum to a name
  it lacks fails with `invalid_enum` and the names it takes.
- **Data Assets.** A data class's fields take the same keys. A game reads them too: a stored value that is
  out of range or an enum name the list lacks is kept and warned about when the asset loads.
- **Scenes.** None of these keys is stored in a scene: they are read from the script each time, so editing
  them changes no scene file. An enum value is stored as its name.

### Gizmo hints in the Scene view

The Scene view draws the hints of the selected GameObjects' scripts, and of every GameObject's while
**Gizmos > Field Gizmos** is on (a view setting saved with your workspace, per scene; MCP:
`set_scene_camera display: {"field_gizmos": true}`, read back in the result's `display`). With it off and
nothing selected nothing is read. The editor draws from the declared hint and the stored value: no game
code runs in Edit mode, and nothing is drawn in Play.

| Hint | Drawn |
|---|---|
| `radius` | a circle around the GameObject; `unit = "cells"` multiplies by the cell width of the nearest Grid (on the GameObject or its nearest parent with one), world units without one |
| `area` | a rectangle centred on the GameObject, the vec2 its width and height (`unit` as for `radius`, the cell's width and height) |
| `points` | a dot at each position |
| `path` | the positions joined in order, with a dot at each |
| `loop` | the same, closed |
| `link` | an arrow to each GameObject the reference (or each element of the list) holds; an unset element, a GameObject of another scene or one that no longer exists draws none |
| `label` | the value as text under the GameObject, one line per label |
| `tint` | the GameObject's frame in that colour, and every other hint of the GameObject takes it |

- **Planes.** A vec2 lies in the plane of the nearest Grid (XY, or XZ with v along -z), XY without one; a
  vec3 is an offset in 3D. Positions are offsets from the GameObject's position: its rotation and scale do
  not apply.
- **Errors.** A GameObject whose script has an unset `required` value, an enum name its list lacks or a
  number out of range gets a red mark wherever its gizmos are drawn, also when it declares no hint and
  whatever the other gizmo settings; hover it for the fixes.
- **Handles.** The selected GameObject's `points`, `path` and `loop` positions get square handles: drag one
  to move the position; it snaps to the centre of the nearest Grid's cell unless Ctrl is held, and Esc
  during the drag puts it back. Each drag is one undo step. Add and remove positions with the list's rows in
  the Inspector.
- **Pick in Scene.** The crosshair button of a GameObject reference in the Inspector (and of each element of
  a list of them) rings every GameObject of the scene the reference takes: any GameObject for
  `type = "entity"`, one carrying the script for a script's name, one of the engine class for a class name
  (`"Sprite"`, `"Camera"`). Click one to set it (one undo step), Esc or the button again to cancel.
- **Referenced By.** The Inspector lists, under a GameObject's components, every script property of the
  scene that references it; click a row to select that GameObject. Deleting a referenced GameObject sets
  those references to None and says how many in the Console; one undo brings back the GameObject and the
  references.

## Lua hot reload during Play

Save a `.lua` file while the game plays and its new code runs in the objects that are already
alive. You can save from the built-in code editor, from another editor (the file watcher sees
it), or with MCP `write_file`. Nothing restarts:

- Every live instance of the script keeps its table, its fields (`self.count`, references held
  by other scripts) and its identity. Only the functions are new.
- Functions you registered by name are registered again on the new code
  (`RegisterEngineEvent(self, "onUpdate")`, `RegisterEvent(self, ev, "onHit")`). Callbacks
  that were anonymous functions or timers created by the old code are dropped, because their
  code no longer exists. The Console line says how many.
- `init` does not run again. Define `onReload(info)` to rebuild what `init` derived:

  ```lua
  local Spinner = { properties = { { name = "speed", type = "float", default = 90 } } }

  function Spinner:init()
      self.angle = 0
      RegisterEngineEvent(self, "onUpdate")
  end

  function Spinner:onUpdate()
      self.angle = self.angle + self.speed * Engine.deltatime
  end

  -- runs once per live instance after a reload; info.path is the script file
  function Spinner:onReload(info)
      Log.print("Spinner reloaded from " .. info.path)
  end

  return Spinner
  ```

- `properties`: a property whose type did not change keeps its runtime value (an enum whose list
  changed keeps its name, flagged in the Inspector when the list lost it). An int that
  became a float (and other simple conversions) is converted. A property whose type changed
  in another way goes back to its default. A new property gets its default, and a removed one
  is cleared.
- Coroutines started with `self:startCoroutine` keep running, and the instance keeps
  `self.gameObject` and its other members.
- Modules loaded with `require` are updated in place, so code that holds the module table sees
  the new functions. Module-local variables (upvalues) start over, so keep state in fields.
  Callbacks and timers created by the module's old code stop, and its top level runs again, so
  what it starts there runs once. The Console line names the reloaded modules.
- **A broken file never stops the game.** The editor compiles and test-runs the new file in a
  separate Lua state first. If that fails, the old code keeps running and the Console shows
  `file:line: message (kept the old code)`. Fix the file and save again.

The Console logs each reload:
`[Script Reload] Reloaded Counter.lua (1 instance, ...; 0.4 ms, 160 ms after the save)`.
A save during a recording (the Recorder, MCP `record_game`, even one that waits for its end)
reloads in it the same way, at the frame the editor picks the change up.

**Preferences > Scripting > Script Changes While Playing** chooses what a save during Play does:

| Setting | What happens |
|---|---|
| Reload Scripts (default) | the swap described above |
| Reload After Stopping Play | nothing until Play stops (MCP `external_changes.deferred` says so) |
| Stop Play and Reload | Play stops and the change is picked up |

The editor's Plays share one Lua state, but each Play starts clean: the project's modules are
loaded again, and the globals the last Play set, changed or removed go back to what they were
before it. A global you set in edit mode (in the Console or with MCP `eval_lua`) is kept. After
Play stops, its globals stay readable until the next Play starts, and the Lua garbage of the Play
is collected at once.

## C++ scripts during Play (opt-in)

C++ scripts are rebuilt at every Play. To reload them while the game runs, turn on
**Preferences > Scripting > Reload C++ Scripts During Play** (off by default). When you save a
`.cpp`/`.h` of a C++ script, the script library is rebuilt in the background, the new library
is loaded next to the old one, and each script object is created again from the new code:

- DPROPERTY values keep their runtime values.
- Other state survives only if the script saves it. Override `saveReloadState` and
  `loadReloadState`, and check `ScriptBase::isReloading()` in the constructor to skip one-time
  setup:

  ```cpp
  void Mover::saveReloadState(ScriptReloadState& state) const { state.values["counter"] = counter; }
  void Mover::loadReloadState(const ScriptReloadState& state) {
      if (auto it = state.values.find("counter"); it != state.values.end()) counter = std::get<int>(it->second);
  }
  ```

- A compile error keeps the old library running. The badge shows "failed, using the last good
  build" and the errors link to their lines.
- Old libraries stay loaded until Play stops, because code from them may still be on the stack.
  A Play session keeps at most 16 of them, and the editor tells you when it is full.

### The toolchain fingerprint

A C++ script library must be built with a compiler and settings that match the editor:
standard library, its ABI, debug iterator level, NDEBUG, architecture, pointer size, and engine
version. Each library carries a small fingerprint. The editor reads it from the file
**before loading the library**, so no code from a mismatched library ever runs, and checks it
again after loading. If it does not match, the editor refuses the library and names each
field, for example `Refused script library: iteratorDebugLevel library=2 editor=0 (...)`.
A difference that is safe,
such as another minor compiler version, is only a warning. To downgrade every refusal to a
warning, at your own risk, set the environment variable `JASPER_FINGERPRINT=warn`.

## Script status badge

The toolbar badge to the right of the Play controls shows the scripts' state at a glance:

- **Lua:** ok, reloading, or error (a file kept its old code).
- **C++:** none, stale (a source changed since the last build), building (with progress when
  the build tool reports it), up to date, failed (using the last good build), or refused
  (fingerprint).
- **Editor C++:** the editor scripts' library (see below).

Hover the badge for a one-line summary. Click it for the per-language rows, the first errors
as links, and **Rebuild C++**, **Cancel Build** and **Show in Console**. When a new failure
happens, the Console comes to the front once. MCP `get_script_status` returns the same model, and
`editor_status.scripts` includes it.

## Editor scripts: your own menus, context items and toolbar buttons

Put a Lua file in a folder named `Editor` (any depth, any case) and annotate functions to
create menu items, like Unity's `[MenuItem]`:

```lua
local Tools = {}

---@menu Tools/Level/Raise Selected [priority=10] [shortcut=Ctrl+Shift+R]
function Tools.raiseSelected(ctx)
    for _, id in ipairs(ctx.selection) do
        local got = Editor.call("get_entity", { entity = id, components = { "transform" } })
        local p = got.data.components.transform.position
        Editor.call("set_transform", { entity = id, position = { p[1], p[2] + 1, p[3] } })
    end
end

---@validate raiseSelected
function Tools.canRaise(ctx)
    return #ctx.selection > 0
end

---@toolbar Snap [icon=magnet] [tooltip=Snap the selection to the grid]
function Tools.snap(ctx)
    Editor.log("snapping " .. #ctx.selection)
end

return Tools
```

- The editor finds items by **reading** the file. None of its code runs when the project opens
  or a menu is drawn. The code runs only when you click an item, or when a `---@validate`
  function runs as its menu opens. A validator has a 2 ms budget: one that is slower or fails
  leaves the item enabled and logs a warning.
- Paths follow Unity: `Tools/...` (or any other top-level name) goes in the main menu.
  `GameObject/...` also goes in the Hierarchy context menu, `Assets/...` in the Project
  window's context menu, `CONTEXT/<Component>/...` in that component's Inspector menu, and
  `SceneView/...` in the Scene view's right-click menu. `---@toolbar` makes a button in the
  toolbar's Tools strip. Icons are Font Awesome names.
- `ctx` holds `menuPath`, `selection` (entity ids), `scene`, `assets` (paths) and `component`.
  `Editor.call(tool, args)` runs any MCP tool and returns `{ok, text, data}`. A tool that
  finishes later takes a callback: `Editor.call(tool, args, function(result) ... end)`.
  `Editor.selection()`, `Editor.select(ids)`, `Editor.log(...)` and `print` (to the
  Console) are available too.
- **One click makes one undo step**, named after the item ("Raise Selected"), however many
  tools it called.
- Editor scripts run in their own Lua state with the math classes (Vector3...), not the game's
  API. They are never part of a game: exports leave them out and `require` refuses them. A
  file in an `Editor` folder without annotations is an ordinary runtime script.
- The stubs include `EditorScript.lua`, which gives the language server `Editor` and
  `EditorMenuContext`.

C++ items work the same way in `.cpp` files under an `Editor` folder:

```cpp
#include "script/EditorMenu.h"

JE_MENU_ITEM("Tools/Bake Lights", 100)
static void bakeLights(const jasperengine::EditorMenuContext& ctx) {
    ctx.log("baking");
    ctx.call("set_transform", R"({"entity": 3, "position": [0, 1, 0]})");
}
```

The item appears before anything is built. The first click builds the project's
editor-scripts library, checks its toolchain fingerprint and runs the item. The badge's
"Editor C++" row shows that build.

## Numbers: expressions and units in every numeric field

Any number field in the Inspector, and any ImGui number field in the editor, takes an
expression when you type into it (Ctrl+click or double-click a drag field):

| You type | Result |
|---|---|
| `2+2*3`, `2^3^2` (= 512), `sqrt(2)`, `sin(pi/2)`, `log(e)` | maths (tinyexpr; `^` is right-associative, `log` is natural) |
| `+=10`, `-=1`, `*=2`, `/=4` | relative to the current value |
| `-5` | an absolute value (a plain number is never relative) |
| `25cm`, `1.5ft`, `3in`, `2km` | on distance fields (stored in metres) |
| `90deg`, `pi rad`, `0.25turn` | on angle fields (stored in degrees) |
| `250ms`, `2min` | on time fields (stored in seconds) |
| `L(0, 10)` | a linear ramp over a multi-object selection: 0, 2.5, 5, 7.5, 10 for five objects |
| `R(1, 2)` | a random value per object, from a seed per edit |

With several objects selected, `+=` and the ramps apply to each object from the value it had.
Integer fields round the result. A unit on a field without units (`5cm` on a plain number) is
an error. Errors show as a tooltip at the position they were found, and the field keeps its
value. The field's tooltip lists the accepted suffixes. MCP `eval_expression` uses the
same evaluator.

## Console: jump to the source

Console lines that mention a source location link to it:

- Lua errors and tracebacks (`scripts/Player.lua:12:`, `[string "..."]:3:`), GCC/Clang
  (`file:line:col:`), MSVC (`file(line,col):`), CMake (`CMake Error at file:line`), glslang,
  HTML UI diagnostics, and asset paths.
- Double-click a row to open its first location in the project. The context menu has
  **Open file:line**, **Open in External Editor** and **Copy Location**. The details pane
  lists every location of a message (all the frames of a traceback).
- Build-tree paths (the generated copies the C++ build compiles) map back to your project
  files.

**Preferences > External Tools > External Script Editor** chooses where these open: the
built-in editor (default), VS Code, Visual Studio, Rider, CLion, Xcode, Sublime Text, Zed, the
system default application, or **Custom**. A custom command uses `{file}`, `{line}`,
`{column}` and `{project}`. Each placeholder fills one argument even when the path has spaces,
for example `myedit --goto "{file}:{line}" -p {project}`. MCP `code_editor open` opens the
built-in editor unless you pass `target: "preferred"`, and `read_console` entries carry
`locations` (`file`, `line`, `column`, `in_project`).

## Graph files (for tools that build on them)

`engine/core/graph` is a generic data model for node graphs: a JSON file of nodes, ports,
edges, variables and groups. It keeps keys it does not know, and its saves are deterministic,
so files diff cleanly. On top of the file it has per-kind versions with migrations, validation
codes (`type-mismatch`, `cycle`, `missing-required-input`, ...) and edit operations with
inverses for undo. Graph kinds (a material graph, an animation graph) register their node types
with `GraphRegistry`. MCP `list_graph_kinds`, `get_graph`, `validate_graph` and `edit_graph`
work on any kind. This spec ships no graph editor and no visual scripting.

A kind sets `strictParams` to have a misspelled parameter or node type and an out-of-range value
count as errors, each issue with a `suggestion` ("did you mean 'value'?"), so `edit_graph` refuses
them; other kinds keep them for a newer build. Loading never refuses a file for them. `edit_graph`
returns `added: [{op_index, id}]`, the id of each new node, edge and group, and an `addNode` with
its own id still gets its type's defaults. A kind's `fileExtension` is enough for its files to be
text for `read_file` and `write_file`, and tracked: another program's edit reports its problems in
`external_changes`; `write_file` and `edit_graph` refuse a file whose `kind` is not its extension's.
An open window or a pool reacts to `edit_graph` and undoable graph edits with
`GraphEditCmd::addChangeListener`, called on execute and on undo, and to a file written any other way
through `HotReloadService`, kind `graph`.

## Navigation agents in scripts

A `NavMeshAgent`'s path is planned by its crowd, over several fixed ticks, and its state is read
from the crowd's corridor ([navigation.md](navigation.md#agents) has the details):

- `pathPending` is true while the crowd plans; `pathStatus` is then `Complete` when the path
  reaches the destination and `Partial` when none does. A path longer than the corridor's 256
  polygons is `Complete`: the crowd extends the corridor as the agent walks, even with
  `autoRepath` off.
- `remainingDistance` follows the corridor; past a truncated corridor's end it adds the straight
  line to the destination (a lower bound).
- `onDestinationReached` fires once, within `stoppingDistance` of the destination, and never at the
  end of a `Partial` path; `onPathFailed` fires once per destination when the path is `Partial`
  or cannot be planned.

```lua
local Guard = {}
function Guard:init()
    self.agent = NavMeshAgent(self.scene, self.entity)
    self.agent.onDestinationReached = function(agent) print("at the post") end
    self.agent.onPathFailed = function(agent)
        if agent.pathStatus == NavMeshPathStatus.Partial then
            print("cannot reach it; " .. agent.remainingDistance .. " m to the nearest point")
        end
    end
end
return Guard
```

## Mesh detail levels from Lua

A Mesh's detail level settings (docs/lod.md) are Lua properties, with the Inspector's names:

| Lua | Inspector | Values |
|---|---|---|
| `mesh.lodEnabled`, `mesh.lodBias` | Detail Levels, Detail Bias | bool; above 1 keeps detail longer |
| `mesh.fadeMode` | Fade Mode | `LodFadeMode.CROSS_FADE` (default), `LodFadeMode.NONE` |
| `mesh.animateCrossFade` | Animate Cross-fading | bool (default true): fade over the scene's Cross-fade Duration |
| `mesh.fadeTransitionWidth` | Fade Transition Width | 0..1 (default 0.1): the distance fade, and always an Instanced Mesh's |
| `mesh.cullBelow` | Cull Below Screen Height | 0..1 share of the view's height (0: never culled) |
| `mesh:forceLod(level)`, `mesh.forcedLod` | | draws that level in every view; -1 is automatic again |
| `mesh.currentLod` (read-only) | | the level the main view drew last (4: culled for its size) |
| `scene.meshLodEnabled`, `scene.meshLodThreshold` | Mesh Detail (LOD) Enabled, Threshold | bool; pixels |
| `scene.crossFade`, `scene.crossFadeDuration` | Cross Fade, Cross-fade Duration | bool; 0.05..2 seconds |

```lua
local mesh = Mesh(scene, self.entity)
mesh.fadeMode = LodFadeMode.CROSS_FADE
mesh.cullBelow = 0.02      -- not drawn under 2 % of the screen's height
mesh:forceLod(2)           -- a cutscene keeps it at LOD 2
mesh:forceLod(-1)          -- automatic again
print(mesh.currentLod)
```

A fading object draws twice for the fade's duration; with `scene.crossFade` off no fade shader
is built or shipped.

## Screen space ambient occlusion from Lua

Select a method and enable the effect separately. For a scene that already has
[baked ambient occlusion](baked-lighting.md#baked-ambient-occlusion), use
`SSAOCombine.MINIMUM` to keep the darkest visibility where the sources overlap.

```lua
local scene = self.scene
scene.ssaoMethod = SSAOMethod.CORTAO
scene.ssaoQuality = SSAOQuality.MEDIUM
scene.ssaoCombine = SSAOCombine.MINIMUM
scene.ssaoRadius = 0.5
scene.ssaoIntensity = 1.0
scene.ssaoEnabled = true
```

When switching AO in an exported game, spell out each property name as above.
The exporter scans scripts for those names to include the required shaders. Building
a name at runtime, as in `scene["ssao" .. suffix]`, can leave a stripped player
without the variant you need.

By default the effect is off, the method is `SSAOMethod.CLASSIC` and `SSAOCombine.MULTIPLY`
multiplies screen, material and vertex visibility. Both methods use the radius in world units
and the intensity. Only Classic uses `scene.ssaoBias`. Switching methods keeps its value.

Use positive radius and intensity values for CORTAO. Choose `SSAOQuality.LOW` (8 samples),
`SSAOQuality.MEDIUM` (12, default) or `SSAOQuality.HIGH` (16). The properties report the
requested settings. A device tier can cap quality or disable the effect. Four optional
CORTAO switches default to `false`.

| Scene property | Effect |
|---|---|
| `scene.ssaoBentNormals` | Sample diffuse environment light towards unoccluded directions. |
| `scene.ssaoTemporal` | Reuse samples from previous frames to reduce noise. |
| `scene.ssaoHalfResolution` | Evaluate at half width and height. |
| `scene.ssaoDepthPyramid` | Use coarser depth levels for samples farther from the pixel. |

Set `scene.ssaoDebug` to `true` to preview filtered visibility on Lit surfaces. The preview is temporary.

## Device tiers: Device

`Device` is the device the game runs on (`docs/device-tiers.md`):

- the Device Tier it gets: `Device.tier` (a `DeviceTier`), `Device.gpuName`, `Device.tierReason`,
  `Device.tierApplied` and `Device.tierForced` (the project's Forced Tier);
- a graphics menu's choice: `Device.setTier(DeviceTier.Low)`, then `Device.resetTier()` to go back;
- the platform's thermal state: `Device.thermalState` (a `ThermalState`) and the event
  `Device.onThermalStateChanged(state)`;
- `Device.onLowMemory`, after the engine cleared its caches for a low-memory warning.

In the editor, a tier applies only in Play, and only when the Game view's Device menu simulates
one or a script calls `Device.setTier`. Subscriptions end with Play, like the `Engine` events.

```lua
Device.onThermalStateChanged = function(state)
    if state >= ThermalState.Serious then
        Log.print("hot device, tier " .. tostring(Device.tier))
    end
end
```

## The Lua API as data

One parser (`tools/lua_api`) reads the Lua bindings at build time and writes `lua-api.json`.
The code editor's completion, the lua-language-server stubs, and the generated Markdown
reference (MCP doc `lua-api-reference`) are all produced from it. Each project gets a copy in
`.jasperengine/engine-api/lua-api.json`. MCP serves it as `jasper://lua-api` (one class:
`jasper://lua-api?class=Vector3`). `python3 -m lua_api doctest` (run from `tools/`) checks the
```` ```lua ```` blocks of the docs against it.

## Changes

- S97 (audio): `AudioSource(scene)` makes a GameObject (an entity with a Transform) whose
  `spatialBlend` is 0, where it made a bare entity; it sounds the same. `getGameObject()` works on
  it instead of throwing, and `sound3D = false` keeps the Transform. A script that counted on the
  missing Transform (`findComponent` of a Transform, `sound3D` as "has a Transform") reads
  `spatialBlend` instead (`docs/mcp/guide/audio.md` section 7).
- Lua state between editor Plays: a Play starts with the globals the last Play set, changed or
  removed put back as they were before it (edit-mode globals stay), where they lasted until the
  editor quit. A script that kept something from one Play to the next in a global keeps it in
  `UserSettings` or a save instead. A hot-reloaded module now stops the callbacks and timers of
  its old code. A reloaded script keeps `self:startCoroutine` and `self.gameObject`, which were nil
  after a reload and broke its running coroutines.
