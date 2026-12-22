# JasperEngine Lua scripting API

Reference for writing Lua gameplay scripts (scene scripts attached to GameObjects). Every
name below is taken from the LuaBridge bindings in `engine/core/script/binding/*.cpp` and
the glue in `engine/core/script/LuaBinding.cpp`. If a name is not here, assume it is NOT
bound; do not guess C++ names.

Notation used in the tables:

| Notation | Meaning | Lua call form |
|---|---|---|
| `prop` (rw) | `addProperty` with getter+setter | `obj.prop`, `obj.prop = v` |
| `prop` (ro) | `addProperty` getter only | `obj.prop` (assigning errors) |
| `fn(args)` | `addFunction` (method) | `obj:fn(args)` (colon!) |
| `Class.fn(args)` | `addStaticFunction` | `Class.fn(args)` (dot!) |
| `Class.NAME` | static property / namespace constant | `Class.NAME` (no parentheses) |

Lua 5.4, LuaBridge3. Integers are 64-bit and floats are doubles on every platform. All standard libs are open (`math`, `string`, `table`, `os`, `io`, ...). In a release player `load`, `loadfile` and `dofile` take Lua text only: a binary chunk fails with "binary chunks are loaded only from the game's content" (the editor and Development Builds take both).

---

## 1. Script module structure

A Lua script is a file under the project's Lua directory that **returns a table** (the module).
The editor attaches it to a GameObject (Script component); its class name is the file base
name (`Player.lua` -> `Player`).

```lua
-- Player.lua
---@class Player : ScriptInstance
local Player = {
    properties = {
        { name = "speed",   displayName = "Speed",   type = "float", default = 200.0 },
        { name = "isActive", displayName = "Is Active", type = "bool", default = true },
        { name = "target",  displayName = "Target",  type = "Sprite" },     -- entity reference
        { name = "bullet",  displayName = "Bullet",  type = "Prefab" },     -- prefab asset
    }
}

function Player:init()
    -- self.scene (Scene) and self.entity (number) are set by the engine
    RegisterEngineEvent(self, "onUpdate")
end

function Player:onUpdate()
    -- per frame
end

return Player
```

Tools: `create_script` (kind `lua`, optional `content`, `entity` to attach) writes the file in
the Lua directory; `check_script` checks syntax (without running) and lists the properties the
Inspector will show; `set_script_properties` sets them on a GameObject. Edit scripts with your
own file tools: before your next tool call the editor reloads the code editor, re-parses
`properties` (new entries appear in the Inspector) and that call's result lists the file in
`external_changes` with syntax errors and their line numbers (during play: once play stops).
Runtime errors only appear when playing: read the Console.

The `---@class Player : ScriptInstance` line (the editor's templates write it; `Player` = the
file name) is a LuaLS annotation, a comment to the engine: it lets lua-language-server type
`self` (`self.scene`, `self.entity` and every property, whose types the editor reads from the
`properties` table) and report a typo such as `self.entiy`. The Lua API stubs it checks
against are in `.jasperengine/engine-api/lua/`, written whenever the editor creates or opens
the project (see [editor-integration.md](editor-integration.md)).

### 1.1 Lifecycle

Unity's MonoBehaviour lifecycle. The engine calls these methods **by name** when the script
defines them (no registration):

| Method | When | Unity |
|---|---|---|
| `init(self)` | once, the first time the GameObject is active in hierarchy, **whether or not the script is enabled**; after every instance and reference of the scene exists | `Awake` |
| `onEnable(self)` | the script becomes active and enabled: after `init` at load / instantiate / activation, and every time it is re-enabled or its GameObject re-activated | `OnEnable` |
| `start(self)` | once, at the start of the frame after its first `onEnable`, before that frame's `onFixedUpdate`/`onUpdate`; not run while disabled or inactive (it waits), nor for a GameObject `GameObject.destroy` is about to remove (destroyed in `init`, a singleton's duplicate). A script's registered updates begin only after its `start`: one enabled during a frame gets its first `onUpdate` in the next frame, after `start` | `Start` |
| `onDisable(self)` | the script stops being active and enabled: `self.enabled = false`, its GameObject or a parent deactivated, destroy, scene unload, Play stop; always before `onDestroy` | `OnDisable` |
| `onDestroy(self)` | once: `GameObject.destroy` (end of frame) / `destroyImmediate`, scene unload (a `SceneManager.loadScene`), Play stop / application quit; only if `init` ran | `OnDestroy` |
| `onApplicationPause(self, paused)` | the app goes to the background (`true`) and returns (`false`); scripts of active GameObjects, enabled or not | `OnApplicationPause` |
| `onApplicationFocus(self, focused)` | the app lost / gained the focus (platforms that report it). Order: focus `false` before pause `true`, pause `false` before focus `true`; the same moments as `Engine.onFocus` / `onPause` / `onResume` ([platform-services.md](platform-services.md)) | `OnApplicationFocus` |
| `onApplicationQuit(self)` | Play stop / app shutdown, before `onDisable`/`onDestroy` | `OnApplicationQuit` |

Order, deterministic: a scene load runs all `init` (parents before children, siblings in order,
scripts in component order), then all `onEnable`, then the scene's HTML documents start;
`start` follows at the next frame. A scene with child scenes: every scene's GameObjects exist
before any script runs; the loaded scene's scripts run `init`/`onEnable` first, then each child
scene's, depth-first in child-scene order; `start` runs at the next frame after all of them.
A script that needs another scene's script reads it in `start`, never relying on that script's
own `start` having run. A scene load first unloads the old scenes (their
`onDisable`, then `onDestroy`), then the new ones `init`: a singleton clearing
`Manager.instance` in `onDestroy` does not clobber the new one. `GameObject.instantiate`
returns after the copies' `init` and `onEnable` ran. `go:setActive(true)` runs `init` (first
time) and `onEnable` before it returns; `setActive(false)` runs `onDisable`. Play stop (and
an exported build's shutdown): `onApplicationQuit` to every script, then `onDisable`, then
`onDestroy`. A mobile OS may end an app without the shutdown: save state in
`onApplicationPause(true)`.

| Step | What happens |
|---|---|
| Instance creation | Every Script component entry has an instance, enabled or not (Unity components exist when disabled), also on inactive GameObjects. The file's chunk is executed once **per instance** (compiled once, run per attached script); the instance gets its methods from the returned module table. So file-level `local` variables are per instance; a `require`d module that no GameObject has attached is one table for the running game (scene scripts, `*.test.lua` cases and `eval_lua` share it; Stop drops it). `require` of an attached script's own file runs it once more as a module of its own: what it returns, and its file-level locals, are not any attached instance's (a `local instance` singleton read through `require` is another, empty one); the Console warns once per Play. Project setting `scripting.shared_script_modules` = true (1.1.1) runs each file once instead. |
| Fields set | `self.__name` (class name), `self.scene` (Scene userdata), `self.entity` (integer Entity id), then every property `self.<name>` = Inspector value (so a property hides a method of the same name: `check_script` and `check --lua` warn). |
| References | After all instances of the scene exist, entity-reference properties are resolved (second pass). So in `init()` all references are valid, but the referenced script's own `init()` may not have run yet. |
| Lifecycle | `init`, `onEnable`, `start`, ... as above. Register events in `init` (or `onEnable`, unregistering in `onDisable`). |
| Events | Methods registered with `RegisterEngineEvent` / `RegisterEvent` are called by the engine. |
| Coroutines, timers | `self:startCoroutine(fn)` and `self:invoke(...)` belong to the instance: deactivating the GameObject stops its coroutines (not its timers), destroying it or unloading its scene ends both (2.17). |
| Release | After `onDestroy` (or for a GameObject never active, without it): subscriptions made through `RegisterEngineEvent`/`RegisterEvent` and `Event` listeners the instance owns are removed. |

Script messages besides the lifecycle (defined methods, no registration; every script of the
GameObject that defines it gets the call, enabled or not, after the fixed step that caused it):

| Method | When |
|---|---|
| `onCollisionEnter(self, collision)`, `onCollisionStay`, `onCollisionExit` | a collider of this GameObject's Rigidbody started / keeps / stopped touching another (`Collision`, seen from this side; 4.14.1) |
| `onTriggerEnter(self, other)`, `onTriggerStay`, `onTriggerExit` | a trigger pair (either side a trigger / sensor): `other` is the other `Collider` |
| `onCollisionEnter2D(self, collision)`, `...Stay2D`, `...Exit2D`, `onTriggerEnter2D(self, other)`, `...Stay2D`, `...Exit2D` | the same for Rigidbody 2D (`Collision2D`, `Collider2D`; 4.13.2) |
| `onJointBreak2D(self, joint)` | a `Joint2D` of this GameObject, or whose bodyA is it, broke (its `breakForce` / `breakTorque` passed; `joint` still exists during the call, its `breakAction` decides what follows) |
| `onParticleSystemStopped(self)` | a version 2 `ParticleSystem` of this GameObject with `main.stopAction = ParticleSystemStopAction.Callback` finished (stopped and its last particle gone; never in an editor preview) |

The contact callbacks come once per fixed step that steps (2D first, then 3D; triggers, then
collisions; Enter, Stay, Exit), only while the GameObject is active; a collider's `receiver`
("Send Callbacks To") also gets them. Sleeping bodies get no Stay and no Exit; when the other side
is destroyed, deactivated or its collider removed you still get the Exit. Rules and data:
`jasper://docs/physics` (Collision and trigger callbacks). They cannot yield.

Every instance also has (Unity's MonoBehaviour members):

| Member | Kind | Meaning |
|---|---|---|
| `self.enabled` | rw boolean | the Script entry's enabled flag (the Inspector checkbox); assigning calls `onEnable`/`onDisable` at once, inside the assignment (as Unity), and `start` at the next frame the first time. Only `true`/`false` (else error). |
| `self.isActiveAndEnabled` | ro boolean | GameObject active in hierarchy and the script enabled |
| `self.gameObject` | ro `GameObject` | the script's GameObject (cached) |
| `self:getScript(className)` ... | methods | the scripts of the same GameObject, its children or parents (4.1) |

`enabled`, `isActiveAndEnabled` and `gameObject` are reserved: a `properties` entry with one
of these names is an error (the script does not run until it is renamed).

Update methods (`onUpdate`, `onFixedUpdate`, `onPostUpdate`, input events) are called **only if
registered** with `RegisterEngineEvent`, and are skipped while the script's GameObject is
inactive or the script disabled. A function named like an Engine event that is still not
registered when the script's `start` has ended is logged at Info level, once per script and Play (not `onBack`: see 1.3). `RegisterEvent` (component/physics events) is not guarded.
Disabling a script does not stop what it started (tweens, sounds); deactivating its GameObject
pauses its updates. Unity names (`Awake`, `Start`, `Update`, `OnEnable`, ...) are never called:
`check_script` warns about them.

Migration (projects from before this lifecycle):

- A **disabled** script's `init` now runs (Unity's Awake): check `self.enabled` in `init` or
  remove the script to keep it fully off. A script on a GameObject that starts **inactive** gets
  its `init` when the GameObject is first activated (it used to run at load). `onDestroy` now
  also runs on scene unload and Play stop.
- Methods named `start`, `onEnable`, `onDisable`, `onApplicationPause/Focus/Quit` are now called
  by the engine; a script that called its own `start()` from `init` now runs it twice.
- `self.gameObject = ...`, `self.isActiveAndEnabled = ...` and a non-boolean `self.enabled`
  now raise an error; a `properties` entry or a field of the script's table named `enabled`,
  `isActiveAndEnabled` or `gameObject` stops the script (renamed, it runs). The script's table
  also holds these three members and the `getScript*` methods (it is per instance).
- C++: `ScriptBase` methods named `init`, `start`, `onEnable`, `onDisable`, `onDestroy`,
  `onApplicationPause/Focus/Quit` are now overrides the engine calls (twice if the script also
  calls them itself, e.g. `init()` from its constructor); one with another signature (`bool
  init()`) no longer compiles: rename it. Disabled C++ scripts are compiled into the build too
  (they can be enabled at runtime).

The editor reads `properties` by executing the file in an isolated Lua state of its own
(engine globals there are inert stand-ins, see [checks](../checks.md)), and the game runs it
again for every instance, so keep the top level free of side effects (only define the table
and functions) and the defaults plain values.

### 1.1.1 Shared Script Modules

Project Settings > Scripting > Shared Script Modules (`scripting.shared_script_modules`, off unless a
project turns it on; a Play or a game started after the change uses it):

| | Off (default) | On |
|---|---|---|
| An attached script's file | runs once per instance | runs once per run (Play, game) |
| File-level `local`s | per instance | shared by every instance and `require` caller |
| The class table (`M.x = ...`, `M.cache`) | per instance | one table, shared |
| `require` of an attached script's file | a copy of its own | the same class table, whatever spelling (`"a.b"`, `"a/b"`) |
| `self.x = v` | per instance | per instance |
| Hot reload | each instance takes the new code; the `require` copy is patched in place | the one table patched in place, its data kept |

```lua
local hp = 100          -- on: ONE hp for every enemy; keep per-instance state in self.hp
local Enemy = { cache = {} }
function Enemy:init()
    self.hp = 100       -- per instance in both modes
    Enemy.cache[self.entity] = true   -- on: every instance writes the same table
end
return Enemy
```

A Play's stop clears the shared modules.

### 1.2 `properties` entries

Each entry is a table: `name` (field name on `self`, required), `displayName` (Inspector
label, defaults to `name`), `type` (string, case-insensitive; default `float` if missing),
`default` (optional).

| `type` string(s) | Lua value on `self` | `default` format |
|---|---|---|
| `"bool"`, `"boolean"` | boolean | `true` / `false` |
| `"int"`, `"integer"` | integer | `3` |
| `"float"`, `"number"` | number | `5.0` |
| `"string"` | string | `"text"` |
| `"vector2"`, `"vec2"` | `Vector2` | `{1, 2}` (array table) |
| `"vector3"`, `"vec3"` | `Vector3` | `{1, 2, 3}` |
| `"vector4"`, `"vec4"` | `Vector4` | `{1, 2, 3, 4}` (w defaults 1) |
| `"color3"` | `Vector3` | `{r, g, b}` |
| `"color4"` | `Vector4` | `{r, g, b, a}` (a defaults 1) |
| `"prefab"`, `"prefabasset"` | `PrefabAsset`, or `nil` when left None | no default (assigned in Inspector) |
| `"asset"`, `"assetref"` (with `assetType = "texture"`, `"model"`, `"audio"`, ...) | `AssetRef`, or `nil` when left None | a path (`"textures/hero.png"`), or none |
| `"list"` with `of = <any type of this table but list>` (Unity's `List<T>`) | a Lua array of `of` values; an unassigned reference in it is `false` | an array of `of`'s defaults (`{1, 2}`, `{{0, 1, 0}}`), or none (empty) |
| a data class name (`"ItemData"`), or `"asset"` with `assetType = "dataasset"` (any class) | that Data Asset's shared table (2.4.3), or `nil` when left None | a path (`"items/sword.dataasset"`), or none |
| `"entity"`, `"entitypointer"`, `"pointer"` | the first Lua script instance (enabled or not) on the referenced GameObject if it has one, otherwise an `EntityHandle`; `nil` if unassigned. For the GameObject itself (`getChildren()`, `setActive()`...) use `"GameObject"` (a project script class named `GameObject` would win) | none |
| any other string = a wrapper class name (see list below) | an instance of that wrapper class for the referenced entity; `nil` if unassigned | none |
| any other string = a Lua script class name (e.g. `"Enemy"`) | that GameObject's `Enemy` script instance table (its `self`) | none |

A changed `default` reaches values the scenes store only under `scripting.changed_property_defaults` = `follow`
(older projects); `keep` (new projects) leaves them. A property the stored scene lacks starts at its default at runtime.

A data class name wins over a script of the same name. The Inspector shows a list as rows with Add (+),
reorder and Remove, and a Data Asset field as a picker of the class's assets.

Wrapper class names accepted as `type` (case-insensitive): every wrapper class over a GameObject (section 4):
the names `getComponent` takes (`Camera`, `Sprite`, `Animator`, `Rigidbody2D`...), and `GameObject`,
`Primitive` and `EntityHandle`.
An unknown name falls back to `EntityHandle` (with a warning in the log).

The wrapper only wraps the entity; it does not check the entity really has that component. A wrapper
that would add its component when made (`Animator`, `Grid`, `CanvasGroup`, `SortingGroup`...) is an
`EntityHandle` instead (with a warning in the log) for a GameObject without it: a reference never changes the scene.
Pick the type that matches the referenced object (a sprite -> `"Sprite"`, a label -> `"Text"`,
a sound -> `"AudioSource"`).

### 1.3 Event registration (globals)

| Function | Meaning |
|---|---|
| `RegisterEngineEvent(self, "methodName" [, tag])` | Subscribes `self:methodName(...)` to `Engine.<methodName>`. The method name must equal the Engine event name and must already exist on `self` (error otherwise). |
| `RegisterEvent(self, eventObject, "methodName" [, tag] [, priority])` | Subscribes `self:methodName(...)` to any event object (component or physics event, or an `Event`). `priority` is for an `Event` or `CancellableEvent` only (pass `nil` as the tag: `RegisterEvent(self, ev, "m", nil, 10)`); engine events run in subscription order. |

Both look the method up by name at each call: `self.onUpdate = other` takes effect at the next
event. While `self[methodName]` is not a function (nil, a value) the call is skipped, with one
warning per subscription.
| `UnregisterEngineEvent(self, "methodName" [, tag])` | Removes that `RegisterEngineEvent` subscription (same tag); `true` if it existed. Unity's `-=`. |
| `UnregisterEvent(self, eventObject, "methodName" [, tag])` | Removes that `RegisterEvent` subscription; `true` if it existed. |

Re-registering the same method (same tag) replaces the previous subscription. Subscriptions
also end when the instance is released (destroy, scene unload, Play stop). The usual Unity
pattern works: register in `onEnable`, unregister in `onDisable`. Every event object
(`Engine.onUpdate`, `button.onPress`, ...) also has `ev:add(tag, fn)`, `ev:remove(tag) -> bool`
and `ev:has(tag) -> bool`.

**`Event()`** (Unity's UnityEvent / a C# `event`): an event a script owns and invokes.

```lua
function Health:init()
    self.onDied = Event()                          -- other scripts listen to it
end
function Health:hit(n) if n >= self.hp then self.onDied:invoke(self) end end

function Hud:onEnable()
    self.health = GameObject.findObjectOfType("Health")
    self.health.onDied:addListener(self, "showGameOver")   -- owned by self: dropped when self goes
end
function Hud:onDisable() self.health.onDied:removeListener(self, "showGameOver") end
```

| Member | Meaning |
|---|---|
| `Event()` | a new event |
| `ev:addListener(fn [, priority])` / `ev:addListener(self, "method" [, priority])` | adds a listener (the second form is owned by `self`: removed once that script is released); adding the same one twice is ignored, whatever its priority: remove it first to change its priority |
| `ev:removeListener(fn)` / `ev:removeListener(self, "method")` | `true` if it was there |
| `ev:removeAllListeners()` | |
| `ev:invoke(...)` | calls the listeners by priority with these arguments; a listener's error is logged (with its traceback) and the others still run; listeners added during `invoke` run from the next one, removed ones are skipped at once |
| `ev.listenerCount` | ro |
| `ev:add(tag, fn [, priority])`, `ev:remove(tag)`, `ev:has(tag)` | the event object protocol: `RegisterEvent(self, ev, "method")` / `UnregisterEvent` work on it; a tag added again replaces its listener, with the new priority |
| `ev:getListeners()` | `{name, priority, monitor}` per listener, in the order they run: `name` is `"Class:method"` for a script's method (`RegisterEvent`'s too), the tag of another tagged listener, `"function <source>:<line>"` for a function |

**Priority.** Every listener form takes an integer `priority` from -1000000 to 1000000 (default 0):
higher runs first, equal ones in the order added (all 0: add order). `Event.MONITOR` runs after every
other listener; side effects go in monitors: they run after the decision.

**`CancellableEvent()`**: an `Event` whose listeners may refuse the change before it happens. Read
`invoke`'s result; when `true`, do not apply the change. Each listener gets a `CancelEventArgs` first,
then `invoke`'s arguments; `e:cancel()` vetoes, and the deciding listeners after it are skipped. Then
the `Event.MONITOR` listeners run with `e.cancelled` final (they cannot cancel).

```lua
function Door:init() self.onOpening = CancellableEvent() end
function Door:open(by)
    if self.onOpening:invoke(self, by) then return false end   -- a listener refused
    self.isOpen = true
    return true
end

function Lock:onEnable()
    self.door = GameObject.findObjectOfType("Door")
    RegisterEvent(self, self.door.onOpening, "check", nil, 10)
    RegisterEvent(self, self.door.onOpening, "report", nil, Event.MONITOR)
end
function Lock:check(e, door, by) if self.locked then e:cancel() end end
function Lock:report(e, door, by) if e.cancelled then print("locked") end end
```

| Member | Meaning |
|---|---|
| `ev:invoke(...)` | `true` when a listener cancelled (then do not apply the change), else `false` |
| `e:cancel()` | vetoes; nothing undoes it. An error in a monitor listener or after its `invoke` ended |
| `e.cancelled` | ro: whether a listener of this invoke cancelled |
| `ev.cancelledBy` | ro: the listener (as `getListeners` names it) that cancelled the latest invoke; `nil` when it went ahead |
| `tostring(ev)` | `CancellableEvent(N listeners, last invoke cancelled by <name>)`, `(…, last invoke went ahead)` or `(…, not invoked yet)` |

A listener that should change a value instead of refusing gets a table: pass `{amount = 10}` to
`invoke`, let listeners change `amount`, and read it after `invoke`. A plain `Event` has no veto
(`ev:cancel()` is an error).

Engine events (names valid for `RegisterEngineEvent`; handler arguments in order):

| Event | Handler args | When |
|---|---|---|
| `onUpdate` | none | every frame (variable step; use `Engine.deltatime`) |
| `onFixedUpdate` | none | every fixed step (`Engine.updateTime`, default 1/60 s), 0..n times per frame, before physics steps |
| `onPostUpdate` | none | every frame after the scenes' update, the timers and the coroutines (Unity's `LateUpdate`); what it moves is drawn in the same frame. It comes after the animation: a bone a clip keys can be set here (a procedural tail, a look-at) and its skin is drawn with it; on an Animator's skin when the Animator writes that bone (`writeBones` all, or the bone exposed) |
| `onDraw` | none | every frame before drawing |
| `onViewLoaded` | none | view ready |
| `onCanvasChanged` | none | view/canvas size changed (C++ name is onViewChanged; Lua name is `onCanvasChanged`). A change between a script's `init` and its `start`, while its events wait, reaches it once right after its `start` |
| `onViewDestroyed` | none | view destroyed: the GPU context went (Android in the background, a lost WebGL context). Scenes, scripts and HTML UI documents stay; their GPU objects are made again after `onViewLoaded` |
| `onPause`, `onResume`, `onShutdown` | none | application lifecycle (pause = to the background; idempotent). The first frame after a resume or a view restore gets a delta of at most `Engine.updateTime`: no clock jumps by the time away |
| `onFocus` | `hasFocus` | the app gained or lost focus (a dialog, the notification shade, another window); `onFocus(false)` comes before `onPause`, `onFocus(true)` after `onResume` |
| `onBack` | `source` | Back that no menu document took ([html-ui.md](html-ui.md) "Back and menus"); one subscriber takes it. The engine never calls a script's `onBack` by name: the game's one handler subscribes through `Engine.onBack` and calls what it routes to |
| `onVisibilityChanged` | `visible` | the window was hidden or shown again (minimized, unmapped, fully covered on macOS; a hidden web page): a hidden desktop game updates without drawing ([platform-services.md](platform-services.md)) |
| `onOrientationChanged` | `orientation` (`ScreenOrientation`) | the interface rotated, after `onCanvasChanged` |
| `onSafeAreaChanged` | none | `Screen.safeArea` changed (rotation, platform insets, `Screen.setExtraInsets`), after `onCanvasChanged` / `onOrientationChanged` |
| `onLowMemory` | none | the system is short of memory (Android, iOS); `Device.onLowMemory` follows at the next frame, after the engine cleared its caches |
| `onSceneLoaded` | none | a scene loaded by SceneManager is ready |
| `onKeyDown`, `onKeyUp` | `key, isRepeat, mods` | key event (`key` is an `Input.KEY_*` value) |
| `onCharInput` | `char` | a character was typed: a one-character UTF-8 string, one call per character (an emoji is one call on every platform) |
| `onMouseDown`, `onMouseUp` | `button, x, y, mods` | mouse button (`Input.MOUSE_BUTTON_*`) |
| `onMouseMove` | `x, y, mods` | mouse moved |
| `onMouseScroll` | `xoffset, yoffset, mods` | wheel |
| `onMouseEnter`, `onMouseLeave` | none | pointer enters/leaves window |
| `onTouchStart`, `onTouchMove`, `onTouchEnd`, `onTouchCancel` | `pointer, x, y` | touch |
| `onGamepadConnect`, `onGamepadDisconnect` | `gamepad` | gamepad |
| `onGamepadButtonDown`, `onGamepadButtonUp` | `gamepad, button` | gamepad button |
| `onGamepadAxisMove` | `gamepad, axis, value` | axis -1..1 |
| `onButtonDown`, `onButtonUp` | `action` (name) | an input action's button went down / up this frame (Project Settings > Input), before `onUpdate` |

Component events (use `RegisterEvent`; this is exactly the form the editor generates):

```lua
RegisterEvent(self, Button(self.scene, self.entity):getButtonComponent().onPress, "onPress")
RegisterEvent(self, Image(self.scene, self.entity):getUIComponent().onClick, "onClick")
RegisterEvent(self, self.scene:getPhysicsSystem().beginContact2D, "onBeginContact")
```

| Source (wrapper + getter) | Event field | Handler args |
|---|---|---|
| `Button(...):getButtonComponent()` | `onClick` (the click: released over it, or a Submit while selected), `onPress`, `onRelease` (fires on every release, wherever the pointer is: not a click) | none |
| `Image(...):getUIComponent()` (any UI element) | `onClick` (released over the element while interactable: a button's click), `onDoubleClick`, `onPointerDown`, `onPointerUp`, `onPointerMove`, `onPointerEnter`, `onPointerLeave`, `onDragStart`, `onDrag`, `onDragEnd` | `x, y` |
| same | `onGetFocus`, `onLostFocus` | none |
| `Scrollbar(...):getScrollbarComponent()` | `onChange` | `step` |
| `Slider(...):getSliderComponent()` | `onValueChanged` (a drag, or `slider.value` changing it) | `value` |
| `Panel(...):getPanelComponent()` | `onMove` / `onResize` | none / `width, height` |
| `InputField(...):getInputFieldComponent()` | `onChange`, `onSubmit` | none |
| `Action(...):getActionComponent()` (any Action/Tween/Animation entity) | `onStart`, `onPause`, `onStop`, `onStep` | none |
| `AudioSource(...):getAudioSourceComponent()` | `onStart` (play, playOnAwake, a resume), `onPause`, `onStop` (`stop()`, `fadeOut`, the natural end of a non-looping clip, a voice stolen) | none |
| `PoseAnimator(...):getPoseAnimatorComponent()` | `onFinish` | none |
| `self.scene:getPhysicsSystem()` (2D) | `beginContact2D`, `endContact2D` | `bodyA, shapeA, bodyB, shapeB` (Rigidbody2D, index, Rigidbody2D, index) |
| same | `beginSensorContact2D`, `endSensorContact2D` | `sensorBody, sensorShape, visitorBody, visitorShape` |
| same | `hitContact2D` | `bodyA, shapeA, bodyB, shapeB, point (Vector2), normal (Vector2), speed` |
| same | `preSolve2D` (return false to disable contact) | `bodyA, shapeA, bodyB, shapeB, manifold (Manifold2D)` |
| same | `shouldCollide2D` (return false to skip) | `bodyA, shapeA, bodyB, shapeB` |
| `self.scene:getPhysicsSystem()` (3D) | `onContactAdded3D`, `onContactPersisted3D` | `bodyA, bodyB, contact (Contact3D)` |
| same | `onContactRemoved3D` | `bodyA, bodyB, shapeA, shapeB` |
| same | `onBodyActivated3D`, `onBodyDeactivated3D` | `body` (Rigidbody) |
| same | `shouldCollide3D` (return false to skip) | `bodyA, bodyB, baseOffset (Vector3), result (CollideShapeResult3D)` |

Prefer the per-object callbacks (`onCollisionEnter`, `onTriggerEnter2D`..., 1.1): they come only
to the GameObjects involved. These physics events are scene-wide: they fire for ANY pair of
bodies. Filter in the handler, e.g.
`if bodyA.entity == self.entity or bodyB.entity == self.entity then ... end`. They run on the main
thread after the step (2D: also `stayContact2D`, `staySensorContact2D`, same arguments as the
begin ones); 3D gets a `Contact3D` snapshot whose setters apply from the next step; with
`physicsSystem.synchronousContactEvents3D = true` (a Lua `shouldCollide3D` turns it on) they run
inside the step with live contacts.
2D contact events need "Contact Events" (sensor events: sensor + "Sensor Events", hit: "Hit
Events") enabled on the Collider 2D (Inspector, or `body.shapeContactEvents = true`,
`body.shapeSensorEvents = true`, `body.shapeEnableHitEvents = true`).
Contact and activation events (2D and 3D) are delivered on the main thread right after the
physics step that found them, inside that fixed step, in the same order on every run: a handler
may move, create or destroy bodies. The filters (`preSolve2D`, `shouldCollide2D`,
`shouldCollide3D`) answer inside the step; with a `shouldCollide3D` handler the 3D step runs on the
main thread only (slower for big worlds).

### 1.4 Getting wrappers for your own GameObject

`self.gameObject` is the script's `GameObject`. `self.entity` is a plain integer: wrap it with a
bound constructor `(Scene, Entity)` for the other wrappers:

```lua
local go     = self.gameObject                         -- same as GameObject(self.scene, self.entity)
local sprite = Sprite(self.scene, self.entity)
local text   = Text(self.scene, self.entity)
local body2d = Rigidbody2D(self.scene, self.entity)   -- body must exist (or use go:getRigidbody2D())
local sound  = AudioSource(self.scene, self.entity)
```

Wrappers are cheap value handles; caching them in `init` (`self.go = GameObject(...)`) is fine.
Constructors with only `(Scene)` (e.g. `GameObject(self.scene)`, `Sprite(self.scene)`)
**create a new entity**.

### 1.5 Example: move with arrow keys

```lua
local Mover = {
    properties = {
        { name = "speed", displayName = "Speed", type = "float", default = 300.0 },
    }
}

function Mover:init()
    self.go = GameObject(self.scene, self.entity)
    RegisterEngineEvent(self, "onUpdate")
end

function Mover:onUpdate()
    local dt = Engine.deltatime
    local dx, dy = 0, 0
    if Input.isKeyPressed(Input.KEY_LEFT)  then dx = dx - 1 end
    if Input.isKeyPressed(Input.KEY_RIGHT) then dx = dx + 1 end
    if Input.isKeyPressed(Input.KEY_UP)    then dy = dy + 1 end
    if Input.isKeyPressed(Input.KEY_DOWN)  then dy = dy - 1 end

    local p = self.go.position                  -- Vector3 copy
    self.go.position = Vector3(p.x + dx * self.speed * dt, p.y + dy * self.speed * dt, p.z)
    -- equivalent: self.go:setPosition(x, y, z)  or  self.go:setPosition(x, y)
end

return Mover
```

The same with input actions (Project Settings > Input; keyboard, gamepad and on-screen stick
add up, smoothed like Unity's Input Manager):

```lua
function Mover:onUpdate()
    local move = Input.getVector("Horizontal", "Vertical")    -- length <= 1
    local p = self.go.position
    self.go.position = Vector3(p.x + move.x * self.speed * Engine.deltatime, p.y + move.y * self.speed * Engine.deltatime, p.z)
end
```

Edge detection (pressed this frame): `Input.getKeyDown(Input.KEY_SPACE)` (or
`Input.getKeyDown("space")`), `Input.getButtonDown("Jump")`, `Input.getMouseButtonDown(0)`;
`Input.isKeyPressed` / `getKey` are the held state. The `onKeyDown(key, isRepeat, mods)` event
works too:

```lua
function Mover:onUpdate()
    if Input.getButtonDown("Jump") then Log.print("jump") end
end
```

### 1.6 Example: 2D physics (Rigidbody2D)

```lua
local Ball = {
    properties = {
        { name = "pushForce", displayName = "Push Force", type = "float", default = 20.0 },
        { name = "jumpImpulse", displayName = "Jump Impulse", type = "float", default = 5.0 },
    }
}

function Ball:init()
    self.body = Rigidbody2D(self.scene, self.entity)  -- Rigidbody 2D set up in the editor
    self.jumpHeld = false
    RegisterEngineEvent(self, "onFixedUpdate")
    RegisterEngineEvent(self, "onUpdate")
end

function Ball:onFixedUpdate()
    -- forces: every fixed step, no deltatime factor (Newtons, Box2D meters)
    local dir = 0
    if Input.isKeyPressed(Input.KEY_RIGHT) then dir = dir + 1 end
    if Input.isKeyPressed(Input.KEY_LEFT)  then dir = dir - 1 end
    if dir ~= 0 then
        self.body:applyForceToCenter(Vector2(dir * self.pushForce, 0), true)
    end
end

function Ball:onUpdate()
    local down = Input.isKeyPressed(Input.KEY_SPACE)
    if down and not self.jumpHeld then
        self.body:applyLinearImpulseToCenter(Vector2(0, self.jumpImpulse), true)
    end
    self.jumpHeld = down

    if self.body.position.y < -500 then           -- position is in points (pixels)
        self.body.position = Vector2(0, 200)       -- teleport
        self.body.linearVelocity = Vector2(0, 0)
    end
end

return Ball
```

Mass: `self.body:getMass()` (method, kg). To get a target acceleration `a` in points/s^2:
`F = mass * a / self.body.pointsToMeterScale` (default scale 64 points per meter).

3D equivalent: `local rb = Rigidbody(self.scene, self.entity)`; in `onFixedUpdate`:
`rb:applyForce(Vector3(0, 10, 0))`; mass is a property: `rb.mass`.


### 1.7 UI pointer callbacks (Unity's EventSystem)

The component UI (RectTransform elements with an Image) sends Unity's pointer messages to scripts
by method name, `e` a `PointerEventData`. Each finger and mouse button is its own pointer: two
fingers press two buttons, lifting one releases only its own. A message goes to the element under
the pointer, else its first ancestor whose script defines the method (ExecuteHierarchy).

| Method | When |
|---|---|
| `onPointerEnter(e)` / `onPointerExit(e)` | the pointer comes over / leaves the element or a child (every GameObject on the way gets it; a finger enters on its down and leaves with its up) |
| `onPointerDown(e)` / `onPointerUp(e)` | pressed; released or cancelled (`e.canceled`): the up goes to the GameObject that got the down |
| `onPointerClick(e)` | released over the pressed GameObject without a drag (`e.clickCount`: 2 for a double click within 0.3 s) |
| `onInitializePotentialDrag(e)` | on the down, to the drag handler (set `e.useDragThreshold = false` to start the drag at once) |
| `onBeginDrag(e)`, `onDrag(e)`, `onEndDrag(e)` | past 4 px; each move; the release or cancel |
| `onDrop(e)` | released while dragging, to the handler under the pointer (`e.pointerDrag` is what was dragged) |
| `onScroll(e)` | the wheel over it (`e.scrollDelta`) |

`PointerEventData` (read-only unless noted): `pointerId` (-1 / -2 / -3 the mouse's left / right /
middle button, a finger's `Touch.fingerId`), `button` (`Input.MOUSE_BUTTON_*`), `isTouch`,
`position`, `delta`, `pressPosition` (canvas px, y down, as `Input.getMousePosition` and
`Engine.canvasWidth`), `uiPosition`, `uiDelta` (the scene's UI units, as element positions; they
differ from canvas px under a Canvas Scaler), `localPosition` (the receiving element's own), `scrollDelta`,
`clickCount`, `clickTime`, `dragging`, `eligibleForClick`, `canceled`, `useDragThreshold` (rw),
`used`, `use()` (a used down is not handled by the built-in Button, Panel, Scrollbar and
InputField), and the GameObjects (or nil) `pointerEnter`, `pointerPress`, `rawPointerPress`,
`pointerDrag`, `target` (the one receiving the call).

```lua
---@class Slot : ScriptInstance
local Slot = {}
function Slot:onBeginDrag(e) self.start = self.gameObject.position end
function Slot:onDrag(e) local p = self.gameObject.position; self.gameObject.position = Vector3(p.x + e.uiDelta.x, p.y + e.uiDelta.y, p.z) end
function Slot:onDrop(e) Log.print(e.pointerDrag.name .. " dropped on " .. self.gameObject.name) end
return Slot
```

- The right and middle mouse buttons reach these callbacks (`e.button`); Button, Panel, Scrollbar
  and InputField react to the left button and fingers only.
- A press ends cancelled (`onPointerUp` with `e.canceled`, `onEndDrag`, no click, no drop) when the
  touch is cancelled, released outside the canvas, the app pauses or loses focus, or the pressed
  element is deactivated or disabled (`Button.disabled` too).
- The legacy component events (`ui.onPointerDown(x, y)`, `onClick`, `onDrag`...) still fire per
  pointer, on the element the pointer pressed only; `ui:getPointerEventData()` gives the event of
  the one running. A method subscribed with `RegisterEvent` to such an event (the old pattern) is
  not also called with `e` under the same name while subscribed.
- `Input.isPointerOverUI([pointerId])`: the pointer (none: the mouse or any finger) is over UI that
  takes it, or a press there holds it; check it before world clicks (Unity's
  `EventSystem.IsPointerOverGameObject`).
- C++ scripts override `onPointerDown(PointerEventData& e)` ... on `ScriptBase`.

The selection messages (keyboard, gamepad and TV menus, jasper://docs/ui): `onSelect(e)`,
`onDeselect(e)` (the GameObject selected or deselected), `onMove(e)` (`e.moveDir`
`MoveDirection.UP`..., `e.moveVector`; `e:use()` skips the Button's navigation), `onSubmit(e)`
(`e:use()` skips its click) go to the selected Button's GameObject; `onCancel(e)` goes up its
parents to the first script that defines it (otherwise the game gets Escape or B). `e`:
`BaseEventData` (`target`, `selectedObject`, `used`, `use()`); onMove's is an `AxisEventData`. C++:
`onSelect(BaseEventData&)` ... `onMove(AxisEventData&)`.
- Gestures (pinch, rotate) are two pointers: keep each finger's `position` by `pointerId`.

---

## 2. Globals and singletons

### 2.1 Engine (all static: `Engine.x`, `Engine.fn()`)

| Name | Kind | Notes |
|---|---|---|
| `deltatime` | ro | seconds since last frame (capped at `maxDeltatime`, times `timeScale`). Same value inside `onFixedUpdate` (`Time.deltaTime` gives the fixed step there, 2.16). |
| `unscaledDeltatime`, `unscaledTime` | ro | the frame delta before `timeScale` (0 while paused or held) and its sum: `Time.unscaledDeltaTime` / `Time.unscaledTime` |
| `maxDeltatime` | rw | cap of a frame's delta (default 0.25 s; values <= 0 are ignored with a warning): `Time.maximumDeltaTime` |
| `updateTime` | rw | fixed step in seconds (default 1/60), Unity's `Time.fixedDeltaTime`. Also `Engine.setUpdateTimeMS(ms)` |
| `timeScale` | rw | game speed (Unity's `Time.timeScale`): scales the frame delta, physics steps, actions, animations, tweens, particles. 1 = real time, 0 = frozen (frames still draw, `onUpdate` runs with delta 0). Clamped to [0, 100] |
| `fixedDeltatime` | rw | the capture frame time, `Time.captureDeltaTime` (prefer that name); 0 (default, and in an exported game) = measured frames; when > 0 every frame advances exactly this many seconds (before `timeScale`): captures, reproducible runs. NOT the fixed step: `Time.fixedDeltaTime`. Reading this name logs one warning per Play |
| `gameTime` | ro | scaled seconds the update loop has run since the game started (not while paused or held); 0 when the editor's Play starts, before the scripts' `init` |
| `frameCount` | ro | frames the update loop has run since the game started (not while paused or held); 0 when the editor's Play starts |
| `interpolationAlpha` | ro | fixed-step interpolation factor: how far the frame is between the last fixed step and the next (bodies are drawn this far from their pose before the last step) |
| `framerate` | ro | fps (measured) |
| `targetFrameRate` | rw | Unity's `Application.targetFrameRate`: -1 (default) = the platform's rate (60 on mobile, every animation frame on the web, vsync-paced on desktops); desktops and the editor ignore it while `vSyncCount > 0`. Kept across scene loads |
| `vSyncCount` | rw | Unity's `QualitySettings.vSyncCount` 0..4 (present every Nth vblank); starts from the project's VSync; mobile and web ignore it |
| `dynamicBatching` | rw | Dynamic Batching (Project Settings > Graphics, on by default): consecutive Sprites, small meshes and UI elements that share a material draw as one draw call, the same image. Starts from the project's setting and goes back to it when Play stops (`jasper://docs/profiling`, Dynamic Batching) |
| `isFocused` | ro | Unity's `Application.isFocused` (true at start) |
| `isVisible` | ro | false while the window can't be seen: the game updates without drawing (true at start, always on Android and iOS) |
| `isDevelopmentBuild` | ro | Unity's `Debug.isDebugBuild`: true in the editor's Play and in exports built with the Debug build type |
| `systemTime` | ro | |
| `canvasWidth`, `canvasHeight` | ro | current canvas, never 0: in `init()` the first frame's layout where the screen is known before the view (desktop windows, web, iOS); on Android the project size, and `onCanvasChanged` fires before the first `onUpdate` when the window differs |
| `preferredCanvasWidth`, `preferredCanvasHeight` | ro | project canvas size |
| `setCanvasSize(w, h)` | static fn | |
| `viewRect` | ro | `Rect` |
| `scalingMode` | rw | `Scaling.*` |
| `getPixelsPerUnit()` | static fn | the project's Pixels Per Unit (1-256, default 1: a world unit is a pixel); sprites and tilemaps with `pixelsPerUnit` 0 take it |
| `setDefaultTextureFilter(f)`, `getDefaultTextureFilter()` | static fn | the filter every Texture made from now on starts with (`TextureFilter.NEAREST` or `LINEAR`; the project's Default Filter Mode at start): a `Sprite:setTexture` of pixel art stays crisp; saved references keep theirs |
| `setAtmosphereQuality(q)`, `getAtmosphereQuality()`, `resetAtmosphereQuality()` | fn | the volumetric fog and clouds tier (`AtmosphereQuality.*`): overrides the project's per-platform one until reset |
| `textureStrategy` | rw | `TextureStrategy.*` |
| `setTextureQuality(q)`, `getTextureQuality()` | static fn | 0 (full) to 3 (an eighth): top mips dropped from streamable textures at load (Unity's Global Mipmap Limit); sprites and UI keep theirs. The export sets the platform's from Project Settings > Texture |
| `setTextureMemoryBudget(mb)`, `getTextureMemoryBudget()`, `getTextureMemoryUsage()` | static fn | MB of resident textures (0 = unlimited); over it the largest streamable textures drop mips (each keeps 64 px). Usage is in bytes |
| `setTextureLowMemoryFallback(bool)`, `isTextureLowMemoryFallback()` | static fn | RGB565 / RGBA4444 instead of RGBA8 when a GL device samples none of a texture's formats |
| `isTextureFormatSupported(name)` | static fn | `"BC7"`, `"ASTC_6x6"`, `"ETC2_RGBA8"`...: the GPU samples it with filtering (`jasper://docs/textures`) |
| `useDegrees` | rw | default `true`: all engine angles are degrees |
| `scene` | rw | main scene (also `Engine.getScene()`, `Engine.setScene(s)`) |
| `getMainScene()`, `getLastScene()`, `addSceneLayer(s)`, `removeScene(s)`, `removeAllSceneLayers()`, `removeAllScenes()`, `isSceneRunning(s)`, `executeSceneOnce(s)`, `hasScenesToExecuteOnce()` | static fn | multi-scene control |
| `pauseGameEvents(bool)` | static fn | |
| `mouseCursor` | rw | `CursorType.*` |
| `mouseMode` | rw | `MouseMode.*` |
| `setMousePosition(x, y)` | static fn | |
| `callMouseInTouchEvent`, `callTouchInMouseEvent`, `allowEventsOutCanvas`, `ignoreEventsHandledByUI` | rw | input routing flags; `callTouchInMouseEvent` (the mouse is also finger 0) starts at Project Settings > Input > Simulate Touch From Mouse (`input.simulate_touch_from_mouse`) |
| `isUIEventReceived()` | static fn | |
| `platform` | ro | `Platform.*` |
| `graphicBackend` | ro | `GraphicBackend.*` |
| `openGL` | ro | bool |
| `asyncLoading` | rw | |
| `isViewLoaded()`, `startAsyncThread()`, `commitThreadQueue()`, `endAsyncThread()`, `isAsyncThread()` | static fn | |
| `getQueuedResourceCount()` | static fn | asset jobs queued or running (reads included): 0 only once loading is idle |
| `setMaxResourceLoadingThreads(n)` | static fn | the most workers asset (Background) jobs take at once, applied live; 0 = derived from the reserved frame workers |
| `framebuffer` | rw | |
| `clearAllSubscriptions()`, `clearComponentSubscriptions()` | static fn | do not call from gameplay scripts |
| event objects (`onUpdate`, `onFixedUpdate`, ... see 1.3) | static props | use via `RegisterEngineEvent` |

### 2.2 Input (all static)

Functions:

| Function | Returns |
|---|---|
| `Input.isKeyPressed(key)`, `Input.getKey(key)` | bool, key currently held |
| `Input.getKeyDown(key)`, `Input.getKeyUp(key)` | bool, pressed / released this frame (both true for a tap inside one frame; the fixed step's window in `onFixedUpdate`) |
| `Input.isMousePressed(button)`, `Input.getMouseButton(button)` | bool, button held |
| `Input.getMouseButtonDown(button)`, `Input.getMouseButtonUp(button)` | bool, this frame |
| `Input.getGamepadButtonDown(id, button)`, `Input.getGamepadButtonUp(id, button)` | bool, this frame |
| `Input.getMouseDelta()` | `Vector2`, canvas pixels moved this frame |
| `Input.getMouseScrollDelta()` | `Vector2`, wheel offsets of this frame |
| `Input.getTouchCount()`, `Input.getTouch(i)` | this frame's touches (0-based, nil out of range): the fingers down, then those lifted in the frame: `{pointer, position, phase, delta, startPosition, time, began}` plus Unity's fields (below) |
| `Input.getTouchDown(pointer)`, `Input.getTouchUp(pointer)` | bool, this frame |
| `Input.getPointerLockState()` | `Input.POINTER_UNLOCKED` / `POINTER_PENDING` / `POINTER_LOCKED` |
| `Input.getPenPressure()` | number, the latest pointer input's pressure: 0..1 for a pen or stylus, -1 for a mouse or a finger |
| `Input.isTouch()` | bool, any touch active |
| `Input.isMouseEntered()` | bool |
| `Input.getMousePosition()` | `Vector2` |
| `Input.getMouseScroll()` | `Vector2`, deprecated: the last wheel event, never reset (use `getMouseScrollDelta`) |
| `Input.getTouchPosition(pointer)` | `Vector2` |
| `Input.numTouches()` | integer |
| `Input.findTouchIndex(pointer)` | integer |
| `Input.getTouches()` | list of the fingers down now, each a table `{pointer, position, phase, delta, startPosition, time, began}` |
| `Input.isGamepadConnected(id)`, `Input.getGamepadName(id)`, `Input.isGamepadButtonPressed(id, button)`, `Input.getGamepadAxis(id, axis)`, `Input.numGamepads()`, `Input.getGamepadId(index)` | gamepad |
| `Input.getModifiers()` | bitmask of `Input.MODIFIER_*` |
| `Input.deviceOrientation` (property) | `DeviceOrientation.*`: how the device is held; `Unknown` on desktops and flat Android devices |
| `Input.acceleration` (property) | `Vector3`, the accelerometer in g (x right, y up, z toward you; face up `(0, 0, -1)`), turned with `Screen.orientation` while `Input.compensateSensors`. The first read starts the sensor and reads `(0, 0, 0)` until its first sample: calibrate once `Input.accelerationEventCount > 0`. `(0, 0, 0)` without an accelerometer |
| `Input.accelerationEventCount` (property) | integer, accelerometer samples this frame (starts the sensor too) |
| `Input.hasAccelerometer` (property) | bool: false on desktops and on the web until a sample comes |
| `Input.compensateSensors` (property) | bool, default true (Unity's): `acceleration` turned with the screen orientation; false: the device's frame |

Unity-style polling with edges, touches and input actions (details: `jasper://docs/input`).
`key` is an `Input.KEY_*` code or a control name (`"space"`, `"a"`, `"left_shift"`,
`"mouse_left"`, `"gamepad_a"`; Unity spellings like `"left ctrl"`, `"joystick button 0"` too):

| Function / property | Returns |
|---|---|
| `Input.getKey(key)`, `Input.getKeyDown(key)`, `Input.getKeyUp(key)` | bool: held / pressed this frame / released this frame |
| `Input.getMouseButton(b)`, `getMouseButtonDown(b)`, `getMouseButtonUp(b)` | bool; `b` 0 left, 1 right, 2 middle |
| `Input.getGamepadButtonDown(id, button)`, `getGamepadButtonUp(id, button)` | bool; `id` -1 any pad; `button` `Input.GAMEPAD_BUTTON_*` or a name |
| `Input.anyKey`, `Input.anyKeyDown` (properties) | bool: any key, mouse or gamepad button held / pressed this frame. `Input.anyKeyDown()` works too (S22's spelling: a boolean called without arguments gives itself back) |
| `Input.inputString` (property) | UTF-8 text typed this frame (`"\b"` backspace, `"\n"` return) |
| `Input.mouseDelta`, `Input.mouseScrollDelta` (properties) | `Vector2`: movement this frame (canvas px, y down; works captured), wheel steps (y up) |
| `Input.getPressedControl()` | string or nil: the first control pressed this frame (`"space"`, `"mouse_left"`, `"gamepad_a"`, `"left_x+"`) |
| `Input.touchCount`, `Input.touches` (properties), `Input.getTouch(index)` (0-based), `Input.getTouchById(fingerId)` | Unity's touches this frame (ended/cancelled ones included in their last frame): `Touch` or nil |
| `Input.multiTouchEnabled` (rw, default true), `Input.touchSupported` | false: only the first finger is reported / `System.isTouchDevice()` |
| `Input.isPointerOverUI([pointerId])` | bool: the pointer (-1 the mouse, a finger's `fingerId`; none: the mouse or any finger) is over UI that takes events (component UI or HTML content) or held by it (1.7) |
| `Input.getAxis(name)`, `Input.getAxisRaw(name)` | number: the action's smoothed / raw value (-1..1, button 0..1; mouse movement unclamped). `name`: an action of the actions asset's "Input Manager" map, else the first of that name by map priority, or `"Map/Action"` |
| `Input.getButton(name)`, `getButtonDown(name)`, `getButtonUp(name)` | bool |
| `Input.getVector(xName, yName)` | `Vector2`, length <= 1 |
| `Input.hasAction(name)`, `Input.getActionNames()` | bool / string list |
| `Input.setActionEnabled(name, enabled)`, `Input.isActionEnabled(name)` | a disabled action reads 0 / false |
| `Input.simulateButton(name, pressed [, source])`, `Input.simulateAxis(name, value [, source])`, `Input.addAxisDelta(name, delta [, source])`, `Input.clearSimulated([source])` | virtual sources (like an on-screen control); `source` a name (default `"script"`) or `self` (cleared with the instance) |
| `Input.getBindings(name)` | list of binding tables (`kind`, `positive`, ...) |
| `Input.setBindings(name, bindings)`, `Input.resetBindings([name])` | `true` or `false, error` / runtime rebinding over the asset's bindings (dropped at Play stop) |
| `Input.exportBindings()`, `Input.importBindings(json)` | the overrides as JSON text / `true` or `false, error` |

Default actions (Unity's Input Manager, the "Input Manager" map of a project without an actions
asset): `Horizontal`, `Vertical`, `Fire1`, `Fire2`, `Fire3`, `Jump`, `Mouse X`, `Mouse Y`,
`Mouse ScrollWheel`, `Submit`, `Cancel`. An unknown action name logs one error and reads 0 / false.

`Touch` (a table): `fingerId` (= `pointer`), `phase` (`TouchPhase.Began`, `Moved`, `Stationary`,
`Ended`, `Canceled`: the values of `Input.TOUCH_*`), `position`, `startPosition`, `deltaPosition`
(= `delta`, canvas px, y down), `deltaTime` (unscaled s since it last moved), `tapCount`, `time`
(s since it touched), `began` (true with `Began` only: a tap lifted before the next frame is `Began`,
then `Ended` the frame after).

Constants (static properties, integers, no parentheses):

- Keys: `Input.KEY_A` .. `Input.KEY_Z`, `Input.KEY_0` .. `Input.KEY_9`, `KEY_SPACE`,
  `KEY_ENTER`, `KEY_ESCAPE`, `KEY_TAB`, `KEY_BACKSPACE`, `KEY_INSERT`, `KEY_DELETE`,
  `KEY_LEFT`, `KEY_RIGHT`, `KEY_UP`, `KEY_DOWN`, `KEY_PAGE_UP`, `KEY_PAGE_DOWN`, `KEY_HOME`,
  `KEY_END`, `KEY_CAPS_LOCK`, `KEY_SCROLL_LOCK`, `KEY_NUM_LOCK`, `KEY_PRINT_SCREEN`,
  `KEY_PAUSE`, `KEY_F1` .. `KEY_F25`, `KEY_KP_0` .. `KEY_KP_9`, `KEY_KP_DECIMAL`,
  `KEY_KP_DIVIDE`, `KEY_KP_MULTIPLY`, `KEY_KP_SUBTRACT`, `KEY_KP_ADD`, `KEY_KP_ENTER`,
  `KEY_KP_EQUAL`, `KEY_LEFT_SHIFT`, `KEY_LEFT_CONTROL`, `KEY_LEFT_ALT`, `KEY_LEFT_SUPER`,
  `KEY_RIGHT_SHIFT`, `KEY_RIGHT_CONTROL`, `KEY_RIGHT_ALT`, `KEY_RIGHT_SUPER`, `KEY_MENU`,
  `KEY_APOSTROPHE`, `KEY_COMMA`, `KEY_MINUS`, `KEY_PERIOD`, `KEY_SLASH`, `KEY_SEMICOLON`,
  `KEY_EQUAL`, `KEY_LEFT_BRACKET`, `KEY_BACKSLASH`, `KEY_RIGHT_BRACKET`, `KEY_GRAVE_ACCENT`,
  `KEY_WORLD_1`, `KEY_WORLD_2`, `KEY_UNKNOWN`, `KEY_LAST`.
  On Android the system Back button or gesture arrives as a `KEY_ESCAPE` press (released on
  the next frame); volume and other device keys stay with the system.
- Mouse: `Input.MOUSE_BUTTON_LEFT`, `MOUSE_BUTTON_RIGHT`, `MOUSE_BUTTON_MIDDLE`,
  `MOUSE_BUTTON_1` .. `MOUSE_BUTTON_8`, `MOUSE_BUTTON_LAST`.
- Modifiers: `Input.MODIFIER_SHIFT`, `MODIFIER_CONTROL`, `MODIFIER_ALT`, `MODIFIER_SUPER`,
  `MODIFIER_CAPS_LOCK`, `MODIFIER_NUM_LOCK`.
- Touch phases: `Input.TOUCH_BEGAN`, `TOUCH_MOVED`, `TOUCH_STATIONARY`, `TOUCH_ENDED`,
  `TOUCH_CANCELED`. Pointer lock: `Input.POINTER_UNLOCKED`, `POINTER_PENDING`, `POINTER_LOCKED`.
  Frames and fixed steps: `jasper://docs/input`.
- Gamepad buttons: `Input.GAMEPAD_BUTTON_A`, `_B`, `_X`, `_Y`, `_LEFT_BUMPER`,
  `_RIGHT_BUMPER`, `_BACK`, `_START`, `_GUIDE`, `_LEFT_THUMB`, `_RIGHT_THUMB`, `_DPAD_UP`,
  `_DPAD_RIGHT`, `_DPAD_DOWN`, `_DPAD_LEFT`, `_LAST`, `_CROSS`, `_CIRCLE`, `_SQUARE`,
  `_TRIANGLE` (full names `Input.GAMEPAD_BUTTON_<X>`).
- Gamepad axes: `Input.GAMEPAD_AXIS_LEFT_X`, `_LEFT_Y`, `_RIGHT_X`, `_RIGHT_Y`,
  `_LEFT_TRIGGER`, `_RIGHT_TRIGGER`, `_LAST`.

### 2.2.2 InputActions (static) and InputAction

Maps of actions bound to controls, from an `.inputactions` asset (`jasper://docs/input`).

| Function | Notes |
|---|---|
| `InputActions.load(path)`, `loadDefault(path)`, `unload()`, `isLoaded()`, `getAssetPath()` | a path in the assets directory |
| `InputActions.get("Map/Action")` | `InputAction` or nil |
| `InputActions.getMap(name)` | `InputActionMap`: `enabled` (rw), `priority` (rw), `gamepad` (rw, -1 any), `enable()`, `disable()`, `setGamepad(id)`, `getActions()` |
| `InputActions.enableMap(name, on)`, `isMapEnabled`, `setMapPriority`, `getMapPriority`, `setGamepad(map, id)`, `getGamepad` | |
| `InputActions.setVirtual(name, number or Vector2)`, `getVirtual(name)` | `virtual/<name>` controls |
| `InputActions.bindVirtualStick(element, name)`, `bindVirtualButton(element, name)`, `unbindVirtualControl(element)` | HTML UI on-screen controls |
| `InputActions.inject(action, number or Vector2, windows)`, `releaseInjected(action)` | 0 windows: a tap, -1: until released |
| `InputActions.startRebind(action, bindingId, {groups, exclude, cancel, timeout}, fn(result))`, `cancelRebind()`, `isRebinding()` | `result.status` completed, canceled or timed_out; `result.path` |
| `InputActions.getConflicts(action, bindingId)` | list of `{action, id, path, groups}` |
| `InputActions.getBindingPath(id)`, `setOverride(id, path)`, `removeOverride(id)`, `saveOverrides()`, `loadOverrides()`, `resetOverrides()` | overrides persist in UserSettings |
| `InputActions.setBindingProcessorOverride(id, {scale, invert, invertX, invertY})`, `getBindingProcessorOverride(id)`, `removeBindingProcessorOverride(id)` | a player's sensitivity and invert: `scale`, `invert` replace the asset's, `invertX`/`invertY` flip one component; saved, loaded and reset with the overrides |
| `InputActions.getBinding(id)` | `InputBinding`: `id`, `path`, `displayName`, `composite`, `overridden`, `getDisplayName()`, `getGroups()`, `getParts()` |
| `InputActions.getBindingDisplayName(id)`, `getControlDisplayName(path)`, `isControlBound(path)` | "Space", "Ctrl+S", "Left Stick" |
| `InputActions.defaultDeadzone` | rw, 0.15 |
| `InputActions.currentScheme`, `currentPointer`, `gamepadFamily`, `lastGamepad` | read-only: `"Keyboard&Mouse"`, `"Gamepad"`, `"Touch"` (`InputScheme.KeyboardMouse`...); `"Xbox"`, `"PlayStation"`, `"Nintendo"`, `"Generic"` (`GamepadFamily.Xbox`...); -1 before any pad |
| `InputActions.onSchemeChanged = function(scheme, previous) end` | once per frame that switched |
| `InputActions.setSchemeOverride(scheme or nil)`, `getSchemeOverride()` | forces the scheme; nil: back to the tracked one |
| `InputActions.getActionDisplayName(action, scheme?)`, `getActionGlyph(action, scheme?)`, `getBindingGlyph(id)` | the action's first binding in the scheme (default current): "Cross", `"gamepad/playstation/cross"`; "" without one |

`InputAction`: `readValue()`, `readVector2()`, `isPressed()`, `wasPressedThisFrame()`,
`wasReleasedThisFrame()`, `getHeldTime()`, `getPhase()` / `phase` (`InputActionPhase.WAITING`,
`STARTED`, `PERFORMED`, `CANCELED`), `name`, `mapName`, `path`, `type` (`InputActionType.BUTTON`,
`AXIS`, `VECTOR2`), `consumedBy`, `getBindings()`, and the events `onStarted`, `onPerformed`,
`onCanceled` (assign a function; it gets an `InputActionEvent`: `action`, `phase`, `value`,
`vector2`, `consume()`).

### 2.2.1 Jobs (static, read-only)

The engine's job system runs asset loading and engine work on worker threads. Lua states are
single-threaded, so scripts never submit jobs; these only report.

| Function | Returns |
|---|---|
| `Jobs.getWorkerCount()` | worker threads (0 in single-thread mode: web without threads) |
| `Jobs.isSingleThreaded()` | bool |
| `Jobs.getQueuedCount(lane)` | jobs queued in `JobLane.High`, `JobLane.Normal` or `JobLane.Background` |
| `Jobs.getRunningCount(lane)` | jobs running in that lane |

`ThreadPoolManager` is deprecated (one release): `ThreadPoolManager.getInstance():getQueueSize()`
returns the Background lane's queue; `initialize` and `shutdown` warn once and do nothing.

### 2.3 Log (static) and DebugOverlay

`Log.print(...)` (= `Log.info(...)`), `Log.verbose(...)` (trace), `Log.debug(...)` (debug builds
only), `Log.warn(...)`, `Log.error(...)`: any values, joined with tabs (`tostring`), like Lua's
`print`, which logs an info line too. Every line goes to the engine log: the editor's Console (Play
and edit time), the platform log of an exported game (logcat, the terminal), the on-device console
and its ring buffer. Lines of Lua carry a Lua traceback per Project Settings > Debug > Log Stack
Traces (default: warnings and errors); a Lua error's `stack traceback:` is split off into
`stackTrace`.

Lua's records are in the `lua` category and carry the chunk and line they were logged from
(the Console's details pane, `read_console`'s `source`). More than 200 identical messages a
second are held back and summed up in one `suppressed N similar messages` line.

- `Log.category(name)`: a category of your own, created on first use, with
  `:trace(s) :debug(s) :info(s) :warn(s) :error(s)` (`local net = Log.category("net")`,
  `net:warn("lag")`). The Console filters by category.
- `Log.setLevel(level [, category])`: the lowest level logged (`"trace"`, `"debug"`, `"info"`,
  `"warn"`, `"error"`, `"fatal"`, `"off"`) for `lua` or the named category; false for an
  unknown level name. `Log.getLevel([category])` reads it back. A line below it reaches nothing,
  the buffer included.

The buffer and its listeners see every record of the engine log (C++ `JE_LOG_*` and `Log::*` of
any category too, from any thread):

| Name | Kind | Notes |
|---|---|---|
| `Log.onMessageReceived` | event | Unity's `Application.logMessageReceived`: `RegisterEvent(self, Log.onMessageReceived, "onLog")`, `function M:onLog(message, stackTrace, level)`; main thread (worker-thread lines at the next frame start); lines logged inside a handler are not re-dispatched |
| `Log.getEntries([maxCount [, levels]])` | fn | buffered lines, oldest first (the newest `maxCount`; `levels` a list of `LogLevel`): `{id, category, level, message, stackTrace, time, frame, mainThread, fromLua}` |
| `Log.count(level)` | fn | lines of that level since the last clear |
| `Log.clear()` | fn | empties the buffer and the counts |
| `Log.bufferSize` | rw | lines kept (default 500, Project Settings > Debug; 0 = none, at most 100000) |
| `LogLevel.TRACE` (= `VERBOSE`), `DEBUG`, `INFO`, `WARN`, `ERROR`, `FATAL` | enum | 0 - 5, the engine log's one level scale: compare with the names, not numbers |

`DebugOverlay` (static), the on-device console and stats overlay (Unity's IngameDebugConsole and
Graphy), details in `jasper://docs/debugging`:

| Name | Kind | Notes |
|---|---|---|
| `enabled` | rw | master switch (initial value: Project Settings > Debug > Overlay and the build type); works in any build |
| `showConsole()`, `hideConsole()`, `toggleConsole()` | fn | no-ops (warned once) while not enabled |
| `consoleVisible` | ro | |
| `statsMode` | rw | `DebugOverlay.STATS_OFF`, `STATS_FPS`, `STATS_FULL` (another value raises an error) |
| `consoleTab` | rw | `"console"` or `"variables"` (the Variables tab; another value raises an error) |
| `getStats()` | fn | `{fps, frameMs, frameMsAvg, frameMsMin, frameMsMax, frameMs1PercentLow, drawCalls, instances, triangles, processMemoryBytes, luaMemoryBytes, audioVoices, audioVoicesMax, audioVoiceTails, bodies2D, bodies3D, entities, scenes, coroutines, timers, htmlUiDrawCalls}`; works while not enabled |
| `addCommand{name, description, aliases, args, cheat, run, complete, owner}` | fn | a typed console command: `args` `{name, type, optional, default, min, max, choices}` (`string`, `int`, `float`, `bool`, `enum`, `vector3`, `gameobject`, `rest`); `run(args, call)` gets them by name and position, `call:print(...)`, `call:fail(msg)`, its return is the result's `value`; `true` or `false, reason` |
| `addCommand(name, description, fn [, owner])` | fn | the old form: `fn(args)` gets a list of strings; names `[a-z0-9_.-]`; removed with its script (`owner`, default the calling method's `self`) |
| `executeCommand(line)` | fn | `{ok, status, command, lines, log, value, error, usage, cheat}`; the game's call, never gated |
| `completeCommand(line [, cursor])`, `getCommands()`, `removeCommand(name)` | fn | `{replacement, candidates, start}`; `{name, description, usage, aliases, cheat, builtIn, args}` each |
| `commandsEnabled` | rw | Project Settings > Debug > Console Commands: the field, agents and `--command` may type commands |
| `cheatsUsed`, `onCheatUsed`, `resetCheatsUsed()` | ro, event, fn | a `cheat = true` command ended ok (the event fires once, with its name) |
| `addVariable{name, type, default, min, max, choices, description, cheat, onChanged, owner}` | fn | a console variable (`string`, `int`, `float`, `bool`, `enum`, `vector3`; never saved): its handle (`.value` rw, `.name`, `.default`, `:reset()`, `:isDefault()`) or `nil, reason`; typing its name prints it, `name value` sets it clamped to `min`/`max`; `onChanged(value, previous)`; a `cheat` one reverts when Console Commands turns off and at Play stop |
| `getVariable(name)`, `setVariable(name, value)`, `removeVariable(name)` | fn | the value (nil when none); the result table (silent, never a cheat; `value.clamped`); true when it went |
| `getVariables()`, `differences()` | fn | the variables as `help` describes them; `{name, value, default, cheat}` of each off its default |

`Debug` (static): script debugging, details in `jasper://docs/debugging` (sections 10-12):

| Name | Kind | Notes |
|---|---|---|
| `drawLine(from, to [, color] [, duration] [, depthTest])` | fn | Unity's `Debug.DrawLine`; `color` a `Vector4` or `Vector3` (white), `duration` 0 one fixed step (stays while paused), seconds (unscaled), -1 until the scene unloads; depth tested by default |
| `drawRay(origin, direction, ...)` | fn | the ray is `direction` long |
| `drawWireBox(center, size [, rotation] [, color] [, duration] [, depthTest])` | fn | `rotation` a `Quaternion` |
| `drawWireSphere(center, radius, ...)` | fn | three circles |
| `drawText(position, text, ...)` | fn | faces the camera, on top unless `depthTest` is true, at most 63 characters |
| `clear()` | fn | every shape of every scene |
| `drawEnabled` | ro | the calls record now (Play or a development player, Project Settings > Debug > Debug Draw); off, a call does nothing |
| `breakPlay()` | fn | Unity's `Debug.Break`: pauses the editor's Play at the end of this frame and logs the line; nothing in exports |

```lua
local function aim(scene, muzzle, forward, health)
    local hit = Physics.raycast(scene, muzzle, forward, 30)
    Debug.drawRay(muzzle, forward * 30, hit and Vector4(1, 0, 0, 1) or Vector4(0, 1, 0, 1))
    if health < 0 then Debug.breakPlay() end
end
```

### 2.4 PlayerPrefs / UserSettings (static, persistent key/value)

Unity's PlayerPrefs, lowerCamel: `PlayerPrefs.getInt(k [, default=0])`, `setInt(k, v)`,
`getFloat(k [, default=0.0])`, `setFloat(k, v)`, `getString(k [, default=""])`,
`setString(k, v)`, `hasKey(k)`, `deleteKey(k)`, `deleteAll()`, `save()`.

```lua
PlayerPrefs.setInt("Minigame_Money", PlayerPrefs.getInt("Minigame_Money") + 10)
if not PlayerPrefs.hasKey("OnboardingDone") then showOnboarding() end
PlayerPrefs.setString("progress", Json.encode(progress))   -- a table: through Json
PlayerPrefs.save()                                          -- after an important write
```

`UserSettings` is the same store with more types (PlayerPrefs reads what it wrote):
getters with an optional default `UserSettings.getBoolForKey(k [, def])`, `getIntegerForKey`,
`getLongForKey`, `getFloatForKey`, `getDoubleForKey`, `getStringForKey`, `getDataForKey`;
setters `setBoolForKey(k, v)`, `setIntegerForKey`, `setLongForKey`, `setFloatForKey`,
`setDoubleForKey`, `setStringForKey`, `setDataForKey`; `hasKey(k)`, `deleteKey(k)` (=
`removeKey(k)`), `deleteAll()`, `save()`.

- Read a key with the type you wrote it with (as in Unity): another type gives the default
  (Android keeps the types, desktop and web store text). Getters never raise: a stored value
  that does not read as the type asked for gives the default, with a warning once per key.
- `hasKey` is true for a stored empty string, and `getString` returns that `""`.
- `setInt` takes an integer within 32 bits (`6 / 2` is fine, `3.5` raises "integer expected";
  larger: `UserSettings.setLongForKey`); `setString` takes a string (`Json.encode` tables).
- Numbers are written the same in every locale (`0.5`, never `0,5`).
- `deleteKey` of a missing key does nothing; `deleteAll` removes every key of this game (on
  iOS/macOS the keys the game wrote or read back, never other SDKs' entries such as ad consent).
- Keys are non-empty strings without zero bytes (`PlayerPrefs` raises, `UserSettings` logs and
  ignores them); values may hold any bytes.

When values reach the disk (call `save()` after an important write; a crash loses at most
the last second on desktop):

| Platform | Store | Written |
|---|---|---|
| Editor (Play) | `<project>/.jasperengine/user/rundata/UserSettings.xml` (Edit > Clear User Settings (PlayerPrefs)..., MCP `user_settings`) | a second after a change, on `save()`, on Play stop |
| Desktop exports | `UserSettings.xml` in the user data folder (`data://`, below) | a second after a change, on `save()`, app pause, quit |
| Android | SharedPreferences `UserSettings` | at once in the background; `save()` waits for it |
| iOS / macOS app | NSUserDefaults | by the system; `save()` synchronizes |
| Web | localStorage, keys `<identifier>/<key>` | at once |

### 2.4.1 Json (static)

`Json.encode(value [, opts])` -> string, `Json.decode(text [, opts])` -> value; both raise
on errors with the place (`Json.encode: cannot encode a function at $.player.onHit`,
`Json.decode: syntax error at line 3, column 14: unexpected '}'; expected string literal`).
`Json.tryEncode` / `Json.tryDecode` return `nil, message` instead (a valid `null` gives
`Json.null`, so `nil` always means failure). `Json.readFile(path [, opts])` and
`Json.writeFile(path, value [, opts])` are below (2.4.2).

```lua
local t = Json.decode(response)           -- JsonConvert.DeserializeObject
local ts = t.utc_timestamp
local body = Json.encode({playerID = id}) -- JsonConvert.SerializeObject
local ok, err = Json.tryDecode(text)       -- untrusted text: no raise
Log.print(Json.encode(state, {pretty = true}))
```

| Lua | JSON |
|---|---|
| table with keys exactly `1..n` (n >= 1) | array |
| empty table | `[]` (`{}` with `Json.object(t)` or `{emptyTable = "object"}`) |
| any other table | object (integer keys as `"1"`; other key types are an error) |
| `Json.array(t)` / `Json.object(t)` (marks `t`, returns it) | always array / object (a marked array with holes is an error; its keys other than `1..n` are not written) |
| integer / float | integer / number with a decimal point (`1` / `1.0`); NaN and infinities are an error |
| string | string (must be UTF-8; `invalidUtf8 = "replace"` or `"ignore"`) |
| `Json.null` (`Json.isNull(v)`) | `null` |
| `Vector2/3/4`, `Quaternion` | `{"x":..,"y":..[,"z"][,"w"]}` |
| a value whose metatable has `__tojson(self)` | what it returns |
| function, thread, other userdata, a cycle, nesting deeper than 512 | error with the path |

Decoding: objects and arrays are tables (empty ones marked, so `Json.encode(Json.decode(s))`
keeps `[]` and `{}`; a decoded `[]` stays an array only while it is empty: once it has keys,
they decide, as for an unmarked table), integers are Lua integers (`1.0`, `1e2`, and integers beyond int64 are
floats), `null` is `Json.null` (`{null = "nil"}`: omitted from objects, holes in arrays).
Object keys are written sorted. Options: encode `pretty` (indent 2), `indent` (0..64),
`invalidUtf8` (`"error"`/`"replace"`/`"ignore"`), `emptyTable` (`"array"`/`"object"`);
decode `null` (`"sentinel"`/`"nil"`), `allowComments`. Unknown option names raise (typos).

### 2.4.1.1 Base64 (static)

`Base64.encode(bytes)` -> string: RFC 4648 Base64 of a Lua string's bytes (zeros included),
alphabet `A-Z a-z 0-9 + /`, padded with `=` (`Convert.ToBase64String`); a non-string raises.
`Base64.decode(text)` -> the bytes as a string, or `nil, message`, never a raise, for text
from a save (`Convert.FromBase64String`). Padding may be left out, and where it is used it must
be right. Whitespace or line breaks, the URL-safe `-` `_`, and any other character give `nil` and
the byte where the problem is.

```lua run
local text = Base64.encode("id=7,count=3")      -- "aWQ9Nyxjb3VudD0z"
local bytes, err = Base64.decode(text)          -- "id=7,count=3", nil
local none, why = Base64.decode("aWQ9 Nyxj")    -- nil, "invalid character ' ' at byte 5 ..."
```

### 2.4.2 Files and saves (File.*, data://)

| Function | Returns |
|---|---|
| `File.readText(path)` | the whole file (bytes as they are), or `nil, message` |
| `File.writeText(path, text)` | `true`, or `nil, message`; atomic (a crash leaves the old or the new file), makes missing folders |
| `File.appendText(path, text)` | `true`, or `nil, message` (not atomic; makes the file) |
| `File.exists(path)` | boolean (files and folders) |
| `File.remove(path)` | `true` (also when nothing was there), or `nil, message`; files only |
| `File.makeDirs(path)` | `true`, or `nil, message` |
| `File.list(dir)` | sorted names of the files and folders of a `data://`, `asset://` or `lua://` folder (packed or loose), or `nil, message` |
| `Json.readFile(path [, opts])` | the decoded value, or `nil, "not found: data://save.json"` / `nil, "data://save.json: syntax error at ..."` |
| `Json.writeFile(path, value [, opts])` | `true`, or `nil, message` (encode error or write error) |

Paths: `data://x` is the user data folder (Unity's `Application.persistentDataPath`), the
only writable one; `asset://x` (the assets folder; Unity `Resources`/`StreamingAssets`) and
`lua://x` (the Lua folder) are read-only and work inside an Android APK and a packed export;
a bare relative path means `data://`; `..` segments and unknown `scheme://` are refused;
absolute paths are read on desktop and in the editor only. Wrong argument types raise;
file problems return `nil, message` ("not found: ...", "permission denied: ...",
"read-only path: asset://...").

```lua
-- save / load a table
local ok, err = Json.writeFile("data://garden.json", {coins = 120, plots = plots})
if not ok then Log.warn("save failed: " .. err) end
local state = Json.readFile("data://garden.json") or {coins = 0, plots = {}}
```

Where `data://` is: the editor's Play mode `<project>/.jasperengine/user/rundata`; a prebuilt
desktop player its working directory (`run_build`'s: the build's folder); desktop Compile
builds a per-user folder named after Project Settings `application.identifier` (the project
name when it is the default): Linux `$XDG_DATA_HOME/<id>` (`~/.local/share/<id>`), Windows
`%APPDATA%\<id>`, macOS `~/Library/Application Support/<id>` (older builds saved in the
working directory: `UserSettings.xml` is copied over once; other files they wrote there are
not); Android the app's internal files; iOS Documents; Web `/datafs` (IndexedDB).

Web: files persist in IndexedDB. `File.writeText`, `Json.writeFile` and `File.remove` store
within half a second (and when the tab is hidden); `System.syncFileSystem()` stores now.
The first scene starts once the saved files are restored (`System.isUserDataLoaded()`; at
most 3 s), so `init` reads them; if the restore takes longer, `data://` writes return
`nil, "the saved files are not restored yet ..."` until it is done (the restore would replace
them). Plain Lua `io` works with `FileData.getSystemPath("data://x")`
paths, but on Web call `System.syncFileSystem()` after writing.

Data assets (Unity ScriptableObjects) are the `.dataasset` files of 2.4.3; plain data a game only
reads can also be a JSON file (`Json.readFile("asset://levels/1.json", {allowComments = true})`)
or a Lua module every script `require`s.

### 2.4.3 DataAsset (static): Data Assets, Unity's ScriptableObject

A **data class** is a Lua module whose first lines hold `---@dataasset`: its `properties` (1.2,
without GameObject references: an asset outlives the scenes) are the fields of its assets, its
functions their methods. Make an asset with Assets > Create > Data Asset > <class> (or MCP
`edit_data_asset`); the Inspector edits its values, with undo. A script property typed with the
class name holds one.

```lua
-- lua/data/ItemData.lua
---@dataasset
local ItemData = {
    properties = {
        { name = "displayName", type = "string", default = "Item" },
        { name = "price", type = "int", default = 10 },
        { name = "icon", type = "asset", assetType = "texture" },
        { name = "upgrade", type = "ItemData" },
        { name = "tags", type = "list", of = "string" },
    }
}
function ItemData:label() return self.displayName .. " (" .. self.price .. ")" end
return ItemData
```

| Function | Returns |
|---|---|
| `DataAsset.load(pathOrGuid)` | the asset's table (path relative to the assets folder, `asset://`, or its GUID), or `nil, message` |
| `DataAsset.loadAll(className)` | every asset of the class the game ships, sorted by path (one that does not load is left out, warned), or `nil, message` |
| `DataAsset.create(className)` | a new table of the class with its defaults, of no file, or `nil, message` |
| `DataAsset.classOf(t)` / `DataAsset.pathOf(t)` | the class / file of an asset's table, `nil` for anything else (`pathOf` of a created one) |

```lua
local Shop = { properties = { { name = "featured", type = "ItemData" }, { name = "stock", type = "list", of = "ItemData" } } }
function Shop:start()
    print(self.featured:label())
    for _, item in ipairs(DataAsset.loadAll("ItemData")) do print(item.displayName, item.price) end
end
return Shop
```

- One table per asset and run: every property, list and `load` gets the same table, made on its first
  use (an asset's references to other Data Assets are their tables too; cycles are fine).
- Changes made to a table in the game stay in that run and are never written to the file (Unity's
  editor keeps them; JasperEngine never does). The next Play reads the files again.
- A field the file lacks has its class default; a value of no field (a field renamed in the class)
  stays in the file, unused, and the Inspector and `edit_data_asset` report it.
- Exports ship every `.dataasset` (references at their current paths) and an index of the classes
  (`je-dataassets.json`) for `loadAll`; C++ games read the JSON themselves.

### 2.4.4 SaveGame (static, save slots)

Game progress goes in `SaveGame`, not in hand-written JSON files: named slots (`slot1`,
`autosave`; `a-z 0-9 _ -`, at most 48) of namespaces (`main` by default) holding any Lua value
but functions and other userdata. Vectors, quaternions, integer keys, integers versus floats and
binary strings come back exactly (Json does not keep them). Writes run off the main thread;
every write is a new checksummed generation and the newest valid one is read, so a crash or a
damaged file costs at most the last save. Errors are values `{code, message, path?}`, never raised
(but wrong argument types). The full guide: `jasper://docs/saved-data`.

| Function | Returns |
|---|---|
| `SaveGame.write(slot, value [, opts])` | `true`, or `false, err` (`name`, `encode`, `too_large`, `newer_version`); `opts`: `namespace`, `meta` (save menu data), `requires`, `replaceAll`, `force`, `onComplete(ok, err)`, `owner` |
| `SaveGame.read(slot [, opts])` | `data, info` (`info.version`, `generation`, `savedAt`, `namespaces`, `meta`, `migratedFrom`, `recoveredFrom`, `problems`), or `nil, err` (`not_found`, `corrupt`, `newer_version`, `migration`) |
| `SaveGame.readAsync(slot, fn [, opts])` | nothing; `fn(data, info)` later on the main thread |
| `SaveGame.list()`, `SaveGame.info(slot)` | slots newest first: `slot, version, savedAt, size, generations, namespaces, meta, requires, status` |
| `SaveGame.exists(slot)`, `delete(slot)`, `flush([slot])`, `unload([slot])` | boolean / `true` or `false, err` |
| `SaveGame.getBackups(slot)`, `restoreBackup(slot, generation [, onComplete])` | generations `{generation, savedAt, version, size, valid}` / `true` or `false, err` |
| `SaveGame.version`, `SaveGame.addMigration(fromVersion, fn)` | the data version writes stamp; `fn(namespaces, info)` returns the namespaces upgraded to `fromVersion + 1` |
| `SaveGame.storage()` | `{used, quota, free}` (-1 when unknown) |

```lua
SaveGame.version = 2
SaveGame.addMigration(1, function(ns) ns.main.gold = ns.main.coins or 0; ns.main.coins = nil; return ns end)

local ok, err = SaveGame.write("slot1", {level = "forest", pos = Vector3(4, 0, 2), gold = 120},
    {meta = {title = "Forest"}, onComplete = function(done, e) if not done then Log.warn(e.message) end end})
SaveGame.write("slot1", {"sword", "shield"}, {namespace = "inventory"})   -- only this namespace re-encoded

local data, info = SaveGame.read("slot1")
if not data then Log.warn(info.code .. ": " .. info.message) end
for _, s in ipairs(SaveGame.list()) do Log.print(s.slot .. " " .. s.status) end
```

- `write` encodes the value at once (later changes to the table are not saved) and a `read`
  right after returns it, before it reaches the disk; `onComplete` runs in a later frame.
- Many writes to one slot coalesce (one file write in flight, one waiting): saving every frame
  is safe, but save at checkpoints. App pause, quit and Play stop flush what is queued.
- Big data: split it into namespaces (a write re-encodes only its namespace) or slots.

### 2.5 System (static)

`System.getScreenWidth()`, `getScreenHeight()`, `isTouchDevice()`, `isFullscreen()`,
`requestFullscreen()`, `exitFullscreen()`, `isWindowMaximized()`, `maximizeWindow()`,
`restoreWindow()`, `setWindowSize(w, h)`, `isWindowResizable()`, `setWindowResizable(b)`,
`setWindowTitle(s)`, `quit()`, `showVirtualKeyboard(text, options?)` (options
`{keyboard = "email", enterKey = "send", autocapitalize, autocorrect, secure, multiline, maxLength}`,
the HTML attribute values), `updateVirtualKeyboardText(text, caret?)`, `hideVirtualKeyboard()`,
`setClipboardText(s)`, `getClipboardText()` (the system clipboard, UTF-8; on Web the text of
the last copy or paste), `getDirSeparator()`, `getAssetPath()`, `getUserDataPath()`, `getLuaPath()`,
`getShaderPath()`, `syncFileSystem()` (Web: stores the `data://` files in IndexedDB now; true),
`isUserDataLoaded()` (Web: the saved files are restored; elsewhere true); web ads:
`initializeCrazyGamesSDK()`, `showCrazyGamesAd(type)`, `happytimeCrazyGames()`,
`gameplayStartCrazyGames()`, `gameplayStopCrazyGames()`, `loadingStartCrazyGames()`,
`loadingStopCrazyGames()`. Ads and purchases on Android and iOS: the native bridge
([native-bridge.md](native-bridge.md), section 10).

Platform services ([platform-services.md](platform-services.md) has the per-platform details):

| Function | Returns |
|---|---|
| `System.openURL(url)` | bool: the system took it (browser, store, `mailto:`); `javascript:`/`data:`/`file:`/`vbscript:` and scheme-less URLs refused. Web: a blocked popup opens on the next click (false) |
| `System.getSystemLanguage()` | `SystemLanguage.*` (Unity's `Application.systemLanguage`) |
| `System.getLanguageCode()`, `getRegionCode()`, `getLocale()` | `"es"`, `"MX"` (the platform's region setting first; `""` unknown), `"es-MX"` |
| `System.getPreferredLanguages()` | `{"es-MX", "en-US"}` (BCP 47, most preferred first) |
| `System.getAppVersion()`, `getAppBuild()`, `getAppIdentifier()`, `getAppName()` | Player version, build (integer: Android versionCode, iOS `CFBundleVersion`), identifier, name of the running app |
| `System.getOperatingSystem()` | Unity's `SystemInfo.operatingSystem` format (`"Android OS 14 / API-34 (...)"`, `"iOS 17.1"`) |
| `System.getOperatingSystemVersion()`, `getAndroidApiLevel()` | `"14"`, 34 (0 off Android) |
| `System.getDeviceModel()`, `getDeviceType()` | `"Google Pixel 8"`, `DeviceType.*` |
| `System.getSystemMemorySize()`, `getProcessorCount()` | MiB (0 unknown), logical processors |
| `System.isEditor()` | true only in the editor's Play mode |
| `System.getInternetReachability()` | `NetworkReachability.*` (a network is there, not that a server answers; not every frame) |
| `System.vibrate([ms])` | bool; 400 ms by default, iOS ignores the length |
| `System.hapticFeedback(HapticFeedback.*)` | bool |

### 2.5.1 Screen (static)

| Name | Kind | Notes |
|---|---|---|
| `Screen.orientation` | rw | `ScreenOrientation.*`: get = how the interface is shown now (never `AutoRotation`); set = a fixed orientation or `AutoRotation` |
| `Screen.autorotateToPortrait`, `autorotateToPortraitUpsideDown`, `autorotateToLandscapeLeft`, `autorotateToLandscapeRight` | rw | bools: where `AutoRotation` may turn; applied once at the frame's end (any order); all four off keeps the last set |
| `Screen.sleepTimeout` | rw | `SleepTimeout.NeverSleep` (-1, keeps the screen on) or `SleepTimeout.SystemSetting` (-2) |
| `Screen.width`, `Screen.height` | ro | the view's size in pixels (Unity's), read now: they change after a resize or a rotation; 0 before the view exists. Canvas units: `Engine.canvasWidth` / `canvasHeight` |
| `Screen.dpi`, `Screen.refreshRate` | ro | dots per inch (0 unknown), Hz |
| `Screen.safeArea` | ro `Rect` | the part no notch, rounded corner or home indicator covers: canvas units, top-left origin, extra insets included |
| `Screen.safeAreaInsets` | ro `EdgeInsets` | canvas units from each canvas edge |
| `Screen.deviceSafeArea`, `Screen.deviceSafeAreaInsets` | ro | without the extra insets |
| `Screen.safeAreaPixels` | ro `Rect` | view pixels, top-left, extras included |
| `Screen.cutouts` | ro `Rect[]` | canvas units; empty when none or unknown (iOS) |
| `Screen.extraInsets` | ro `EdgeInsets` | canvas units |
| `Screen.setExtraInsets(l, t, r, b [, unit])` | fn | space kept free (a banner): `unit` `"canvas"` (default) or `"pixels"`; persists across scene loads |
| `Screen.clearExtraInsets()` | fn | |

Safe areas: the Safe Area component, HTML `env(safe-area-inset-*)`, editor device simulation:
jasper://docs/safe-area.

The pixel size is `Screen.width` / `Screen.height` (also `System.getScreenWidth()` / `getScreenHeight()`);
the canvas `Engine.canvasWidth` / `canvasHeight`. `LandscapeLeft` = the device turned counter-clockwise from portrait.

Files (for saves prefer `File.readText` / `File.writeText` / `Json.readFile`, 2.4.2):
`File()` / `File(path, write)` with `:open`, `:flush`, `:close`, `:readString()`,
`:writeString(s)`, `:read8/16/32()`, `:eof()`, `:length()`, `:seek(n)`, `:pos()`;
`Data(path)` reads asset data; `FileData.getBaseDir(p)`, `FileData.getFilePathExtension(p)`,
`FileData.getSystemPath(p)`. Constants `FileErrors.FILEDATA_OK`, `INVALID_PARAMETER`,
`FILE_NOT_FOUND`, `OUT_OF_MEMORY`.

`require("folder.module")` loads `folder/module.lua` from the Lua directory (or its `lua/`
subfolder). Use it for shared helper modules.

### 2.5.2 Device (static): Device Tier, thermal state, memory warnings

| Name | Kind | Notes |
|---|---|---|
| `Device.tier` | ro | `DeviceTier.Low`, `Medium`, `High`, `Ultra`: the tier in effect (set, simulated or detected) |
| `Device.gpuName`, `Device.tierReason` | ro | the renderer name, and why it got its tier |
| `Device.tierApplied` | ro | false in the editor until the Game view simulates a tier or a script sets one |
| `Device.tierForced` | ro | the tier is the project's Forced Tier (`quality.forced_tier.<family>`), not the detected one |
| `Device.thermalState` | ro | `ThermalState.Nominal`, `Fair`, `Serious`, `Critical` (desktops and the web: Nominal) |
| `Device.setTier(tier)`, `Device.resetTier()` | fn | a graphics menu's tier for the rest of the run, and back |
| `Device.onThermalStateChanged` | event | `function(state)` |
| `Device.onLowMemory` | event | a low-memory warning was handled (caches cleared, streamed textures a mip lower) |
| `Device.gpuQuirks`, `Device.gpuDriver` | ro | the names of the GPU quirks in effect (driver workarounds; no setter), and the driver's version |

```lua
Device.onThermalStateChanged = function(state)
    if state == ThermalState.Critical then
        Device.setTier(DeviceTier.Low)
    end
end
```

Details: jasper://docs/device.

### 2.6 GameObject.instantiate / destroy (static, Unity-style)

```lua
GameObject.instantiate(original)                              -- -> GameObject or nil
GameObject.instantiate(original, parent --[[, worldSpace]])    -- parent: GameObject or a script self
GameObject.instantiate(original, position, rotation --[[, parent]]) -- Vector3, Quaternion (world)
GameObject.instantiate(prefab, scene --[[, position, rotation]]) -- prefab into a given scene
GameObject.destroy(obj --[[, delaySeconds]])                   -- deferred to end of frame
GameObject.destroyImmediate(obj)
```

- `original`: a `PrefabAsset`, a prefab path/name string, a prefab id number, a GameObject
  (any wrapper), or a script instance (`self` of some script).
- A rotation is REQUIRED with a position: use `Quaternion.IDENTITY` or `Quaternion(0, 0, deg)`.
- Returns a `GameObject` wrapper of the new root. If `original` was a script instance, returns
  the copy's script instance of the same class instead. `nil` when nothing was made, or when the
  copy's `init` / `onEnable` destroyed it with `destroyImmediate` (a deferred `destroy` there
  returns the copy: it goes at the end of the frame).
- Prefabs go to the active scene unless a parent or scene is given.
- `obj` for destroy: any wrapper or a script `self` (destroys its GameObject). `nil` is ignored.

```lua
local b = GameObject.instantiate(self.bullet, Vector3(x, y, 0), Quaternion.IDENTITY)
if b then GameObject.destroy(b, 2.0) end
```

Finding objects (Unity's `GameObject.Find`, `FindWithTag`, `FindObjectOfType`): they search
**every running scene** (the main scene, then its layers bottom to top; ascending entity ids
within a scene; while a scene starts, its own objects too, so `init` finds them). They are
linear scans: call them in `init`/`start` and keep the result, not every frame.

```lua
GameObject.find("Player")                     -- first ACTIVE GameObject named so, or nil
GameObject.find("Canvas/Panel/Score")          -- a Score below Panel below Canvas
GameObject.find("/Canvas/Panel/Score")         -- ... with Canvas a root
GameObject.findWithTag("Player")               -- first active GameObject with the tag, or nil
GameObject.findGameObjectsWithTag("Enemy")     -- list (possibly empty)
GameObject.findObjectOfType("ScoreManager")    -- a script instance (active and enabled), or nil
GameObject.findObjectsOfType("Enemy", true)    -- every Enemy script, also inactive / disabled
GameObject.findObjectOfType("Camera")          -- a wrapper name: a Camera for a GameObject with a camera
```

`className` is a Lua script class (the file name) or a wrapper class name of 1.2 that has a
component (`"Camera"`, `"AudioSource"`, `"Rigidbody"`, `"Sprite"`, ...; `"GameObject"` is an
error). Without `includeInactive`, only active GameObjects (and, for scripts, enabled ones)
count. A tag the project does not define logs "Tag: X is not defined." and finds nothing.

By name, three lookups differ (a path is names joined by `/`; a leading `/` starts at a root):

| Lookup | Searches | Inactive | `"A/B"` |
|---|---|---|---|
| `GameObject.find(path)` | every running scene | skipped | a B whose parent is an A, at any depth |
| `scene:findEntity(path [, parent])` | one scene (below `parent`) | found | the same; a GameObject's own name with `/` first |
| `go:findChild(path)` | `go`'s direct children, per name | found | B, a child of A, a child of `go` |

Repeated names (one `SafeArea` per UI prefab): `scene:findEntity("MainMenu/SafeArea")`.

### 2.7 PrefabAsset / PrefabManager

| Name | Kind |
|---|---|
| `PrefabAsset.load(nameOrPathOrGuid)` / `PrefabAsset.load(id)` | static fn, e.g. `PrefabAsset.load("enemies/Enemy")` (".prefab" optional; the path from the project or from `assets/`, or the file name of a prefab no other shares) |
| `PrefabAsset()` | empty constructor |
| `id`, `valid`, `guid`, `path`, `name` | ro properties |
| `isValid()` | method |
| `==`, `tostring()` | metamethods |
| `PrefabManager.findPrefab(...)`, `getPrefabId(...)`, `getPrefabName(...)`, `getPrefabGuid(...)`, `getPrefabNames()`, `PrefabManager.prefabCount` | static |

A `"Prefab"` script property left at None is `nil`: check before instantiating.

### 2.7.1 Asset / AssetRef (asset identity)

Every asset has a GUID that survives renames and moves (`jasper://docs/assets`). `Asset` answers
from the editor's asset database in Play and from the build's `assetmap.bin` in exported games.
Paths are relative to the assets directory for textures, models, audio, fonts, UI documents and
data files, and to the project for scenes, prefabs, materials, shaders and scripts.

| Name | Kind |
|---|---|
| `Asset.path(guid)` | static fn: the current path, or `nil` (a former GUID or a sub-asset's resolves too) |
| `Asset.guid(path)` | static fn: the GUID, or `nil` |
| `Asset.exists(guidOrPath)` | static fn: boolean |
| `Asset.ref(guidOrPath)` | static fn: an `AssetRef` |
| `guid`, `path`, `type` (`"texture"`, `"model"`, ...), `valid` | `AssetRef` ro properties |
| `isValid()`, `==`, `tostring()` | `AssetRef` method, metamethods |

Component path fields (`AudioSource.filename`, `Model.filename`...) stay plain strings in Lua.

### 2.8 SceneManager (static)

`SceneManager.loadScene(idOrName)`, `addChildScene(idOrName)`, `removeChildScene(idOrName)`,
`preloadScene(idOrName)`, `getPreloadProgress(idOrName)`, `cancelPreload(idOrName)`,
`setLoadingScene(idOrName)`, `holdLoading()`, `releaseLoading()`, `isCoveredByLoading(...)`,
`getSceneId(name)`, `getSceneName(id)`, `getSceneNames()`, `getScenePtr(id)`,
`clearAll()`. Properties (ro unless noted): `sceneCount`, `currentSceneId`,
`currentSceneName`, `loadPending`, `loadingSceneId`, `loading`, `loadingProgress`,
`loadingDelay` (rw), `loadingTimeout` (rw), `persistentScene` (the DontDestroyOnLoad scene, nil
until the first `DontDestroyOnLoad`). `moveGameObjectToScene(obj, scene)` (2.8.1).
With a loading scene (Project Settings > Loading), it covers the game's start scene too: the start
loads under it from the first frame, so the loading scene's scripts start first.

### 2.8.1 Persistent objects (DontDestroyOnLoad)

```lua
function AudioManager:init()
    DontDestroyOnLoad(self)          -- or GameObject.dontDestroyOnLoad(self) / (self.gameObject)
end

-- a manager placed in every scene (Unity's `if (instance == null) ... else Destroy(gameObject)`)
function AdsManager:init()
    if GameObject.persistSingleton(self) ~= self then return end
    -- the one manager from here on
end
```

> **Cameras draw their own scene.** Do not make a level's camera persistent: in the persistent
> scene it draws only the persistent objects, and the level falls back to a default camera (a
> warning says so). Keep a Camera in every level and persist a manager that finds and positions
> it after each load (`GameObject.findObjectOfType("Camera")` in its `onSceneLoaded` engine event, or
> the level's camera script asking the manager). A camera brought by a persistent GameObject
> becomes the persistent scene's camera (for persistent world objects or UI).

| Function | Semantics |
|---|---|
| `DontDestroyOnLoad(obj)` / `GameObject.dontDestroyOnLoad(obj)` | `obj`: a script instance (its GameObject) or any GameObject wrapper. Its **root** GameObject, with its children, components and running state, moves into the persistent scene and survives every `SceneManager.loadScene`. Returns true. A GameObject with a parent: warning "DontDestroyOnLoad only works for root GameObjects", nothing happens (false). `nil`: ignored. Already persistent: nothing. In the editor outside Play: nothing (false). |
| `GameObject.isPersistent(obj)` | in the persistent scene, or marked to move there (true from the call on) |
| `GameObject.persistSingleton(self)` | the instance of `self`'s class that survives: another one already on a persistent GameObject (or marked earlier, also in the same start pass) is returned and `self`'s GameObject is destroyed (at the end of the frame); else `self` is made persistent and returned |
| `SceneManager.persistentScene` | the persistent `Scene` (named "DontDestroyOnLoad"), or nil before the first `DontDestroyOnLoad`; `GameObject.instantiate(prefab, SceneManager.persistentScene)` instantiates straight into it (check for nil) |
| `SceneManager.moveGameObjectToScene(obj, scene)` | moves a root GameObject to a running scene (`Engine.scene`, a layer) or to the persistent scene; out of the persistent scene it stops persisting (the next load destroys it). Every wrapper of it and its children made before the move follows it (Rules, Wrappers). Error logged, false: not a root, "the target scene is not loaded" |

Rules:
- **The move is a real move**: the same script instance tables (fields, other scripts' references
  to them), the same Lua state, sounds play on (the voice is kept), Rigidbody / Rigidbody2D keep
  their velocities (the body is made again in the persistent scene's world), running actions,
  tweens, particles, Animation Players keep going, subscriptions to its component events stay.
  No lifecycle method runs for it (Unity). Entity ids are kept when free; otherwise the
  GameObject gets a new id and `self.entity` changes with it. Reloaded as when copied: the GPU
  state (one frame), UI documents (their DOM and data models start again), fluids, Vertex
  Animators and Trail Renderers restart (a trail's points are cleared).
- **When it moves**: never inside a callback. Called in `init`/`onEnable` of a scene being
  loaded: at the end of that scene's start, before its HTML documents start (the usual case,
  nothing is lost). From `onUpdate`, coroutines, timers, an instantiated object's `init`: after
  this frame's update. Between frames (input callbacks, tools): at the start of the next frame.
  Always before a scene load tears the scenes down. `self.scene` and `self.entity` change when
  it moves; `self.gameObject` follows.
- **Wrappers** made before the move follow the moved GameObject and its children wherever they
  are kept (fields, nested tables, locals, closures, other scripts, component wrappers such as
  `Rigidbody2D(self.scene, self.entity)`), also after the old scene unloads: `.scene` and
  `.entity` give the new ones. One of a GameObject destroyed later says "it was destroyed".
  `==` and table keys compare wrappers by identity, as always: two wrappers of one GameObject
  (one kept from before the move, one made after) are two keys; compare `.entity` and `.scene`.
- **Drawing**: the persistent scene is a scene layer above the loaded scenes (and their layers
  and child scenes) and below the loading scene: persistent UI covers the game, the loading
  screen covers everything. It draws with a default UI camera, or the first Camera a persistent
  GameObject brings (see the camera note above). `Engine.scene` is always the loaded main scene,
  never the persistent one (also in a new level's `init`). It clears its own depth: persistent world objects draw on top of the level
  (move them into the level with `moveGameObjectToScene` to depth-sort them with it).
- **Physics**: the persistent scene has its own worlds (default gravity, set it with
  `SceneManager.persistentScene:setGravity2D(...)`): persistent bodies collide only with
  persistent bodies. A joint to a body that stays behind is removed (warning).
- **Audio**: 2D sounds (music) are untouched; 3D sounds are heard by the loaded main scene's
  camera (the persistent scene places the listener there every frame while one plays).
- **Subscriptions**: what a level script subscribes to on a persistent GameObject (its Button's
  `onPress`...) goes when that script is released (its scene unloads), Lua and C++ alike.
- **Events**: subscriptions to the old scene's events (`self.scene:getPhysicsSystem()...`) stay
  on that scene until it unloads: register scene-wide events on `self.scene` after the move (or
  use the per-object callbacks). Engine events (`RegisterEngineEvent`) keep working and follow
  the GameObject's active state.
- **Play stop / quit** destroys the persistent objects after the quit pass (`onApplicationQuit`,
  `onDisable`, `onDestroy`); nothing persists into edit mode. The persistent scene stays (empty)
  until then once made. `Engine.removeAllScenes()` (low level) takes it off the screen until
  the next load adds it again.
- **Finds** (`GameObject.find*`, `findObjectOfType`) see persistent objects; the editor's
  Hierarchy lists them under a "DontDestroyOnLoad" row in Play, MCP as the running scene
  "DontDestroyOnLoad" (`persistent: true`).

### 2.8.1 Transition (static): screen transitions

An engine overlay that covers the screen in an ink colour and reveals it again: it survives scene
loads and covers the HUD's layer scenes and the loading scene (`jasper://docs/pixel-fx` has every
kind and option). Kinds are names or `TransitionKind` values (`IRIS`, `BLINDS`, `SLASH`,
`PIXEL_DISSOLVE`, `CRT_OFF`, `BURN_AWAY`, `FADE`); a left-out kind, duration or option comes from
Project Settings > Graphics > Screen Transitions (the rim then takes the project's ramp, or the
built-in orange ember ramp: give `opts.rampColors = {"#1a1a2e", "#ffffff"}`, 1-16 colours inner to
outer, or `palette` and `ramp` for a matching rim). Unscaled time.

| Member | |
|---|---|
| `Transition.play(kind?, duration?, opts?)` | cover 45 %, hold 10 % (`opts.hold`), reveal 45 %; `opts.onCovered` at the hold. Returns a `TransitionHandle` |
| `Transition.cover(...)` / `Transition.reveal(...)` | one phase each (cover holds until reveal or stop) |
| `Transition.loadScene(scene, kind?, duration?, opts?)` | covers, loads, holds while loading, reveals; an unknown scene gives an invalid handle |
| `Transition.stop()` | ends it, uncovered |
| `Transition.active`, `covered`, `coverage`, `phase`, `kind` | read only (`phase`: none, cover, hold, reveal) |
| `handle:isDone()`, `handle.progress`, `handle:stop()`, `handle.valid` | `Coroutine.waitFor(handle)` waits for it |

```lua
local handle = Transition.play(TransitionKind.FADE, 0.6, {color = "#000000", throughRamp = true})
Coroutine.waitFor(handle)
PixelFX.glitch(0.25, 1.0)   -- a burst of the scene's Glitch post effect (where it is enabled)
```

### 2.8.2 PixelFX (static): sprite effects over time

Plays a `library:sprite` effect on a GameObject's own material (`jasper://docs/pixel-fx`): game time
(a hit-stop holds it; Hit Stop Exempt keeps it running) unless `opts.unscaled`. A feature the material
lacks is turned on in that GameObject's material (never a `.material` file) and the effect starts once
its variant draws (`progress` 0 until then; the development build logs it once per material). One
effect per feature: a new one replaces the running one.

| Member | |
|---|---|
| `PixelFX.play(go, effect, duration, opts?)` | `effect`: `flash`, `fade_out`, `fade_in`, `blink`, `dissolve`, `undissolve`, `petrify`, `freeze`, `poison`, `outline_pulse`. Returns a `PixelFXHandle` |
| `opts` | `ease` (`"linear"`, `"quad_out"`, ...), `unscaled`, `color` (`"#rrggbb"`), `count` (blink, outline_pulse; 3), `ramp` (a strip or `<palette>.palette#ramp:<name>`), `hold` (status looks), `embers` (dissolve: a Pixel Particles preset such as `"ember"`, or a `.particles` path), `emberRate` (40 a second), `onFinished` |
| `PixelFX.set(go, name, value)` | a channel (`"flash"`, `"fade"`, `"dissolve"`, `"ramp"`) or any `library:sprite` property; stops that feature's effect |
| `PixelFX.activeCount` | effects still playing |
| `handle:isDone()`, `handle.progress`, `handle:stop()`, `handle.valid`, `handle.onFinished` | `Coroutine.waitFor(handle)` waits for it; `stop()` puts its value back at 0 |

Every effect ends at its neutral 0 (the sprite as drawn) except `fade_out` and `dissolve`, which end
gone (1).

```lua
local enemy = GameObject(self.scene, self.scene:findEntity("Enemy"))
PixelFX.play(enemy, "flash", 0.15, {color = "#ffffff"})
local burn = PixelFX.play(enemy, "dissolve", 0.9, {embers = "ember"})
Coroutine.waitFor(burn)
```

### 2.9 Scene (`self.scene`) - methods from EntityRegistry and Scene

Entities are plain integers (`0` = none).

| Method / property | Notes |
|---|---|
| `exists` | ro: false once the scene was unloaded or deleted (a Scene kept across a scene load); never raises |
| `findEntity(name)` / `findEntity(name, parent)` | -> Entity (0 if not found); the lowest id; a path `"A/B"` as in 2.6 (finding objects) |
| `findByTag(tag)` / `findEntityByTag(tag)` | -> Entity |
| `findAllByTag(tag)` / `findEntitiesByTag(tag)` | -> table of Entity |
| `getEntityName(e)`, `setEntityName(e, name)` | |
| `isEntityCreated(e)` | |
| `hasComponent(e, className)` | whether entity `e` has the component of that wrapper (`"Mesh"`, `"Camera"`...) |
| `setEntityActive(e, b)`, `isEntityActive(e)`, `isEntityActiveInHierarchy(e)` | |
| `setEntityTag(e, tag)` (tag must be defined in project), `getEntityTag(e)` | |
| `setEntityLayer(e, n)`, `getEntityLayer(e)` | |
| `addEntityChild(parent, child, changeTransform)` | |
| `getEntityList()`, `getLastEntity()`, `isParentOf(a, b)`, `findOldestParent(e)` | |
| `createEntity()`, `destroyEntity(e)` | low level; prefer `GameObject(self.scene)` / `GameObject.destroy` |
| `camera` | rw property, Entity of the active camera (also when it is disabled: `Camera(scene, scene.camera).rendering` says whether it renders); `setCamera(cameraWrapperOrEntity)` |
| `backgroundColor` (Vector4, rw); `setBackgroundColor(r,g,b[,a])` | |
| `gravity2D` (Vector2, rw); `setGravity2D(x, y)` | |
| `gravity3D` (Vector3, rw); `setGravity3D(x, y, z)` | |
| `physicsInterpolation` (bool, rw) | bodies drawn between their last two fixed steps (default true); the scene setting `physics_interpolation` |
| `rebuildPhysics([keepVelocity])` (method) | the scene's 2D and 3D physics worlds made again from its components, as at a Play's start: a level rebuilt in place then runs as in a fresh Play. Bodies where their Transforms are, still unless `keepVelocity`; touching contacts fire no Exit/Enter; handles stay valid. Returns false when called inside the physics step (it runs when the step ends). `jasper://docs/physics` "Repeatable runs" |
| `sceneTime` (number, rw), `sceneTimePaused` (bool, rw) | the scene clock game-time shaders animate on (`Water.getTime(scene)`): seconds the scene has run, scaled by `Time.timeScale`; set it to jump the animation, pause it to hold it while the game runs (it already holds while the game is paused) |
| `fixedTimestep` (number, rw) | the fixed step (seconds) while this is the main scene, 0 = the project's (default); the scene setting `fixed_timestep`. A load into this scene applies it before its scripts' `init`; a load into a scene without one after it brings the project's back. Setting it at runtime takes effect at the next load: change the running step with `Time.fixedDeltaTime` |
| `physics2DSubSteps` (integer, rw) | Box2D sub-steps of each fixed step, 1-16 (default 4); the scene setting `physics_2d_sub_steps` |
| `physics2DPointsPerMeter`, `physics2DMaxRotation` (number, rw) | canvas points in a 2D metre (64; a change rebuilds the bodies where they are) and a 2D body's rotation per fixed step at most (45 degrees); `jasper://docs/physics` "World settings" |
| `physics2DContactHertz`, `physics2DContactDampingRatio`, `physics2DContactPushSpeed`, `physics2DContactOffset`, `physics2DJointHertz`, `physics2DJointDampingRatio`, `physics2DBounceThreshold`, `physics2DMaxLinearSpeed` (number, rw); `physics2DWarmStarting`, `physics2DContinuous`, `physics2DSleep`, `physics2DContinuousChains`, `physics2DContinuousPairs` (bool, rw) | the 2D solver's tuning (Box2D's defaults) |
| `physics3DVelocityIterations`, `physics3DPositionIterations`, `physics3DCollisionSteps` (integer, rw); `physics3DBounceThreshold`, `physics3DSleepThreshold`, `physics3DSpeculativeDistance` (number, rw) | the 3D solver's settings (Jolt's defaults); out of range values are clamped |
| `ambientLight2DColor`, `ambientLight2DIntensity`, `ambientLight2DWithoutLights` (bool: the 2D ambient tints unlit 2D objects with no Light 2D in the scene too; on in new scenes, off in scenes saved before it), `light2DSteps` (0-16: each Light 2D's light in this many hard bands, 0 off), `globalIlluminationColor`, `globalIlluminationIntensity`, `ambientMode` (`AmbientMode.COLOR` / `GRADIENT`: Environment Lighting's source), `ambientSkyColor`, `ambientEquatorColor`, `ambientGroundColor` (the Gradient's colours, sRGB), `maxLightsPerObject` (1-16; the other lights reaching an object go into its ambient), `litQuality` (`LitQuality.STANDARD` / `HIGH`: the built-in Lit's specular anti-aliasing and direct-light energy compensation; new scenes are High, scenes saved before it Standard), `physicalLightEV100` (the exposure, -6..24, lights in lux, candela or lumen are drawn at: Sunny 15, Overcast 12, Interior 7, Night 2), `shadowQuality` (`ShadowQuality` AUTO/NONE (hard only)/LOW/MEDIUM/HIGH/ULTRA, the shadow quality tier), `shadowDistance` (metres, 0: the tier's), `shadowFadeFraction`, `shadowCascadeBlend`, `capsuleShadowsEnabled`, `capsuleShadowIntensity` (0..1), `capsuleShadowSoftness` (0..2; `jasper://docs/lighting`), `effectiveShadowTier` (read-only `ShadowTier` LOW/MEDIUM/HIGH/ULTRA; `jasper://docs/shadows`), `lightState`, `shadow2DQuality`, `sceneColorScale` (`SceneColorScale`: resolution of the scene-colour copy that shaders requiring scenecolor sample; `HALF` default), `htmlUiRenderMode` (`UIRenderMode.OVERLAY`, the default: the screen HTML UI documents composite after post-processing at the output resolution; `CAMERA`: in the camera pass, render scale and post apply; `OVERLAY_ABOVE_LAYERS`: as OVERLAY, once every scene has drawn, over the scene layers added after it), `htmlUiMsaaSamples` (their MSAA samples: 0 = the project's, 1, 2, 4, 8; the next frame makes the target again), `postProcessing` (a `PostProcessingSettings` copy: edit its fields, then assign it back, `local p = scene.postProcessing; p.tonemap = TonemapMode.ACES; p.fxaaEnabled = true; scene.postProcessing = p`; enums `TonemapMode` NONE/ACES/NEUTRAL/REINHARD/AGX, `MonochromeMode` GRAYSCALE/SEPIA, `CavityType` SCREEN/WORLD/BOTH (`cavityEnabled`, `cavityType`, ...: Blender-style edge highlights on 3D meshes), `depthOfFieldEnabled`, `depthOfFieldFocusDistance`, `depthOfFieldFocusRange`, `depthOfFieldFalloff`, `depthOfFieldRadius`, `depthOfFieldNearBlur` (depth of field), `VignetteFalloff` SMOOTHNESS/RADII (`vignetteStart`, `vignetteEnd`); fields as `get_scene_settings` `post_processing.<field>` in camelCase; `scene.postProcessing = PostProcessingSettings()` turns everything off; costs and presets: `jasper://docs/post-processing`), `resolvedPostProcessing` (read-only `PostProcessingSettings` copy: what the renderer's last frame used, the Post-processing Volumes resolved at the main camera, with the effects their ticked switches and strengths turn on switched on, at their neutral where none weighs anything; the scene's own without a volume with a profile), `postProcessPasses` (a list of `PostProcessPass`: `shader`, `enabled`, `scale` 0.1-1, `setUniform`/`getUniform`, `setTexture(uniform, path)`/`getTexture`; assign the list back; `jasper://docs/post-processing`), `enableUIEvents` | rw properties (partial list; also ssao*/ssr*/fixedResolution*/postProcess* rendering options) |
| `ssaoEnabled`, `ssaoMethod` (`SSAOMethod.CLASSIC`, `CORTAO`), `ssaoRadius`, `ssaoIntensity`, `ssaoCombine` (`SSAOCombine.MULTIPLY`, `MINIMUM`), `ssaoDebug` | rw screen AO settings (`jasper://docs/lighting`). Classic uses `ssaoBias`. CORTAO uses `ssaoQuality` (`SSAOQuality.LOW`, `MEDIUM`, `HIGH`), `ssaoBentNormals`, `ssaoTemporal`, `ssaoHalfResolution`, `ssaoDepthPyramid` |
| `defaultMeshShader`, `defaultUIShader`, `defaultSkyShader`, `defaultPointsShader`, `defaultLinesShader` (string, rw) | the scene's default shader of each type ("" built-in) |
| `setDefaultShaderUniform(ShaderType.MESH, name, float/Vector2/3/4)`, `getDefaultShaderUniform(type, name)` (-> Vector4), `hasDefaultShaderUniform(type, name)`, `removeDefaultShaderUniform(type, name)` (-> bool) | a property value of that default shader, inherited by every object without a shader of its own (an object's own value wins; `ShaderType.MESH`/`UI`/`SKYBOX`/`POINTS`/`LINES`; other types log an error). A value changed every frame belongs in `Shader.setGlobal*` |
| `getPhysicsSystem()`, `getAudioSystem()`, `getActionSystem()`, `getMeshSystem()`, `getRenderSystem()`, `getUISystem()` | subsystem objects (below) |
| `findEntitiesWith({"Transform", "MeshComponent"}[, {"UIComponent"}])` | -> table of Entity with every listed component and none of the excluded ones, in the order of the first one's array (parents before children for `Transform`); names are the component class names |
| `getChangeTick()` | -> integer: the scene's change tick; a change made after the call is stamped with a newer one |
| `findChangedEntities("Transform", sinceTick)` | -> table of Entity whose component changed after `sinceTick` (added, set through a wrapper setter, a component field, the editor or `markChanged`) |
| `markChanged(e, "MeshComponent")` | -> bool: stamps the component changed after a write the engine cannot see; false when `e` has none |
| `setPositions(entities, values)`, `setRotations(entities, values)`, `setScales(entities, values)` | -> count: the local positions / rotations (Euler degrees, as `GameObject:setRotation`) / scales of many entities in one call, `values` holding x, y, z per entity in the order of `entities` (a list of ids). One script moving thousands of objects this way costs one call, where a script per object costs a dispatch and bound calls each. (jasper://docs/lua-scripting 'Many moving objects') Raises at the first entity without a Transform or value that is no number (the ones before it are set); no garbage |
| `getPositions(entities, out)` | -> count: their local positions, x, y, z per entity into `out` (keep it: no garbage once it has grown) |
| `getSignature(e)` | -> 256-character string of `0`/`1`, MSB first (bit 0 is the last character); `EntityManager:setSignature` also takes the 64-character strings of older scripts |
| `getCanvasScaler()` | the scene's `CanvasScaler` (UI scale, `jasper://docs/ui`): rw `uiScaleMode` (`UIScaleMode.FollowGameCanvas`/`ConstantPixelSize`/`ScaleWithScreenSize`/`ConstantPhysicalSize`), `scaleFactor`, `referenceResolution` (Vector2), `screenMatchMode` (`ScreenMatchMode.MatchWidthOrHeight`/`Expand`/`Shrink`), `matchWidthOrHeight` (0 width..1 height), `physicalUnit` (`PhysicalUnit.Centimeters`/`Millimeters`/`Inches`/`Points`/`Picas`), `fallbackScreenDPI`, `useProjectDefault`; ro `canvasSize` (Vector2, UI units now), `appliedScaleFactor`. Reads give what applies; setting a field of a scene on the project default overrides from it. Applies from the next frame |

`PhysicsSystem` (from `self.scene:getPhysicsSystem()`): `gravity` / `gravity2D` /
`gravity3D` (rw), `interpolation` (rw, as `scene.physicsInterpolation`), `pointsToMeterScale2D` (rw, as `scene.physics2DPointsPerMeter`),
`subSteps2D` (rw, 1-16, as `scene.physics2DSubSteps`), event objects (section 1.3),
`createRigidbody2D(e)`, `removeRigidbody2D(e)`, `createRigidbody(e)`, `removeRigidbody(e)`,
`removeSubscriptionsByTag(substring)` (the scene's physics event callbacks whose tag holds it),
`clearSubscriptions()` (all of them, every script's) (partial).

The other subsystems (from `self.scene:getActionSystem()`, `getMeshSystem()`, ...):

| Object | Members |
|---|---|
| `ActionSystem` | `actionStart(e [, newRun])` (newRun default true: a stopped action starts a new run; false resumes inside its old one), `actionStop(e)`, `actionPause(e)`, `getDuration(e)` (seconds: a tween, an animation's frames, a keyframe track), `getFrameDuration(frame)` (an `ActionFrame` of an animation) |
| `AudioSystem` (on the scene) | `stopSceneSounds()`: this scene's sounds (`AudioSystem.stopAll()`: every scene's) |
| `MeshSystem` | `loadGLTF(e, path [, async [, skipEntities [, changeRootTransform [, bakeSceneRoot]]]])` (changeRootTransform default true: the entity takes the file's root transform), `hasPendingAsyncModelLoads()`, `isAsyncModelLoadPending(e, path)`, `cancelAsyncModelLoad(e, path)`, `cancelAsyncModelLoads()` |
| `RenderSystem` | `isAllLoaded()` (everything the scene waits for has loaded), `getLoadCount()` -> `loaded, total` (a loading screen's progress) |
| `UISystem` | `parentToLayoutSpace(e, v2)`, `layoutToParentSpace(e, v2)` (an anchored element's offset is in its layout parent's space, its position in its parent's), `hasPendingImages()`, `resetButtonStates()` (every button unpressed, pointers released) |

`AudioSystem` (static): `AudioSystem.stopAll()`, `pauseAll()` / `resumeAll()` (the mixer's Master
bus holds, as in the app pause but apart from it; a source a script paused stays paused), `AudioSystem.globalVolume` (rw,
= `AudioListener.volume`), `preload(path [, loadType])` (decode or open a clip ahead; held until
`unload` or the editor's Play stop), `unload(path [, loadType])` (Unity's UnloadAudioData: the preload pin goes and the cached
copies nothing holds drop; returns how many; a held clip goes at its release), `getLoadState(path [,
loadType])` (`AudioLoadState.*` of a clip in the cache: a preload turns Loaded or Failed by itself), `isOutputAvailable()` (false without an audio device: sounds still mix, meters still read),
`getVoiceCount()`, `getDspTime()` (Unity's `AudioSettings.dspTime`: seconds mixed since the output opened, on every
driver), `getOutputLatency()` (seconds from a mix to the speaker: the mixer's path to Master and the device's buffer as
its backend reports it; 0 without a device but that path).

```lua run
assert(AudioSystem.getDspTime() >= 0)
assert(AudioSystem.getOutputLatency() >= 0)
```

`Audio` (static, free voices with no AudioSource): `Audio.play(eventOrClip [, opts])` -> `SoundHandle`
(a Sound Event by GUID or `.soundevent` path, or a clip path; `opts = {target = GameObject (3D, follows
it, stops when it is destroyed), position = Vector3 (3D, fixed), scene = Scene (the owner: it holds
and stops with it; default the target's, else the main scene), volume = 1, pitch = 1, group = "SFX"
(default the event's, else Master), delay = 0 (s), unscaled = false (the delay's time), loop = false
(a clip loops until `stop()` or its owner scene stops it; a Sound Event keeps its own loop), and for a voice with
`target` or `position` its distance model as an AudioSource's: minDistance = 1, maxDistance = 1000, rolloff = 1,
attenuation = `AudioSourceAttenuation.INVERSE_DISTANCE` (each replaces that value of the event's `spatial`),
spatialBlend = 1 (0 plays 2D; between them a 2D voice with that share of its 3D gain and pan)}`; an unknown
name gives an invalid handle and one warning per name per Play), `Audio.stopAll([group])` -> integer
(the voices of `Audio.play`, triggers and one-shots, all or those on `group` or below it;
`AudioSystem.stopAll()` also stops the sources' main voices). Inside a physics callback they run at
the frame's audio update: the handle is valid at once, `stopAll` answers 0.
`Audio.mark(label)` writes a marker line (at most 200 bytes) at this sample of an audio capture and does
nothing without one; `Audio.isCapturing()` -> boolean. Both exist in every build (a release player: no-op
and false), so a script behaves the same everywhere.

```lua run
Audio.mark("doc test")
assert(type(Audio.isCapturing()) == "boolean")
```

`Microphone` (static, Unity's Microphone; off until Project Settings > Player > Microphone Usage
Description is set, then on every platform): `Microphone.permission` ("granted", "denied", "undetermined",
"not_declared", "unavailable"); `Microphone.requestPermission(function(granted, permission) end)` shows the OS
prompt when undetermined and answers on a later frame; `Microphone.start({device, seconds = 10 (at most
`Microphone.maxSeconds`, 60), loop = false, sampleRate = 0 (the output's)})` -> true, or false and the reason;
`Microphone.stop()`; `isRecording`, `position` (frames), `seconds`, `sampleRate`, `level` and `peak` (0..1, the
last few milliseconds: a threshold on `level` tells speech from silence), `devices`, `stopReason`;
`Microphone.onStopped = function(reason) end` ("full", "paused", "device_lost"); `Microphone.createClip(name
[, fromSeconds [, lengthSeconds]])` -> "microphone:<name>" for `AudioSource:loadSound` (its `pitch` plays it higher
and shorter), or nil and the reason; `Microphone.releaseClip(name)`. Rules: `jasper://docs/audio` 8.

```lua run
assert(type(Microphone.permission) == "string")
assert(Microphone.isRecording == false)
assert(Microphone.maxSeconds == 60)
```

The music (one track that survives scene loads; `jasper://docs/sound` Music): `Audio.playMusic(eventOrClip [, opts])`
-> bool (a clip, or a Sound Event played as a playlist; `opts = {crossfade = 0 (s, equal power), sync = "now" | "beat"
| "bar" | "section_end" (the playing track's next one), snapshot = "Combat" (reached at the switch), snapshotSeconds
(default the crossfade), group (default the event's output, else `audio.music_group`), volume = 1,
ignoreListenerPause = false}`; the playing track again does nothing; false for a `layer` event),
`Audio.stopMusic([fade [, {sync}]])`, `Audio.advanceMusic()` -> bool (the section ends at its next loop end),
`Audio.playStinger(eventOrClip [, sync = "beat"])` -> `SoundHandle` (on the next beat or bar, owned by the music),
`Audio.getMusic()` -> string, `Audio.getMusicTime()` -> seconds, `Audio.getMusicPosition()` -> `{section, bar, beat,
beatFraction, bpm, beatsPerBar}` or nil (no music or no tempo). For visuals that follow the beat (a pulse, a
progress bar) read `Audio.getMusicSmoothPosition()` / `Audio.getMusicSmoothTime()`: the same values moving smoothly
between the device's mix callbacks (the exact ones step by a device block, 120 ms on some phones). Never schedule
from them: they trail the mix by up to one block, are not latency-compensated (`AudioSystem.getOutputLatency()`), and
equal the exact ones on the deterministic and null drivers. `Audio.setMusicVolume(volume [, seconds])` and
`Audio.setMusicPitch(pitch [, seconds])` change the music live (a duck, a slow motion): on the playing track and every
later one, reached linearly over unscaled `seconds` (default 0); the pitch moves the beats, the callbacks and
`getMusicTime` with it. `Audio.getMusicVolume()`, `Audio.getMusicPitch()` (1 and 1 at each Play's start). `Audio.onMusicBeat` (bar, beat) and
`Audio.onMusicSection` (section, clip) are called in the frame whose mix holds them: frame-accurate; a stinger or a
synced switch is the sample-exact way. A time that is negative or not a number, or an unknown `sync`, is refused
with one warning.

```lua run
assert(Audio.getMusic() == "")
assert(Audio.getMusicPosition() == nil)
assert(Audio.getMusicSmoothPosition() == nil and Audio.getMusicSmoothTime() == 0)
assert(Audio.advanceMusic() == false)
Audio.setMusicPitch(0.82)
assert(math.abs(Audio.getMusicPitch() - 0.82) < 1e-6)
Audio.setMusicPitch(1)
Audio.onMusicBeat:add("doc", function(bar, beat) end)
Audio.onMusicBeat:remove("doc")
```

`SoundHandle` (a value naming one play): `isValid()`, `isPlaying()`, `stop()`, `pause()`, `resume()`,
`fadeOut(seconds [, opts])` (`opts.pause`, `opts.unscaled`, as `AudioSource:fadeOut`),
`fadeTo(volume, seconds [, opts])`; properties `volume`, `pitch`, `pan`, `position` (rw; setting it
stops following), `time`, `voiceCount` (ro). Getters of an invalid handle give 0 or the zero vector,
setters do nothing; a value that is not a number is refused with a warning.

`AudioPlayOn` (flags, add them): `UIClick` 1, `UIPress` 2, `UIHover` 4, `Collision2D` 8, `Collision3D`
16, `Sensor2D` 32, `Sensor3D` 64: what plays an AudioSource by itself (`AudioSource.playOn`).

```lua
-- a footstep that follows this object, a fade of one play, and a Button that clicks by itself
local step = Audio.play("events/footstep.soundevent", {target = self, volume = 0.8, group = "SFX"})
if step:isValid() then
    step:fadeOut(0.2)
end
local sound = AudioSource(self.scene, self.entity)
sound.event = "events/click.soundevent"
sound.playOn = AudioPlayOn.UIClick + AudioPlayOn.UIHover
Audio.stopAll("SFX")
```

`AudioListener` (static, Unity's): `pause` (rw: every source but the `ignoreListenerPause` ones
holds; a pause menu), `volume` (rw, 0..1, everything). Where sounds are heard from is a component:
`go:addAudioListener()` / `getAudioListener()` / `removeAudioListener()` (an `AudioListenerComponent`, `enabled`);
without one the main camera hears. `go:addAudioReverbZone()` / `getAudioReverbZone()` / `removeAudioReverbZone()`
(an `AudioReverbZoneComponent`: `enabled`, `minDistance`, `maxDistance`, `outputGroup`, `wet`, `roomSize`, `damp`,
`width`). `AudioSourceComponent.occlusion`, `occlusionVolume`, `occlusionCutoff` (rw) and `occlusionAmount` (ro,
0 open .. 1 blocked); `jasper://docs/audio` Audio Sources.

Ambience (`jasper://docs/sound` Ambience): `go:addAmbienceZone()` / `getAmbienceZone()` / `removeAmbienceZone()` (an
`AmbienceZoneComponent`: `enabled`, `shape` (`AmbienceZoneShape.SPHERE` / `BOX`), `radius`, `size` (Vector3), `priority`,
`requireLineOfSight`, `events` (a table of Sound Event paths: a copy, assign the whole table; paths or GUIDs), `snapshot`,
`fadeTime`). `Audio.setAmbience(events [, opts])` plays `events` (a Sound Event's path or GUID, a list of them; `{}` is
silence) in place of the zones' choice, crossfaded over `opts.fade` (seconds, default 1) with `opts.snapshot`, until
`Audio.setAmbience(nil [, {fade}])` hands back to the zones (default the active zone's Fade Time); it outlives scene
loads (fading in again in the new scene) and ends at Play stop. `Audio.getAmbience()` -> `{zone = GameObject or nil,
events = {path...}, fading, override, snapshot}`. `AudioSystem.stopAll()` silences the ambience until the zone changes or
`Audio.setAmbience` is called; `Audio.stopAll()` leaves it. A scattered Sound Event played with `Audio.play` fires until
`handle:stop()` (or `Audio.stopAll`).

```lua run
Audio.setAmbience({}, {fade = 0})
assert(Audio.getAmbience().override == true)
assert(#Audio.getAmbience().events == 0)
Audio.setAmbience(nil)
assert(Audio.getAmbience().override == false)
assert(AmbienceZoneShape.BOX ~= AmbienceZoneShape.SPHERE)
```

`AudioMixer` (static, the project's Audio Mixer, Project Settings > Audio; `jasper://docs/audio`):
`setFloat(name, value [, seconds [, opts]])` -> bool (an exposed parameter: a group volume in dB, an
effect value; it overrides snapshots until `clearFloat(name)`), `getFloat(name)` -> number or nil,
`clearFloat(name)`, `hasParameter(name)`, `getParameterNames()`, `transitionTo(snapshot, seconds
[, opts])`, `transitionToSnapshots(names, weights, seconds [, opts])`, `getSnapshotNames()`,
`getCurrentSnapshot()`, `getGroup(name)` -> `AudioMixerGroup` or nil, `getGroupNames()`,
`getMeter(group)` -> dB (-80 silent), `saveParameters()` / `loadParameters()` (the `remember`
ones, UserSettings), `dbToLinear(db)`, `linearToDb(v)`. `opts = {unscaled = true}`: unscaled
time (default: the mixer's update mode, scaled). `AudioMixerGroup`: `name`, `id` (ro), `volume`
(dB), `mute`, `solo`, `bypassEffects` (rw), `setVolume(db, seconds [, opts])`, `getEffect(index
(1-based) or type)` -> `AudioMixerEffect` (`type`, `id` ro; `bypass`, `wet` rw;
`setParameter(name, value [, seconds [, opts]])` -> bool, `getParameter(name)`), `getEffectCount()`,
`getMeter()`.

### 2.10 Physics / Physics2D / LayerMask (static)

| Name | Notes |
|---|---|
| `LayerMask.nameToLayer(name)`, `LayerMask.layerToName(n)` | layers 0..31 from Project Settings |
| `LayerMask.getMask("A", "B")` or `LayerMask.getMask({"A", "B"})` | -> integer mask |
| `Physics2D.raycast(scene, origin, direction, maxDistance [, mask [, options]])` | Vector2 origin/dir -> `RayReturn` |
| `Physics2D.raycast(scene, ray [, mask [, options]])` | `Ray` (Vector3) form |
| `Physics2D.raycastAll(...)` | same args -> table of `RayReturn` |
| `Physics.raycast(scene, origin, direction, maxDistance [, mask [, options]])`, `Physics.raycastAll(...)` | 3D, Vector3 origin/dir; a collider around the origin is no hit unless `options.hitFromInside` |
| `Physics2D.raycastXY(scene, ox, oy, dx, dy, distance, result [, mask [, options]])`, `Physics.raycastXYZ(scene, ox, oy, oz, dx, dy, dz, maxDistance, result [, mask [, options]])` | numbers in, -> bool hit; the hit is written into the table `result` (`hit`, `distance`, `pointX`, `pointY` [, `pointZ`], `normalX`, `normalY` [, `normalZ`], `body`, `colliderIndex`; zeros on a miss). Keep `result` and pass it again: no garbage, where `raycast` makes a `RayReturn` per call, even on a miss |
| shape casts, overlaps, checks, `closestPoint`, `rigidbody:sweepTest`, `rigidbody2d:cast` | 2.10.3 |
| `ignoreLayerCollision(l1, l2 [, ignore=true])`, `getIgnoreLayerCollision(l1, l2)`, `getLayerCollisionMask(l)`, `setLayerCollisionMask(l, mask)`, `resetLayerCollisionMatrix()` | on both `Physics` and `Physics2D` |
| `ignoreCollision(a, b [, ignore=true])`, `getIgnoreCollision(a, b)` | on both: two GameObjects / bodies (3D: Rigidbody, 2D: Rigidbody 2D) of one scene never collide; runtime only. Error if one has no body of that dimension |
| `ALL_LAYERS`, `DEFAULT_RAYCAST_LAYERS`, `IGNORE_RAYCAST_LAYER` | static props on both |
| `Physics.debugDraw`, `Physics.debugDrawContacts` | rw static bools: draw the colliders and joints (and contact points) of every playing scene, 3D and 2D (the Game view's Physics toggle) |
| `Physics.debugDrawQueries` | rw static bool: draw the queries of the main thread for 1 s |

`RayReturn` (ro, Unity's `RaycastHit`): `hit` (bool), `distance`, `point` (Vector3), `normal`
(Vector3), `body` (Entity), `colliderIndex`, `collider` (`Collider` / `Collider2D`, nil without a
body), `gameObject`, `rigidbody` (`Rigidbody` / `Rigidbody2D`, nil for a CharacterController),
`transform` (the GameObject).

```lua
local hit = Physics2D.raycast(self.scene, Vector2(x, y), Vector2(0, -1), 100)
if hit.hit then local e = hit.body end
```

### 2.10.3 Shape casts and overlaps (Physics, Physics2D)

Every query ends with `[, layerMask [, options]]`; options: `ignore` (GameObjects, bodies or
entities), `triggers` (`QueryTriggerInteraction.USE_GLOBAL`, `IGNORE`, `COLLIDE`), 3D
`hitFromInside`, `hitBackfaces`, 2D `startInColliders`, `maxHits` (256). Casts return the nearest
`RayReturn` or nil; `...All` a table, nearest first, one hit per collider. Bad sizes, distances
or directions raise an error naming the argument.

| Name | Notes |
|---|---|
| `Physics.sphereCast(scene, origin, radius, direction, maxDistance)`, `sphereCastAll` | a collider the sphere starts in is skipped unless `hitFromInside` (then distance 0, normal -direction) |
| `Physics.boxCast(scene, center, halfExtents, direction, orientation, maxDistance)`, `boxCastAll` | `orientation` a Quaternion (nil: identity) |
| `Physics.capsuleCast(scene, point1, point2, radius, direction, maxDistance)`, `capsuleCastAll` | the centres of the capsule's two spheres |
| `Physics.overlapSphere(scene, center, radius)`, `overlapBox(scene, center, halfExtents [, orientation])`, `overlapCapsule(scene, point1, point2, radius)` | -> table of `Collider`, each once |
| `Physics.checkSphere`, `checkBox`, `checkCapsule` | the overlap's arguments -> boolean |
| `Physics.closestPoint(scene, point, collider)` | -> Vector3 on a convex `Collider`, `point` when inside; error for a mesh |
| `Physics.queriesHitTriggers` (true), `Physics.queriesHitBackfaces` (false) | rw statics: the defaults of `triggers` and `hitBackfaces` |
| `rigidbody:sweepTest(direction, maxDistance [, options])`, `sweepTestAll` | the body's solid colliders moved; never hits the body |
| `Physics2D.circleCast(scene, origin, radius, direction, distance)`, `circleCastAll` | points |
| `Physics2D.boxCast(scene, origin, size, angle, direction, distance)`, `boxCastAll` | `size` the whole box |
| `Physics2D.capsuleCast(scene, origin, size, capsuleDirection, angle, direction, distance)`, `capsuleCastAll` | `CapsuleDirection2D.VERTICAL` / `HORIZONTAL` |
| `Physics2D.overlapCircle(scene, point, radius)`, `overlapBox(scene, point, size, angle)`, `overlapCapsule(scene, point, size, capsuleDirection, angle)`, `overlapPoint(scene, point)`, `overlapArea(scene, pointA, pointB)` | -> the first `Collider2D` (lowest GameObject, then index) or nil; `...All` -> table |
| `Physics2D.queriesHitTriggers` (true), `Physics2D.queriesStartInColliders` (false) | rw statics; Unity's start-in-colliders default is true |
| `rigidbody2d:cast(direction, distance [, options])`, `castAll` | the body's shapes moved; never hits the body |
| `Physics.overlapSphereNonAlloc(scene, center, radius, results [, mask [, options [, colliders]]])`, `overlapBoxNonAlloc(scene, center, halfExtents, results [, orientation, ...])`, `overlapCapsuleNonAlloc`; `Physics2D.overlapPointNonAlloc` ... `overlapAreaNonAlloc(..., results [, mask [, options [, colliders]]])` | GameObject ids into `results` (`#results == count` after), collider indices into `colliders`; returns the count; no garbage once the tables have grown |

```lua
-- grounded: a sphere just below the feet, never the player's own body
local feet = self.gameObject.position - Vector3(0, 0.9, 0)
local grounded = Physics.checkSphere(self.scene, feet, 0.2, Physics.DEFAULT_RAYCAST_LAYERS, {ignore = {self.gameObject}})
local hit = Physics.sphereCast(self.scene, self.gameObject.position, 0.3, Vector3(0, 0, 1), 10)
if hit then Log.print(hit.gameObject.name .. " at " .. hit.distance) end
```

A hit's `physicsMaterial` (a `PhysicsMaterial`, nil without one) is the material where it landed: a
Mesh Collider slot's or a terrain layer's (`part` the slot or layer, -1 the collider's own), else the
collider's, else the body's. Contacts: `ContactPoint.thisMaterial` / `otherMaterial` /
`thisPart` / `otherPart`, `Collision.otherMaterial` (and the 2D twins), `Contact3D:getMaterial1()`.

```lua
-- footsteps: what is under the player
local ground = Physics.raycast(self.scene, self.gameObject.position, Vector3(0, -1, 0), 2)
if ground and ground.physicsMaterial then Log.print("on " .. ground.physicsMaterial.path) end
```

### 2.10.4 Launches and trajectories (Physics, Physics2D)

| Name | Notes |
|---|---|
| `Physics.solveLaunch([scene,] from, to, options)` | options `{flightTime = s}` (always reaches) or `{speed = n, arc = "low" \| "high"}`; `gravity`, `drag`, `timeStep`, `rigidbody` (its gravity, damping and the fixed step: lands exactly). -> `velocity, flightTime`, or `nil, minSpeed` out of reach |
| `Physics.predictTrajectory([scene,] position, velocity [, options])` | options `radius` (0: a ray), `gravity`, `drag`, `timeStep`, `maxTime` (10), `maxPoints` (1024), `layerMask`, the query options (triggers ignored by default) -> `points, hit, time` |
| `Physics2D.solveLaunch`, `Physics2D.predictTrajectory` | the same in points (`Vector2`) |
| `Physics.debugDrawColor` | `PhysicsDebugColor.BODY_TYPE` (default) or `PHYSICS_MATERIAL` (a colour per material in the debug lines) |

```lua
-- throw a grenade onto the target with the body's own gravity and damping
local body = self.gameObject:getRigidbody()
local velocity, flight = Physics.solveLaunch(self.gameObject.position, target, {speed = 14, arc = "high", rigidbody = body})
if velocity then body.linearVelocity = velocity end
local points, hit = Physics.predictTrajectory(self.scene, self.gameObject.position, Vector3(6, 8, 0), {radius = 0.2})
```

The components (`GameObject:getLaunchPad()`, `addLaunchPad()`, `removeLaunchPad()`, and
`AreaEffector`, `SurfaceEffector`, `LaunchPad2D`, `AreaEffector2D`, `SurfaceEffector2D` alike; nil
without one) have the Inspector fields as properties (`pad.mode = LaunchMode.FIXED_SPEED_HIGH_ARC`,
`area.forceTarget = EffectorForceTarget.COLLIDER`), the pad `onLaunched` (`function(entity, velocity)`)
and the read-only `reachable`, `minSpeed`, `targetPoint`, `launches`, `lastLaunched`, an effector's
`bodies` (what it acted on in the last step). `CharacterController.affectedByEffectors`,
`externalVelocity` (rw: what effectors and pads give it, moved by after each step) and `isLaunched`;
the 2D controller has them too, with `mass`.

### 2.10.1 Water (static)

The water surfaces of a scene are its meshes drawn with `library:water` or a fork of it (a
manifest with `@role water`; enabled, active), each resting at the top of its world bounds and
covering their XZ extent; with `WAVES` (and `GERSTNER`) the heights follow the same waves the
shader draws, on its clock, the scene clock (`Water.getTime(scene)`: the seconds the scene has
run, scaled by `Time.timeScale`, held while the game is paused, 0 when the scene starts; a
stopped scene's follows the Scene view's Always Refresh), so a script and the screen agree. Where waters overlap the one whose
bottom (the material's `buoyancyDepth` below its surface; none at 0) is highest wins. Each call
looks through the scene's meshes: for many points a frame, keep the results.

| Name | Notes |
|---|---|
| `Water.getHeight(scene, x, z)` | surface height (world Y, waves included) of the topmost water over (x, z); `nil` where none covers it |
| `Water.getNormal(scene, x, z)` | its normal (`Vector3`; up without `WAVES`); `nil` where none |
| `Water.isUnderwater(scene, point)` | `point` (`Vector3`) is under the surface of the water it is in (false inside a Water Excluder) |
| `Water.getTime(scene)` | the scene clock the waves run on, seconds (one value a frame); without `scene` the main scene's |
| `Water.sample(scene, point)` | a `WaterSample`: `inWater`, `surfaceHeight`, `normal`, `flowVelocity` (the volume's flow + the surface's motion: rising and falling, and with `GERSTNER` rolling back and forth), `volume` (entity), `hasWater`; Water Volumes first, then the meshes above |
| `Water.sampleHeight(scene, x, z)` | the surface height there, Water Volumes first; `nil` where no water is |

A Water Volume (`go:getWaterVolume()`, `WaterVolume(scene, entity)`): `size` (Vector3, local: XZ
extent, Y depth), `surfaceOffset`, `infinite`, `density`, `flow`, `linearDrag`, `angularDrag`,
`waves` (`WaterVolumeWaves.FROM_MATERIAL` / `NONE`), `enabled`. A Buoyancy (`go:getBuoyancy()`,
`Buoyancy(scene, entity)`): `columns` (`BuoyancyColumns.AUTO_2x2` / `AUTO_3x3` / `CUSTOM`),
`customPoints` ({Vector3...}), `volumeScale`, `dragScale`, `enabled`.

A `WaterSample` also tells `excluder` (the Water Excluder keeping the point dry: `inWater` is then
false, the surface still reported), `excluded`, and the Water Wakes there: `wakeFoam` (0..1) and
`wakeHeight` (metres of wake crest; both 0 without a wake).

A Water Excluder (`go:getWaterExcluder()`, `WaterExcluder(scene, entity)`; keeps water out: no
surface drawn, no underwater fade, nothing floats in it but the Rigidbody it belongs to): `enabled`,
`shape` (`WaterExcluderShape.BOX` / `SPHERE` / `CONVEX_HULL`, the hull of the GameObject's mesh),
`center`, `size` (Vector3, local, Box and Sphere), `hullStatus` (ro: `"ready"`, `"pending"`,
`"no_mesh"`, `"flat"`, `"no_physics"`, `"none"` for the other shapes), `hullFaces` (ro),
`contains(point)`. A Water Wake (`go:getWaterWake()`, `WaterWake(scene, entity)`; foam and waves
behind it on the water while it moves): `enabled`, `foam`, `waves` (0..2), `width`, `length`
(metres; 0: from the excluder or the mesh), `emitting` and `speed` (ro, the last step). The
scene's wake map: `scene.waterWakeResolution` (`WaterWakeResolution.AUTO` / `LOW` / `MEDIUM` /
`HIGH`: 128, 256, 512 texels; AUTO 256, 128 on mobile and web), `scene.waterWakeArea` (metres),
`scene.waterWakeFade` (seconds).

```lua
local y = Water.getHeight(self.scene, pos.x, pos.z)
if y and pos.y < y then -- swimming
end
local hold = self.gameObject:getWaterExcluder()
hold.shape = WaterExcluderShape.BOX
hold.size = Vector3(2, 1, 5)
local wake = self.gameObject:getWaterWake()
wake.foam = 1.5
if Water.sample(self.scene, pos).excluded then -- in the dry hold
end
```

Buoyancy needs no script: a dynamic `Rigidbody` with `buoyancy > 0` floats (4.14). The
`library:underwater` post-process pass switches itself on under a surface (shaders guide,
"Water").

### 2.10.2 Shader (static): global shader values

Unity's `Shader.SetGlobal*` / `Shader.PropertyToID`: values every shader declaring them reads
(a member of its `u_vs_globals` / `u_fs_globals` block, or a texture uniform of the name), and
library shader parameters bound to them follow (the shaders guide, "Global values").
Project Settings > Graphics > Shader Globals declares them with their defaults; Play starts and
stops with those. `name` is the global's name or the id `propertyToID` gave. Setters return
`false` (and log once) when the global is of another kind; wrong argument types raise an error.

| Name | Notes |
|---|---|
| `Shader.propertyToID(name)` | a stable integer for this run |
| `Shader.setGlobalFloat(name, n)`, `setGlobalInt(name, i)` | an int is stored as a float (Unity's SetGlobalInt) |
| `Shader.setGlobalVector(name, Vector4 \| Vector3 \| Vector2)` | missing components 0 |
| `Shader.setGlobalColor(name, Vector4 \| Vector3)` | sRGB in, stored linear (alpha as is) |
| `Shader.setGlobalMatrix(name, Matrix4)` | only a `matrix4` global |
| `Shader.setGlobalFloatArray(name, {n...})`, `setGlobalVectorArray(name, {Vector4...})` | 1..64; a first set fixes an undeclared array's size |
| `Shader.setGlobalTexture(name, Texture \| "path" \| Framebuffer)` | `nil`: the default texture again |
| `Shader.getGlobalFloat/Int/Vector/Color/Matrix/FloatArray/VectorArray/Texture(name)` | `getGlobalColor` is sRGB; `nil` when unknown or of another kind |
| `Shader.hasGlobal(name)`, `Shader.getGlobalNames()` | declared first, then the ones scripts made |
| `Shader.resetGlobals()` | back to the defaults; the names scripts made are dropped |

```lua
local tint = Shader.propertyToID("FogTint")
function Fog:onUpdate()
    Shader.setGlobalColor(tint, Vector4(1, 0.5 + 0.5 * math.sin(Engine.gameTime), 0, 1))
end
```

Values outlive scene loads (like Unity). A material or component parameter can follow one:
`setShaderGlobalBinding(member, global)` (4.3).

### 2.11 Angle (static)

`Angle.degToRad(d)`, `Angle.radToDeg(r)`, `Angle.defaultToRad(a)`, `Angle.defaultToDeg(a)`,
`Angle.radToDefault(r)`, `Angle.degToDefault(d)` ("default" = degrees unless
`Engine.useDegrees = false`). Lua's `math.sin/cos` take radians.

### 2.12 Color (static)

`Color.linearTosRGB(...)`, `Color.sRGBToLinear(...)`: accept `Vector3`, `Vector4`, `(r,g,b)`
or `(r,g,b,a)`.

### 2.12.1 UI (static)

`UI.canvasToUI(scene, Vector2)` / `UI.uiToCanvas(scene, Vector2)`: game canvas pixels (`Input`,
touches) to a scene's UI units and back (they differ when its Canvas Scaler scales the UI);
`UI.reducedMotion` (rw, default false): Text Effects skip their motion layers.
`UI.defaultFont` (rw): Project Settings > UI > Default Font, the .ttf/.otf of every Text without a font
("" the engine font); a change reaches them at once and is not saved.
`UI.getSelected(scene)` (a GameObject or nil) / `UI.setSelected(scene, obj)` (nil deselects; false
when it cannot be selected): the scene's keyboard/gamepad selection, Unity's
`EventSystem.currentSelectedGameObject` / `SetSelectedGameObject` (jasper://docs/ui).

### 2.13 Timer (static): delayed calls, repeats, coroutines

```lua
local h = Timer.after(2.0, function() self:explode() end, { owner = self })   -- once, in 2 s of game time
Timer.every(0.5, function(t) self:blink() end, { count = 10, owner = self })   -- 10 times (fn gets the Timer)
Timer.every(1, function(t) return self.alive end, { delay = 0, unscaled = true }) -- false stops it
Timer.nextFrame(fn --[[, opts]]);  Timer.afterFrames(3, fn --[[, opts]]);  Timer.afterFixedSteps(1, fn --[[, opts]])
local co = Timer.run(function()              -- a coroutine the scheduler drives
    Timer.wait(1.0)                          -- game seconds (or the run's clock)
    Timer.waitRealtime(0.5)                  -- wall-clock seconds, even while paused
    Timer.waitFrames(2)                      -- simulated frames
    Timer.waitFixedStep()                    -- one fixed update
    Timer.waitUntil(function() return self.ready end)   -- checked once per frame
end, { owner = self })
local _ = h:cancel(), h:isActive(), h:isDone(), h.remaining, h.interval, h.unscaled, h.id
co:cancel(); co:isActive(); Timer.cancelAll(self)
```

- Options: `owner` (a script instance, `self`: cancelled when that script goes away), `clock`
  (`"game"`: scaled by `Time.timeScale`, the default; `"unscaled"`; `"real"`), `unscaled = true`
  (the same as `clock = "unscaled"`), `count` (every: how many calls), `delay` (every: the first
  call's delay, the interval by default), `catchUp` (every: after a stall, up to 8 missed periods
  at once; by default a repeat fires at most once a frame and keeps its phase).
- The callback gets the timer; a repeating one returning `false` stops (`isDone()` then true).
- A timer: `cancel()` (true when it stopped it), `isActive()`, `isDone()`, read-only `id`,
  `remaining` (seconds to the next call, 0 when done), `interval` (0 for a one-shot), `unscaled`;
  `tostring` gives `Timer(5, 0.75 s left, every 0.50 s)`. `Coroutine.waitFor(timer)` waits for it
  (true when it ran out, false when cancelled; a repeating timer without a count raises).
  `self:invoke` / `invokeRepeating` (2.17) return timers with the same fields.
- The game and unscaled clocks run only while the game runs: not in the editor's Pause (Step
  advances one frame), not while loading or held. Timers run after the scenes' update, before
  `onPostUpdate`; fixed-step ones after each fixed update.
- `Timer.run` starts at once and runs up to its first wait. `Timer.wait*` outside `Timer.run`
  raises `Timer.wait must be called inside Timer.run`.
- An error in a callback or coroutine is reported with its traceback (in the editor it pauses
  Play, like an error in an event) and cancels that timer or coroutine.
- Without an owner a timer lives until Play stops. `list_timers` (MCP) shows what is pending.

For delayed destruction `GameObject.destroy(obj, delay)` also works; tweens are Actions.

### 2.13.1 InputRecording (static): record and replay input

```lua
InputRecording.start({ checkpointFrames = 60 })            -- true | nil, err (one at a time)
local path = InputRecording.stop("data://recordings/run.input.json")   -- written before stop returns
local replay = InputRecording.play("asset://demo/attract.input.json",
    { loop = true, stopOnRealInput = true, onFinished = function(r) self:showMenu() end })
InputRecording.checkpoint("score", self.score)            -- a value checkpoints compare
InputRecording.marker("boss_start")                       -- names this moment (nil, err when nothing records)
local _ = replay:isDone(), replay.frame, replay.diverged, InputRecording.frame
replay:stop(); InputRecording.stopReplay()
```

- A recording from `start()` is `start: "now"`; `stop()` writes `data://` only (`lua://` and
  `asset://` are read-only). `maxBytes` caps it (1 MB, at most 16 MB): at the cap it stops with a
  warning and the file says `truncated: true`.
- `play(source)` takes a `lua://`, `asset://` or `data://` path, or a decoded file table. While it
  runs real device input is blocked (`blockRealInput = false` lets it through); with
  `stopOnRealInput` the first real key, button or touch ends it and reaches the game (attract mode).
- `replay.diverged` is nil or `{frame, differences}` (recordings with checkpoints, on the platform
  that recorded them). `Coroutine.waitFor(replay)` waits for it.
- `marker(name)` while a recording records (Record Input's or `start()`'s) adds `{frame, name}` to
  its `markers` (1 to 64 characters, at most 1000): the editor's replay runs to it (`play {pause_at:
  "boss_start"}`, the replay bar's Run To) and `benchmark --input` splits its numbers there.

### 2.14 Profiler (static): samples, counters, frame statistics

```lua
Profiler.beginSample("AI think")             -- a scope in Window > Analysis > Profiler (CPU Usage)
self:think()
Profiler.endSample()
local path = Profiler.sample("Pathfind", function() return self:findPath() end)   -- fn's results
Profiler.counter("Enemies alive", #self.enemies)   -- a monitor (the Monitors module, get_frame_times)
Profiler.enabled = true                      -- start recording (read it to know whether it records)
local s = Profiler.frameStats()              -- {drawCalls, instances, triangles, cpuMs, fps, gpuMs?, gpuPasses?}
Profiler.gpuTiming = true                    -- time every render pass on the GPU (false again: the timers stop)
for _, pass in ipairs(Profiler.frameStats().gpuPasses or {}) do Log.info(pass.name .. " " .. pass.ms) end
local garbage = Profiler.frameStats().gcAllocBytes -- while recording: the Lua memory the last frame allocated
local load = Profiler.lastLoadTiming()       -- {kind, scene, firstFrameMs, totalMs?, mainStallMs?, settledMs?, phases?} or nil
local r = scene:getRenderStats()             -- by pass: mainDrawCalls, shadowDrawCalls, mainTriangles, instancedDraws...
```

- Samples nest. An `endSample` without its `beginSample` is ignored (logged once). An error in
  `Profiler.sample`'s function is rethrown after the sample closes.
- Every Lua callback runs inside a `Lua` scope (the CPU chart's Scripts); with Deep Profile Lua
  (the Profiler's toolbar, `capture_profile deep_lua`) each callback gets a scope of its own,
  named by its chunk and line.
- `frameStats().gpuMs` is there only while GPU timing runs (the Profiler records, an agent called
  `get_gpu_passes`, `Profiler.gpuTiming` is true); GPU times arrive a few frames late.
- `Profiler.gpuTiming = true` keeps GPU timing on until it is set false or the game stops; while it
  is on, `frameStats().gpuPasses` lists `{name, ms}` per pass of the newest timed frame (the names
  `get_gpu_passes` gives). Where the backend has no GPU timer it stays false, with one warning.
- `frameStats().gcAllocBytes` and `gcAllocCalls` are there only while the profiler records: the
  Lua memory the last recorded frame allocated and its new allocations (GC Alloc).
- `Profiler.lastLoadTiming()` is the last scene load (from `SceneManager.loadScene`) or startup
  (`kind` `"startup"`: the game's launch, Play's start in the editor) that reached its first
  frame: `firstFrameMs` from the request to the end of the first frame drawn after it, `totalMs`
  to loaded, `settledMs` to nothing left uploading, `mainStallMs`, and `phases` `{name, startMs,
  ms}`; nil before any.
- In a release game (no profiler) the functions do nothing, `enabled` and `gpuTiming` stay false,
  `frameStats()` still works, and `lastLoadTiming()` has `kind`, `scene` and `firstFrameMs` only.

### 2.14.1 Performance (static): gameplay frame times in every build

```lua
Performance.setSampling(true)                    -- gameplay starts
Performance.setSampling(false, "menu")           -- the main menu: excluded, named in excluded.reasons
Performance.onSample(function(s)                 -- every 300 s of gameplay, then a new window
    Log.print(string.format("p50 %.0f fps, p10 %.0f fps, main thread %.1f ms", s.fps.p50, s.fps.p10, s.mainThreadCpuMs or -1))
end, 300)
local s = Performance.getSummary{histogram = true}   -- the window now, not reset
Performance.reset()                              -- a new window (sampling stays as it is)
```

| Name | Notes |
|---|---|
| `setSampling(on, reason?)`, `isSampling()` | off by default (one branch a frame); off with a reason counts the time in `excluded.reasons` |
| `getSummary(options?)` | `{seconds, frames, fps {avg, p50, p10}, frameMs {p50, p90, p99, max}, cpuMs {avg, p90}, mainThreadCpuMs, mainThreadCpu, gpuMs?, hitches, excluded {paused, resume, loading, stall, game, reasons}, thermal, tier, tierChanges, gpu, driver, quirks, backend, platform, version, buildId, histogram?}`; with no committed second only `seconds`, `frames`, `excluded` |
| `onSample(fn, seconds?)` | `fn(summary)` each `seconds` (30..3600, default 300) of committed gameplay; `onSample(nil)` removes it; cleared at Stop |
| `reset()` | a new window now |

- Only gameplay counts: seconds paused or hidden, the 2 s after a resume, scene loads, stalls of 1 s
  and seconds the game turned sampling off are discarded whole. `Engine.timeScale = 0` is not
  excluded: call `setSampling(false, "pause_menu")`.
- `mainThreadCpuMs` is the frame thread's own CPU (its thread clock): far below `cpuMs.avg`, the frame
  waits on the driver, locks or I/O. It is nil on the web (`mainThreadCpu = "unavailable"`).
- The engine sends nothing: the game asks the player before it sends a summary anywhere.

### 2.15 Crash (static): reports of earlier sessions, the report hook, tags

```lua
if Crash.lastSessionEndedAbnormally() then Log.warn("the last session did not end cleanly") end
Crash.setTag("level", "forest-2")                -- a line of this session's crash.txt (16 tags)
for _, report in ipairs(Crash.getPendingReports()) do
    Log.print(report.kind .. " " .. report.id .. ": " .. report.reason)
end
Crash.setReportHook(function(report)             -- once per pending report, now
    -- {id, kind = "crash"|"hang"|"abnormal_exit", reason, time, version, product, handled, files}
    return true                                  -- true marks it handled: not offered again
end)
Crash.markHandled("20261026T143200Z-4242")       -- the same by id (false: unknown)
```

- The engine never sends a report anywhere: the hook decides. Reports hold file paths and log
  lines; ask the player before sending one. `files` are paths to read with the file API.
- Pending means from an earlier session and not handled yet; the current session's reports
  appear at the next start.
- Editor Play reads the editor's own reports (docs/crash-diagnostics.md).

"Report a Problem" (user reports, kind `"user"`): capture, then the game's own form, then write.

```lua
Crash.beginReport(function(ok, err) openReportForm() end)   -- ok: the frame is in the draft (fn runs a frame later)
local report, err = Crash.createReport{note = "the door does not open", category = "gameplay", fields = {level = "forest-2"}}
-- report: {id = "<session>-user1", kind = "user", category = "gameplay", files, ...}; nil, "too_many_pending: ..." past 3
local bytes = Crash.readReportFile(report.id, "user.txt")   -- an Http body; nil, "not_found"
Crash.markHandled(report.id)                                -- after the upload; else offered again next start
Crash.cancelReport()                                        -- drops the draft
```

- `createReport` options: `note` (required, 4000 bytes), `category` (`[a-z0-9_]{1,32}`), `fields` (16),
  `screenshot` (true), `logTail`, `done(report, err)` (write on a job). The web keeps them in memory.

**Journal** (static): the Gameplay Journal, recent game events saved with crash, hang and user reports.

```lua
Journal.log("level.start", {name = "forest-2", seed = 42})   -- kind [A-Za-z0-9_.:-]{1,48}, 12 fields
local on = Journal.enabled                                   -- read-only property
Journal.getEntries(20)                                       -- {{time, frame, kind, text}, ...} oldest first
Journal.getText()                                            -- journal.txt
Journal.clear()
```

- Events, not frames. The editor's Console shows each entry in the `journal` category.

### 2.15.1 Localization (static): String Tables and the game language

```lua
local label = Localization.get("ui.shop.coins", {count = 3})        -- "3 coins"; fallback as 3rd argument
local lives = Localization.format("{n, plural, one {# life} other {# lives}}", {n = 2})
Localization.setLanguage("de")                   -- false for a bad tag; "" follows the device again
print(Localization.language, Localization.languages[1], Localization.getLanguageName("de"))
Localization.onLanguageChanged = function(code) Log.print("language " .. code) end
local scan = Localization.scan()                 -- {literal = {...}, missing = {...}} (development)
```

- Keys are `ns.key`; texts are ICU (`{n, plural, one {...} other {...}}`). Prefer
  `data-l10n-id` in HTML and a Text's `localizationKey` / `text:setLocalized(key, args)` over
  setting `text` from `Localization.get`: those follow language changes by themselves.
- `language`, `languages` and `onLanguageChanged` are fields; `TitleArt.setLanguage` sets the
  same language. Tables: `edit_string_table`, jasper://docs/localization.
### 2.15.2 Dialogue (static) and DialogueRunner: dialogue graphs

```lua
Dialogue.onCondition("shop", function(runner, verb, args)        -- shop.canAfford(5) in a dialogue
    if verb == "canAfford" then return Dialogue.variables.get("gold") >= args[1] end
end)
Dialogue.onAction("shop", function(runner, verb, args)           -- shop.open:weapons
    if verb == "open" then return "wait" end                     -- the runner waits for resume()
end)
local runner = DialogueRunner(self.scene, self.entity)          -- adds a Dialogue Runner if missing
runner.dialogue = "dialogue/guard.dialogue"
runner.onLine = function(r, line)                                 -- {node, key, text, speakerName, options...}
    for _, o in ipairs(line.options) do Log.print(o.index .. ". " .. o.text) end
end
runner.onEnd = function(r, result) Log.print("ended: " .. result) end
runner:start("greet", {player = "Ana"})                          -- {player} in a text, or in an expression
runner:choose(1)                                                  -- or runner:advance() on a line without choices
Dialogue.variables.set("gold", 20)
Dialogue.variables.save("slot1")                                 -- values and visits as SaveGame namespace "dialogue"; load(slot)
```

- `state` is `idle`, `line`, `waiting` or `ended`; `isRunning`, `currentNode`, `currentLine` (the
  last line) are fields. Handlers are game-wide, one per prefix, cleared at Stop: register them in
  `init`. An unregistered prefix makes a condition false and warns once per run.
- Write conversations as `.dialogue` graphs (`edit_graph`), never as Lua tables; walk them with
  `run_dialogue` (jasper://docs/dialogue).
### 2.16 Time (static, Unity's Time)

The game clocks under their Unity names. The old `Engine` names stay (the table below maps
them); prefer `Time` in new code.

| Name | Kind | Notes |
|---|---|---|
| `deltaTime` | ro | game seconds of this frame (times `timeScale`, 0 during a hit-stop); inside `onFixedUpdate` (a fixed step) the fixed step `fixedDeltaTime`; inside a Hit Stop Exempt GameObject's callbacks the delta without the hit-stop. A scene load's own time is never game time: the frame after a load (`SceneManager.loadScene`, `Transition.loadScene`; not an additive `addChildScene`) runs at most one `fixedDeltaTime`, as after a pause or a resume. Any other frame is capped at `maximumDeltaTime` (default 0.25 s) before `timeScale`: a slow frame after the load (shaders being made, first draws) still moves motion driven by `deltaTime` by up to that much at once, unless `smoothStartFrames` caps it |
| `unscaledDeltaTime` | ro | the frame delta before `timeScale` (runs at time scale 0: pause menus); inside a fixed step `fixedUnscaledDeltaTime`; 0 while the app or the editor's Play is paused |
| `fixedDeltaTime` | rw | game seconds per fixed step (physics, `onFixedUpdate`): starts at Project Settings > Time > Fixed Timestep (`time.fixed_timestep`, default 1/60); a scene's Fixed Timestep (`scene.fixedTimestep`) applies when a load makes it the main scene; a value set here survives loads into scenes without one |
| `fixedUnscaledDeltaTime` | ro | `fixedDeltaTime / timeScale` (0 at time scale 0) |
| `time` | ro | game seconds since the game started (inside a fixed step, `fixedTime`); in the editor every Play starts it at 0, before the scripts' `init` (Unity) |
| `fixedTime` | ro | sum of the fixed steps run since the game started (inside a step: the time at its start) |
| `unscaledTime` | ro | sum of `unscaledDeltaTime` since the game started |
| `realtimeSinceStartup` | ro | wall clock seconds since the engine started (pauses included) |
| `timeSinceLevelLoad` | ro | game seconds since the last `SceneManager.loadScene` (or Play start) |
| `frameCount` | ro | frames the update loop has run since the game started (0 in a Play's `init`) |
| `timeScale` | rw | game speed, [0, 100]: scales the frame delta, physics, actions, tweens, animations, particles, `Coroutine.wait` and timers (not `waitRealtime`, unscaled timers, audio, HTML UI) |
| `maximumDeltaTime` | rw | cap of a frame's delta: starts at Project Settings > Time > Maximum Allowed Timestep (`time.maximum_delta_time`, default 0.25); values <= 0 are ignored with a warning |
| `smoothStartFrames` | rw | frames after a scene load whose delta is capped at `fixedDeltaTime`: a slow frame (shaders being made, first draws) becomes slow motion instead of a jump. Starts at Project Settings > Time > Smooth Start Frames (`time.smooth_start_frames`, default 0: off); read at each load, so a script may set it before `SceneManager.loadScene` |
| `maximumFixedStepsPerFrame` | rw | fixed steps a frame may run; 0 (default) automatic: as many as `maximumDeltaTime` lets through, whatever the time scale (none dropped at time scale 1), also the most a higher value gives. A lower cap drops the rest of a long frame (one warning per Play) |
| `droppedFixedSteps` | ro | fixed steps the cap dropped since Play (or the game) started |
| `captureDeltaTime` | rw | when > 0 every frame advances exactly this many seconds (before `timeScale`); 0 (default, and in an exported game) = measured frames. Not the fixed step (`fixedDeltaTime`) |
| `smoothDeltaTime` | ro | exponential average of `deltaTime` |
| `inFixedTimeStep` | ro | true inside `onFixedUpdate`, the physics step and the coroutines waiting for it |

| Old name | `Time` name |
|---|---|
| `Engine.deltatime` | `Time.deltaTime` (but the frame delta inside `onFixedUpdate` too) |
| `Engine.updateTime` | `Time.fixedDeltaTime` (the fixed step) |
| `Engine.fixedDeltatime` | `Time.captureDeltaTime` (a fixed frame delta, NOT the fixed step) |
| `Engine.timeScale` | `Time.timeScale` |
| `Engine.gameTime` | `Time.time` |
| `Engine.frameCount` | `Time.frameCount` |
| `Engine.unscaledDeltatime`, `Engine.unscaledTime` | `Time.unscaledDeltaTime`, `Time.unscaledTime` |
| `Engine.maxDeltatime` | `Time.maximumDeltaTime` |
| `Engine.systemTime` | `Time.realtimeSinceStartup` (from engine start, not an absolute clock) |

#### HitStop (static) and HitStopExempt

Hit-stop (pixel-art game feel, `docs/pixel-fx.md`): the game freezes, or slows, for a moment on a
hit. It counts down on unscaled time; `Time.deltaTime`, physics, game timers and `Coroutine.wait`,
actions, tweens, animations, scaled particles, Camera Follow and scaled shakes stop. Unscaled time,
audio, the HTML UI clock and anything with an unscaled switch run on.

| `HitStop` | Notes |
|---|---|
| `play(seconds [, opts])` | from the next frame; `opts.timeScale` (0 frozen .. 1, default 0), `opts.exclude = {go...}` (they and their children keep running for this hit), `opts.only = {go...}` (only they and their children freeze; the world runs), `opts.shake` = a Shake Preset name or `{amplitude = pixels, seconds = s}` (a kick), shaking through the freeze on unscaled time. Overlapping calls keep the longer remaining time and the lower scale |
| `stop()` | ends it now |
| `active`, `remaining` | ro: a hit-stop runs; unscaled seconds left |
| `unfrozenDeltaTime` | ro: this frame's delta without the hit-stop |

`HitStopExempt(scene, entity)` adds the Hit Stop Exempt component when missing; rw `enabled`,
`includeChildren` (default true). Its GameObject keeps running through a hit-stop: its
animations, actions (a tween follows the GameObject it moves), particles, shakes, follow and its
scripts' `Time.deltaTime` / `Engine.deltatime`. Rigidbodies run with the physics world.

```lua
HitStop.play(0.08, {shake = "pixel_hit"})              -- freeze 80 ms, shake 2 px meanwhile
HitStop.play(0.12, {only = {GameObject.find("Hero")}}) -- only the hero freezes
assert(HitStop.active)
HitStop.stop()
```

#### CullingGroup, BoundingSphere and SimulationCulling

Culling (`docs/scripting/culling-groups.md`): which spheres are on screen and in which distance
band, and a component that freezes far GameObjects. Sphere indices are 1-based, bands 0-based (0
nearest, -1 before the first evaluation). Frustum only: no occlusion.

| `CullingGroup(scene)` | Notes |
|---|---|
| `setBoundingSphereCount(n)`, `setBoundingSpheres({BoundingSphere...})`, `setSphere(i, s)`, `getSphere(i)` | at most 100,000 spheres; new ones at the origin, radius 0 |
| `setSphereTarget(i, go \| entity, radius [, offset])` | the sphere follows the GameObject |
| `eraseSwapBack(i)` | the last sphere and its state move into i |
| `setBoundingDistances({d1, ...})` | 0 to 8 ascending distances; band b holds [d[b-1], d[b]) |
| `setDistanceReferencePoint(Vector3 \| go)` | default: the target camera, else the main camera |
| `onStateChanged = function(index, isVisible, wasVisible, band, previousBand)` | each changed sphere after the evaluation; the first reports all (previousBand -1) |
| `isVisible(i)`, `getDistance(i)`, `queryIndices(visible \| band \| visible, band, out [, first])` | queryIndices fills out[1..n] and returns n |
| `enabled`, `targetCamera` (entity or nil = any camera), `bandHysteresis`, `boundingSphereCount` (ro) | |
| `dispose()`, `isValid()` | made in a script's callback: disposed with the script; at most 256 a scene |

`SimulationCulling(scene, entity)` adds the component when missing: rw `enabled`,
`simulationDistance`, `reducedRateDistance`, `reducedUpdateInterval`, `hysteresis`, `boundsRadius`,
`simulateWhenVisible`, `freezeWhenGroundNotLoaded`, `cullScripts`, `cullAnimator`, `cullPhysics`;
ro `state` ("full", "reduced", "culled"), `reason` ("none", "distance", "ground_not_loaded"),
`focusDistance`. Statics: `addFocus(scene, Vector3 | go)` (id), `setFocus(scene, id, Vector3)`,
`removeFocus(scene, id)`, `setCameraIsFocus(scene, bool)`, `isCameraFocus(scene)`, `distanceScale`
(rw), `setGroundCheck(scene, function(x, y, z, radius) return loaded end | nil)`. Messages:
`onSimulationCulled(reason)`, `onSimulationResumed()`.

### 2.17 Coroutines and invoke (Coroutine, self:startCoroutine, self:invoke)

Engine coroutines are Lua functions the engine resumes: a wait helper suspends the running one
until its condition holds, then it continues on a later frame (Unity's `StartCoroutine` /
`yield return`). Lua yields through plain calls, so helpers compose (`self:moveTo(p)` may wait).

```lua
function Spawner:init()
    self.loop = self:startCoroutine(function()
        Coroutine.wait(2)                         -- WaitForSeconds(2): game time
        while true do
            self:spawn()
            Coroutine.wait(self.interval)
        end
    end)
    self:invokeRepeating("blink", 1, 0.5)          -- InvokeRepeating("blink", 1, 0.5)
end
function Spawner:openDoor()                        -- `yield return StartCoroutine(Open())`
    self:startCoroutine(function()
        local ok = Coroutine.waitFor(self:startCoroutine(self.animateOpen, self))
        Coroutine.waitUntil(function() return self.player.ready end, 5)   -- false after 5 s
    end)
end
```

| Script instance method | What it does |
|---|---|
| `self:startCoroutine(fn, ...)` / `self:startCoroutine("method", ...)` | runs `fn(...)` (or `self:method(...)`) in a new coroutine owned by this script, now until its first wait, and returns its `Coroutine`. Raises when the GameObject is inactive or the method is missing; allowed on a disabled script. An error inside is logged with the coroutine's traceback (the handle gets status `"error"`), never raised in the caller |
| `self:stopCoroutine(co)` / `self:stopCoroutine("method")` | stops that coroutine (it must be this script's) / every coroutine of this script started with that method name; ended or unknown: nothing |
| `self:stopAllCoroutines()` | every coroutine this script started (no other script's) |
| `self:invoke(fn, delay [, unscaled])` / `self:invoke("method", delay [, unscaled])` | calls `fn()` / `self:method()` once after `delay` seconds; returns a `Timer`. A missing method is logged once when it fires |
| `self:invokeRepeating(fnOrName, delay, interval [, unscaled])` | first after `delay`, then every `interval` (> 0) seconds |
| `self:cancelInvoke([timerOrName])` | no argument: every timer of this script; a method name: its timers; a Timer: that one |
| `self:isInvoking([timerOrName])` | a matching timer is pending |

| Wait helper (inside an engine coroutine) | Resumes | Returns |
|---|---|---|
| `Coroutine.wait(seconds)` | after `seconds` of game time (scaled; never at `timeScale` 0; <= 0: next frame) | elapsed game seconds |
| `Coroutine.waitRealtime(seconds)` | after unscaled seconds (runs at time scale 0) | elapsed unscaled seconds |
| `Coroutine.nextFrame()` (= `coroutine.yield()`) | next frame (Unity's `yield return null`) | nothing |
| `Coroutine.waitFrames(n)` | after `n` frames (n >= 1) | nothing |
| `Coroutine.waitForFixedUpdate()` | after the next fixed step's physics (none at time scale 0) | nothing |
| `Coroutine.waitForEndOfFrame()` | after this frame's draw | nothing |
| `Coroutine.waitUntil(pred [, timeout [, unscaled]])` | when `pred()` is truthy, checked every frame | `true`, or `false` on timeout |
| `Coroutine.waitWhile(pred [, timeout [, unscaled]])` | when `pred()` is falsy | same |
| `Coroutine.waitFor(x)` (= `coroutine.yield(x)`) | when `x` is done | see below |

`waitFor(x)`: a `Coroutine` -> `true, ...what it returned` / `false, error` (`false, "stopped"`),
at once when it already ended; a `Timer` -> `true` when it fired, `false` when cancelled (an
endless `every` raises "never done"); a Tween or any Action, an `AudioSource`, an
`AnimationPlayer` -> `true` when stopped / not playing, `false` when its GameObject is gone; an
anime animation or timer -> `true` completed, `false` cancelled; anything else with an
`isDone()` method (the HTTP request handle) -> `true, x` once `x:isDone()` is truthy.

Statics: `Coroutine.start(fn, ...)` (unowned: survives scene loads, ends at Play stop; for
`require`d modules and HTML UI document scripts), `Coroutine.running()` (the handle or nil),
`Coroutine.isInside()`. A `Coroutine` handle: `status` (`"running"`, `"suspended"`,
`"finished"`, `"stopped"`, `"error"`), `error` (string with traceback, or nil), `owner` (the
script instance or nil), `id`, `isDone()`, `stop()`. Lua's own `coroutine` library is untouched:
`coroutine.wrap` generators work inside engine coroutines (the wait helpers do not, inside them);
`coroutine.resume` of an engine coroutine (`coroutine.running()` inside one) is refused with an error
and the engine ends it. Two coroutines waiting for each other (`waitFor`) raise "they would wait for
each other forever".

Timers outside scripts: the global `Timer` (2.13: `Timer.after`, `Timer.every`, the frame and
fixed-step timers, `Timer.run`), on the engine's scheduler (`list_timers` shows them). HTML UI
animation timing stays `anime.createTimer` (milliseconds, the UI clock); for gameplay use
`self:invoke` / `Timer.after`.

Frame order: fixed steps (`onFixedUpdate`, physics, then the coroutines waiting
`waitForFixedUpdate`), `onUpdate`, the scenes' update, then `invoke` timers and the coroutines whose
wait is over (seconds, frames, predicates, `waitFor`; in the order they were started),
`onPostUpdate`, destroys, the late transform pass (what moved since the scenes' update gets its
world matrices, so it is drawn in this frame), the draw, then the coroutines waiting
`waitForEndOfFrame`. Every wait
resumes on a later frame, except `waitForEndOfFrame` (same frame) and a `waitFor` of an ended
coroutine (at once).

Lifetime:

| Event | Coroutines of the script | Its timers | Unowned (`Coroutine.start`, `Timer.after`) |
|---|---|---|---|
| `self.enabled = false` (script disabled) | continue | continue | - |
| GameObject (or a parent) deactivated | stopped (to-be-closed variables close) | continue | - |
| GameObject destroyed, scene unloaded (`loadScene`), Play stop | stopped | cancelled | continue on loads; end at Play stop |
| `Time.timeScale = 0` | scaled waits wait | scaled timers wait | same |
| App in background, editor Play paused | nothing runs, no clock advances (realtime too) | same | same |

A coroutine that stops itself (`self:stopAllCoroutines()`, `Coroutine.running():stop()`) runs
on to its next wait, which ends it. Errors read `Lua coroutine error in Spawner (GameObject
'Spawner', scene 'Level1'), started at Spawner.lua:12: ... stack traceback: ...` (timers:
`Lua timer error in ..., created at ...`). In the editor such an error stops Play, like an
error in an event callback ("Script crash" in the Console). MCP `get_runtime_entity` lists each
script's coroutines (what each waits for) and timers; `get_play_state` has the totals.

### 2.18 Http (static, HTTP(S) requests)

Full reference, options, error codes, platform notes and examples: `jasper://docs/networking`.
The callback runs once, on the main thread, right before `onUpdate` of a later frame; errors are
values (`res.ok`, `res.errorCode`, `res.error`); pass `owner = self` so the request ends with
the script (no callback). Plain `http://` works only to localhost unless
`player.allow_insecure_http`.

| Call | Meaning |
|---|---|
| `Http.get(url [, options] [, callback])` | GET; `head`, `delete` likewise |
| `Http.post(url, body [, options] [, callback])` | POST: string body as is, table as JSON; `put`, `patch` likewise |
| `Http.request{url = ..., method = ..., onComplete = ...}` | any method, every option |
| `Http.download(url, "data://x" [, options] [, callback])` | into a file (`<path>.part`, renamed on success) |
| `Http.getTexture(url [, options] [, callback])` | `res.textureData` for `image:setTexture(res.url, res.textureData)` |
| `Http.cancelAll()`, `Http.isAvailable()`, `Http.encodeUrl(s)`, `Http.decodeUrl(s)` | |
| `Http.maxConcurrentRequests`, `Http.userAgent`, `Http.timeout`, `Http.logFailures` (rw) | 8, `JasperEngine/<version> (<platform>)`, 30 s, false |

Options: `headers`, `query`, `body`, `json`, `form`, `timeout`, `connectTimeout`, `redirects`,
`verifyTls`, `responseType` (`"text"`, `"binary"`, `"json"`: `res.data`), `maxBodySize`,
`onProgress = function(req, received, total)`, `owner`, `file`, `resume`, `keepPartial`.
`HttpRequest` (returned): `id`, `url`, `method`, `state` (`HttpState.Queued/Running/Done/Cancelled`),
`progress`, `bytesReceived`, `bytesTotal`, `response`, `req:isDone()`, `req:cancel()`.
`HttpResponse`: `ok`, `status`, `errorCode`, `error`, `headers`, `body`, `data`, `textureData`,
`file`, `url`, `redirected`, `method`, `elapsed`, `bytesReceived`, `res:json()`, `res:header(name)`.

```lua
Http.get("https://backend.example.com/Now", {responseType = "json", timeout = 10, owner = self}, function(res)
    if res.ok then self.serverTime = res.data.time else Log.warn(res.error) end
end)
```

### 2.18.1 Bundles (static, content bundles)

Content bundles: scenes and what they use, exported apart (`build_project {bundle}`) as
`.jbundle` files the game downloads into `Bundles.directory` (`"data://bundles/"`) and mounts.
Guide: `docs/content-bundles.md`. A failing call returns `nil, err` (`err.code`, `err.message`:
the message names the fix). A game built without a bundle signing key, or a player without the
`bundles` module (the `lite2d` and `lite3d` players), answers `not_available`, and
`Bundles.list()` is empty.

| Call | Meaning |
|---|---|
| `Bundles.list()` | every bundle the game knows, the newest build of a name first: `{name, stamp, version, source ("embedded"/"file"), path, status, data, scenes, privateModules, reason}` |
| `Bundles.get(name)` | the one in use, else the newest known; `nil` when none |
| `Bundles.info(path)` | a `data://` file read without mounting: `{name, stamp, version, platform, shaderLanguage, data, scenes, downloadSize, unpackedSize, locked, compatible, reason}` |
| `Bundles.compare(catalog)` | the `.jcatalog` bytes (`Http.get` with `responseType = "binary"`, `res.body`) or a `data://` path: one row per bundle, `{name, file, path, version, downloadSize, unpackedSize, sha256, data, installedStamp, installedStatus, catalogStamp, ownKey, status, code?, reason?}`; download `file` (beside the catalog) to `path` |
| `Bundles.mount(path [, options] [, callback])` | a `.jbundle` directly in `Bundles.directory`, verified off the main thread; `callback(result, err)` on the main thread. `options`: `apply` (`"next_start"`/`"when_mounted"`, default Project Settings > Player > Bundles > Apply Updates), `key`, `remember`. `result`: `{name, stamp, status, activated, scenes, waitingForRestart, reloaded, failedToReload, settingsWaitingForRestart, stopped, kept, replaced}` |
| `Bundles.unlock(name, key [, {remember, apply}] [, callback])` | a `locked` bundle's own key (64 hex digits) from the game's server: `result` or `nil, err`; its own files are readable at once. Under When Mounted the rest applies at the next safe point (`result.applies == "next_frame"`) and `callback(result, err)` gets that result |
| `Bundles.forget(name)`, `Bundles.remove(name)`, `Bundles.enable(name)` | drop a remembered key; delete that name's files (a mounted one stays in use until the game ends); put a disabled bundle back on probation (next start). `true` or `nil, err` |
| `Bundles.markHealthy()` | this start is healthy: the bundles on probation leave it; `false` when none was |

Statuses: `active`, `superseded`, `pending_restart`, `disabled`, `locked`, `needs_update`,
`needs_app_update`, `wrong_platform`, `bad_signature`, `bad_key`, `corrupt`; errors add
`restart_required`, `not_in_bundle_directory`, `not_available`. Compare rows: `not_installed`,
`update_available`, `up_to_date` (also a build here waiting for its key), `installed_newer`,
`disabled`, `incompatible` (`code` `needs_app_update` or `wrong_platform`) and `installed_unusable`
(that build is here and refused: `code` is its status; do not download it again). At Next Start, a
newer build of an active bundle is `pending_restart` (in `waitingForRestart`); a new name is active
at once and its scenes load with `SceneManager.loadScene`. When Mounted waits for a safe point
between frames (no load in flight), up to 20 s, else it mounts At Next Start and answers
`restart_required`.

```lua
Http.download(serverFolder .. row.file, row.path, {owner = self}, function(res)
    if not res.ok then Log.warn(res.error) return end
    Bundles.mount(row.path, {}, function(result, err)
        if err then Log.warn(err.code .. ": " .. err.message) return end
        SceneManager.loadScene(result.scenes[1])
    end)
end)
```

A Lua module that keeps game-wide state and is shared by bundles gets a line `---@single_copy`;
`---@compat <n>` marks a change of behaviour under the same names. Both are read at export.

### 2.14 Native (static, native code of the platform)

Full reference, every platform's conventions, mocks and SDK settings: `jasper://docs/native-bridge`.
A plugin name answers from, in order: a C++ plugin, the platform's class/object (Java/Kotlin on
Android, Objective-C/Swift on iOS/macOS, JavaScript on the Web), a Lua mock
(`<Lua folder>/native_mocks/<Plugin>.lua` or `Native.setMock`). Values are JSON (the `Json` rules);
errors are values; callbacks and events run on the main thread before `onUpdate`.

| Call | Meaning |
|---|---|
| `Native.call(plugin, method, ...)` | sync: `value, nil, nil` or `nil, errMessage, errCode` |
| `Native.callAsync(plugin, method [, args] [, callback] [, options])` | `callback(result, errMessage, errCode)`; options `thread` (`"main"`/`"background"`), `owner`, `timeout`; returns a `NativeCall` |
| `Native.on(plugin, event, handler [, owner])` / `Native.off(id)` | native events (`handler(payload)`) |
| `Native.has(plugin [, method])` | an implementation exists here |
| `Native.setMock(plugin, table)`, `Native.clearMock(plugin)`, `Native.emitMock(plugin, event, payload)`, `Native.pending()` | Lua mocks |

`NativeCall`: `id`, `plugin`, `method`, `result`, `errorCode`, `errorMessage`, `call:isDone()`
(`Coroutine.waitFor(call)`), `call:cancel()`, and for mocks `call:resolve(value)`,
`call:reject(code, message)`. Codes: `not_found`, `no_method`, `bad_args`, `exception`,
`unsupported_type`, `invalid_utf8`, `cancelled`, `timeout`, `async_only`, `not_ready`, `unavailable`.

```lua
local version, err = Native.call("Device", "getCode")
Native.callAsync("Ads", "showRewarded", {"unit-1"}, function(result, err, code)
    if err then Log.warn(code .. ": " .. err) else self.coins = self.coins + result.amount end
end, {owner = self})
```

---

## 3. Math

### 3.1 Vector2 / Vector3 / Vector4

| | Vector2 | Vector3 | Vector4 |
|---|---|---|---|
| Constructors | `()`, `(x, y)`, `(Vector2)`, `(Vector3)`, `(Vector4)` | `()`, `(x, y, z)`, `(Vector2, z)`, `(Vector3)`, `(Vector4)` | `()`, `(x, y, z, w)`, `(Vector2, z, w)`, `(Vector3, w)`, `(Vector4)` |
| Fields (rw) | `x y` | `x y z` | `x y z w` |
| Constants | `ZERO UNIT_X UNIT_Y NEGATIVE_UNIT_X NEGATIVE_UNIT_Y UNIT_SCALE` | `ZERO UNIT_X UNIT_Y UNIT_Z UNIT_SCALE` | `ZERO UNIT_X UNIT_Y UNIT_Z UNIT_W UNIT_SCALE` |
| `+ -` (vector) | yes | yes | yes |
| `*` | `v * number`, `number * v`, `v * v` | `v * number`, `number * v`, `v * v` | `v * number`, `number * v`, `v * v` |
| `/` | `v / number`, `number / v`, `v / v` | `v / number`, `number / v`, `v / v` | `v / number`, `number / v`, `v / v` |
| unary `-`, `==`, `<`, `<=`, `>`, `>=`, `tostring` | yes | yes | yes |
| Methods | `length() squaredLength() distance(v) squaredDistance(v) dotProduct(v) normalize() normalized() normalizeL() midPoint(v) makeFloor(v) makeCeil(v) perpendicular() crossProduct(v) normalizedCopy() reflect(n) swap(v) isValid()` | `length() squaredLength() dotProduct(v) absDotProduct(v) distance(v) squaredDistance(v) normalize() normalized() normalizeL() crossProduct(v) midPoint(v) makeFloor(v) makeCeil(v) perpendicular() reflect(n) isValid()` | `dotProduct(v) divideByW() swap(v) isNaN() isValid()` |
| Unity's moves | `moveTowards(target, maxDelta) lerp(target, t) lerpUnclamped(target, t)` | same | same |

Constants are static properties returning copies: `Vector3.ZERO` (no parentheses).
`v * v`, `v / v` and `number / v` are component-wise. `<` is true when every component is
smaller, `<=` when every component is smaller or equal (so `a < b` and `b < a` can both be
false). `==` with a value of another class is `false`. There is no `v + number`.
`lerp` is Unity's `Lerp`: `t` is clamped to 0..1 (`lerpUnclamped` extrapolates); `moveTowards`
steps at most `maxDelta` toward the target and never past it (a negative delta moves away).
`a:lerp(b, t)` and `Vector3.lerp(a, b, t)` are the same call:

```lua run
local a, b = Vector3(0, 0, 0), Vector3(10, 0, 0)
assert(Vector3.lerp(a, b, 0.25) == Vector3(2.5, 0, 0))
assert(a:lerp(b, 2) == b and a:lerpUnclamped(b, 2) == Vector3(20, 0, 0))
assert(Vector2(0, 0):moveTowards(Vector2(3, 4), 2.5) == Vector2(1.5, 2))
```

### 3.2 Quaternion

| Item | Notes |
|---|---|
| `Quaternion()` | identity (w=1); same as `Quaternion.IDENTITY` |
| `Quaternion(w, x, y, z)` | raw components (w first) |
| `Quaternion(xDeg, yDeg, zDeg)` | Euler angles in default units (degrees), ZYX order |
| `Quaternion.euler(x, y, z [, order])` | Euler angles with an order (`RotationOrder.*`, default ZYX, as `Quaternion(x, y, z)`); four numbers to the constructor are always `(w, x, y, z)`: `Quaternion(x, y, z, RotationOrder.YXZ)` is not Euler angles (`check --lua` and `check_script` warn on it) |
| `Quaternion(angle, axisVector3)` | angle-axis (a unit axis); `Quaternion.angleAxis(angle, axis)` normalizes the axis (Unity's `AngleAxis`) |
| `Quaternion(Matrix3)`, `Quaternion(Matrix4)`, `Quaternion(xAxis, yAxis, zAxis)` | |
| `Quaternion.IDENTITY` | static |
| fields `w x y z` (rw); `* (Quaternion)`, `* (Vector3)` rotates a vector, `* number` / `number *` scales; `+ - unary- == tostring` | |
| methods | `fromEulerAngles(x, y, z, order)`, `getEulerAngles(order)`, `fromAngle(a)` (Z axis), `fromAngleAxis(a, axis)`, `fromAxes(...)`, `fromRotationMatrix(m)`, `getRotationMatrix()`, `xAxis() yAxis() zAxis()`, `dot(q) norm() inverse() unitInverse() exp() log()`, `normalize() normalized() normalizeL()`, `getRoll() getPitch() getYaw()` (default units) |
| static | `Quaternion.slerp(t, a, b [, shortestPath])`, `Quaternion.nlerp(t, a, b [, shortestPath])`, `Quaternion.squad(...)`, `Quaternion.slerpExtraSpins(...)`, `Quaternion.lookRotation(forward [, up])` |

`RotationOrder.XYZ`, `XZY`, `YXZ`, `YZX`, `ZXY`, `ZYX`. An order names the product of the three
axis rotations, left to right, so the last letter turns a vector first:

| Unity | JasperEngine |
|---|---|
| `Quaternion.Euler(x, y, z)` (z, then x, then y) | `Quaternion.euler(x, y, z, RotationOrder.YXZ)` |
| `Quaternion.AngleAxis(angle, axis)` | `Quaternion.angleAxis(angle, axis)` |

```lua run
local unity = Quaternion.angleAxis(45, Vector3(0, 1, 0)) * Quaternion.angleAxis(10, Vector3(1, 0, 0))
local q = Quaternion.euler(10, 45, 0, RotationOrder.YXZ)
assert(math.abs(q:dot(unity)) > 0.99999)
```

A wrong argument (nil, another class, an order that is not a `RotationOrder`, a matrix index
outside 0..2 or 0..3) raises an error.

### 3.3 Other math types (partial)

| Class | Key members |
|---|---|
| `Rect(x, y, w, h)` | rw `x y width height`; `contains(...)`, `setRect(...)`, `fitOnRect(r)`, `getVector()`, `isZero()`, `isNormalized()` |
| `EdgeInsets(left, top, right, bottom)` | rw `left top right bottom`; `isZero()`, `==`, `tostring` (Screen.safeAreaInsets) |
| `Ray(origin, direction)` (Vector3) | rw `origin direction`; `getPoint(t)`; `intersects(AABB/OBB/Plane/Rigidbody2D/Rigidbody/...)`; `Ray.NO_HIT` |
| `Matrix3`, `Matrix4` | `+ - == tostring`; `*` by a matrix, a number (either side) or a vector (`m * Vector3`, Matrix4 also `m * Vector4`; `Matrix4 * Vector3` applies the translation); `row column get set identity inverse transpose`; Matrix4 static `translateMatrix rotateMatrix rotateXMatrix rotateYMatrix rotateZMatrix scaleMatrix lookAtMatrix orthoMatrix perspectiveMatrix frustumMatrix` |
| `Plane`, `AABB`, `OBB`, `Sphere` | geometry helpers (`intersects`, `contains`, `getCenter`, `getSize`, `merge`, ...); `AABB`/`OBB` `getCorner(c)` (`AABB.CornerEnum.*`), `getCorners()` -> table of 8 `Vector3` copies, `corners[i]` = `getCorner(i - 1)` (empty for a null or infinite box) |
| `AnimationCurve()` | Unity's curve. Static `constant(v)`, `linear(t0, v0, t1, v1)`, `easeInOut(t0, v0, t1, v1)`; `evaluate(t)`; `addKey(time, value [, inTangent, outTangent])` / `addKey(CurveKey)` -> 1-based index (-1 when a key is at that time); `removeKey(i)`; `moveKey(i, time, value)` / `moveKey(i, CurveKey)` -> its new index; `getKey(i)` -> `CurveKey` (nil out of range); ro `keyCount`; rw `keys` (table of `CurveKey`), `preWrapMode`, `postWrapMode` (`CurveWrap.*`) |
| `CurveKey(time, value [, inTangent, outTangent])` | rw `time value inTangent outTangent` (slopes; `math.huge` is a step) |
| `Gradient()` | Unity's gradient (white, opaque). `setKeys(colorKeys, alphaKeys)`: `{{time, Vector3 sRGB}, ...}` (or `GradientColorKey`s), `{{time, alpha}, ...}`; `evaluate(t)` -> Vector4 **linear**; rw `mode` (`GradientMode.*`), `colorKeys`, `alphaKeys`; ro `colorKeyCount`, `alphaKeyCount`; `getColorKey(i)`, `getAlphaKey(i)` (1-based) |
| `GradientColorKey(time, colorV3)`, `GradientAlphaKey(time, alpha)` | rw `time`, `color` (**sRGB**: given and read as pickers show it, stored linear) / `alpha` |

### 3.4 Curves and gradients (AnimationCurve, Keyframe, Gradient, MinMaxCurve, MinMaxGradient)

Unity's types over the engine's `Curve` (cubic Hermite keys; the curve fields of components and
particle effects hold the same values). **Key indices are 1-based** (C++ and MCP: 0-based); an
index out of range gives `nil`, `false` or `-1`, never an error.

| Class | Members |
|---|---|
| `Keyframe(time, value[, inTangent, outTangent])` | rw `time value inTangent outTangent` (a step: `math.huge`), `inTangentMode outTangentMode` (`TangentMode.*`), `broken` |
| `AnimationCurve()` | `evaluate(t)`; `addKey(t, v)` / `addKey(keyframe)` -> index; `removeKey(i)` -> bool; `moveKey(i, keyframe)` -> new index; `getKey(i)` -> Keyframe or nil; `smoothTangents(i, weight)`; ro `length` (keys); rw `preWrapMode postWrapMode` (`WrapMode.*`); static `AnimationCurve.linear(t0, v0, t1, v1)`, `AnimationCurve.constant(t0, t1, v)`, `AnimationCurve.easeInOut(t0, v0, t1, v1)` |
| `GradientColorKey(colorVector3, time)`, `GradientAlphaKey(alpha, time)` | rw `color`/`alpha`, `time` |
| `Gradient()` | `evaluate(t)` -> Vector4 (sRGB 0-1); `setKeys(colorKeys, alphaKeys)` (Lua lists, at most 8 each); ro `colorKeys alphaKeys` (lists); rw `mode` (`GradientMode.Blend`/`Fixed`), `linear` (blend in linear space) |
| `MinMaxCurve([constant])`, `MinMaxCurve(min, max)`, `MinMaxCurve(multiplier, curve)`, `MinMaxCurve(multiplier, minCurve, maxCurve)` (Unity's) | `evaluate(t[, random])` (random 0-1 picks between the two); rw `mode` (`MinMaxCurveMode.*`), `constant`/`constantMin`, `constantMax`, `curve`/`curveMin`, `curveMax`, `multiplier`; static `MinMaxCurve.twoConstants(a, b)`, `fromCurve(curve, multiplier)`, `twoCurves(min, max, multiplier)` |
| `MinMaxGradient([color])` (Vector4, or Vector3 opaque; sRGB), `MinMaxGradient(min, max)` (two colours), `MinMaxGradient(gradient)`, `MinMaxGradient(minGradient, maxGradient)` (Unity's) | `evaluate(t[, random])` -> Vector4; rw `mode` (`MinMaxGradientMode.*`), `color`/`colorMin`, `colorMax`, `gradient`/`gradientMin`, `gradientMax` |

```lua
local curve = AnimationCurve.linear(0, 0, 1, 2)
local i = curve:addKey(0.5, 1.5)              -- 2: the new key's 1-based index
curve.postWrapMode = WrapMode.PingPong
local y = curve:evaluate(1.25)                -- as at 0.75
local fade = Gradient()
fade:setKeys({ GradientColorKey(Vector3(1, 1, 1), 0) }, { GradientAlphaKey(1, 0), GradientAlphaKey(0, 1) })
local half = fade:evaluate(0.5).w             -- 0.5
```

---

## 4. Object wrappers

Class hierarchy (methods/properties are inherited):

```
EntityHandle
 |- GameObject
 |   |- Camera, Light, Light2D, ShadowCaster2D, ReflectionProbe, LocalVolumetricFog, FogZone, Bone, Points, LineRenderer, Lattice,
 |   |  FluidSimulation, ParticleSystem, TrailRenderer, PostProcessingVolume, TextMesh
 |   |- Mesh
 |   |   |- Primitive -> Mirror
 |   |   |- Sprite, Tilemap, Model, MeshPolygon, Terrain
 |   |- RectTransform
 |       |- Text, Polygon, LayoutGroup, Slider
 |       |- Image -> Button, Panel, Scrollbar, Progressbar, InputField
 |- AudioSource, PoseAnimator, AnimationPlayer, VertexAnimator, Rigidbody2D, Joint2D, Rigidbody, Fog, VolumetricClouds, Skybox
 |- Action -> Tween (AlphaTween, ColorTween, PositionTween, RotationTween, ScaleTween),
             SpriteAnimation, Animation,
             KeyframeTracks (MorphTracks, LatticeTracks, RotateTracks, ScaleTracks, TranslateTracks)
Joint3D, AnimationState, AnimationEvent, AnimatorStateInfo, VertexAnimatorSocketPose, PhysicsMaterial (standalone classes)
```

Constructors: every wrapper has `(Scene, Entity)` to wrap an existing entity. Most also have
`(Scene)` which creates a new entity with that component. Exceptions: `Rigidbody2D`,
`Rigidbody`, `Bone`, `PoseAnimator`, `AnimationPlayer` and `VertexAnimator` have only `(Scene, Entity)`; `AudioSource` also has `(Scene, is3D)`.

A wrapper made with `(Scene)` owns its new entity (`entityOwned` is true): when the garbage
collector takes it, the entity is destroyed. Keep it (e.g. in `self`) as long as the object
should exist, or set `entityOwned = false` to leave the entity to the scene. A wrapper collected
after its scene ended (play stop, scene change) does nothing: the scene destroyed the entity.

A wrapper kept after its GameObject was destroyed, or after its scene was unloaded (a module
table across a scene load), raises a Lua error on any call ("GameObject 12 no longer exists: it
was destroyed" / "...: its scene was unloaded"), which `pcall` catches; nothing is logged. Only
`exists` (false then), `entity`, `scene` (nil once the scene is unloaded) and `entityOwned` still
answer. Test `go.exists` before using a kept wrapper, or `GameObject(scene, id).exists` for an id.
A wrapper kept past its scene's unload is refused as an argument too (`GameObject.destroy(go)`,
`other:addChild(go)`, `obj.parent = go`): the call raises "...: its scene was unloaded" or takes it
as no GameObject; one C++ hands a script after the unload is live.
A Scene kept the same way (`self.scene` stored in a module, a coroutine's local) raises "Scene no
longer exists: it was unloaded" (or "...: it was deleted") on any call or when passed as an argument,
from the end of its unload's `onDestroy` calls; storing, comparing and printing it never raise. Test
`scene.exists` before using a kept Scene.

### 4.1 EntityHandle (base of everything)

| Member | Kind |
|---|---|
| `scene` | ro, Scene |
| `entity` | ro, integer |
| `exists` | ro: false once the GameObject was destroyed or its scene unloaded |
| `name` | rw |
| `tag` | rw (tag must exist in Project Settings) |
| `layer` | rw integer |
| `activeSelf`, `activeInHierarchy` | ro |
| `entityOwned` | rw |
| `setActive(bool)`, `isActive()`, `isActiveInHierarchy()`, `compareTag(tag)` | methods; the physics bodies under a switched-off GameObject leave the world in the next physics step and come back at rest where they were (a level section: switch its root) |
| `getScript(className)` | method: the Lua script instance of that class on this GameObject (enabled or not; Unity's `GetComponent<Enemy>()`), or nil |
| `getScripts([className])` | method: a list of its script instances (all, or of that class), component order |
| `getScriptInChildren(className [, includeInactive])` | method: this GameObject first, then its descendants (pre-order); inactive GameObjects only with `includeInactive` |
| `getScriptsInChildren(className [, includeInactive])` | method: list |
| `getScriptInParent(className [, includeInactive])` | method: this GameObject, then its parents upward |
| `hasComponent(className)`, `getComponent(className)` | methods: by a component wrapper's name (`"Mesh"`, `"Camera"`, `"Animator"`: every wrapper class of this section but `GameObject`, `Primitive` and `EntityHandle`): whether it has that component; that wrapper, or nil without it (Unity's `GetComponent<T>()`). An unknown name errors |

Script instances (`self`) have the same seven methods for their own GameObject:
`self:getScript("Weapon")`. Lua scripts only (C++ scripts are not reachable from Lua); a
non-string `className` errors. Annotate the result for LuaLS: `local enemy = go:getScript("Enemy") ---@type Enemy`.

### 4.2 GameObject

| Member | Kind | Notes |
|---|---|---|
| `position` | rw `Vector3` | local position; every read makes a new Vector3 (garbage): per-frame reads use `getPositionXYZ()` |
| `setPosition(x, y [, z])` | method | z 0 when left out |
| `getPositionXYZ()`, `getScaleXYZ()`, `getWorldPositionXYZ()` | method | -> x, y, z as numbers, no garbage; nothing (nil) without a Transform |
| `getWorldPosition()` | method | Vector3, current: a move of it or a parent earlier in the frame is included (Unity's `transform.position`) |
| `rotation` | rw `Quaternion` | |
| `setRotation(xDeg, yDeg, zDeg)` | method | Euler, default units (degrees); 2D: `setRotation(0, 0, angle)` |
| `getWorldRotation()` | method | Quaternion, current as `getWorldPosition()` |
| `scale` | rw `Vector3` | |
| `setScale(s)`, `setScale(x, y, z)` | method | uniform, or per axis |
| `getWorldScale()` | method | current as `getWorldPosition()` |
| `visible` | rw bool | setting it copies the value to the children (next frame); `setVisibleOnly(b)` changes only this one. Only setting it does: copies (`GameObject.instantiate`), scene moves (`DontDestroyOnLoad`) and reparenting keep each child's own value. A parent hidden in the editor does not hide its children until a script hides it; to hide a whole subtree reliably use `setActive(false)` |
| `addChild(goOrEntity)`, `removeChild(goOrEntity)`, `removeParent()` | methods | keep the child's local values |
| `parent` | rw `GameObject` or nil | Unity's `transform.parent`: assigning keeps the world placement (nil: to the root) |
| `setParent(goOrScriptOrNil [, worldPositionStays])` | method | Unity's `SetParent` (default true keeps the world placement, false the local values); refused (logged) for itself, one of its children, another scene's GameObject |
| `childCount`, `getChild(i)`, `getChildren()` | ro / methods | the direct children in Hierarchy order; `getChild` is 0-based (nil out of range), `getChildren` a table |
| `findChild(path)` | method | Unity's `Transform.Find`: a child by name, or a path of names below it (`"Arm/Hand"`); nil when missing |
| `moveToTop()`, `moveUp()`, `moveDown()`, `moveToBottom()` | methods | sibling order = 2D draw order (below) |
| `billboard`, `fakeBillboard`, `cylindricalBillboard` (rw), `billboardRotation` (rw), `setBillboard(a,b,c)`, `setBillboardRotation(x,y,z)` | | |
| `localMatrix` (rw), `modelMatrix` (ro), `normalMatrix` (ro), `updateTransform()` | | `modelMatrix` is current as `getWorldPosition()`; `normalMatrix` is the last frame's |
| (no Transform) | | On a GameObject without a Transform (an action, a tween) `position`, `rotation`, `scale`, `parent`, the matrices and `getWorld*()` are nil; setting one raises `GameObject '<name>' has no Transform` |
| `getRigidbody2D()` | method | returns `Rigidbody2D`, CREATING the component if missing |
| `removeRigidbody2D()` | method | |
| `getJoint2D()` | method | the GameObject's `Joint2D`, `nil` when it has none |
| `getRigidbody()` / `removeRigidbody()` | method | 3D, same semantics |
| `getJoint3D()`, `getRagdoll()` | method | the GameObject's `Joint3D` / `Ragdoll`, `nil` when it has none |
| `getRay(direction)` | method | Ray from world position |
| `getAnimationPlayer()` | method | the GameObject's `AnimationPlayer` (4.8.2), `nil` when it has none (it never adds one) |
| `hasAnimationPlayer()` | method | bool |
| `getAnimator()` | method | the GameObject's `Animator` (4.8.4); without one its `AnimationPlayer`; `nil` without either |
| `getVertexAnimator()` | method | the GameObject's `VertexAnimator` (4.8.3), `nil` when it has none (it never adds one) |
| `hasVertexAnimator()` | method | bool |
| `GameObject.instantiate`, `GameObject.destroy`, `GameObject.destroyImmediate` | static | section 2.6 |

```lua run
local holder = GameObject(scene)
holder.name = "Holder"
local arm = GameObject(scene)
arm.name = "Arm"
arm:setParent(holder)
assert(arm.parent.entity == holder.entity and holder.childCount == 1)
assert(holder:findChild("Arm").entity == arm.entity and holder:getChild(0).entity == arm.entity)
arm.parent = nil
assert(arm.parent == nil and holder.childCount == 0)
GameObject.destroy(holder)
GameObject.destroy(arm)
```

`go:getComponent("Sprite")` gives the wrapper of a component the GameObject has, nil without it
(`go:hasComponent("Sprite")` asks); wrapping the entity yourself (`Sprite(self.scene, self.entity)`)
works too, but a member of a wrapper over a missing component raises
`Retrieving non-existent component SpriteComponent: entity <id>`.

**2D draw order.** A 2D or UI scene's camera draws without a depth test, in Hierarchy order: a
parent before its children, and among siblings the later one on top (a GameObject created at
runtime goes last, so on top). Position Z does not change the order (it only has to stay inside
the camera's near/far range, -10..10 by default); there is no sorting layer, and `layer` only
selects the cameras that render a GameObject. Reorder with `moveToTop()`/`moveUp()`/`moveDown()`/
`moveToBottom()` (among siblings) or in the Hierarchy. A camera with `depthTest` on (3D, and
cameras created with `Camera(scene)`) draws opaque meshes by depth, then transparent ones (most
sprites) sorted by their distance to the camera position, not by Z.

### 4.3 Mesh (base of Primitive, Sprite, Model, Tilemap, ...) - partial

| Member | Kind |
|---|---|
| `color` | rw `Vector4` (sRGB): submesh 0's base colour; a custom or library shader's main colour `@property` (`main`, else `baseColor`) |
| `setColor(r, g, b)`, `setColor(r, g, b, a)`, `setColor(Vector4)` | method |
| `alpha` | rw |
| `enabled` | rw (a model made of parts: every part) |
| `setTexture(path)`, `setTexture(id, TextureData)`, `setTexture(framebuffer)`, `setTexture(texture)`, `getTexture()` | method: submesh 0's main texture: the shader's `@texture ... main` (else its first `@texture`) for a custom or library shader, `baseColorTexture` for the built-in Lit |
| `setShaderTexture(uniform, path or framebuffer [, submesh])`, `getShaderTexture(uniform [, submesh])` | methods: a `@texture` of the submesh's shader in its material (`""` back to the default; submesh 0 when not given; a `Framebuffer` is runtime only, never saved) |
| `setPropertyBlock(block [, submesh])`, `getPropertyBlock([submesh])` | methods: the Mesh's `MaterialPropertyBlock` (or one submesh's, which wins); `getPropertyBlock` gives a copy; an empty block removes them |
| `normalTexture` | rw path of submesh 0's normal map (`""` none; assigning `""` removes it) |
| `setNormalTexture([submesh,] path)`, `setNormalTexture(id, TextureData)`, `getNormalTexture([submesh])` | methods: the normal map of submesh 0 or of a submesh (tangent-space, OpenGL convention, green up; on sprites, tilemaps and polygons it answers Light 2Ds whose `height` is above 0; same size and frame layout as the colour texture; a Tilemap's submesh `i` is the tileset of its colour texture `i`; a map turns `receiveLights` on) |
| `material` | rw `Material`; `getMaterial([submesh])`, `setMaterial([submesh,] mat)` |
| `castShadows`, `receiveShadows`, `staticShadowCaster` (cached in the static shadow layer, `jasper://docs/shadows`), `receiveLights` (false on a new Sprite, Tilemap or TilemapLayer), `transparent`, `faceCulling`, `cullingMode`, `customShader` | rw |
| `contributeBakedLighting` (it occludes in and receives the scene's light bake), `lightmapScale` (its Scale In Lightmap) | ro (set in the editor) |
| `lightProbeUsage` (`LightProbeUsage.BLEND_PROBES`: a mesh the bake's Baked Indirect does not light takes its ambient from the baked light probes near it; `OFF`: the scene ambient) | rw |
| `allowGpuInstancing` (its draws may batch with those of the same mesh and material, `jasper://docs/meshes`) | rw |
| `renderOnTop` (drawn over the world, its own faces still hiding each other, `jasper://docs/meshes`) | rw |
| `getAABB()`, `getWorldAABB()`, `getNumSubmeshes()` | methods (a model made of parts: 4.8) |
| `vertexCount` | ro (Unity's `Mesh.vertexCount`) |
| `setGeometry{positions, normals, uvs, colors, indices, dynamic, reserve}` | method: the mesh's geometry from arrays at runtime (Unity's `Mesh.vertices`, `normals`, `uv`, `colors`, `triangles`): one triangle submesh, each array a list of vectors or a flat list of numbers (3, 3, 2, 4 a vertex). Left out: smooth normals from the triangles, uv (0, 0), white (`colors` are linear and tint as a model's vertex colours do), the vertices in order. `indices` are 0-based, three a triangle, counter-clockwise from the front; 32-bit past 65,536 vertices. `dynamic = true` for geometry rebuilt often: while the vertex and index counts stay, the GPU buffers are rewritten in place. Pass `reserve = {vertices = N, indices = M}` on each dynamic update to reuse GPU buffers while the data fits and the index format stays the same. When the data exceeds capacity, the buffer grows by half or enough to fit the data and reserve, whichever is larger. An array that does not fit is an error naming it. On a `Mesh(scene)` or a Primitive; it replaces what a Primitive made |
| `setShaderUniform(name, float/Vector2/3/4)`, `getShaderUniform(name)`, `removeShaderUniform(name)` | methods: a value under its materials' parameters (a material setting the same name wins, and a warning says so): to win over the material use a `MaterialPropertyBlock` |
| instancing: `createInstancedMesh()`, `addInstance(...)`, `updateInstance(i, ...)`, `removeInstance(i)`, `getNumInstances()`, `clearInstances()` | methods |

`Material.load(path)` returns a copy of a `.material` asset's material ("assets/" optional), as a mesh
of the running scenes uses it: `mesh:setMaterial(Material.load("Models/Coin/Coin.material"))` gives a
runtime mesh the asset's look, edits of the asset included. Only materials of the build: one no mesh of a
running scene uses gives nil and an error naming the fix (put it on a mesh of the scene; a hidden
template works). A walk of the scene's meshes: load once, not every frame.
`Material` (rw): `baseColorFactor`, `metallicFactor`, `roughnessFactor`, `alphaMode`,
`alphaCutoff`, `emissiveFactor`, `baseColorTexture`, `emissiveTexture`,
`metallicRoughnessTexture`, `occlusionTexture`, `normalTexture` (a `Texture` assigned is copied:
`m.emissiveTexture = m.baseColorTexture`), `lighting`
(`MaterialLighting.*`: the stages evaluating the object's lights; set it on the copy
`getMaterial(i)` returns, then `setMaterial(i, m)`), `uvScale` and `uvOffset` (`Vector2`:
Tiling and Offset of the maps on the first UV set; a tiled mesh draws outside instancing batches), `stochasticTiling` (Stochastic Tiling of
the built-in Lit's maps) with `stochasticCellSize`, `stochasticBlendSharpness`, `stochasticContrast`
and `stochasticRotation` (see the shaders guide). Shader library (same copy-then-set rule):
`shader` (`""` built-in Lit, `"library:<name>"`, or a fork), `blendMode`
(`MaterialBlendMode.*`), `cullMode`, `depthWrite`, `depthTest`, `depthOffsetFactor`,
`depthOffsetUnits`, `sortPriority` (draw order within its queue, opaque or transparent, lower
first, before distance); methods `setShaderParam(name, value)` (colours linear; a
`Vector3` colour is opaque), `getShaderParam(name)` (unset: the manifest default),
`removeShaderParam(name)`, `setShaderTexture(uniform, path)` (`""` back to the default; on a
`@texture ... cube` uniform it sets a 2D texture: use the cube form), `setShaderTexture(uniform,
framebuffer)` or `setShaderTexture(uniform, texture)` (a copy; a framebuffer is runtime only),
`setShaderCubeTexture(uniform, path)` (a `@texture ... cube` uniform: one image holding the six
faces, the layouts a Skybox takes) or `setShaderCubeTexture(uniform, front, back, left, right,
up, down)` (six images: +Z, -Z, -X, +X, +Y, -Y), `getShaderTexture(uniform)` (a cube map's single image or front
face), `setShaderFeature(define, on)` (a `@keywords` value is
`"GROUP_VALUE"`), `isShaderFeatureEnabled(define)`, `setShaderGlobalBinding(member, global)`
(the parameter follows a global shader value, 2.10.2, over its own; `nil` unbinds) and
`getShaderGlobalBinding(member)` (`nil` unbound). A material with `shader = ""` feeds the
shader its submesh draws with (the mesh's `customShader`, else the scene default): a copy from
`getMaterial` / `material` resolves defaults and features against that one. UI (Image, Text,
Polygon), Points, LineRenderer, TrailRenderer and Skybox objects have the same
parameter/texture/feature/global binding methods for their `customShader` (but
`setShaderCubeTexture`: set a cube uniform of theirs from the editor or MCP), and (but Skybox)
`blendMode` and `depthWrite`; a post-process pass: `scene:setPostProcessGlobalBinding(index,
member, global)`.
`stencil` (`MaterialStencil()`: `compare` (`MaterialStencilCompare.*`: `AUTO` takes the shader's
rule, `DISABLED`, `NEVER` ... `ALWAYS`), `ref`, `readMask`, `writeMask` (0-255), `pass`, `fail`,
`depthFail` (`MaterialStencilOp.*`)) and `colorWrite` (`MaterialColorWrite.*`: `AUTO`, `NONE`,
`RGB`, `ALL`, or the bits `R`, `G`, `B`, `A` summed): on the material (`m.stencil.ref = 2`
edits the copy's) and on UI, Points and LineRenderer objects (a copy there: set it back,
`local s = image.stencil; s.compare = MaterialStencilCompare.EQUAL; image.stencil = s`).
Built-in Lit extended lobes (glTF `KHR_materials_*`; the same copy-then-set rule; each lobe
compiles in only while its `...Enabled` is true, so animating a factor never recompiles):
`emissiveStrength` (multiplies `emissiveFactor`), `clearcoatEnabled`, `clearcoatFactor`,
`clearcoatRoughness`, `clearcoatNormalScale`; `sheenEnabled`, `sheenColor` (Vector3, linear),
`sheenRoughness`; `anisotropyEnabled`, `anisotropyStrength`, `anisotropyRotation` (radians);
`iridescenceEnabled`, `iridescenceFactor`, `iridescenceIor`, `iridescenceThicknessRange`
(Vector2, nm); `transmissionEnabled`, `transmissionFactor`; `volumeEnabled`, `thicknessFactor`,
`attenuationColor`, `attenuationDistance` (`math.huge`: no absorption); `specularEnabled`,
`specularFactor`, `specularColor`, `ior`; `hexTilingEnabled`, `hexTilingRotation`,
`hexTilingContrast`. Their maps read only: `clearcoatTexture`, `clearcoatNormalTexture`,
`sheenTexture`, `anisotropyTexture`, `iridescenceTexture`, `transmissionTexture`,
`specularTexture`. The Shading Model: `shadingModel` (`ShadingModel.STANDARD` / `HAIR`), and the
hair's `hairPrimaryColor`, `hairPrimaryShift`, `hairPrimaryWidth`, `hairSecondaryColor`,
`hairSecondaryShift`, `hairSecondaryWidth`, `hairRotation` (radians), read only `hairFlowTexture`.
The Vertex Color section: `vertexColorUse` (`VertexColorUse.TINT`, `MASKS`, `OFF`),
`vertexColorAlphaOpacity` (Tint: A multiplies the opacity), and in Masks the input each channel
masks, `vertexColorR`, `vertexColorG`, `vertexColorB`, `vertexColorA` (`VertexColorTarget.*`).
E.g. `local m = mesh:getMaterial(); m.clearcoatEnabled = true;
m.clearcoatFactor = 1; mesh:setMaterial(m)`. More: `jasper://docs/materials`.
`MaterialPropertyBlock()` (Unity's, saved with the mesh here): values and textures by the
shader's member or `@texture` name, over the material's; the built-in Lit takes
`baseColorFactor`, `emissiveFactor` and `baseColorTexture`. Methods `setFloat(name, n)`,
`setVector(name, Vector4|Vector3|Vector2)`, `setColor(name, Vector4|Vector3)` (sRGB in, the shader
reads linear), `setTexture(name, path)` (`""` removes it), `getFloat`, `getVector`, `getColor`
(sRGB), `getTexture`, `hasProperty(name)`, `clear()`, `isEmpty()`. Meshes with equal blocks still
batch together. E.g. `local b = MaterialPropertyBlock(); b:setColor("baseColor", Vector4(1, 0.5,
0, 1)); mesh:setPropertyBlock(b)`.
`blendMode = MaterialBlendMode.CUSTOM` blends with the material's own `blendSrc`, `blendDst`,
`blendSrcAlpha`, `blendDstAlpha` (`MaterialBlendFactor.*`: `ZERO`, `ONE`, `SRC_COLOR`,
`SRC_ALPHA`, `DST_COLOR`, `DST_ALPHA` and the `ONE_MINUS_` forms) and `blendOp`
(`MaterialBlendOp.*`: `ADD`, `SUBTRACT`, `REVERSE_SUBTRACT`, `MIN`, `MAX`; Min and Max ignore the
factors) with `blendOpAlpha` for the alpha channel: Unity's `Blend DstColor SrcColor` is `blendSrc = DST_COLOR, blendDst = SRC_COLOR`.
`extraPass` (`MaterialPass`, edited in place on the copy, then `setMaterial`): one more draw
of the submesh after its mesh's main draws (`order = MaterialPassOrder.BEFORE`: ahead of
them; on a mesh of several submeshes every After pass draws after all of its submeshes and
every Before pass ahead of all of them, in submesh order; `TRANSPARENT`: in the transparent
queue, sorted at the object's distance by the material's `sortPriority`, after every opaque
draw) with its own
`shader` (`""`: none), the same state fields as the material plus `stencil` and `colorWrite`,
and the same parameter/texture/feature methods (`setShaderCubeTexture` included), resolved
against its own shader; e.g.
`m.extraPass.shader = "shaders/outline"; m.extraPass:setShaderParam("width", 0.05)`.

### 4.3.1 VertexColors (EntityHandle)

The Vertex Colors component of a Model or Mesh GameObject: `VertexColors(self.scene, self.entity)`
(`valid` is false without the component). Writes change the colours in memory only, never the
`.vcolors` file, and have no undo; a copy of the GameObject that shares the file's values gets its
own on its first write.

| Member | Kind |
|---|---|
| `valid` | ro: the GameObject has the component |
| `enabled` | rw: off draws the mesh as without it |
| `format` | ro `"rgba8"` or `"rgba16f"` |
| `channelNames` | ro `{r, g, b, a}` names (`""` unnamed) |
| `targets` | ro list of `{node, primitive}` (a model's glTF node and primitive) or `{submesh}` (a primitive, a merged or OBJ model), with `name`, `vertexCount`, `triangleCount` |
| `applyOps(ops [, target])` | `edit_mesh_colors`' op tables (`jasper://docs/meshes`), world space, on every target or one; all or nothing; errors name `ops[i]` from 1. Returns one result per target (`target`, `ops`, `stats`, `hash`). No `selection`, `from_texture` or `transfer` (editor only) |
| `getValue(target, vertex)`, `getValues(target, first, count)` | the stored `Vector4` (linear) of GPU vertices, without runtime paint; at most 65,536 a call |
| `setValues(target, first, values)` | `Vector4` or `{r, g, b[, a]}` values from vertex `first`; clears those vertices' face colours |
| `stats(target)` | `count`, `min`, `mean`, `max`, `p05`, `p50`, `p95` (per channel), `histogram` |
| `sampleAt(worldPoint)`, `sampleAt(hit)` | the `Vector4` drawn at the nearest surface point or a `MeshRaycast` hit, runtime paint included; `nil` when nothing is loaded |
| `paint(worldPoint or hit, opts)` | runtime paint over the stored colours; returns the vertices touched |
| `clearRuntime()` | drops all runtime paint |

A `target` is an index into `targets` (1-based) or one of its tables; vertex ids are 0-based, as in
the op tables. A world point is read in the mesh's bind pose; a `MeshRaycast` hit on a posed
skinned mesh paints where the ray hit.

`paint` options: `radius` (world units, 0.5), `value` (`{r, g, b[, a]}`, a `Vector4` or `"#RRGGBB"`),
`channels` (`"rgba"` subset; default `"rgb"` for a value of three, else `"rgba"`), `strength`
(0-1, 1), `hardness` (0-1, the share of the radius at full strength, 0), `hold` (seconds at full
value; omitted: it stays) and `fade` (seconds to fade after the hold). Times are game time. A layer
that has faded costs nothing per frame.

```lua
local Splash = {}

function Splash:init()
    self.colors = VertexColors(self.scene, self.entity)
end

function Splash:onHit(hit)
    -- green in G for 3 s, then gone over 2 s; the stored colours come back
    self.colors:paint(hit, { radius = 0.4, value = {0, 1, 0}, channels = "g", hold = 3, fade = 2 })
end

return Splash
```

### 4.4 Primitive (Mesh)

`createPlane(w, d [, tiles])`, `createGrid(w, d, segments [, tiles])` (the plane as segments x
segments quads, 1..255, for `library:water` WAVES), `createWall(w, h [, tiles])`, `createBox(w, h, d [, tiles])`,
`createSphere(r)` / `createSphere(r, slices, stacks)`, `createCylinder(r, h)` /
`(baseR, topR, h)` / `(r, h, slices, stacks)` / `(baseR, topR, h, slices, stacks)`,
`createCapsule(...)` (same overload shapes as cylinder), `createTorus(r, ringR [, sides, rings])`.
Color/texture via Mesh: `Primitive(self.scene, self.entity):setColor(1, 0, 0, 1)`.
Axes (local space, every shape centred on the origin): `createPlane` and `createGrid` lie in XZ facing +Y
(width along X, depth along Z, uv (0, 0) at -X -Z); `createWall` stands in XY facing +Z, the way a camera
looks at it from +Z (width along X, height along Y, uv (0, 0) at the top left); `createBox` spans width
on X, height on Y, depth on Z; `createSphere`, `createCylinder` and `createCapsule` stand along Y (a
capsule's `h` is between its two half-sphere centres); `createTorus` lies in XZ around Y.

### 4.5 Sprite (Mesh)

| Member | Kind |
|---|---|
| `width`, `height` | rw (points); an axis set to 0 is the native size: the frame shown, following each texture and frame. Reads give the size drawn |
| `nativeSize` | rw: true = `width` and `height` 0 (Unity's Simple sprite); false keeps the size drawn now |
| `setSize(w, h)` | method |
| `flipX`, `flipY` | rw: Flip X mirrors the quad about the pivot; Flip Y draws the image upside down (Unity's, whatever the camera) |
| `size` | rw `Vector2`: the quad in world units (Unity's `SpriteRenderer.size`, Sliced corners keep theirs); an axis at 0 is `width`/`height` over `pixelsPerUnit` |
| `textureRect` | rw `Rect`; `setTextureRect(x, y, w, h)` |
| `textureScaleFactor` | rw |
| `pivotPreset` | rw `PivotPreset.*`; a `Sprite(scene)` starts at `BOTTOM_LEFT`: set `FRAME` (the frame's pivot, a texture's centre) for Unity's placement |
| `pixelsPerUnit` | rw: texels per world unit, 0 = the project's (`Engine.getPixelsPerUnit()`); `width`/`height` stay pixels |
| `pixelRotation` | rw `PixelRotation.*`: under a Pixel Perfect Camera, `CAMERA` (its policy), `STEPS_90` or `ON_GRID` |
| `sortingLayerId`, `sortingLayerName`, `sortingOrder` | rw: 2D draw order (4.9.3) |
| `spriteSortPoint` | rw `SpriteSortPoint.CENTER` or `PIVOT`: what Custom Axis sorting measures |
| `worldSize` | ro `Vector2`: the quad in world units |
| `enabled` | rw |
| frames: `addFrame(...)` (rects in texture pixels; `Points:addSpriteFrame` takes UV units), `removeFrame(idOrName)`, `setFrame(idOrName)` | methods |
| `startAnimation(framesTable, framesTimeTable, loop)`, `startAnimation(startFrame, endFrame, intervalMs, loop)`, `startAnimation(name, intervalMs, loop)` | methods |
| `pauseAnimation()`, `stopAnimation()` | methods |
| `getShadowCaster2D()`, `removeShadowCaster2D()` | methods |
| sheet sprites: `sheet` (rw path: an `.aseprite` file, a texture or a `.spriteatlas`, relative to the assets folder or with `assets/` before it; setting it shows frame 0), `frame` (rw index, 0-based), `frameName` (rw), `frameCount` | properties |
| inline frames: `frame`, `frameName` read the frame drawn (-1 and "" when its rect is none of them) | properties |
| `drawMode` | rw `SpriteDrawMode.SIMPLE` / `SLICED` (a bordered frame as 9 parts at the sprite's size) |
| `getSheet()` -> `SpriteSheet` or nil | method |
| `playTag(name, speed)`, `stopTag()`; `tag` (name or nil), `isTagPlaying` | tags at the sheet's durations, direction and repeat (no clip events) |
| `getTag(name)` -> `{name, from, to, direction, repeat, durationMs, color, userData}`, `getTags()` | methods |
| `getSlice(name)` -> `{name, rect, center, pivot, visible, userData}` on the shown frame in local units, `getSlices()`, `getUserData()` | methods |
| plus Mesh: `color`, `alpha`, `setColor`, `setTexture`, ... | |

`SpriteSheet.load(path)` (any sheet: an `.aseprite` file, a texture, a `.spriteatlas`; nil and a logged error when there is none) gives `path`, `frameCount`,
`pageCount`, `frameNames`, `tags`, `slices`, `properties` and `findFrame(name)` (-1 when absent),
`getFrame(nameOrIndex)`, `getTag(name)`, `getSlice(name, frame)` (pixels, y down).

```lua
local hero = Sprite(self.scene, self.entity)
hero.sheet = "assets/sprites/hero.aseprite"
hero:playTag("walk")
local hurt = hero:getSlice("hurt")
if hurt and hurt.visible then
    print(hero.tag, hero.frame, hurt.rect.width)
end
local sheet = SpriteSheet.load("assets/sprites/hero.aseprite")
if sheet then
    print(sheet.frameCount, sheet:findFrame("hero 3"), sheet:getTag("walk").durationMs)
end
```

#### SpriteSkin (EntityHandle)

`SpriteSkin(scene, entity)` is the GameObject's Sprite Skin (added when it has none): `enabled`
(rw), `rootBone` (rw entity), `bones` (rw table of entities, in the frame skin's bone order),
`skinBoneCount` (ro, 0 when the shown frame has no skin) and `skinned` (ro: drawn through its
bones now). Move or rotate the bone GameObjects to bend the Sprite.

```lua
local skin = SpriteSkin(self.scene, self.entity)
if skin.skinned then
    GameObject(self.scene, skin.bones[2]):setRotation(0, 0, 30)
end
```

### 4.6 SpriteAnimation (Action)

`setAnimation(framesTable, framesTimeTable, loop)` / `setAnimation(startFrame, endFrame,
intervalMs, loop)`, plus Action: `start()`, `pause()`, `stop()`, `isRunning()`,
`isPaused()`, `isStopped()`, `speed` (rw), `target` (rw).

### 4.7 Tilemap (Mesh) - partial

`addRect(...)`, `removeRect(idOrName)`, `getRect(idOrName)`, `clearRects()`,
`addTile(...)`, `removeTile(idOrName)`, `getTile(idOrName)`, `clearTiles()`,
`findRectByString(s)`, `findTileByString(s)`, `getWidth()`, `getHeight()` (methods),
`textureScaleFactor`, `reserveTiles`, `enabled` (rw), `clearAll()`.

### 4.8 Model (Mesh)

`loadModel(path)`, `loadGLTF(path)`, `loadOBJ(path)`, `getAnimation(i)`,
`findAnimation(name)`, `playAnimation(indexOrName [, fadeTime])`, `stopAnimations(fadeTime)`,
`getBone(indexOrName)`, `getMorphWeight(indexOrName)`, `setMorphWeight(indexOrName, w)`,
`resetToBindPose()`, `enabled` (rw), `filename` (ro, the file it loaded), `preserveHierarchy` (rw: set it
before `loadModel` to give every node of the file its own GameObject), `removedParts` (rw, a table of node paths
such as `{"Car/Spoiler"}`: set it before `loadModel` and those nodes and everything under them get no GameObject and
no mesh; the file is still read whole), `getAnimationCount()`,
`getPoseAnimator()` (the model's PoseAnimator, added when missing),
`getHumanoidInfo()` (`{humanoid, animationType ("generic"/"humanoid"), humanScale, missing = {slot names},
extraMapped, error?}`: its Avatar; nil without bones), `rootBoneSource` (rw: the GameObject, set as a GameObject or its id, whose
Model's bones this model's skins use, so an outfit moves with the character; nil: its own skeleton; a GameObject
without a Model, the model itself or one that wears it logs an error and changes nothing), `getUnmatchedBones()`
(the skins' joints that found no bone of the source, by name).

**A model made of parts.** A glTF with several mesh nodes loads each into a child GameObject
(a part; the Model's own mesh stays empty), and the Mesh and Model API reaches the parts: a mesh-wide
setter (`castShadows`, `receiveLights`, `customShader`, `setShaderUniform`, ...) writes every part
and its getter reads the first (lowest node index); calls on "submesh 0" (`setColor`, `color`,
`setTexture`, `material`, `setNormalTexture(path)`) act on each part's first submesh;
an index (`setMaterial(i, m)`, `getMaterial(i)`) counts submeshes part after part
(`getNumSubmeshes()` is their sum; past the end: logged, nothing changes); `getAABB()` and
`vertexCount` cover all parts; `setMorphWeight(name, w)` goes to every part with a target of that
name, `setMorphWeight(i, w)` to every part with that many targets. Instancing and `setAsMirror` are
refused there (logged): call them on a part (`model:findChild("Body")`).

With an Animation Player on the Model's GameObject (4.8.2), `playAnimation(name [, fadeTime])`
crossfades to the player's state of that name (over the player's `defaultFadeTime` when no fade
is given) and fades out the model's running entity animations; an index is a player state, in
list order (0-based); an index past the player's states is the entity animation of that index. A
name the player lacks falls back to the entity animation of that name (the player's
states fade out). `stopAnimations(fadeTime)` fades the player out too. Without a player,
`playAnimation` uses the model's entity animations (glTF animations loaded as Animation
entities), as before; `getAnimation` / `findAnimation` always return entity animations (none
after the Inspector's Use Animation Player). Two glTF animations with the same name are both
named like that as entity animations, but without a player `playAnimation` and `findAnimation`
take the names the Inspector shows: `"Wave"` is the first one and `"Wave 2"` the second. With a
player, its states are `"Wave"` and `"Wave 2"`.

### 4.8.1 PoseAnimator (EntityHandle)

Plays a pose animation (`.poseanim`, project-relative path: `"assets/anim/walk.poseanim"`) live on a humanoid
Model; it lives on the Model's GameObject. `PoseAnimator(scene, entity)` adds the component when
missing, `model:getPoseAnimator()` does the same. It runs in play mode and in games, not in the
editor's edit mode. Models load asynchronously: until `isLoaded()` the animator waits (calls made
before are kept: `play`, `goToPose`...). A missing or invalid file logs one error and leaves the bones
alone; the animator tries the file again every second (and at once on `setAnimation`), so a fixed
file plays without a restart.

`setAnimation(path)` / `getAnimation()` (loads again), `play()`, `pause()`, `stop()` (time 0,
shows pose 0), `isPlaying()`, `setTime(t)` / `getTime()` / `getLength()` (seconds),
`setSpeed(s)` / `getSpeed()` (negative plays backwards), `setWeight(w)` / `getWeight()` (0..1
blend over the Model's clips or rest pose), `autoplay` (rw), `poseFrameRate` (rw, fps, 0 smooth:
held drawings, each pose on whole steps from its key), `getPoseCount()`, `getPoseName(i)`,
`findPose(name)` (0-based; -1 when absent), `goToPose(indexOrName [, duration [, overshoot [,
anticipation]]])` (live spring transition from the pose shown, then holds that pose; playback
stops; returns false for an unknown pose), `isLoaded()`, `onFinish` (a function called when a
one-shot animation ends), `getPoseAnimatorComponent()`.

```lua
local anim = Model(self.scene, self.entity):getPoseAnimator()
anim.onFinish = function() anim:goToPose("Idle", 0.2) end
anim:play()
```

Crossfade over the Model's clip by moving the weight each frame, e.g. in `onUpdate`:
`anim:setWeight(anim:getWeight() + (target - anim:getWeight()) * math.min(1, Engine.deltatime * 8))`.
Ready-made animations: `get_pose_animation {templates: true}` (`jasper://docs/pose-animation`).

`loadModel` / `loadGLTF` also take an `.fbx` path: it loads the glTF the editor converted the FBX
into (`.jasperengine/imported/<path>.fbx.glb` in the editor, `<path>.fbx.glb` next to it in an
exported game, which ships only that). Every FBX of the assets is converted before Play and export.

### 4.8.2 AnimationPlayer (EntityHandle)

Unity's legacy Animation component: plays Animation Clips (`.anim` files, or a model's read-only
clips `"models/hero.gltf#Walk"`, paths relative to the assets folder) with fades, blends, queues
and wrap modes, and fires clip events. `AnimationPlayer(scene, entity)` adds the component when
missing; `GameObject:getAnimationPlayer()` returns `nil` without one. Players run in play mode
and in games (edit mode previews clips in the Animation window). Calls made before the clips load
are kept. Clip tracks bind by path below the player's GameObject; renames and reparents rebind
on the next frame. User guide: `docs/animation-clips.md`; agents: `jasper://docs/animation`.
A clip's audio cues play by themselves (no Lua API; author them with `edit_animation {clip, audio}`):
to play a sound from code use `Audio.play`, and react to clip events as below.

| Member | Notes |
|---|---|
| `play(name [, fade [, mode]])` | instant: the other states of `name`'s layer stop (rewound), `name` plays from 0 at weight 1 (from its end when the speed is negative); clears that layer's queue. `mode`: `PlayMode.STOP_SAME_LAYER` (default) or `PlayMode.STOP_ALL` (every layer). `fade` > 0: same as `crossFade` |
| `crossFade(name [, fade [, mode]])` | fades the other states of the layer (or all with `STOP_ALL`) out and `name` in; no fade = `defaultFadeTime` |
| `blend(name, weight [, fade])` | moves one state's weight, the others untouched; total weight under 1 is filled by the rest (scene) pose |
| `queue(name [, fade])` | plays after the playing states of `name`'s layer finish (loop / ping_pong: at the end of the current cycle; clamp_forever: on reaching its end); with a fade it starts `fade` s earlier and crossfades; queuing the playing state restarts it; nothing playing on the layer = play. One queue per layer |
| `stop()`, `stop(name)` | stop and rewind, the pose stays; `stop()` clears every queue, `stop(name)` the state's layer queue |
| `rewind()`, `rewind(name)` | time 0 |
| `sample()` | applies the current times once (e.g. paused) |
| `isPlaying()`, `isPlaying(name)` | bool; false for a `once` state that ended (held) |
| `getState(name)` | an `AnimationState` (below) |
| `addClip(path [, name [, options]])` | appends an entry (`path` relative to the assets folder, `"anim/walk.anim"`; the editor's `"assets/anim/walk.anim"` is read the same way; `name` empty or nil = the file stem / model clip name); false when the name is taken. `options`: `{retarget = bool (play a generic clip as a humanoid clip, from its source model), mirror = bool, footIK = bool, layer = int}` (other keys or types are an error) |
| `removeClip(name)`, `getClipCount()`, `getClipName(i)` | `getClipName` is 0-based, `""` out of range |
| `speed`, `defaultClip`, `defaultFadeTime`, `playAutomatically`, `enabled` | rw; `speed` multiplies every state (negative plays backwards); `enabled = false`: time stops, nothing is written |
| `poseFrameRate` | rw, fps (0 = smooth): every track holds on whole steps from its previous key (each key shows at its time), fades step too; events fire at their true times |
| `applyRootMotion` | rw bool (Unity's Apply Root Motion): the base layer's clip root motion moves the GameObject; off, a clip with a `root_motion` block plays in place |
| `legacyRootDrift` | rw bool: with `applyRootMotion` off, clips with a `root_motion` block keep their drift instead of playing in place (set on players saved before that rule) |
| `isLoaded()` | every clip loaded and bound |
| `getState(name).trackCount`, `getState(name).boundTracks` | the clip's tracks and how many found their GameObject: 0 bound of several plays and moves nothing (the clip names another hierarchy, the Console warns once) |
| `getAnimatedProperties(name)` | the state's bound property tracks, `{"path:component.property", ...}` (debugging; empty while its clip loads). A clip animating a script field sets `self.<field>` (read it in `onUpdate`; a write of yours there is overwritten by the clip in the same frame, as in Unity) |
| `onEvent` | rw, a function called with ONE `AnimationEvent` (below) per clip event |
| `onFinish` | rw, a function called with the state name when a `once` state ends, and once when a `clamp_forever` state first reaches its end (never for loop / ping_pong); fires on a zero-weight layer too |
| `getLayerCount()` | >= 1 (layer 0 is the base layer) |
| `getLayerName(i)`, `getLayerIndex(name)` | `""` / -1 when unknown |
| `addLayer(name [, weight [, blend [, mask]]])` | appends an authored layer (`blend` `"override"` or `"additive"`, `mask` an asset-relative `.mask`); its index, or -1 when the name is taken |
| `removeLayer(layer)` | not the base layer; its clip entries move to layer 0 (warning); bool |
| `setLayerWeight(layer, w [, fade])`, `getLayerWeight(layer)` | runtime weight 0..1, fading linearly over `fade` s (scaled time); the getter returns the current, possibly fading, value; layer 0 is always 1 |
| `setLayerMask(layer, path)`, `getLayerMask(layer)` | runtime Avatar Mask (`""` clears it; a path as `addClip`'s); a layer whose mask is missing contributes nothing |
| `setLayerBlendMode(layer, mode)`, `getLayerBlendMode(layer)` | runtime `"override"` / `"additive"` (layer 0: always override) |
| `setLayerMeshSpaceRotation(layer, enabled)`, `getLayerMeshSpaceRotation(layer)` | authored Mesh Space Rotation (the Inspector's checkbox): bones where the layer's mask starts or stops keep its direction relative to the character; ignored on layer 0 and additive layers |
| `stopLayer(layer [, fade])` | fades every state of the layer out (instant without a fade) and clears its queue |
| `controller` | rw, the controller of the GameObject's Animator (asset-relative `.controller`, `""` = none); setting one adds an Animator playing it and disables the player, which then hands over |
| `hasController()` | bool: the player hands over to an Animator with a controller |
| `setFloat(name, v [, dampTime])`, `getFloat(name)` | a controller parameter; `dampTime` > 0 eases toward `v` with SmoothDamp, a set without it snaps |
| `setInteger(name, v)`, `getInteger(name)`, `setBool(name, b)`, `getBool(name)` | the other parameter types; a wrong type warns once and converts (`setBool` on a trigger sets it, `setFloat` on an int rounds) |
| `setTrigger(name)`, `resetTrigger(name)` | a trigger stays set until a transition reading it fires (`getBool` reads it meanwhile) |
| `hasParameter(name)`, `getParameterType(name)` | bool; `"float"`, `"int"`, `"bool"`, `"trigger"` (`""` when unknown) |
| `getCurrentStateName([layer])` | the layer's current state, without the layer prefix (`""` when none) |
| `getCurrentStateInfo([layer])`, `getNextStateInfo([layer])` | a `ControllerStateInfo` (below); the next state is valid only during a transition |
| `isInTransition([layer])` | bool |
| `playInLayer(name, layer [, normalizedTime])` | Unity's `Animator.Play`: with a controller, jumps to `name` (`"Layer.State"` or `"State"`) on `layer` (-1: any) at `normalizedTime` (default 0); without one, plays the clip state from that normalized time |
| `crossFadeInLayer(name, seconds, layer)` | Unity's `CrossFadeInFixedTime`: a transition of `seconds` to `name` on `layer` (-1: any) |
| `onStateEnter`, `onStateExit` | rw, functions called with `(layer, name)` when a controller state is entered / exited |
| `getAnimationPlayerComponent()` | the ECS component: `enabled`, `defaultClip`, `playAutomatically`, `speed`, `defaultFadeTime`, `needsLoad`, `onEvent`, `onFinish`, `onStateEnter`, `onStateExit` |

`layer` arguments are a 0-based index or a layer name; an unknown layer warns once and does
nothing (getters return 0, `""` or -1). Layers (Unity's animation layers): each clip entry plays on
one; a layer has a weight, a blend (Override replaces what is below as much as its weight says,
Additive adds the clip's change from its `additive_reference` time, default its first frame) and an
optional Avatar Mask (`.mask`). Events fire only on layers with weight > 0 (the base always fires).

**Handover to an Animator.** A *disabled* player on a GameObject with an Animator (what a scene
saved when the player played Animator Controllers loads as, and what Create Animator Controller
from Clips makes) forwards to the Animator: `play(name)` jumps to a state (`"Layer.State"` or
`"State"`), `play(name, fade)` and `crossFade(name, seconds)` are a transition of that many seconds
(a `PlayMode` has no effect), `playInLayer` / `crossFadeInLayer` add the layer and the normalized
start time, `stop()` stops it until the next `play` or until the player is enabled again, `blend`
and `queue` warn once and do nothing, `isPlaying(name)` takes controller state names, and
`setEnabled` / the layer weights / the parameter calls / the state reads are the Animator's (an
Animator without a controller: the parameter calls warn once and return defaults). After the
frame's pose is written, `onStateEnter(layer, name)` / `onStateExit(layer, name)` (the state name
without its layer) call the player's subscribers, then the methods of those names on the
GameObject's Lua scripts.

A `once` state that reaches its end fires `onFinish`, stops advancing and **holds its last pose**
at its weight until a fade (crossFade / play with a fade / blend to 0) or `stop` releases it, so
`onFinish` then `crossFade("Idle", 0.2)` blends from the end pose; with nothing else playing the
pose stays. `play(name)` or `blend(name, w > 0)` of a held state restarts it; `blend(name, 0,
fade)` fades it out. Events and `onFinish` run after the frame's animation update, in time order; player
calls made inside them take effect next frame.

`AnimationState` (by player + state name, looked up on every access; works across clip list
changes): rw `time`, `normalizedTime`, `speed` (the state's own), `weight`, `wrap` (`"once"`,
`"loop"`, `"ping_pong"`, `"clamp_forever"`; `"default"` = the entry's), `enabled` (false pauses),
`layer` (a runtime move: time and weight are kept, the tracks re-mask), `mirror` and `footIK` (humanoid
clips: runtime overrides of the entry's Mirror / Foot IK; `resetMirror()` / `resetFootIK()` go back to
the entry's); ro `name`, `clip`, `length`, `isHumanoid` (a humanoid clip, or a generic one retargeted),
`trackCount` and `boundTracks` (humanoid tracks aside; 0 / 0 while the clip loads); `isValid()`; `addMixingTransform(path [, recursive=true])`, `removeMixingTransform(path)`,
`clearMixingTransforms()` (Unity's legacy AddMixingTransform: with any, the state animates only
those paths, below them too unless `recursive` is false; multiplied with the layer's mask). An
unknown name reads defaults and writes nothing.

`PlayMode`: `PlayMode.STOP_SAME_LAYER` (0), `PlayMode.STOP_ALL` (1).

`ControllerStateInfo` (a copy, the player's and the Animator's `getCurrentStateInfo`): `isValid`,
`name`, `fullName` (`"Layer.State"`), `normalizedTime` (whole loops counted), `length` (seconds),
`speed`, `loop`.

`AnimationEvent` (a copy): `functionName`, `state`, `time` (seconds in the clip), `args` (a
1-based table of numbers, strings and booleans), `getArgCount()`, `getArgType(i)` (`"number"`,
`"string"`, `"boolean"`), `getNumberArg(i)`, `getStringArg(i)`, `getBoolArg(i)` (0-based `i`).
An event fires for every state with weight > 0 that is not fading out (in a crossfade, only the
incoming clip), forward, backward and across loops, once per crossing. It calls every `onEvent`
subscriber, then the method named `functionName` on each enabled Lua script of the player's own
GameObject with the args spread as parameters. An event named like a method the engine calls
itself (`init`, `onDestroy`) or an engine event (`onUpdate`, `onKeyDown`...) calls that method
again with the event's args (as Unity's `SendMessage`; the clip's binding report warns): give
events their own names.

```lua
function Hero:init()
    self.player = GameObject(self.scene, self.entity):getAnimationPlayer()
    self.player.onEvent = function(event) print(event.functionName, event.args[1]) end
    self.player.onFinish = function(state)
        if state == "Attack" then self.player:crossFade("Idle", 0.2) end
    end
    self.player:play("Walk")
end

function Hero:onFootstep(side, strength) end    -- clip event {function: "onFootstep", args: ["left", 1]}
```

```lua
-- layers: the right arm holds a can over the walk (the "Holding" layer has an arm mask)
local w = self.player:getLayerWeight("Holding")
self.player:setLayerWeight("Holding", w + ((self.holding and 1 or 0) - w) * math.min(1, Engine.deltatime * 15))
self.player:crossFade("Hit", 0.05)          -- on an additive layer: over whatever plays

-- an Animator Controller
local animator = GameObject(self.scene, self.entity):getAnimator()
animator:setFloat("Speed", speed)
animator:setTrigger("Jump")
if animator:getCurrentStateInfo(0).name == "Land" then --[[ ... ]] end
function Hero:onStateEnter(layer, name) print("entered", layer, name) end
```

### 4.8.3 VertexAnimator (EntityHandle)

Plays a baked Vertex Animation (`.vat`, path relative to the assets folder) on the GPU: on the
GameObject, and on every instance of its Instanced Mesh, each with its own clip, time, speed and
crossfade. It lives on the GameObject whose Model is the `.vat`'s mesh (`<name>.vat.glb`).
`VertexAnimator(scene, entity)` adds the component when missing. `GameObject:getVertexAnimator()`
returns `nil` without one. It runs in play mode and in games. In the editor's edit mode it runs
only with `preview` on. Calls made before the `.vat` loads are kept and applied on load. An
unknown clip name or instance index logs one warning and does nothing. Instances count from 0,
like `Mesh:getInstance`. User guide: `docs/vertex-animation.md`; agents:
`jasper://docs/vertex-animation`.

| Member | Notes |
|---|---|
| `play(name)` | starts `name` now (from its end when the speed is negative and it doesn't loop); clears the queue |
| `play(name, fade)` | `fade` > 0: same as `crossFade(name, fade)` |
| `crossFade(name [, fade])` | fades linearly from the current clip to `name`; no fade = `defaultFadeTime`; at its end `name` is the current clip; a crossfade during a crossfade continues from the dominant clip (weight >= 0.5) |
| `blend(a, b, weight)` | holds clips `a` and `b` at a fixed weight of `b` (0..1), `b`'s phase following `a`'s (walk/run by speed); again with the same pair only moves the weight |
| `queue(name)` | plays `name` when the current clip ends (once / clamp_forever) or ends its cycle (loop / ping_pong); nothing playing = play now |
| `stop()` | holds the current pose (`isPlaying()` false) until the next play; clears the queue |
| `isPlaying()`, `isPlaying(name)` | bool; false after `stop` and for a `once` clip that ended |
| `time` | rw, seconds in the current clip |
| `normalizedTime` | ro, 0..1 in the current clip |
| `speed` | rw, multiplies every clip's speed (negative plays backwards); clips keep their phase when it changes |
| `currentClip` | ro, the clip playing (the one faded to during a crossfade, `a` in a blend); `""` before the `.vat` loads |
| `getClipNames()` | the `.vat`'s clip names (a table; empty until loaded) |
| `getClipLength(name)` | seconds; 0 for an unknown clip |
| `getSocketPose(name)`, `getSocketPose(name, i)` | a `VertexAnimatorSocketPose` now: `position` (Vector3), `rotation` (Quaternion), `valid` (false for an unknown socket or before load). Through crossfades. In the GameObject's space; with an instance index, that instance's clip and time, before the instance's own position, rotation and scale |
| `playInstance(i, name [, fade])` | instance `i` plays `name`; `fade` > 0 crossfades |
| `crossFadeInstance(i, name, fade)` | instance `i` fades to `name` over `fade` seconds |
| `setInstanceSpeed(i, speed)`, `setInstanceTime(i, seconds)` | that instance's speed (times the animator's `speed`) and time in its clip |
| `getInstanceClip(i)`, `getInstanceNormalizedTime(i)` | `""` / 0 for an unknown index |
| `getInstanceCount()` | the Instanced Mesh's instances the animator plays |
| `playAll(name [, fade])` | the GameObject and every instance |
| `randomizeTimes(seed)` | every instance (and the GameObject) at a seeded time of its clip: the same seed gives the same times |
| `animation` | rw, the `.vat` (asset-relative); setting it loads the file |
| `defaultClip`, `playAutomatically`, `randomStart`, `defaultFadeTime`, `instanceEvents`, `enabled` | rw; `randomStart`: each instance (and the GameObject) starts at a random time of its first clip; `instanceEvents`: per-instance events and finishes (costs work per instance each frame) |
| `preview` | rw, editor: animate in edit mode (the Inspector's Preview) |
| `isLoaded()` | the `.vat` is loaded and plays on this mesh |
| `getLoadError()` | why it doesn't play (a load error, or `"mesh_mismatch: ..."` when the Model isn't the `.vat`'s mesh); `""` when it plays |
| `onEvent` | rw, a function called with ONE `AnimationEvent` (4.8.2; `state` is the clip name) per clip event; GameObjects without an Instanced Mesh only |
| `onFinish` | rw, a function called with the clip name when a `once` clip ends, and once when a `clamp_forever` clip first reaches its end |
| `onInstanceEvent` | rw, a function called with `(i, event)` per instance event when `instanceEvents` is on |
| `onInstanceFinish` | rw, a function called with `(i, clip)` when `instanceEvents` is on |
| `getVertexAnimatorComponent()` | the ECS component: `enabled`, `animation`, `defaultClip`, `playAutomatically`, `speed`, `randomStart`, `defaultFadeTime`, `instanceEvents`, `preview`, `needsLoad`, ro `loadError`, ro `gpuActive`, `onEvent`, `onFinish`, `onInstanceEvent`, `onInstanceFinish` |

Events fire in play mode only, from the dominant clip: in a crossfade, the outgoing clip until
the midpoint, then the incoming one; in a blend, the clip with weight >= 0.5. A GameObject without
an Instanced Mesh calls every `onEvent` subscriber, then the method named `functionName` on each
enabled Lua script of the GameObject, with the args spread as parameters (as the Animation
Player). Instances call only `onInstanceEvent` / `onInstanceFinish`, and only with
`instanceEvents` on. Events and finishes run after the frame's update, in time order; calls made
inside them take effect next frame. Attachments (GameObjects following a socket) are set in the
Inspector. To attach something to an instance, move it with `getSocketPose(name, i)`.

```lua
function Crowd:init()
    self.vat = GameObject(self.scene, self.entity):getVertexAnimator()
    self.vat.instanceEvents = true
    self.vat.onInstanceFinish = function(i, clip)
        if clip == "Wave" then self.vat:crossFadeInstance(i, "Idle", 0.3) end
    end
    RegisterEngineEvent(self, "onUpdate")
end

function Crowd:onUpdate()
    if not self.started and self.vat:isLoaded() then      -- clip names are known once loaded
        self.started = true
        local clips = self.vat:getClipNames()
        for i = 0, self.vat:getInstanceCount() - 1 do
            self.vat:playInstance(i, clips[math.random(#clips)])
            self.vat:setInstanceSpeed(i, 0.8 + 0.4 * math.random())
        end
        self.vat:randomizeTimes(42)
    end
end
```

### 4.8.4 Animator (EntityHandle)

Unity's Animator: plays an Animator Controller (`.controller`: parameters, layers, state
machines, blend trees, transitions) on the clips of the Animation Player's kinds (`.anim`, model
clips), with Avatar Masks, montages (`.montage`), an IK stack and root motion. `Animator(scene,
entity)` adds the component when missing; `GameObject:getAnimator()` returns it (the Animation
Player without one, `nil` without either); `GameObject:hasAnimator()`. It runs in play mode and in games. Calls before the controller loads
are kept. User guide: `docs/animator.md`; agents: `jasper://docs/animator`. Names that the
controller does not have warn once and do nothing.

| Member | Notes |
|---|---|
| `controller` | rw, the `.controller` path (assets-relative); a change reloads it, parameters and states of the same names carry over |
| `poseFrameRate` | rw, fps (0 = smooth): held poses, every track on whole steps from its previous key, transitions step too; root motion, the root bone's translation and events stay at the true time |
| `setFloat(name, v [, dampTime, deltaTime])`, `getFloat` | with damping: Unity's SmoothDamp towards `v` over `dampTime` s |
| `setInteger`, `getInteger`, `setBool`, `getBool` | `getBool` on a trigger: true while it is set and no transition took it yet |
| `setTrigger(name [, maxAge])`, `resetTrigger(name)` | a trigger stays set until a transition uses it, however late (Unity's rule); with `maxAge` > 0 (seconds of the Animator's time) one that no transition took by then is reset: a jump set in mid-air does not fire on landing; `maxAge` 0: only the Animator's next update can take it, else it is dropped (a one-frame intent); a negative `maxAge` is the same as none |
| `getParameterIndex(name)`, `getParameterCount()`, `getParameterName(i)` | 0-based; -1 / `""` when unknown |
| `hasState(state [, layer])` | bool: the controller has the state (a name or `"Layer.Machine.State"`, in any layer or in `layer`); `play` / `crossFade` of a missing one only warn once |
| `play(state [, layer, normalizedTime])` | at once; `state` a name or `"Layer.Machine.State"`; `normalizedTime` < 0 keeps the current time when it is the current state |
| `crossFade(state, duration [, layer, offset])` | `duration` in the current state's lengths; `crossFadeInFixedTime` in seconds |
| `getCurrentState(layer)`, `getNextState(layer)` | an `AnimatorStateInfo`: `valid`, `name`, `fullPath`, `tag`, `normalizedTime` (laps + fraction), `length` (s, the chosen variation's), `loop`, `speed`, `mirror` and `footIK` (the state's humanoid playback), `variation` (the Variations clip in play, 0-based; -1 without variations) and `variationClip` (its path) |
| `setRandomSeed(seed)` | restarts the generator of the states' Variations: the same seed and the same frames replay the same picks |
| `isInTransition([layer])` | layer 0 by default |
| `getLayerCount()`, `getLayerName(i)`, `getLayerIndex(name)`, `setLayerWeight(layer, w [, fade])`, `getLayerWeight(layer)` | `layer` an index or a name; `fade` seconds to reach `w`; the first layer always weighs 1. Set by index before the controller loaded, the weight applies when it loads; a layer the controller lacks warns once |
| `setLayerMeshSpaceRotation(layer, enabled)`, `getLayerMeshSpaceRotation(layer)` | Mesh Space Rotation: the bones where the layer's mask starts or stops keep its direction relative to the character (an upper-body layer's torso faces where its clip faces, not where the base layer's hips turn); a runtime override of this Animator, not saved, cleared when the controller loads again; no effect on layer 0 or an Additive layer; an unknown layer is warned once and ignored (`false`) |
| `getCurrentStateName([layer])`, `getCurrentStateInfo([layer])`, `getNextStateInfo([layer])` | the names of the Animation Player's controller calls (scripts written for them run as they are): the state's name, a `ControllerStateInfo` |
| `playInLayer(state, layer [, normalizedTime])`, `crossFadeInLayer(state, seconds, layer)` | `play` and `crossFadeInFixedTime` by those names |
| `hasController()`, `hasParameter(name)` | bool |
| `playMontage(path [, rate, section])`, `stopMontage([blendOut])`, `isMontagePlaying()`, `getMontage()`, `getMontageSection()` | a montage plays on the layer whose slot it names, blending in and out |
| `montageJumpToSection(name)`, `montageSetNextSection(from, to)` | |
| `setIKTarget(constraint, position [, weight])`, `clearIKTarget(constraint)`, `setIKWeight(constraint, w)` | world space; a script target wins over the constraint's GameObject |
| `setLookAt(position [, weight])` | the first look_at constraint |
| `isIKReached(constraint)` | the last solve left the end within 1 mm of its target (look_at: the aim within 0.1 degree; foot_ik: on ground it found), measured on the final pose: false for a partial weight, a soft limit, a clamp, a target out of reach, weight 0, a disabled or culled Animator, an unknown name |
| `setIKSoften(constraint, soften)`, `setIKHingeAxis(constraint, axis)`, `setIKTwist(constraint, degrees)`, `setIKAimOffset(constraint, offset)` | the constraint's fields: `soften` 0..1 (0: a hard limit), `axis` the middle bone's local hinge (`Vector3(0, 0, 0)`: auto), `offset` the eyes from the last bone |
| `hasBone(bone)`, `getBonePosition(bone)`, `getBoneRotation(bone)` | world space, from the last evaluated pose (bone GameObjects keep their pose: read it here); `bone` is a humanoid slot (snake_case: `hips`, `spine`, `chest`, `upper_chest`, `neck`, `head`, `left_shoulder`, `left_upper_arm`, `left_lower_arm`, `left_hand`, `left_upper_leg`, `left_lower_leg`, `left_foot`, `left_toes` and their `right_` twins; a humanoid rig only), a path below the Animator's GameObject (`"Armature/mixamorig:Hips/mixamorig:Spine"`), or the name of one bone when no other bone has it (`"mixamorig:RightHand"`); the getters give `nil` until the Animator's rig is bound (while its model loads) and for a bone the rig does not have (warned once, naming the nearest names the rig has), as Unity's `GetBoneTransform` gives null: test with `hasBone` or `if p then`; `hasBone` answers false there without a warning |
| `speed`, `applyRootMotion` | rw |
| `legacyRootDrift` | rw bool: with `applyRootMotion` off, clips with a `root_motion` block keep their drift instead of playing in place (set on Animators saved before that rule) |
| `getDeltaPosition()`, `getDeltaRotation()` | the last update's root motion (world space) |
| `isHumanoid()`, `isLoaded()` | |
| `onEvent` | a function called with one `AnimationEvent` per clip or montage event (leader clip per layer, or all with `eventMode = all`); then the scripts' methods named like the event |
| `onStateEnter`, `onStateExit` | functions called with `(layer, state)`: the layer's name and the state's full path (`"Base Layer.Combat.Attack"`) |
| `onMontageEnded` | `(path, interrupted)` |
| `onAnimatorMove` | `(deltaPosition, deltaRotation)`: set, it takes the root motion over (nothing moves the GameObject) |
| `getAnimatorComponent()` | the ECS component |

```lua
function Hero:init()
    self.animator = GameObject(self.scene, self.entity):getAnimator()
    self.animator.onStateEnter = function(layer, state) print("enter", layer, state) end
    RegisterEngineEvent(self, "onUpdate")
end

function Hero:onUpdate()
    local speed = Input.isKeyPressed(Input.KEY_W) and 1 or 0
    self.animator:setFloat("Speed", speed, 0.1, Engine.deltatime)
    if Input.isKeyPressed(Input.KEY_SPACE) then self.animator:setTrigger("Jump") end
end
```

### 4.9 Camera (GameObject) - partial

rw: `type` (`CameraType.*`), `enabled`, `nearClip`, `farClip`, `leftClip`, `rightClip`,
`bottomClip`, `topClip` (setting one turns `autoResize` and `orthographicSize` off), `aspect`, `yfov`
(the vertical field of view in degrees, the default angle unit; MCP's and the scene's `camera.yfov` is radians:
0.75 there is 43 here),
`target` (Vector3), `useTarget`, `up` (Vector3), `autoResize`, `orthographicSize` (Unity's Size: half the view's
height, the width follows the aspect; 0 off),
`renderToTexture`, `transparentSort`, `depthTest`, `cullingMask`, `transparencyMode`
(`TransparencyMode.SORTED` / `ORDER_INDEPENDENT`: weighted blended OIT for alpha-blended materials),
`oitWeightScale` (`jasper://docs/lighting`), and for a render-to-texture camera `updateMode`
(`CameraUpdateMode.EVERY_FRAME`, `WHEN_VISIBLE`, `INTERVAL`, `VIA_SCRIPTING`), `updateInterval` (unscaled
seconds, Interval) and `renderShadows`; `render()` renders it next frame whatever its mode (several calls
before it: one render), the way to drive a Via Scripting camera (`jasper://docs/camera`).
`enabled` false (or the GameObject inactive) renders nothing, as in Unity: the scene's camera then
gives the display its UI only, and the Game view says No cameras rendering. `scene.camera` still names
it, so a script turns it on again; read-only `rendering` says whether it renders this frame.
Methods: `activate()`, `setOrtho(l, r, b, t, near, far)`, `setPerspective(yfovDegrees, aspect, near,
far)`, `setType(t)`, `setTarget(x, y, z)`, `disableTarget()`, `isUsingTarget()`, `setUp(x,y,z)`,
`getDirection()`, `getRight()`, `getUp()`, `getWorldDirection()`, `getWorldForward()`, `getWorldTarget()`,
`getWorldUp()`, `getWorldRight()`, `screenToRay(x, y)`, `rotateView(a)`,
`rotatePosition(a)`, `elevateView(a)`, `elevatePosition(a)`, `walkForward(d)`, `zoom(d)`,
`slide(d)`, `slideForward(d)`, `slideUp(d)`, `getViewMatrix()`, `getProjectionMatrix()`,
`getViewProjectionMatrix()`, `getDistanceFromTarget()`, `updateCamera()`, `render()`.
`getWorldForward()` is the way the camera looks (Unity's `transform.forward`). `getWorldDirection()`
and `getDirection()` are the camera's +Z axis (world, local), as in OpenGL: they point back, out of
the view, so `getWorldDirection()` is `-getWorldForward()`.
`worldToScreenPoint(v3)` (Unity's `WorldToScreenPoint`) -> Vector3: x, y in canvas pixels from the
top-left (as `screenToRay` and `Input` take them), z the distance in front of the camera in world
units (below 0: behind it, x and y then mean nothing); `screenToWorldPoint(Vector3(x, y, distance))`
is its inverse. Both, and `screenToRay`, use the camera's pose now: a move of the camera or its rig
earlier in the frame is included. The three matrix getters are the last update's (what the last frame
drew): a projection with them in `onUpdate` / `onPostUpdate` after a move lags one frame.
`Camera(scene)` starts in target mode (`useTarget` true): the view is a look-at of `target` (the
origin until set) and the rotation is ignored. Set `cam.useTarget = false` (`disableTarget()`) to aim
it with the GameObject's rotation, as Unity and the editor's GameObject > Camera do: forward is
`rotation * Vector3(0, 0, -1)`. `setTarget(...)` or assigning `target` turns target mode on again.
Orbit: position = target + (cos(pitch)sin(yaw), sin(pitch), cos(pitch)cos(yaw)) * distance, then
`setTarget(target)`.
`camera:getPixelPerfectCamera()` returns its Pixel Perfect Camera, nil without one (4.9.2).

### 4.9.2 PixelPerfectCamera (EntityHandle)

Pixel art on a camera (`jasper://docs/pixel-art`): one base resolution scaled by a whole number,
every sprite, tile, UI element and particle on whole base pixels.

- `PixelPerfectCamera(scene, cameraEntity)`: the camera's component, added when it has none.
- rw: `enabled`, `referenceResolution` (`Vector2`, `(0, 0)` = the project canvas), `upscaleMode`
  (`PixelUpscaleMode.INTEGER`, `INTEGER_EXPAND`, `STRETCH_FILL`), `upscaleRenderTexture`,
  `pixelSnapping`, `rotationMode` (`PixelRotation.STEPS_90`, `ON_GRID`), `subpixelSmoothing`,
  `letterboxColor` (`Vector4`), `keepProjectCanvas` (the world alone on the grid over the project's
  view; the canvas and HTML UI keep the project's resolution; a perspective camera's z = 0 plane),
  `assetsPixelsPerUnit` (0 = the project's Pixels Per Unit).
- ro, the layout of this frame: `pixelRatio` (k), `baseResolution`, `targetResolution`
  (`Vector2`), `viewport` (`Rect`, screen pixels), `snappedPosition` (`Vector3`, where the camera
  draws from), `subpixelOffset` (`Vector2`, base pixels), `cropped`.
- `worldToPixel(Vector3)` -> `Vector2` base pixels of the image (unsnapped), `pixelToWorld(Vector2)`
  -> `Vector3`, `roundToPixel(Vector3)` -> the world position on whole pixels (the snap rule).
- Zoom by changing `referenceResolution` (a new target each change).

```lua run
local cam = Camera(scene)
cam:setType(CameraType.CAMERA_ORTHO)
assert(cam:getPixelPerfectCamera() == nil)
local ppc = PixelPerfectCamera(scene, cam.entity)
ppc.referenceResolution = Vector2(320, 180)
ppc.upscaleMode = PixelUpscaleMode.INTEGER_EXPAND
ppc.rotationMode = PixelRotation.ON_GRID
ppc.subpixelSmoothing = true
assert(cam:getPixelPerfectCamera() ~= nil)
assert(ppc.referenceResolution.x == 320)
local p = ppc:roundToPixel(Vector3(10.5, 4.25, 0))
assert(p.x == 11 and p.y == 4)
assert(Engine.getPixelsPerUnit() >= 1)
local filter = Engine.getDefaultTextureFilter()
Engine.setDefaultTextureFilter(TextureFilter.NEAREST)
assert(Engine.getDefaultTextureFilter() == TextureFilter.NEAREST)
Engine.setDefaultTextureFilter(filter)
```

### 4.9.3 SortingLayer, SortingGroup, SpriteBatch

2D draw order and bulk sprites (`jasper://docs/rendering-2d`).

- `SortingLayer` (static, a dot): `layers` (ro, `{id, name, value}` in draw order), `nameToId(name)`
  (-1 unknown), `idToName(id)` ("" unknown), `getLayerValue(id)` (its place; an unknown id is
  Default's).
- rw on `Sprite`, `Mesh`, `ParticleSystem`, `Points`, `LineRenderer`, `TrailRenderer`:
  `sortingLayerId`, `sortingLayerName` (an unknown layer raises `unknown_sorting_layer`),
  `sortingOrder` (-32768 to 32767).
- `SortingGroup(scene, entity)`: the GameObject's group, added when it has none; rw `enabled`,
  `sortingLayerId`, `sortingLayerName`, `sortingOrder`.
- `SpriteBatch(scene, entity)` on a Sprite: its Sprite Batch, added when it has none. rw `enabled`,
  `mode` (`SpriteBatchMode.RETAINED`, `CLEAR_EACH_FRAME`), `space` (`SpriteBatchSpace.LOCAL`,
  `WORLD`), `capacity`, `sortInstances`; ro `count`, `frameCount`. `frameId(name)`;
  `setPositions(xy [, stride 2|3])`, `setRotations(radians)`, `setScales(s [, stride 1|2])`,
  `setFrames(indices or names)`, `setColors(rgba)`, `setFx(slot, amounts)` (slot `"palette"`,
  `"flash"`, `"fade"`, `"dissolve"`): flat tables, validated once, typed errors (`length`,
  `frame_range`, `unknown_frame`, `fx_slot`) that change nothing; `add(x, y [, frame])` -> index,
  `set(i, x, y)`, `setFrame(i, frame)`, `remove(i)` (the last takes its index), `clear()`.

```lua run
local sprite = Sprite(scene)
sprite:addFrame("a", 0, 0, 8, 8)
sprite.sortingOrder = 3
assert(sprite.sortingLayerName == "Default")
assert(SortingLayer.getLayerValue(sprite.sortingLayerId) >= 0)
local batch = SpriteBatch(scene, sprite.entity)
batch:setPositions({0, 0, 16, 0})
batch:setFrames({"a", 0})
assert(batch.count == 2)
assert(batch:add(32, 0) == 2)
local group = SortingGroup(scene, sprite.entity)
group.sortingOrder = 1
```

### 4.9.4 Outline

QuickOutline as a component (`jasper://docs/materials`, Outline).

- `Outline(scene, entity)`: the GameObject's Outline, added when it has none. rw `enabled`, `mode`
  (`OutlineMode.OUTLINE_ALL`, `OUTLINE_VISIBLE`, `OUTLINE_HIDDEN`, `OUTLINE_AND_SILHOUETTE`,
  `SILHOUETTE_ONLY`), `color` (sRGB `Vector4`, alpha blends), `width` (0 or more; a bad one logs an
  error and changes nothing), `widthUnits` (`OutlineWidthUnits.PIXELS`, `WORLD`),
  `includeChildren` (the Meshes below it too: a model root covers its skinned children).

```lua run
local box = Primitive(scene)
box:createBox(1, 1, 1)
local outline = Outline(scene, box.entity)
outline.mode = OutlineMode.OUTLINE_VISIBLE
outline.color = Vector4(1, 0.8, 0, 1)
outline.width = 3
assert(outline.widthUnits == OutlineWidthUnits.PIXELS)
outline.enabled = false
```

### 4.9.5 DecalProjector

A mesh decal from the surfaces in its box (`jasper://docs/materials`, Decal Projector).

- `DecalProjector(scene, entity)`: the GameObject's Decal Projector, added when it has none, with
  the Mesh it draws (the built-in Lit, alpha blended) when it has no Mesh. rw `enabled`, `size`
  (`Vector3`: width, height, projection depth; each above 0), `maxAngle` (0-90 degrees),
  `surfaceOffset`, `depthBias` (0 or more; a bad value logs an error and changes nothing);
  read-only `triangles` (as last built); `setTexture(path)` (the Mesh's main texture);
  `rebuild()` (after moving a surface in the box).

```lua run
local holder = GameObject(scene)
local decal = DecalProjector(scene, holder.entity)
decal.size = Vector3(1, 0.5, 0.2)
decal.maxAngle = 60
decal:rebuild()
assert(decal.enabled)
```

### 4.9.6 SpringBones

Hair, tails and cloth that swing after the animation (`jasper://docs/animator`, Spring Bones).

- `SpringBones(scene, entity)` or `go:getComponent("SpringBones")`: the GameObject's Spring Bones,
  added when it has none. rw `enabled`; ro `chainCount`; `findChain(name)` (0-based, -1 when none);
  `getChain(chain)` (a chain by index from 0 or by name: `{name, rootBone, enabled, stiffness, damping,
  gravity (Vector3, m/s²), drag, angleLimit (degrees), radius}`; an unknown one is an error);
  `setChain(chain, {stiffness = 0.3, ...})` (only the given fields change, clamped to their ranges);
  `addImpulse(Vector3)` (a world velocity in m/s added once at the next update); `reset()` (every chain
  back to the animated pose, at rest). They run in Play, after every other bone driver.

```lua run
local holder = GameObject(scene)
local springs = SpringBones(scene, holder.entity)
assert(springs.chainCount == 0 and springs:findChain("Tail") == -1)
springs:addImpulse(Vector3(0, 0, 2))
springs:reset()
springs.enabled = false
assert(not springs.enabled)
```

### 4.9.7 Decals (static): runtime decals

Impacts, footprints and splats spawned while the game runs (`jasper://docs/materials`, Runtime
decals); never saved.

- `Decals.spawn(material, point, normal, size, options)`: a decal box centred on `point`, projecting
  along `-normal`; `size` a number (square, as deep as wide) or a `Vector3` (width, height, depth).
  `material`: a texture path (drawn alpha-blended in the built-in Lit) or a `.material` used by a
  mesh of the scene. options (all optional): `rotation` (degrees about the normal, 0), `lifetime`
  (seconds of scene time, 0 = until recycled), `fade` (its last seconds, vertex alpha falling to 0:
  seen on a blending material, as a texture path's; an opaque `.material` stays whole until the
  end), `permanent` (never recycled or replaced), `maxAngle` (80), `scene` (default `Engine.scene`).
  Returns an integer handle, or nil (the reason logged) when nothing in the box receives it: only
  opaque unskinned meshes and Terrain do. Drawn from the next frame, when it joins the pool (a
  decal dropped then recycled nothing); a malformed argument raises.
- `Decals.remove(handle)` (false when not alive), `Decals.clear(scene?)`, `Decals.count(scene?)`,
  `Decals.max()` (Max Decals under the Device Tier's cap), `Decals.isAlive(handle)`.
- A full pool recycles the oldest non-permanent decal; a decal whose surface moves, turns off or
  goes, whose terrain area is edited, or whose Terrain World tile leaves memory, is removed.

```lua
local hit = Physics.raycast(scene, Vector3(0, 5, 0), Vector3(0, -1, 0), 10)
if hit.hit then
    local id = Decals.spawn("Decals/hole.png", hit.point, hit.normal, 0.2, {lifetime = 20, fade = 2})
    if id and Decals.isAlive(id) then Decals.remove(id) end
end
print(Decals.count(), Decals.max())
```

### 4.9.1 CameraShake, CameraShaker, ShakeInstance, CameraFollow

Camera shake (MilkShake's Shaker) and a small follow component. On a camera the shake is a view
offset: `position` and `rotation` are never shaken, so scripts and Camera Follow move the camera
freely while it shakes. Without a camera, a Camera Shaker moves its Transform additively (the
base under it is whatever else writes it). Both run after `onUpdate`, before the frame is drawn.
Agents: `jasper://docs/camera`; users: `docs/camera.md`.

A **preset** is a built-in name (`CameraShake.getPresetNames()`: `explosion`, `light_explosion`,
`earthquake`, `punch`, `shock`, `electrocute`, `drunk`, `offroad`, `jumpscare_2d`, `eh_shake`,
`entity_shake`, `invader_drunk`, `invaders_explosion`, `handheld`, `vibration`, `bump`, and in
art pixels `pixel_hit`, `pixel_heavy`, `pixel_rumble`), a `.shake` path relative to the assets
folder, or a table `{type = "one_shot"|"sustained"|"kick", strength, roughness, fadeIn, fadeOut,
positionInfluence = Vector3, rotationInfluence = Vector3, units = "view"|"pixels", tick, envelope}`
(missing keys: the `.shake` defaults; a kick decays over `fadeOut`; `envelope`, an `AnimationCurve`
over the life 0..1, sets the amplitude in place of the linear fades). An unknown name logs one warning and shakes nothing.
**options** (all optional): `{strength, roughness, seed, unscaled, fadeIn, fadeOut}`:
`strength` / `roughness` scale the preset, the same `seed` shakes the same way, `unscaled`
overrides the shaker's `unscaledTime`, the fades override the preset's.

| `CameraShake` (static, a dot) | Notes |
|---|---|
| `shake(preset [, options])` | a `ShakeInstance` on every global Camera Shaker (Global on, enabled, active, every running scene); with none, an invalid handle and a warning on every such call (as `shakeAt`, `kick`, `addTrauma`): add a Camera Shaker (Global on) to the camera that should shake |
| `shakeAt(position, radius, preset [, options])` | the same, strength and roughness scaled by `max(0, 1 - d / radius)` (d from the shaker, x/y only in 2D); none at d >= radius |
| `addTrauma(amount)` | every global shaker; trauma in [0, 1], shake = trauma ^ power, decaying linearly |
| `kick(amplitudePx, seconds)` | a pixel kick (pixelfx's hit shake: whole pixels, decaying) on every global shaker; a `ShakeInstance` |
| `stopAll([fade])` | every global shaker's shakes fade out over `fade` (default: their fade out; 0: now) |
| `getPresetNames()` | the built-in names (a table) |

| `CameraShaker` (EntityHandle) | Notes |
|---|---|
| `CameraShaker(scene, entity)` | adds the component when missing; `GameObject:getCameraShaker()` returns `nil` without one, `hasCameraShaker()` |
| `shake(preset [, options])`, `shakeAt(position, radius, preset [, options])` | this shaker, whatever its `global`; a disabled shaker keeps the shake for when it is enabled |
| `addTrauma(amount)`, `stopAll([fade])`, `getInstanceCount()` | |
| `trauma` | rw, 0..1 |
| `enabled`, `global`, `unscaledTime` | rw |
| `mode` | rw, `"auto"` (2D for orthographic / UI cameras), `"3d"`, `"2d"` (x/y in tenths of the view height and roll only) |
| `positionScale`, `rotationScale` | rw, gains (>= 0) |
| `startPreset` | rw, played on start and on an enable unless the shake it started still plays (`""` = none) |
| `traumaDecay`, `traumaPower` (1..4), `traumaMaxOffset` (Vector3, units), `traumaMaxAngle` (Vector3, degrees), `traumaFrequency` | rw |
| `pixelSnap` | rw, the applied offset in whole art pixels and no roll (2D) |
| `tickRate` | rw, Hz: the offset changes only on ticks (0: every frame) |
| `offsetPosition`, `offsetRotation` | ro, the offset applied this frame (Vector3; rotation in Euler degrees) |

| `ShakeInstance` (a handle) | Notes |
|---|---|
| `stop([fade])` | fades out over `fade` (default: the preset's fade out; 0: now) |
| `pause([fade])`, `resume([fade])` | the noise slows to a stop over `fade` (default 0) and back; a paused sustained shake holds its offset |
| `isPaused()`, `isFinished()`, `isValid()` | invalid once every instance is gone (finished, its shaker destroyed, its scene unloaded): its calls do nothing |
| `strengthScale`, `roughnessScale` | rw; on a handle from a static call they set every shaker's instance, and read the first live one |
| `state` | ro, `"fading_in"`, `"sustained"`, `"fading_out"`, `"paused"`, `"stopped"` |
| `count` | ro, the live instances (one per shaker reached) |

| `CameraFollow` (EntityHandle) | Notes |
|---|---|
| `CameraFollow(scene, entity)` | adds the component when missing; `GameObject:getCameraFollow()` returns `nil` without one, `hasCameraFollow()` |
| `target` | rw, the GameObject followed (this scene's, or one of the persistent DontDestroyOnLoad scene) or `nil`; another scene's is refused with a warning |
| `offset` (Vector3), `offsetSpace` (`"world"`, `"target"`, `"target_yaw"`) | rw |
| `damping` (Vector3, SmoothDamp seconds per world axis; 0 = rigid), `maxSpeed` (0 = unlimited) | rw |
| `lookAt`, `lookAtOffset` (Vector3), `rotationDamping` | rw; a `useTarget` camera gets its `target` set, others are turned |
| `deadZone` (Vector2, world x/y; orthographic and UI cameras), `useBounds`, `boundsMin`, `boundsMax` | rw |
| `unscaledTime`, `enabled` | rw |
| `avoidObstacles`, `obstacleRadius`, `obstacleLayers` (layer mask), `obstacleRecoverTime` | rw; Obstacle Avoidance (3D): a sphere cast pulls the camera in at once, eases it out |
| `obstacleMinDistance` | rw; never closer to the target; at or past the pivot distance (`offset - lookAtOffset`) raises an error naming the fix |
| `isObstructed`, `obstructedBy` (GameObject or nil), `currentDistance`, `desiredDistance` | ro, this frame |
| `snap()` | the next update places it without damping |

| `WorldMarker` (EntityHandle) | Notes |
|---|---|
| `WorldMarker(scene, entity)` | adds the component when missing; `GameObject:getWorldMarker()` returns `nil` without one |
| `target` | rw, a GameObject of any scene (a HUD scene's marker of a gameplay object), or `nil` (`targetPoint`) |
| `targetPoint` (Vector3, of the main scene; setting it clears `target`), `worldOffset` (Vector3), `camera` (Camera or nil) | rw |
| `offscreen` (`"hide"`, `"clamp_to_edge"`, `"clamp_to_ellipse"`), `padding` (UI units), `arrow` (a child GameObject or nil) | rw |
| `fadeByDistance`, `fadeStart`, `fadeEnd`, `lifetime` (game seconds, 0 forever; setting it restarts the count), `enabled` | rw |
| `isOnScreen`, `isClamped`, `isBehind`, `screenPosition` (canvas px, top-left), `arrowAngle` (degrees clockwise from up), `distance`, `alpha`, `age` | ro, this frame |
| `WorldMarker.spawn(template, point, {lifetime, scene, parent})` | a copy of a GameObject with a World Marker (or an instance of a prefab path) aimed at a world point, destroyed after `lifetime`; `nil` when nothing was made |

Camera Follow owns its Transform while enabled: a script that also moves it is overwritten
(warned once). A target moved in `onPostUpdate`, a timer or a coroutine is followed in the same
frame, damped as if it had moved in `onUpdate`.

```lua
-- MilkShake's CameraShaker.cs, ported
function Hazard:onExplode()
    CameraShake.shake("explosion")
end
function Rush:start()  self.heavy = CameraShake.shake("earthquake")  end
function Rush:finish() if self.heavy then self.heavy:stop(0.2) end end

-- a hit: trauma piles up and settles
function Player:onHit(damage)
    CameraShake.addTrauma(math.min(0.6, damage / 50))
end

-- a pause menu that still shakes (Time.timeScale = 0)
CameraShake.shake("shock", {unscaled = true})
```

### 4.10 Light (GameObject) / Light2D (GameObject)

Light rw: `type` (`LightType.*`), `enabled`, `direction` (Vector3; ro `worldDirection`, as of the
last transform update), `color` (Vector3),
`range`, `intensity`, `innerConeAngle`, `outerConeAngle`, `shadows`, `cameraNear`,
`cameraFar`, `automaticShadowCamera`, `numCascades` (0: the quality tier's), `cullingMask`, `shading`
(`LightShading.*`, the stage evaluating it on MIXED-lighting materials), `intensityUnit`
(`LightUnit.ENGINE`, `LUX` for a directional light, `CANDELA` or `LUMEN` for a point or spot,
`NITS` for an area light; setting the property keeps the number, which then means the new unit),
`useColorTemperature`, `colorTemperature` (Kelvin, 1000-20000, 6500 white; `color` filters
it); methods `setDirection(x,y,z)`, `setColor(r,g,b)`, `setConeAngle(a)`, `setRange(r)`,
`setIntensity(i)`, `setIntensityUnit(unit, preserveBrightness)` (true converts the intensity so
the light stays as bright, through `scene.physicalLightEV100`), `setShadows(b)`,
`setShadowCameraNearFar(n, f)`.
Area Light (`LightType.AREA`) rw: `areaShape` (`AreaLightShape.RECTANGLE/DISC`), `areaWidth`,
`areaHeight` (a Rectangle's), `areaRadius` (a Disc's), metres, not the transform's scale. A spot or
point light's `iesProfile` (rw, an `.ies` path relative to the assets, `""` for none) shapes it,
turned with the light; `intensity` stays the profile's peak.
Shadows (`jasper://docs/shadows`) rw: `shadowType` (`ShadowType.NONE/HARD/SOFT`), `shadowStrength`
(0-1), `shadowBias` and `shadowNormalBias` (shadow texels), `shadowResolution` (0: the tier's),
`cascadeSplitMode` (`CascadeSplitMode.AUTO/MANUAL`), `cascadeSplits` (Vector3, fractions of the
distance), `shadowDistance` (metres, 0: the scene's or the tier's), `shadowAngularDiameter`
(degrees), `shadowSourceRadius` (metres), `shadowUpdateMode` (`ShadowUpdateMode.AUTO/EVERY_FRAME/ON_DEMAND`);
`requestShadowUpdate()` redraws an On Demand light's maps. Contact shadows (directional and spot
lights with shadows): `contactShadows`, `contactShadowLength` (metres), `contactShadowThickness`
(metres), `contactShadowSampleCount` (8..16; `jasper://docs/lighting`).
Light effects (an animated multiplier on the intensity, on game time; no bake, never written to
`intensity`) rw: `effect` (`LightEffect.*`), `effectSpeed` (a multiplier on its rate, >= 0),
`effectMinimum` (0-1, the lowest multiplier), `effectPhase` (0-1), `effectRate` (1-120 Hz, the
steps a second of `FLICKER`, `RANDOM`, `STROBE`), `effectSeed` (0: from the entity); ro
`effectValue` (this frame's multiplier, 1 without an effect). `applyPreset(id)` sets the fields a
built-in preset lists (`"candle"`, `"fire"`, `"strobe"`, `"lightning"`, `"rotary_warning_light"`
...; false and an error listing the ids for an unknown one). Baked lighting rw: `bakeMode`
(`LightBakeMode.REALTIME/MIXED`; MIXED only on point and spot lights), `pattern`
(`LightPattern.*`; `DISCOBALL` only on a point light), `patternSpeed` (negative reverses),
`patternFrequency`, `patternPhase` (0-1), `rotorCenter` (-1..1), `discoVerticalSpeed`,
`shimmerScale`, `shimmerMinimum` (0-1), `indirectMultiplier` (>= 0), `bounceTint` (Vector3,
linear); ro `bakeBounce` (set in the editor), `bakeState` (`LightBakeState.NONE` Realtime,
`NOT_BAKED`, `BAKED`, `STALE`, `OVERFLOW`: only `BAKED` takes its static shadows from the bake).

Light probes (`jasper://docs/lighting`): `LightProbes.sample(scene, position [, normal])` returns the
Vector3 light the scene's baked probes give a surface of that normal (default up) at `position` (light to
multiply by albedo, as Lit's ambient), or the scene ambient where no probe reaches;
`LightProbes.count(scene)` the probes the bake has.

```lua
local here = LightProbes.sample(self.scene, Vector3(0, 1, 0))
if here.x < 0.05 then print("a dark spot: the probes say little light reaches it") end
```

```lua
local lamp = Light(self.scene, self.scene:findEntity("Lamp"))
lamp.effect = LightEffect.CANDLE
lamp.effectMinimum = 0.4
lamp:applyPreset("fluorescent_starter")
if lamp.bakeMode == LightBakeMode.MIXED then print("its static shadows come from the bake") end
print(lamp.effectValue)
```

Light2D rw: `enabled`, `color` (Vector3), `intensity`, `range`, `falloff`, `height`,
`shadows`, `shadowBias`, `shadowSoftness`, `mapResolution`; methods `setColor(r,g,b)`,
`setIntensity(i)`, `setRange(r)`, `setFalloff(f)`, `setHeight(h)`, `setShadows(b)`.
`height`: the light's virtual height above the 2D plane for normal-mapped objects (0 makes
normal maps flat; `Light2D(scene)` starts at 64, as the editor's lights, while
`Light2D(scene, entity)` and loaded lights keep theirs); unlit objects without a
normal map (sprites by default) are lit the same at any height; Lit materials keep their N.L. 2D normal maps use the OpenGL convention (green up), like
3D Lit, Unity and Godot: a map made for the engine's old 2D (DirectX) behaviour needs its green
channel flipped.

### 4.11 UI: RectTransform, Text, Image, Button, Panel, Scrollbar, Slider, Progressbar, InputField

RectTransform (GameObject) rw: `width`, `height`, `anchorPreset` (`AnchorPreset.*`),
`anchorPointLeft/Top/Right/Bottom`, `anchorOffsetLeft/Top/Right/Bottom`,
`positionXOffset`, `positionYOffset`, `positionOffset` (Vector2), `pivot` (Vector2),
`usingAnchors`, `ignoreScissor`, `enabled`; methods `setSize(w, h)`,
`setAnchorPoints(l, t, r, b)`, `setAnchorOffsets(l, t, r, b)`, `setPivot(x, y)` (sizes and
offsets are whole units: a fraction rounds to the nearest, a size below 0 is an error),
`getSafeAreaComponent()` (the Safe Area component driving it, or nil: `SafeAreaComponent`
rw `left`, `top`, `right`, `bottom`, `includeExtraInsets`, `enabled`; its anchors, offsets and
size are driven while it is there).
Canvas Groups over the element (4.11.1), walked on demand: `getInheritedAlpha()` (Unity
`CanvasRenderer.GetInheritedAlpha`), `getGroupsAllowInteraction()`, `getGroupsBlockRaycasts()`,
`isInteractable()` (the groups and the Button / InputField's own `disabled`; Unity
`Selectable.IsInteractable`).
UI position: use `positionXOffset`/`positionYOffset` (as in the bundled example), or
`position`.

| Class | rw properties | methods |
|---|---|---|
| `Text` | `text`, `font`, `fontSize`, `color` (Vector4), `alpha`, `multiline`, `fixedWidth`, `fixedHeight`, `maxTextSize`, `flipY`, `anchorHorizontal` / `anchorVertical` (`TextAnchor.Left`, `Center`, `Right` / `Top`, `Middle`, `Bottom`, `Baseline`, `Capline`, `Midline`; `pivotBaseline`, `pivotCentered` deprecated aliases), `fontSizeUnit` (`TextFontSizeUnit.PixelHeight` or `Em`), `width`/`height` (laid out on read after `setText`); outline/shadow (TMP underlay; UI units, colours sRGB): `outlineWidth`, `outlineColor`, `shadowEnabled`, `shadowColor`, `shadowOffset` (Vector2, right-down), `shadowSoftness`, `shadowDilate`; `visibleCharacters` (-1 all); TMP alignment of the lines inside the fixed box (the anchor places the box): `horizontalAlignment` (`TextHorizontalAlignment`: `LEFT`, `CENTER`, `RIGHT`, `JUSTIFIED`), `verticalAlignment` (`TextVerticalAlignment`: `TOP`, `MIDDLE`, `BOTTOM`, `BASELINE`); TMP Auto Size: `autoSize`, `fontSizeMin`, `fontSizeMax` (the largest whole size that fits the fixed width and height; a bitmap font: the largest multiple of its native size); bitmap fonts (`jasper://docs/pixel-fonts`): `outlineNeighbors` (4 or 8), ro `pixelScale` (0 for a vector font), `effectiveFontSize` (the size drawn: Auto Size's fit, a bitmap font's multiple) | `setColor(r,g,b[,a])`, `setFont(path)`, `setFixedSize(w,h)`, `getNumChars()`, `getCharPosition(i)`, `getLineHeight()`, `updateLayout()` |
| `TextMesh` (GameObject: text in the world, no RectTransform; `Text(scene, e)` on one is an error) | the `Text` properties and methods above but `flipY` and the deprecated pivots, in text units; `pixelsPerUnit` (text units per metre, 100: Font Size 20 is 0.2 m), `boxWidth`/`boxHeight` (the box `fixedWidth`/`fixedHeight` use), `sortPriority` (-100..100, later in the transparent queue), `receiveFog`; ro `width`/`height` (the laid-out box, text units), `worldSize` (Vector2, metres, before the Transform's scale) | `updateLayout()`, `getAABB()` (metres), `getWorldAABB()` |
| `BitmapFont` | `BitmapFont.load(path)` (nil and the reason when it does not load); ro `nativeSize`, `lineHeight`, `baseline`, `glyphCount`, `colored` | `hasGlyph(char)`, `advance(char)`, `measure(text[, scale])` -> width, height (whole pixels, a Text's layout) |
| `TextEffect(scene, entity)` (adds the component) | `enabled`, `autoPlay`, `loop`, `useUnscaledTime` (default true), `startIndex`, `length` (-1 to the end), `forWords`; events `onComplete`, `onCharacterRevealed(index)` | `getLayer(i)` (1..4, a `TextEffectLayerRef` whose fields write through: `type` (`TextEffectType.Wave`/`Bounce`/`Shake`/`Pulse`/`Typewriter`/`FadeIn`/`Grow`/`Unfold`/`Rainbow`/`Gradient`/`None`), `enabled`, `amplitude`, `duration`, `spread`, `phaseStep`, `frequency`, `charactersPerSecond`, `fadeTime`, `gradient` (list of `TextEffectGradientStop` {`color` sRGB Vector4, `position`}), `mix` (`TextEffectMix.Multiply`/`Add`/`Replace`), `saturation`, `lightness`), `setLayer(i, layerOrTable)`, `play()`, `stop()` (plain text), `finish()`, `restart()`, `isFinished()`, `isPlaying()` (`jasper://docs/ui`) |
| `Image` | `color` (Vector4), `alpha`, `textureScaleFactor`, `flipY`, `patchMarginLeft/Right/Top/Bottom`, `pixelsPerUnitMultiplier` (corners drawn at margin / it), `childrenInsideMargins`, `clipChildren` (true for an Image made here: `jasper://docs/ui`) | `setTexture(path)`, `setColor(r,g,b[,a])`, `setPatchMargin(m)` / `(l,r,t,b)`, `getUIComponent()` |
| `Button` (Image) | `label`, `labelColor`, `labelFont`, `labelFontSize`, `colorNormal`, `colorHovered`, `colorPressed`, `colorSelected`, `colorDisabled`, `disabled`, `interactable`, `color` (with a tinting transition: Normal's), `onClick`; `transition` (`ButtonTransition.*`), `fadeDuration`, `scaleHovered/Pressed/Selected`; `navigationMode` (`NavigationMode.*`), `wrapAround`, `selectOnUp/Down/Left/Right` (GameObject or nil), `selectOnEnable`; ro `selected`, `state` (`SelectionState.*`) | `getButtonComponent()`, `getLabelObject()`, `setTextureNormal/Hovered/Pressed/Selected/Disabled(path)`, `setTexture(path)` (with a swapping transition: Normal's), `setColorNormal(r,g,b[,a])` (and Hovered/Pressed/Selected/Disabled), `setLabelColor(r,g,b,a)`, `select()`, `findSelectableOnUp/Down/Left/Right()` (jasper://docs/ui) |
| `Panel` (Image) | `title`, `titleColor`, `titleFont`, `titleFontSize`, `headerColor`, `minWidth`, `minHeight`, `canMove`, `canResize`, `canBringToFront` | `getPanelComponent()`, `setMinSize(w,h)` |
| `Scrollbar` (Image) | `type` (`ScrollbarType.*`), `barSize`, `step`, `barColor`, `barAlpha` | `getScrollbarComponent()`, `setBarTexture(path)` |
| `Progressbar` (Image) | `type`, `value` (0..1), `fillColor`, `fillAlpha` | `getProgressbarComponent()`, `setFillTexture(path)` |
| `Slider` (RectTransform; `Slider(scene)` makes Unity's children) | `value` (clamped; `onValueChanged` when it changed), `normalizedValue`, `minValue`, `maxValue`, `wholeNumbers`, `direction` (`SliderDirection.*`), `interactable`, `fillRect`, `handleRect` (entities) | `setValueWithoutNotify(v)`, `getSliderComponent()` (jasper://docs/ui) |
| `InputField` (Image) | `text`, `disabled`, `textColor`, `textFont`, `fontSize`, `maxTextSize`, `placeholder`, `placeholderColor`, `password`, `passwordChar`, `cursorIndex`, `cursorColor`, `selectionColor`, `cursorBlink`, `cursorWidth`; on the component: `keyboardType` (`InputFieldKeyboardType.EMAIL_ADDRESS`, ...: the phone keyboard), `characterLimit` (0 = none) | `getInputFieldComponent()`, `getTextObject()`, `setSelection(...)` |
| `OnScreenStick` (Image) | `enabled`, `mode` (`OnScreenStickMode.*`), `background`, `handle` (entities), `handleRange`, `deadZone`, `moveThreshold`, `axes` (`OnScreenStickAxes.*`), `snapX`, `snapY`, `hideWhenReleased`, `clampToArea`, `horizontalAction`, `verticalAction`, `visibility`; ro `value` (Vector2, y up), `pressed`, `pointerId`; events `onValueChanged(x, y)`, `onPress`, `onRelease` | `getOnScreenStickComponent()` |
| `OnScreenButton` (Image) | `enabled`, `action`, `value`, `pressWhenPointerEnters`, `releaseWhenPointerLeaves`, `visibility`; ro `pressed`; events `onPress`, `onRelease` | `getOnScreenButtonComponent()` |
| `TouchArea` (Image) | `enabled`, `horizontalAction`, `verticalAction`, `sensitivity`, `invertX`, `invertY`, `visibility`; ro `delta` (this frame, canvas px), `pressed`, `pointerId`; event `onDrag(dx, dy)` | `getTouchAreaComponent()` |

The three on-screen controls feed input actions (`jasper://docs/input` 4.1); wrapping a GameObject
without the component adds it.

Component structs returned by `get*Component()` expose the event objects of section 1.3 and
some raw fields (`ButtonComponent.pressed`, `hovered` ro; `disabled` rw;
`ProgressbarComponent.value` rw; `InputFieldComponent.text` ro). Prefer the wrapper
properties for changes; raw component writes need the matching `needUpdate*` flag, except
`ScrollbarComponent`, `ProgressbarComponent` and `SliderComponent`, whose field writes set it.
A Button's `colorDisabled` defaults to Unity's disabledColor (sRGB 200, 200, 200, 128): it also
shows under a non-interactable Canvas Group.

#### 4.11.1 CanvasGroup (EntityHandle)

Unity's CanvasGroup: fades, disables or makes click-through a UI subtree. Rules, the Hide
pattern, drag and drop, render modes: `jasper://docs/ui`.

- `CanvasGroup(scene, entity)` wraps the GameObject's group and ADDS one when it has none (Unity
  `GetComponent ?? AddComponent`); `CanvasGroup(scene)` makes a new GameObject: a RectTransform
  stretched to its parent with a group.
- rw `enabled`, `alpha` (clamped to 0..1; NaN rejected with a warning), `interactable`,
  `blocksRaycasts`, `ignoreParentGroups`, `renderMode` (`CanvasGroupRenderMode.PER_ELEMENT` |
  `FLATTEN`).
- `fadeTo(alpha, duration [, opts])`, `fadeIn(duration [, opts])`, `fadeOut(duration [, opts])`
  return the running `AlphaTween`; `opts` = `{ease = EaseType.*, unscaled = false, deactivate =
  false, onComplete = function}`. A new fade stops the previous one; on completion the final
  alpha is written, then `onComplete` runs, then `deactivate` calls `setActive(false)`.
- `stopFade([jumpToEnd = false])` (jumpToEnd writes the end alpha and completes the fade),
  `isFading()`, `getGameObject()`, `getCanvasGroupComponent()`.
- GameObject: `getCanvasGroup()` (nil without one), `hasCanvasGroup()`, `addCanvasGroup()`,
  `removeCanvasGroup()`.

```lua
function DelayedUI:onEnable()
    local group = CanvasGroup(self.scene, self.entity)
    group.alpha = 0; group.interactable = false; group.blocksRaycasts = false   -- hidden, click-through
    group:fadeTo(1, 0.3, {onComplete = function() group.interactable = true; group.blocksRaycasts = true end})
end
```

### 4.12 AudioSource (EntityHandle)

Clips that vary (footsteps, hits: no repeats, random pitch and volume) need no script: a Sound Event does it as data (`edit_sound_event`, group audio; then `event` on the AudioSource, `jasper://docs/sound`).

Methods: `play()`, `pause()`, `stop()`, `seek(t)`, `loadSound(path)` (the old clip stays cached, so
switching back decodes nothing), `destroySound()` (stops it and frees its clip when nothing else holds
it), `isPlaying()`, `isPaused()`, `isStopped()`, `getLength()` (0 until `loadState` is Loaded), `getPlayingTime()`
(the mixed position, read once a frame), `getPlaybackTime()` (where the speaker is now: read live, less the start
delay and `AudioSystem.getOutputLatency()` at its pitch; a rhythm game's clock), `playScheduled(dspTime)` (Unity's
PlayScheduled: its first sample at that `AudioSystem.getDspTime()`; sample-accurate on the deterministic driver, within
a mix block on a device; two stems scheduled at one time start together), `getGameObject()`, `setMinMaxDistance(min, max)`, `setInaudibleBehavior(mustTick, kill)`,
`getAudioSourceComponent()`. `AudioSource(scene)` makes a 2D source on a new GameObject,
`AudioSource(scene, true)` a 3D one; `getGameObject()` always works (an entity without a Transform
gets one and stays 2D).
rw: `enabled`, `volume`, `speed` (`pitch` is the same), `pan`, `looping`, `loopingPoint`,
`spatialBlend` (0 = 2D .. 1 = 3D, clamped), `sound3D` (a Transform and a blend above 0; true sets 1,
false sets 0),
`clockedSound`, `protectVoice`, `minDistance`, `maxDistance`, `attenuationModel`
(`AudioSourceAttenuation.*`), `attenuationRolloffFactor`, `dopplerFactor`, `outputGroup` (the
mixer group by name, "" = Master), `loadType` (`AudioLoadType.*`, Auto streams files of 1 MiB and
more), `priority` (0 most important .. 256, default 128), `maxVoices` (1..64, default 8),
`ignoreListenerPause`. Read-only: `loadState` (`AudioLoadState.*`: Loading from `loadSound` until
the clip is ready, then Loaded or Failed; Unloaded without a request), `channels` (the loaded
clip's channels as it plays: 1 under the clip's Force To Mono, 0 with no clip loaded).
`getAudioSourceComponent().onLoad = function(ok) ... end` runs once for each `loadSound` (and the
scene's own load of the clip), in a later audio update, never inside the call.
Sound Events and triggers: `event` (rw: its path; assigning a path or GUID resolves it, `""` clears it;
set, the source plays the event and its clip is ignored), `playOn` (rw, `AudioPlayOn` flags),
`minImpactSpeed`, `fullVolumeImpactSpeed` (contact triggers: below the first nothing plays; below the
second the volume scales with the speed, 0 = no scaling), `pitchRandomSemitones` (0..24),
`volumeRandomDb` (0..60): clip mode's variation of each start.

Mixer and voices: `playOneShot(path [, volumeScale])` (an extra voice over what plays, a clip or a
Sound Event's pick by its `.soundevent` path or GUID, Unity's
PlayOneShot; the oldest one-shot is stolen past `maxVoices`), `fadeIn(seconds [, opts])`,
`fadeOut(seconds [, opts])` (`opts.pause` pauses instead of stopping; the volume comes back for
the next play), `fadeTo(volume, seconds [, opts])`, `isFading()`, `getVoiceCount()`,
`getResolvedLoadType()`; static `AudioSource.playClipAtPoint(scene, path, position [, volume
[, group]])` (stops with `scene`). `isPlaying()` follows the voice: true for a looping clip at any
pitch, and right after `play()`. `play()` on a playing source starts it over; two sources play
one clip at once.

Its own effects (Unity's Audio Low Pass Filter and its siblings; `jasper://docs/audio` 7):
`addEffect(type)` -> `AudioSourceEffect` or nil (a mixer effect but `duck` and `limiter`, up to 4),
`getEffect(index (1-based) or type)` -> `AudioSourceEffect` or nil, `removeEffect(index or type)` ->
bool, `getEffectCount()`. `AudioSourceEffect`: `type`, `index` (ro), `bypass`, `wet` (rw),
`setParameter(name, value [, seconds [, opts]])` -> bool (scaled time unless `{unscaled = true}`;
the mixer's curves), `getParameter(name)` -> number or nil (the value heard now), `hasParameter(name)`,
`isValid()` (false once its place in the list holds another effect).

Several sources on one GameObject (Unity's `GetComponents<AudioSource>()`, `AddComponent`,
`Destroy`): static `AudioSource.getAll(gameObject)` (its own source first, then the further ones in
order), `AudioSource.add(gameObject)` (its own when it has none, else a further one: a hidden child
at its origin, Spatial Blend 1) and `AudioSource.remove(source)`. As Unity's components, the
further ones are not in `childCount`, `getChild`, `getChildren`, `findChild` or `GameObject.find`.

### 4.13 Rigidbody2D (EntityHandle) - 2D physics (Box2D)

| Member | Kind | Notes |
|---|---|---|
| `position` | rw `Vector2` | points (pixels); setting teleports and wakes the body |
| `getPositionXY()`, `getLinearVelocityXY()`, `setLinearVelocityXY(x, y)` | methods | numbers: no Vector2 per read (a `position` or `linearVelocity` read makes one, garbage) |
| `angle` | rw number | default units (degrees) |
| `setPosition(v2 [, interpolate])`, `setAngle(a [, interpolate])` | methods | teleports; `interpolate` true draws it sliding from the pose before the last step (default false: a jump, as the properties) |
| `movePosition(v2)`, `moveRotation(angle)`, `movePositionAndRotation(v2, angle)` | methods | Unity `MovePosition` / `MoveRotation` / `Move`: there at the end of the next fixed step, drawn interpolated; kinematic: by velocity (pushes, stops there), dynamic / static: placed before the step, velocity kept |
| `attachToParentBody` | rw bool | its colliders join the nearest parent's Rigidbody 2D (compound body); no body of its own |
| `attachedRigidbody` | ro `Rigidbody2D` or nil | the body its colliders joined |
| `linearVelocity` | rw `Vector2` | points per second: the centre of mass' velocity |
| `angularVelocity` | rw number | radians per second (Box2D's unit), counter-clockwise; not the degrees of `angle` |
| `worldCenterOfMass` | ro `Vector2` | the centre of mass in world points (Unity's `worldCenterOfMass`) |
| `getPointVelocity(worldPointV2)` | method | points per second of the body's point now at that world point: `linearVelocity` plus the spin about `worldCenterOfMass` (Unity's `GetPointVelocity`) |
| `linearDamping`, `angularDamping`, `gravityScale` | rw | saved fields too (Unity drag, gravity scale) |
| `type` | rw | `BodyType.STATIC`, `BodyType.KINEMATIC`, `BodyType.DYNAMIC` |
| `fixedRotation`, `bullet`, `awake`, `enableSleep`, `enabled` | rw bool | `bullet` = `collisionDetection` CONTINUOUS, `enableSleep` false = NEVER_SLEEP |
| `allowFastRotation` | rw bool | not capped by `scene.physics2DMaxRotation` (wheels) |
| `collisionDetection` | rw | `CollisionDetectionMode2D.DISCRETE` / `CONTINUOUS` (swept against every body, other CONTINUOUS ones with `scene.physics2DContinuousPairs`; DISCRETE only against static ones) |
| `sleepingMode` | rw | `RigidbodySleepMode2D.NEVER_SLEEP` / `START_AWAKE` / `START_ASLEEP` |
| `mass` | rw number | kg; setting it turns `useAutoMass` off (also `getMass()`) |
| `useAutoMass` | rw bool | true: mass from the colliders (area x density) |
| `centerOfMass`, `autoCenterOfMass` | rw `Vector2`, bool | body-local, collider units (points); setting the centre turns auto off |
| `inertia`, `autoInertia` | rw number, bool | kg m^2 about the centre of mass; setting it turns auto off |
| `material` | rw | default material of the colliders without one: a `.physicsmaterial` path, a `PhysicsMaterial` or nil; reads a `PhysicsMaterial` or nil |
| `pointsToMeterScale` | ro | default 64 |
| `getRotationalInertia()`, `applyMassFromColliders()` | methods | |
| `applyForce(forceV2, pointV2 [, wake])` | method | point in world points; `wake` (all six) defaults to true: a sleeping body wakes, as Unity's `AddForce` (false: Box2D skips a sleeping body) |
| `applyForceToCenter(forceV2 [, wake])` | method | |
| `applyForceXY(fx, fy, px, py [, wake])`, `applyForceToCenterXY(fx, fy [, wake])` | methods | the same with numbers |
| `applyTorque(t [, wake])` | method | |
| `applyLinearImpulse(impulseV2, pointV2 [, wake])` | method | |
| `applyLinearImpulseToCenter(impulseV2 [, wake])` | method | |
| `applyAngularImpulse(i [, wake])` | method | |
| `createBoxCollider(w, h)` | method | box from local (0,0) to (w,h); returns collider index |
| `createCenteredBoxCollider(w, h [, centerV2, angle])` | method | centered box |
| `createRoundedBoxCollider(w, h, radius)`, `createCircleCollider(centerV2, radius)`, `createCapsuleCollider(c1, c2, radius)`, `createSegmentCollider(p1, p2)`, `createPolygonCollider({Vector2...})`, `createChainCollider({Vector2...}, loop)` | methods | any number of colliders; a polygon of any number of points, concave too (split in convex pieces); a chain of 2+ points (2-3: segments) |
| `removeAllColliders()`, `getNumColliders()`, `getColliderType(i)` | methods | |
| `removeCollider(i)` | method | -> bool; later indices shift down |
| `setColliderPoints(i, {Vector2...})`, `getColliderPoints(i)` | methods | polygon or chain, any count |
| `setColliderLoop(i, b)`, `isColliderLoop(i)`, `setColliderRadius(i, r)`, `getColliderRadius(i)`, `setColliderCenter(i, v2)` (circle), `getColliderCenter(i)`, `setColliderSegment(i, a, b)` (segment, capsule) | methods | rebuild that collider only at the next step: the body keeps its velocity, joints and other contacts |
| `setColliderMaterial(i, material)`, `getColliderMaterial(i)` | methods | a `.physicsmaterial` path, a `PhysicsMaterial` or nil; the getter returns the one in use (the collider's, else the body's) or nil |
| `setColliderTrigger(i, b)`, `isColliderTrigger(i)` | methods | Unity `isTrigger` (the sensor flag) |
| `getColliderPieceCount(i)` | method | the Box2D shapes of the collider (convex pieces of a polygon, segments of a chain) |
| `load()` | method | rebuilds the whole body (collider edits do not need it) |
| `shapeDensity`, `shapeFriction`, `shapeRestitution`, `shapeSensor`, `shapeContactEvents`, `shapeSensorEvents`, `shapeEnableHitEvents`, `shapePreSolveEvents` | rw | first collider; per collider: `setColliderX(index, v)` / `getColliderX(index)` (`Density`, `Friction`, `Restitution`), `setColliderSensor(i, b)`, `isColliderSensor(i)` ... Friction / restitution of a collider with a material read the material's; setting them gives the collider its own copy of it (Unity `collider.material`) |
| `categoryBitsFilter`, `maskBitsFilter`, `groupIndexFilter` | rw | also `setBitsFilter(category, mask)` |
| `getBodyContacts()`, `getColliderContacts(i)` | methods | tables of `Contact2D` (a new table each call) |
| `getContactCount([i])`, `isTouching([i])` | methods | the count of those touching contacts, of the body or of collider `i` (from 0), and count > 0, without making them: a per-step ground check (a wheel on the ground); sensors have none |
| `getAttachedObject()` | method | GameObject |

`Contact2D`: `getBodyA()`, `getBodyB()` (Rigidbody2D), `getBodyEntityA()`,
`getBodyEntityB()`, `getColliderIndexA()`, `getColliderIndexB()`, `getManifold()`.
`Manifold2D`: `getNormal()`, `getPointCount()`, `getManifoldPointPosition(i)`, ... .
`PhysicsMaterial` (shared with 3D): `PhysicsMaterial.load(path)` (the asset's runtime copy, shared
by every collider naming it until the scene ends; nil when it cannot be read),
`PhysicsMaterial.new{friction = 0.4, bounciness = 0, frictionCombine =
PhysicsMaterialCombine.MINIMUM, bounceCombine = ...}` (a material of the script's own); rw
`friction`, `bounciness`, `frictionCombine`, `bounceCombine`, ro `path` ("" for a new one).
Editing one changes every collider using it at the next step.

### 4.13.1 Joint2D (EntityHandle) - 2D joints

`go:getJoint2D()` (nil when none, the joint on `go` itself), `go:addJoint2D(Joint2DType.WHEEL)` (a
child GameObject "Joint 2D" with bodyA = `go` and Unity's defaults; an error when `go` has no
Rigidbody 2D), `go:getJoints2D()` (every joint whose bodyA is `go`), `Joint2D(scene, entity)`,
`Joint2D(scene)` (a new GameObject "Joint 2D" owned by the handle until its bodyA is set: then it
goes under bodyA and lives as long as that GameObject; one never given a bodyA goes with its
handle). Units: points, degrees (the engine's angle unit), degrees/s or points/s, N, N m, Hz.
Unity mapping: WheelJoint2D = `Joint2DType.WHEEL`, HingeJoint2D = `REVOLUTE`, SliderJoint2D =
`PRISMATIC`, DistanceJoint2D = `DISTANCE` (`rope` = maxDistanceOnly), SpringJoint2D = `DISTANCE`
with `enableSpring`, FixedJoint2D = `WELD`, RelativeJoint2D = `MOTOR`, TargetJoint2D = `MOUSE`.

| Member | Kind | Notes |
|---|---|---|
| `type` | rw `Joint2DType` | changing it rebuilds the joint (fields at the old type's defaults take the new type's) |
| `bodyA`, `bodyB` (alias `connectedBody`) | rw GameObject or nil | set with a GameObject or Rigidbody2D that has a Rigidbody 2D (else a Lua error), or nil (bodyB nil: the world) |
| `anchorSpace` | rw `JointAnchorSpace.LOCAL` / `WORLD` | LOCAL: anchors in each body's space, axis in bodyA's |
| `anchorA` (alias `anchor`), `anchorB` (alias `connectedAnchor`), `autoAnchors`, `axis` | rw | changing them rebuilds the joint before the next step |
| `enableCollision` | rw bool | the connected bodies collide |
| `breakForce`, `breakTorque` | rw number | N, N m; `math.huge` never breaks (default) |
| `breakAction` | rw `JointBreakAction.IGNORE` / `CALLBACK_ONLY` / `DISABLE` / `DESTROY` | default DESTROY; the callback is `onJointBreak2D(joint)` |
| `useLimits`, `lowerAngle`, `upperAngle`, `lowerTranslation`, `upperTranslation` | rw | revolute angles; prismatic and wheel translations |
| `useMotor`, `motorSpeed`, `maxMotorTorque`, `maxMotorForce` | rw | live: change them every frame (a car's throttle) |
| `enableSpring`, `frequency`, `dampingRatio` | rw | wheel suspension, revolute / prismatic / distance spring, mouse stiffness |
| `length`, `autoLength`, `minLength`, `maxLength`, `rope` | rw | distance (setting `length` turns `autoLength` off) |
| `linearFrequency`, `angularFrequency`, `linearDampingRatio`, `angularDampingRatio` | rw | weld (0 = rigid) |
| `linearOffset`, `angularOffset`, `autoOffset`, `maxForce`, `maxTorque`, `correctionFactor` | rw | motor joint (setting an offset turns `autoOffset` off); mouse `maxForce` (0: 1000 x mass) |
| `target` | rw `Vector2` | mouse joint world point |
| `enabled` | rw bool | a disabled joint leaves the simulation (a broken DISABLE joint stays so until enabled) |
| `gameObject` | ro GameObject | the joint's GameObject |
| `destroy([delay])` | method | `GameObject.destroy` of the joint's GameObject (after `delay` seconds) |
| `reactionForce` (Vector2), `reactionTorque`, `jointAngle`, `jointSpeed`, `jointTranslation`, `jointLinearSpeed`, `motorTorque`, `motorForce`, `currentLength`, `limitState` (`JointLimitState2D`), `referenceAngle`, `broken` | ro | the live joint (0 without one) |
| `setDistanceJoint(bodyA, bodyB [, anchorA, anchorB, rope])`, `setRevoluteJoint(a, b, anchor)`, `setPrismaticJoint(a, b, anchor, axis)`, `setMouseJoint(a, b, target)`, `setWheelJoint(a, b, anchor, axis)`, `setWeldJoint(a, b, anchor)`, `setMotorJoint(a, b)` | methods | bodies are entities; build a joint as before local anchors: WORLD anchors and Box2D's defaults for every other field (set properties after) |

```lua
local joint = self.frontWheel:getJoint2D()
joint.useMotor = true
joint.motorSpeed = -720      -- deg/s
joint.maxMotorTorque = 10000
function Car:onJointBreak2D(joint) Log.print("snap") end
```

### 4.13.2 Collision2D, ContactPoint2D, Collider2D (the 2D callbacks' values, read-only)

| Class | Members |
|---|---|
| `Collision2D` | `gameObject`, `collider`, `rigidbody` (the other side's), `thisCollider`, `thisRigidbody`, `otherCollider` / `otherRigidbody` (**this** side: Unity's names), `relativeVelocity` (Vector2, points/s, other minus this; Enter: before the step), `enabled`, `contactCount`, `getContact(i)`, `contacts` |
| `ContactPoint2D` | `point`, `normal` (toward this one), `separation` (points), `normalImpulse`, `tangentImpulse`, `relativeVelocity`, `thisCollider`, `otherCollider` |
| `Collider2D` | `gameObject`, `rigidbody` / `attachedRigidbody`, `index`, `type` (`Collider2DType`), `isTrigger` (sensor), `tag`, `compareTag(tag)`, `receiver`, `isValid()` |

```lua
function UpsideDown:onCollisionEnter2D(c)
    if c.gameObject.tag == "Ground" and c.thisCollider.index == self.detectorCollider then
        GameOver(self)   -- the game's own function
    end
end
```

#### 4.13.1 CharacterController2D (EntityHandle)

`go:getCharacterController2D()` (adds one with defaults if missing), `go:removeCharacterController2D()`,
or `CharacterController2D(scene, entity)`. Points and points per second, as Rigidbody2D.

| Member | Kind | Notes |
|---|---|---|
| `move(motionV2)` | method | slides by motion now (no gravity), writes the Transform; returns `CollisionFlags` bits |
| `simpleMove(speedV2)` | method | speed.y ignored, own gravity (`Physics` 2D gravity); returns `isGrounded` |
| `center` | rw `Vector2` | offset from the Transform position |
| `height`, `radius`, `slopeLimit`, `stepOffset`, `skinWidth`, `minMoveDistance`, `pushStrength` | rw number | defaults: height 128, radius 32 (2 m x 0.5 m at 64 points a metre) |
| `pushBodies`, `movingPlatforms`, `enabled` | rw bool | |
| `setBitsFilter(category, mask)`, `categoryBits`, `maskBits` | method / ro | |
| `isGrounded`, `isOnSteepSlope`, `collisionFlags`, `velocity`, `groundNormal`, `groundEntity`, `groundVelocity` | ro | the last move and physics step |

`CollisionFlags.NONE`, `SIDES` (1), `ABOVE` (2), `BELOW` (4): test with `flags & CollisionFlags.SIDES ~= 0`.

### 4.14 Rigidbody (EntityHandle) - 3D physics (Jolt)

| Member | Kind | Notes |
|---|---|---|
| `position` | rw `Vector3` | teleport |
| `getPositionXYZ()`, `getLinearVelocityXYZ()`, `setLinearVelocityXYZ(x, y, z)` | methods | numbers: no Vector3 per read (a `position` or `linearVelocity` read makes one, garbage) |
| `rotation` | rw `Quaternion` | |
| `setPosition(p [, interpolate])`, `setRotation(q [, interpolate])` | methods | teleports; `interpolate` true draws it sliding from the pose before the last step (default false: a jump, as the properties) |
| `movePosition(p)`, `moveRotation(q)`, `movePositionAndRotation(p, q)` | methods | Unity `MovePosition` / `MoveRotation` / `Move`: there at the end of the next fixed step, drawn interpolated; kinematic: by velocity (pushes and carries, stops there; from `onUpdate` over the frame's steps), dynamic / static: placed before the step, velocity kept; the last call before a step wins |
| `attachToParentBody` | rw bool | its colliders join the nearest parent's Rigidbody (compound body, `jasper://docs/physics`); no body of its own |
| `attachedRigidbody` | ro `Rigidbody` or nil | the body its colliders joined |
| `linearVelocity`, `angularVelocity` | rw `Vector3` | also `setLinearVelocityClamped(v)`, `setAngularVelocityClamped(v)` |
| `mass` | rw property | kg; setting it turns `automaticMass` off (2D uses `getMass()` method) |
| `automaticMass`, `centerOfMass`, `automaticCenterOfMass`, `inertiaTensor`, `inertiaTensorRotation`, `automaticInertiaTensor` | rw | setting a value turns its automatic off; `resetCenterOfMass()`, `resetInertiaTensor()` |
| `linearDamping`, `angularDamping` | rw numbers | Unity drag / angularDrag, 0.05 by default (Jolt's) |
| `maxLinearVelocity`, `maxAngularVelocity` | rw numbers | m/s, rad/s |
| `interpolation` | rw `RigidbodyInterpolation.*` | `SCENE` (default), `NONE`, `INTERPOLATE`, `EXTRAPOLATE` |
| `type` | rw `BodyType.*` | switches live (same body, joints and contacts); `isKinematic` (rw) is Unity's; `setType(t)` returns false for a body with a mesh / heightfield collider. Kinematic: follows its GameObject's transform written from any callback (`onUpdate`, `onFixedUpdate`, a coroutine) with a velocity |
| `isSleeping()`, `sleep()`, `wakeUp()` | methods | |
| `material` | rw `PhysicsMaterial` | default material of the colliders without one |
| `motionQuality` | rw | `RigidbodyMotionQuality.DISCRETE` / `LINEAR_CAST` |
| `friction`, `restitution`, `gravityFactor`, `sensor`, `allowSleeping`, `enabled`, `shapeDensity`, `collisionGroupID`, `categoryBitsFilter`, `maskBitsFilter`, `collideKinematicVsNonDynamic` | rw | `friction` / `restitution`: the surface of colliders without a material |
| switched off (`enabled` false, or its GameObject inactive) | | out of the world from the next physics step; velocity, force, impulse, `move*` and wake calls are ignored (nothing is kept for later), reads give the last state; switched back on it is at rest where it was |
| `buoyancy`, `waterDrag`, `waterAngularDrag` | rw numbers | floating in a `library:water` (2.10.1): Jolt's buoyancy at the centre of mass each fixed step of a dynamic body, 1 neutral, more floats, less sinks, 0 (default) ignores water; drags default 0.5 and 0.01 |
| `applyForce(f)`, `applyForce(f, point)` | method | f in Vector3; single-arg = at center (no `applyForceToCenter` in 3D) |
| `applyForceXYZ(fx, fy, fz [, px, py, pz])` | method | the same with numbers |
| `applyImpulse(i)`, `applyImpulse(i, point)`, `applyTorque(t)`, `applyAngularImpulse(a)` | methods | |
| `activate()`, `deactivate()` | methods | |
| `createBoxCollider(w, h, d)`, `createSphereCollider(r)`, `createCapsuleCollider(halfH, r)`, `createCylinderCollider(halfH, r)`, `createTaperedCapsuleCollider(...)`, `createConvexHullCollider(...)`, `createMeshCollider(...)`, `createHeightFieldCollider(...)` | methods | each also with `(Vector3 pos, Quaternion rot, ...)` prefix overload; any number of colliders, vertices and indices |
| `getNumColliders()` / `getColliderCount()`, `getColliderType(i)`, `removeCollider(i)` (later indices shift), `removeAllColliders()`, `load()`, `getAttachedObject()` | methods | |
| `setColliderPosition(i, v)`, `setColliderRotation(i, q)`, `setColliderBoxSize(i, v)`, `setColliderRadius(i, r)`, `setColliderHalfHeight(i, h)`, `setColliderTaperedRadii(i, top, bottom)`, `setColliderVertices(i, vertices [, indices])` and their getters | methods | swap the shape at the next step: the body keeps its id, joints and contacts; a capsule's half height 0 is a sphere (negative: an error) |
| `setColliderTrigger(i, on)`, `isColliderTrigger(i)` | methods | Unity Is Trigger per collider: passes through, sensor contacts, no mass |
| `setColliderMaterial(i, m)` (a `PhysicsMaterial`, a path, or nil), `getColliderMaterial(i)`, `setColliderFriction(i, f)`, `setColliderBounciness(i, b)` and getters | methods | friction / bounciness give the collider its own copy of its material (Unity `collider.material`) |
| `setAllowedDOFsAll()`, `setAllowedDOFs2DPlane()`, `setAllowedDOFs(...)`, `setOverrideMassAndInertia(...)` | methods | |
| `getAllowedDOFs()` | method | -> translationX, translationY, translationZ, rotationX, rotationY, rotationZ (booleans, `setAllowedDOFs` order) |
| `overrideMassProperties` | ro bool | `setOverrideMassAndInertia` was called |
| `getPointVelocity(p)`, `getAccumulatedForce()`, `getCenterOfMassPosition()` | methods | |

`Contact3D` (global events): `getApproachSpeed()` (how fast the bodies came together along the
normal before the solver), `getWorldSpaceNormal()`, `getPenetrationDepth()`, `getBaseOffset()`,
`getColliderIndex1()`, `getColliderIndex2()`, `getRelativeContactPointsOnA(i)` / `OnB(i)`,
`numContactPoints`, `snapshot` (true after the step: setters apply from the next step), rw `combinedFriction`,
`combinedRestitution`, `sensor`.

#### Collision, ContactPoint, Collider (the 3D callbacks' values, read-only)

| Class | Members |
|---|---|
| `Collision` | `gameObject`, `rigidbody`, `collider` (the other side's), `thisCollider`, `thisRigidbody`, `impulse` (Vector3, estimated N s on this body), `relativeVelocity` (Vector3, other minus this), `contactCount`, `getContact(i)` (0-based, error out of range), `contacts` (new 1-based table each read) |
| `ContactPoint` | `point`, `normal` (from the other collider toward this one), `separation` (< 0 penetrating), `impulse`, `thisCollider`, `otherCollider` |
| `Collider` | `gameObject`, `rigidbody` / `attachedRigidbody`, `index`, `type` (`Collider3DType`), `isTrigger`, `tag`, `compareTag(tag)`, `receiver` (GameObject or nil), `isValid()`; `==` compares GameObject and index |

Values are copies taken at the step (safe to keep); a GameObject gone since reads as nil.

**Joint3D** (EntityHandle; `go:getJoint3D()`, `go:addJoint3D(Joint3DType.HINGE)` (a child "Joint 3D"
with bodyA = `go`, Unity's defaults; an error without a Rigidbody), `go:getJoints3D()` (every joint
whose bodyA is `go`), `Joint3D(scene, entity)`, `Joint3D(scene)` a new GameObject "Joint 3D" that
goes under its bodyA once that is set, as `Joint2D(scene)`): ro `gameObject`, method
`destroy([delay])`, rw `enabled`, `type` (`Joint3DType.*`), `bodyA`, `bodyB` (alias `connectedBody`;
Entity or GameObject, nil = the world), `anchorSpace` (`JointAnchorSpace.LOCAL` for new joints),
`anchor`, `anchorB` (alias `connectedAnchor`), `autoAnchors` (alias
`autoConfigureConnectedAnchor`), `anchorA`, `axis`, `normal` (alias `secondaryAxis`), `twistAxis`,
`planeAxis` (alias `swingAxis`), `axisX`, `axisY`, `enableCollision`, `breakForce`, `breakTorque`,
`breakAction`, `useLimits`, `limitsMin`, `limitsMax`, `limitsSpringFrequency`,
`limitsSpringDamping`, `useMotor`, `motorTargetVelocity`, `motorMaxForce`, `useSpring`,
`springStiffness`, `springDamper`, `springTargetPosition`, `maxFriction`, `minDistance`,
`maxDistance`, `coneHalfAngle`, `twistMinAngle` / `twistMaxAngle` (aliases `lowTwistLimit` /
`highTwistLimit`), `normalHalfConeAngle` (alias `swing1Limit`: about the swing axis),
`planeHalfConeAngle` (alias `swing2Limit`: about the normal of twist and swing axes), `swingType` (`SwingType.CONE` / `PYRAMID`), `motorTargetRotation`,
`motorSpringFrequency`, `motorSpringDamping`, `xMotion` ... `angularZMotion` (`JointMotion.LOCKED` /
`LIMITED` / `FREE`), `linearLimitMin/Max`, `angularLimitMin/Max`, `useDrive`, `driveStiffness`,
`driveDamping`, `angularDriveStiffness`, `angularDriveDamping`, `driveMaxForce`, `driveMaxTorque`,
`targetPosition`, `targetRotation`, `targetVelocity`, `targetAngularVelocity`. Read-only:
`currentForce`, `currentTorque` (Vector3, N and N m), `angle`, `velocity` (hinge), `position`,
`speed` (prismatic), `currentLength` (distance), `broken`, `live`. Angles in the engine's unit,
bodyA's relative to the connected body from the pose the joint is made in. Breaking calls
`onJointBreak(force, joint)` on the joint's GameObject and bodyA's scripts. The old helpers
`setFixedJoint`, `setHingeJoint`, ... `setPulleyJoint` (world points) still work.

```lua
local hinge = Joint3D(self.scene)          -- a door on its frame
hinge.type = Joint3DType.HINGE
hinge.bodyA = self.door                    -- Unity's "this"
hinge.connectedBody = self.frame
hinge.anchor = Vector3(-0.5, 0, 0)         -- in the door's local space
hinge.axis = Vector3(0, 1, 0)
hinge.useLimits = true
hinge.limitsMin, hinge.limitsMax = 0, 110
```

**Ragdoll** (EntityHandle; `go:getRagdoll()`): rw `enabled`, `simulated` (false: the parts are
kinematic and follow the animation; true: dynamic, the Animation Player paused), `inheritVelocity`,
`selfCollision`, `totalMass`, `root`, `animator`; ro `partCount`; `getParts()` (table of
`Rigidbody`), `applyImpulse(impulse, point)` (the part nearest the point; after `simulated = true`
in the same frame too), `applyForce(force)` (every part by its mass); event
`onBeforeAnimatedRestore` (`RegisterEvent(self, ragdoll.onBeforeAnimatedRestore, "fn")`, fn(entity)
before a ragdoll goes back to animated). Made by the Ragdoll wizard (`create_ragdoll`), or at run
time by `Ragdoll.create(root [, options])`: the wizard on a live character, every part made before
the next step; `options` `bones` (`{pelvis = go or name below root, leftHips, leftKnee, leftFoot,
rightHips, rightKnee, rightFoot, leftArm, leftElbow, rightArm, rightElbow, middleSpine, head}`, the
others guessed from the humanoid map or bone names), `totalMass` (20), `start` (`"simulated"`
default, `"animated"`), `selfCollision` (true), `flipForward` (false); returns the Ragdoll, or an
error naming the bones it could not find.

```lua
function Enemy:die(hitPoint, push)
    local ragdoll = Ragdoll.create(self.object, {totalMass = 70})
    ragdoll:applyImpulse(push, hitPoint)
end
```

#### 4.14.1 CharacterController (EntityHandle)

`go:getCharacterController()` (adds one with defaults if missing), `go:removeCharacterController()`,
or `CharacterController(scene, entity)`. World units (metres).

| Member | Kind | Notes |
|---|---|---|
| `move(motionV3)` | method | sweeps by motion now (no gravity), writes the Transform; returns `CollisionFlags` bits and the part of motion it did not make (Vector3) |
| `moveKinematic(motionV3)` | method | a scripted path (mantle, ladder, elevator, cutscene) instead of `move`: no step-up, floor stick, steep-slope stop, gravity or `minMoveDistance`; still collides, slides, pushes and reports hits; same returns. 3D only |
| `simpleMove(speedV3)` | method | speed.y ignored, own gravity; returns `isGrounded` |
| `trySetSize(height, radius, centerV3)` | method | false (old size kept) when it does not fit there |
| `center` | rw `Vector3` | setting `center`, `height`, `radius` goes through `trySetSize` |
| `height`, `radius`, `slopeLimit`, `stepOffset`, `skinWidth`, `minMoveDistance`, `mass`, `pushStrength` | rw number | Unity defaults: 2, 0.5, 45, 0.3, 0.02, 0.001; mass 70, push 100 N |
| `pushBodies`, `movingPlatforms`, `inheritPlatformYaw`, `pushedByKinematics`, `detectCollisions`, `characterCollisions`, `enhancedEdgeRemoval`, `enabled` | rw bool | |
| `setBitsFilter(category, mask)`, `categoryBits`, `maskBits` | method / ro | |
| `isGrounded`, `isOnSteepSlope`, `collisionFlags`, `velocity`, `groundNormal`, `groundEntity`, `groundVelocity` | ro | the last move and physics step |

Script hook `function MyScript:onControllerColliderHit(hit)`: `hit.controller`, `hit.entity`,
`hit.point`, `hit.normal`, `hit.moveDirection`, `hit.moveLength`.

#### 4.14.2 WheelCollider, VehicleDrivetrain (EntityHandle)

`go:getWheelCollider()` / `go:getVehicleDrivetrain()` (add one with defaults if missing),
`go:removeWheelCollider()`, `go:removeVehicleDrivetrain()`, or `WheelCollider(scene, entity)` /
`VehicleDrivetrain(scene, entity)`. Metres, kg, N, N m; angles in the engine's angle unit. Inputs
reach the vehicle at the next fixed step; read-outs are the last step's ([physics.md](physics.md),
"Vehicles").

| WheelCollider member | Kind | Notes |
|---|---|---|
| `motorTorque`, `brakeTorque`, `steerAngle` | rw number | the inputs (steer positive right); with a drivetrain they read what it applied |
| `radius`, `mass`, `wheelDampingRate`, `suspensionDistance`, `forceAppPointDistance` | rw number | Unity defaults 0.5, 20, 0.25, 0.3, 0 |
| `center` | rw `Vector3` | in the GameObject's space |
| `suspensionSpring` | rw `JointSpring` | a copy: `local s = wc.suspensionSpring; s.spring = 50000; wc.suspensionSpring = s` |
| `forwardFriction`, `sidewaysFriction` | rw `WheelFrictionCurve` | copies, as `suspensionSpring` |
| `maxSteerAngle`, `maxBrakeTorque`, `maxHandBrakeTorque` | rw number | a drivetrain's limits (70, 1500, 4000) |
| `driveTransform`, `enabled` | rw bool | `driveTransform`: the GameObject follows `getWorldPose()` |
| `isGrounded`, `rpm`, `sprungMass`, `suspensionCompression`, `attachedRigidbody`, `valid` | ro | `attachedRigidbody`: the body's GameObject, nil while no vehicle has it |
| `getGroundHit()` | method | a `WheelHit` (`point`, `normal`, `forwardDir`, `sidewaysDir`, `force`, `forwardSlip`, `sidewaysSlip`, `collider`) or nil |
| `getWorldPose()` | method | returns position, rotation of the drawn wheel |

`JointSpring(spring, damper, targetPosition)` and
`WheelFrictionCurve(extremumSlip, extremumValue, asymptoteSlip, asymptoteValue, stiffness)` make
the values (no arguments: Unity's defaults).

| VehicleDrivetrain member | Kind | Notes |
|---|---|---|
| `throttle`, `steer`, `brake`, `handBrake` | rw number | -1..1, -1..1 (positive right), 0..1, 0..1 |
| `setGear(n)` | method | the MANUAL gear (-1 reverse, 0 neutral) |
| `rpm`, `gear`, `speed` | ro | `speed`: m/s along the body's forward |
| `maxTorque`, `minRPM`, `maxRPM`, `shiftUpRPM`, `shiftDownRPM`, `clutchStrength`, `maxPitchRollAngle` | rw number | |
| `transmission` | rw `VehicleTransmissionMode` | `AUTO` or `MANUAL` |
| `enabled`, `valid` | rw / ro bool | |

```lua
-- rear-wheel drive on the arrow keys
local Car = {}

function Car:init()
    self.rear = { GameObject.find("Wheel Rear Left"):getWheelCollider(), GameObject.find("Wheel Rear Right"):getWheelCollider() }
    self.front = { GameObject.find("Wheel Front Left"):getWheelCollider(), GameObject.find("Wheel Front Right"):getWheelCollider() }
    RegisterEngineEvent(self, "onFixedUpdate")
end

function Car:onFixedUpdate()
    local throttle = (Input.isKeyPressed(Input.KEY_UP) and 1 or 0) - (Input.isKeyPressed(Input.KEY_DOWN) and 1 or 0)
    for _, wheel in ipairs(self.rear) do wheel.motorTorque = 400 * throttle end
    local steer = (Input.isKeyPressed(Input.KEY_RIGHT) and 1 or 0) - (Input.isKeyPressed(Input.KEY_LEFT) and 1 or 0)
    for _, wheel in ipairs(self.front) do wheel.steerAngle = 25 * steer end
end

return Car
```

### 4.15 Actions and Tweens

Action (EntityHandle): `start()`, `pause()`, `stop()`, `restart()` (stops a running or paused
action and starts it from the beginning, in the same update), `isRunning()`, `isPaused()`,
`isStopped()`, `getTimeCount()`, `getActionComponent()`; rw `target` (Entity),
`ownedTarget`, `speed` (scales the action's own time: 2 plays twice as fast, a negative speed
plays back to the start and holds there), `startOffset` (seconds of the action's own time each new
run starts at: `start()` from stopped, `restart()`; not a resume after `pause()`, not editor
previews), `randomStart` (each new run starts at a random point of one cycle, overriding
`startOffset`: copies of a looping tween or Animation stop moving in lockstep; the same every
playthrough), `weight`; `setTarget(gameObjectOrEntity)`. A child of an Animation keeps its own
offset across the Animation's loops; a Particle System's controller ignores both (its Start Delay
and Prewarm do that).
`stop()` also cancels a `start()` asked for earlier in the same frame.

Tween (Action): rw `duration`, `loop`, `pingPong` (forward and then back, in twice the
duration), `useUnscaledTime` (advances at time scale 0, default false: scaled like Unity), `curve` (an `AnimationCurve`: the ease when the function type is `EaseType.CURVE`, the value over the
normalized time 0-1); `setFunctionType(EaseType.*)`, `getTime()`, `getValue()`, `getTweenComponent()` (its `curve` too).
A non-looping tween stops on the update it reaches its end, after applying the end value.

| Tween | `setAction(...)` (pass every argument; C++ defaults do not apply) |
|---|---|
| `PositionTween` | `(startV3, endV3, duration, loop)` |
| `RotationTween` | `(startQuat, endQuat, duration, loop)`; `setSpinAction(startQuat, axisV3, angle, duration, loop)` turns by `angle` (any size, so full turns) around `axis` |
| `ScaleTween` | `(startV3, endV3, duration, loop)` |
| `ColorTween` | `(startV3, endV3, duration, loop)` or `(startV4, endV4, duration, loop)` |
| `AlphaTween` | `(startAlpha, endAlpha, duration, loop)`; rw `alphaTarget`: `AlphaTweenTarget.AUTO` (default: the target's enabled Canvas Group when it has one, else its colour alpha), `COLOR`, `CANVAS_GROUP` |

```lua
local tw = PositionTween(self.scene)                    -- new action entity
tw:setTarget(GameObject(self.scene, self.entity))
tw:setAction(Vector3(0, 0, 0), Vector3(200, 0, 0), 1.0, false)
tw:setFunctionType(EaseType.QUAD_OUT)
tw:start()
```

Audio actions (an action GameObject with an `AudioSourceComponent`) and Mixer Snapshot actions start
and stop with the Action API above (their sound follows; a standalone audio action stops itself when its
sound ends, so `onStop` fires). `GameObject:getAudioSnapshotComponent()` (nil without one) gives the
`AudioSnapshotComponent`: rw `snapshot` (a mixer snapshot name), `seconds`, `unscaled`, `revert` (back to
the previous snapshot on stop, while the mixer still shows this one), `revertSeconds` (-1: `seconds`).

Animation (Action): rw `loop`, `ownedActions`, `blendWeight`, `defaultFadeTime`;
`fadeIn(t)`, `fadeOut(t)`, `addActionFrame(...)`, `getActionFrameSize()`,
`getActionFrame(i)` (partial). Keyframe tracks: `TranslateTracks`, `RotateTracks`,
`ScaleTracks`, `MorphTracks` (all `KeyframeTracks`) with `setTimes`, `setValues`, `setEasings`,
`setEasing`; rw `loop` (starts over after the last key) and `relative` (position, rotation
and scale tracks: values are offsets from the target's pose when the track starts: position
plus value, rotation times value, scale times value; an anchored UI element moves by its
RectTransform position offset).
`LatticeTracks(scene, times, points, values)` (a `KeyframeTracks` too) keys lattice offsets:
`points` are flat indices (`i + rx*(j + ry*k)`), `values[key][n]` the offset of `points[n]`;
also `setPoints`. Its target needs a LatticeComponent; points it does not animate keep their
offsets (`relative` does not apply to it).

`Ease(EaseType.X)` / `Ease.linear(t)`, `Ease.easeInQuad(t)`, `Ease.easeOutQuad(t)`,
`Ease.easeInOutQuad(t)`, ... `Ease.easeOutBounce(t)` (static helpers, t in 0..1).

### 4.16 ParticleSystem

A GameObject with a Particle System (`ParticleSystem(scene)` makes one, as does origin/main's
`ParticleSystem(scene, true)`; a script property of
type ParticleSystem, or `object(ref, 'ParticleSystem')` in eval_lua). Methods: `play()`,
`pause()`, `stop([clear])` (true also removes the particles), `restart()`,
`emit(count [, {position, velocity, size, color, lifetime}])` (born at the system's next tick), `seek(t)` (restart and simulate to
t seconds), `step(ticks)`, `sendTrigger(name)` (the effect's Trigger sub-emitters named so),
`setFloat(name, v)` / `setVector3(name, v)` / `setColor(name, v)` and `getFloat` / `getVector3` /
`getColor` for the effect's exposed parameters (a set returns false for a name it does not expose),
`setInlineEffect(json)` / `getInlineEffect()`, `addCollisionPlane(gameObject)` /
`clearCollisionPlanes()`. rw: `enabled`, `playOnAwake`, `playbackSpeed`, `seed` (0: a new seed
at every play), `effect` (a .particles path; "" plays the inline effect), `useUnscaledTime` (the
GameObject's own: it ticks with the unscaled frame time and plays at `Engine.timeScale` 0, a pause
menu or UI particles; the effect's `ps.main.useUnscaledTime` does the same for every system playing
it). ro: `isPlaying`, `isPaused`, `isEmitting`, `particleCount` (with its sub-emitter children), `time`.

Events, one batch per frame on the main thread after the simulation (plain tables, 1-based):
`onCollision(fn)` (position, normal, velocity, particleId, killed; at most the Collision
module's maxCollisionEvents per tick), `onParticleDeath(fn)` (position, velocity, particleId),
`onSubEmit(fn)` (position, entry, count, trigger: "birth", "death", "collision" or "trigger").

```lua
local ps = ParticleSystem(scene)
ps.effect = "fx/sparks.particles"
ps:play()
ps:onCollision(function(events)
    print(#events .. " hits, first at " .. events[1].position.y)
end)
```

Pixel particles (S49): `ps.pixelArt` is the Pixel Art module's view (`snap`, `pixelSizes`,
`integerSize`, `fade` (`ParticleFade.Dither` / `Cutout` / `Alpha`), `ditherSize`, `holdFrameRate`,
`secondaryOffset`, `wobbleAmplitude`, `flickerBelow`, ...); `ps.renderer.renderMode =
ParticleSystemRenderMode.Pixel` with `ps.renderer.pixelShape` (`ParticlePixelShape.Dot` ... `Glow`).
A module's colour (`ps.colorOverLifetime.color`, `ps.main.startColor`) is a live
`ParticleSystemGradient`: it reads as a MinMaxGradient, and `:setRamp(palettePath, rampName[,
steps])` makes it a Palette Ramp of that system (a MinMaxGradient value has `setRamp` too, and rw
`ramp`, `rampSteps`, `rampReverse`, `rampBias`). rw `ps.simulationMode` (`ParticleSimulationMode.Simulated`
/ `Analytic`; a change restarts the system); `ps:getAnalyticParticle(slot, time)` is the CPU twin of an
Analytic particle (`alive`, `index`, `age`, `life`, `position`, `velocity`, `rotation`, `size`,
`color`, `rampStep`; nil for a Simulated system). An Analytic system raises no `onParticleDeath`,
`onCollision` or sub-emitter events (adding a listener warns `analytic_no_events`).

```lua
local ps = ParticleSystem(scene)
ps.renderer.renderMode = ParticleSystemRenderMode.Pixel
ps.renderer.pixelShape = ParticlePixelShape.Disc
ps.pixelArt.fade = ParticleFade.Dither
ps.colorOverLifetime.color:setRamp("palettes/fx.palette", "fire")
```

Deprecated (the old Action API, kept for old scripts: they edit the inline effect and warn
once): rw `maxParticles`, `rate`, `maxPerUpdate`, `emitter`, `loop`, `localSpace`,
`emitterShape` (`ParticleEmitterShape.*`), `running`, `target` (the system's own GameObject: it
lives on the old target now), `speed` (= `playbackSpeed`); `isRunning()`, `isStopped()`,
`getTimeCount()` (= `time`); `start()`, `reset()`, `setTarget(go)`,
`addBurst(time, count)` / `addBurst(time, minCount, maxCount)`, `setBursts(...)`,
`clearBursts()`, `setLifeInitializer(min [, max])`, `setPositionInitializer(minV3 [, maxV3])`,
`setSpherePositionInitializer(...)`, `setHemispherePositionInitializer(...)`,
`setCirclePositionInitializer(...)`, `setConePositionInitializer(...)`,
`setVelocityInitializer(...)`, `setAccelerationInitializer(...)`, `setColorInitializer(...)`,
`addColorGradientStop(...)`, `setColorGradient(...)`, `clearColorGradient()`,
`setAlphaInitializer(...)`, `setSizeInitializer(...)`, `setSpriteIntializer(...)`,
`setRotationInitializer(...)`, `setScaleInitializer(...)` and
`set*Modifier(fromTime, toTime, from, to [, EaseType])` for Position/Velocity/Acceleration/
Color/Alpha/Size/Sprite/Rotation/Scale. Component: `getParticleSystemComponent()` (the old misspelt `getParticlesomponent()` still works,
deprecated). The old Action's `isPaused()` method is the property `isPaused` now: write
`ps.isPaused` (calling it fails). More: jasper://docs/particles.

### 4.16.1 VisualEffect (EntityHandle)

A GameObject's Visual Effect (a `.vfx`: a timeline of layers; GameObject > Effects > Visual
Effect): `gameObject:getVisualEffect()` (nil without one) or `VisualEffect(scene, entity)` (adds
one). Methods: `play()` (a new seed each play with Auto Random Seed), `pause()`, `stop()`,
`seek(t)` (fires no marker), `setFloat(name, v)` / `setColor(name, Vector4)` /
`setGradient(name, Gradient)` for the effect's exposed parameters, `setPathEndpoints(path, from,
to)` (the path lands on two world points), `setPath(path, splineGameObject)`, `clearPath(path)`
(each returns false and warns for a name the effect lacks), `onFinished(fn)` and `onMarker(name,
fn)` (once per forward crossing). rw: `effect`, `time` (a write seeks), `speed`, `loop`
(`VisualEffectLoop.Asset` / `On` / `Off`). ro: `duration`, `isPlaying`.

`VisualEffect.spawn(asset [, options])` plays one with no GameObject and returns a
`VisualEffectHandle` (`stop()`, ro `isPlaying`, `time`). Options: `position`, `rotation`, `scale`,
`parent` (follows it and ends with it), `from` / `to` (the first path's ends, or `path`'s), `seed`,
`overrides` (`{name = value}`), `exemptFromHitStop`, `scene`. Recycled per asset; freed when it
ends or its scene unloads. `VisualEffect.reduceFlashing` (0 to 1) scales every flash.

```lua
local fx = self.gameObject:getVisualEffect()
fx:setFloat("power", 1.5)
fx:onMarker("impact", function(name) print("hit at " .. name) end)
fx:play()
local h = VisualEffect.spawn("Effects/blast.vfx", {position = Vector3(0, 1, 0), scale = 1.5})
```

### 4.17 FluidSimulation (GameObject)

Pavel Dobryakov's WebGL fluid (GameObject > Effects > Fluid Simulation): a GPU stable-fluids
solve with his look (shading, bloom, sunrays) drawn into a texture. `FluidSimulation(scene)`
makes one; `output` (`FluidOutput.*`) says where it goes: `SCREEN` (over the main camera),
`MATERIAL` (the entity's Sprite/Image/Mesh texture), `TEXTURE` (only the `fluid|<entity>`
texture link and `getTexture()`). Positions are fluid coordinates: (0,0) bottom-left, (1,1)
top-right. Full guide (presets, costs, deterministic runs, MCP): `jasper://docs/fluid`.

rw (the component's fields, Pavel's defaults): `enabled`, `output`, `interactive` (pointer drags
splat), `aspectRatio` (0 auto); solver `simResolution` (128), `dyeResolution` (1024),
`densityDissipation` (1), `velocityDissipation` (0.2), `pressure` (0.8), `pressureIterations`
(20), `curl` (30), `gradientScale` (1); clock `simulationRate` (60 steps/s), `maxSubsteps` (4),
`timeScale`, `paused`; splats `splatRadius` (0.25), `splatForce` (6000), `colorful`,
`colorUpdateSpeed`, `splatsOnStart`, `randomSplatCount` (0: random 5-24), `seed` (0: new each
start; set one for repeatable runs); look `shading`, `backColor` (Vector3, or
`setBackColor(r, g, b)`), `transparent` (alpha = max(r, g, b)), `bloom`, `bloomIterations`,
`bloomResolution`, `bloomIntensity`, `bloomThreshold`, `bloomSoftKnee`, `sunrays`,
`sunraysResolution`, `sunraysWeight`. ro `preset` (the matching preset id, `""` when custom).
Setters log an error and keep the old value for NaN/infinite or negative numbers (and 0 for
resolutions, `simulationRate`, `maxSubsteps`, `splatRadius`).

| Method | Meaning |
|---|---|
| `splat(x, y, dx, dy, r, g, b)` | a splat at the next step (also while paused): velocity in Pavel's force units (a pointer delta x `splatForce`), HDR colour (his pointer colours ~0.15) |
| `splat(posV2, velV2, colorV3 [, radius])` | the same with vectors; `radius` in `splatRadius` units (0: the component's) |
| `randomSplats([count])` | a seeded random burst (none/0: 5-24 splats) |
| `step([n])` | queues `n` (1) fixed steps for the next frame, also while paused (deterministic stepping) |
| `reset()` | restarts at the next frame: zero fields, the seed, the start burst |
| `applyPreset(id)` / `getPreset()` | `"default"`, `"mobile"`, `"smoke"`, `"ink"`, `"calm-water"`, `"psychedelic"`; sets the solver and look fields only (false: unknown id) |
| `FluidSimulation.getPresetIds()` | static: the preset ids, in order |
| `getStats()` | `FluidStats`: `steps`, `time`, `splats`, `simWidth`, `simHeight`, `dyeWidth`, `dyeHeight`, `gpuBytes`, `passesLastFrame`, `seed`, `shadingActive`, `bloomActive`, `sunraysActive`, `manualFiltering`, `compactFormats` (the device fallbacks in use), `outputWidth`, `outputHeight`, `targetFailures` (bloom or sunrays targets the device could not make: that feature is off, `getError()` says why), `drawn` (the last frame drew the output) |
| `getTexture()` | the output `Texture` (RGBA8) |
| `getFluidSimulationComponent()` | the raw component (no validation) |

```lua
function Fluid:init()
    self.fluid = FluidSimulation(self.scene)   -- keep it: the wrapper owns the entity
    self.fluid.output = FluidOutput.SCREEN
    self.fluid.transparent = true
    self.fluid:applyPreset("ink")
    self.fluid.seed = 42
    RegisterEngineEvent(self, "onUpdate")
end

function Fluid:onUpdate()
    if Input.isKeyPressed(Input.KEY_SPACE) then
        self.fluid:splat(0.5, 0.2, 0, 800, 0.1, 0.4, 1.0)   -- while held: an upward blue jet
    end
end
```

### 4.17.1 VideoPlayer (EntityHandle)

Unity's VideoPlayer (Add Component > Video > Video Player; jasper://docs/video).
`self.gameObject:getVideoPlayer()` (nil without one; `hasVideoPlayer()`), `VideoPlayer(scene)`
makes a GameObject with one.

- Settings (read/write): `enabled`, `source` (`VideoPlayerSource.*`), `clip` (asset path), `url`
  (`https://...`, `data://...`, absolute or asset path), `playOnAwake`, `waitForFirstFrame`,
  `isLooping`, `skipOnDrop`, `playbackSpeed` (0.0625..16), `timeUpdateMode`
  (`VideoTimeUpdateMode.*`), `renderMode` (`VideoRenderMode.*`), `targetCamera` (a GameObject or
  nil: the main camera), `targetCameraAlpha`, `aspectRatio` (`VideoAspectRatio.*`),
  `targetMaterialRenderer` (GameObject or nil: this one), `targetMaterialProperty`
  (`"baseColorTexture"`, a shader `@texture` uniform), `targetSubmesh` (-1 all),
  `renderTextureWidth`/`renderTextureHeight` (0: the video's), `audioOutputMode`
  (`VideoAudioOutputMode.*`), `directVolume`, `directMute`, `targetAudioSource`.
- `time` (seconds; setting it seeks), `frame` (setting it seeks), read only: `canSetTime`,
  `frameCount`, `frameRate`, `length`, `width`, `height`, `isPrepared`, `isPlaying`, `isPaused`,
  `prepareProgress` (0..1), `texture` (a `Texture`, nil before prepared), `backend`, `videoCodec`,
  `audioCodec`, `error`.
- `prepare()`, `play()`, `pause()`, `stop()`, `stepForward()`, `getFramebuffer()`
  (`image:setTexture(vp:getFramebuffer())`), `VideoPlayer.canPlay(pathOrUrl)` ("probably", "maybe",
  ""), `VideoPlayer.clearCache([url])`, `getVideoPlayerComponent()` (the raw fields).
- Events (function properties, called with the player): `onPrepareCompleted`, `onStarted`,
  `onLoopPointReached`, `onErrorReceived(player, message)`, `onSeekCompleted`,
  `onFrameReady(player, frameIndex)`.

### 4.18 Other wrappers (partial)

- `Points`: `addPoint(...)`, `updatePoint(i, ...)`, `removePoint(i)`, `clearPoints()`,
  `getNumPoints()`, `setTexture(path)`, rw `maxPoints`, `enabled`. `getPoint(i)` (0-based) gives a
  copy (`PointData`: rw `position`, `color`, `size`, `rotation`, `textureRect`, `visible`): a change
  goes back with `updatePoint(i, point)`; `PointData()` makes one for `addPoint`.
  `addSpriteFrame([id,] [name,] rect)` takes the rect in UV units (0..1), not pixels as
  `Sprite:addFrame` does; a rect outside them logs one warning per Points.
- `LineRenderer` (Unity's LineRenderer, jasper://docs/lines-trails): the polyline:
  rw `positionCount` (growing repeats the last point), `setPosition(index, V3)` /
  `getPosition(index)` (**0-based** like Unity; out of range is an error naming the count;
  `setPosition(x, y[, z])` with numbers still moves the GameObject), `setPositions(table)`,
  `getPositions()`, rw `loop`, `useWorldSpace`; the width: rw `widthMultiplier` (0 = the 1-pixel
  hairline), `startWidth`, `endWidth` (set one: the curve becomes linear between them, multiplier
  1), `widthCurve` (an `AnimationCurve` copy: edit it, assign it back), `widthUnit`
  (`LineWidthUnit.*`); rw `colorGradient` (a `Gradient` copy), `startColor`, `endColor` (sRGB
  Vector4, the gradient's ends), `numCornerVertices`, `numCapVertices` (0..90), `alignment`
  (`LineAlignment.*`), `textureMode` (`LineTextureMode.*`), `textureScale` (Vector2), `texture`
  (path: the built-in shader's base map), `sortPriority`, `mode` (`LineRendererMode.*`: the
  polyline API switches to `Polyline`, the segment API to `Segments`). The segments (debug lines):
  `addLine(aV3, bV3 [, colorV4 [, colorB]])`, `updateLine(i, ...)`, `removeLine(i)`,
  `clearLines()`, `getNumLines()`, rw `maxLines`, `enabled`; the shader methods as Points.
- `TrailRenderer` (Unity's TrailRenderer; `TrailRenderer(scene)` makes a GameObject with one,
  `object:addTrailRenderer()` adds one to a GameObject (AddComponent; its own when it has one),
  `object:getTrailRenderer()` is nil without one, `object:hasTrailRenderer()`): rw `time`,
  `minVertexDistance`, `emitting`, `autodestruct`, `enabled`, the width and colour properties
  of LineRenderer (`widthMultiplier`, `startWidth`, `endWidth`, `widthCurve`, `widthUnit`,
  `colorGradient`, `startColor`, `endColor`, `numCornerVertices`, `numCapVertices`, `alignment`,
  `textureMode`, `textureScale`, `texture`, `sortPriority`: curve and gradient run from the head,
  0, to the tail, 1); `clear()` (after a teleport); ro `positionCount`; `getPosition(i)`,
  `setPosition(i, V3)` (0-based, the oldest first; the live head is not one), `getPositions()`,
  `addPosition(V3)`, `addPositions(table)`; the shader methods (`customShader`,
  `setShaderParam`, `setShaderTexture`, `setShaderFeature`, `blendMode`, ...).
- `Polygon` (UI): `addVertex(x, y)` / `(Vector3)`, rw `color`, `alpha`, `flipY`;
  `setColor(r,g,b[,a])`, `setTexture(path)`.
- `MeshPolygon`: `addVertex(...)`, ro `width`, `height`, rw `flipY`.
- `LayoutGroup` (RectTransform): rw `type` (`LayoutGroupType.*`), `useAllWrapSpace`,
  `wrapCellWidth`, `wrapCellHeight`; ro `contentWidth`, `contentHeight`; `resize()`.
- `ShadowCaster2D`: rw `shape` (`ShadowCaster2DShape.AUTO_QUAD` / `POLYGON`), `closed`,
  `enabled`; `addVertex(x, y)`, `clearVertices()`, `getVertexCount()`.
- `CapsuleShadowCaster` (capsule shadows, `jasper://docs/lighting`): rw `enabled`, `castShadows`
  (`CapsuleCastShadows.ON` / `CAPSULES_ONLY`); ro `capsuleCount`; `addCapsule(bone, radius, length)`
  (its index, -1 past 8), `removeCapsule(i)`, `clearCapsules()`, `get/setCapsuleBone(i)`,
  `get/setCapsuleRadius(i)`, `get/setCapsuleLength(i)`, `get/setCapsuleOffset(i)`,
  `get/setCapsuleDirection(i)` (`CapsuleDirection.X_AXIS/Y_AXIS/Z_AXIS`), `fitToSkeleton()` (false:
  no humanoid bones under the GameObject).
- `Fog`: rw `type` (`FogType.*`), `color`, `density`, `linearStart`, `linearEnd`. Height fog
  (`type = FogType.HEIGHT`, see `jasper://docs/atmosphere`): rw `colorMode` (`FogColorMode.*`),
  `attenuationDistance`, `baseHeight`, `maximumHeight`, `startDistance`, `maxFogDistance`,
  `maxOpacity`, `directionalInscattering`, `anisotropy`, `skyFill`, `skyFillAngle`; colour mode
  `FogColorMode.LIT`: rw `albedo`, `ambientMultiplier`, `emissive`; volumetric
  fog: rw `volumetric`, `volumetricDistance`, `lightShafts`, `noiseIntensity`, `noiseScale`,
  `wind` (Vector3, also `setWind(x, y, z)`), `qualityOverride` (`AtmosphereQualityOverride.*`);
  `applyPreset(id)` ("morning_haze", "ground_mist", "mountain_valley", "horizon_haze", "night";
  false for an unknown id: it writes the Fog's own fields; Fog Profiles are the shared looks).
  Colours are sRGB here, linear in the component.
  Fog Profile: rw `profile` (a `FogProfile`, a `.fogprofile` path or `builtin:<id>`, nil for none;
  set in Play it applies at once, is never saved and cancels a blend), `blendTo(profile|nil,
  seconds)` (cross-fades over game time from the current mix; nil returns to the Fog's own fields;
  at the end the profile is the runtime one), ro `blending`, `getResolved(field)` (the value the
  main camera sees: own field, profile, blend, Fog Zones and script writes). In Play a write to a
  look field goes above the profile and the zones, so it always shows; `clearOverride(field)`,
  `clearOverrides()` remove those writes, and Stop drops them.
- `FogProfile` (a shared fog look, `jasper://docs/atmosphere`): `FogProfile.load(path)` (nil when
  the file does not read), `FogProfile.builtin(id)` ("morning_haze", "ground_mist",
  "mountain_valley", "horizon_haze", "night", "bright_haze", "murky", "infernal", "toxic"); ro
  `key`, `name`, `description`, `readOnly`; `get(field)` (nil when not set), `isSet(field)`,
  `clone()` (a mutable copy for this run, never written to a file); a clone's `set(field, value)`,
  `clear(field)`. Loaded and built-in profiles are read-only (every Fog using one shares it).
- `FogZone` (GameObject, `FogZone(scene)`): rw `shape` (`FogZoneShape.*`), `size` (Vector3, before
  the Transform's scale; also `setSize(x, y, z)`), `blendDistance` (0: a hard switch), `priority`,
  `weight`, `profile` (as Fog's); ro `currentWeight` (at the main camera). Its profile's fields
  blend over the scene's fog as the camera comes in.
- `PostProcessingVolume` (GameObject, `PostProcessingVolume(scene)`, `jasper://docs/post-processing`):
  rw `shape` (`PostProcessingVolumeShape.GLOBAL` everywhere, `BOX`, `SPHERE`), `size` (Vector3,
  before the Transform's scale; also `setSize(x, y, z)`), `blendDistance` (metres, 0: a hard
  switch), `priority`, `weight` (0..1: tween it to fade a volume), `profile` (a `.postprofile` path,
  nil for none); ro `currentWeight` (at the main camera, 0 without a readable profile). The
  profile's ticked fields blend over `scene.postProcessing` (a ticked effect switch or strength turns
  the effect on in the scene, at its neutral outside the volume); `scene.resolvedPostProcessing` is what the renderer's
  last frame used (read-only copy).

```lua
local night = FogProfile.builtin("night")
local fog = GameObject.findObjectOfType("Fog")
fog:blendTo(night, 8.0)            -- eight seconds of game time
local mine = night:clone()
mine:set("emissive", Vector3(0.6, 1.4, 0.0))
fog.profile = mine                 -- runtime only
```
- `LocalVolumetricFog` (GameObject, `LocalVolumetricFog(scene)`): rw `shape`
  (`FogVolumeShape.*`), `size` (Vector3, before the Transform's scale; also `setSize(x, y, z)`),
  `attenuationDistance`, `albedo` (also `setAlbedo(r, g, b)`), `blendDistance`, `falloff`
  (`FogVolumeFalloff.*`), `noiseIntensity`, `noiseScale`, `scrollSpeed`. Shows only through a
  height fog's volumetric fog.
- `VolumetricClouds` (`VolumetricClouds(scene)`; a scene draws its first): rw `preset`
  (`CloudsPreset.*`: setting it applies the look), `rendering` (`CloudsRendering.*`), `coverage`,
  `density`, `shapeScale`, `shapeFactor`, `erosionFactor`, `erosionScale`, `bottomAltitude`,
  `altitudeRange`, `earthCurvature`, `windDirection`, `windSpeed`, `weatherMap` (image path, ""
  for the built-in map), `weatherMapScale`, `sunLightDimmer`, `ambientLightDimmer`,
  `maxDistance`, `qualityOverride`.
- `Light`: also rw `volumetricIntensity` (point and spot lights in the volumetric fog: 1, 2 or 4 by quality).
- `Skybox`: `setTextures(positiveX, negativeX, positiveY, negativeY, positiveZ, negativeZ)` (six
  images in the Inspector's slot order Positive X ... Negative Z; `+Z` is the front, `+X` the right,
  `+Y` up: not the front-first order of `Texture:setCubePaths` and `setShaderCubeTexture`),
  `setTexture(path)` (one image holding the six faces),
  `setTexturePositiveX(path)` ... `setTextureNegativeZ(path)` (one face), rw `color`, `alpha`, `rotation`,
  `visible` (false: no sky drawn nor captured by reflection probes, its lighting kept; also
  `setVisible(bool)`; an inactive sky entity draws none either).
- `Texture` (`Texture(path)`, or a component's): `setCubePaths(front, back, left, right, up, down)`
  (six faces: +Z, -Z, -X, +X, +Y, -Y), `setCubePath(index, path)` (one face: 0 +X, 1 -X, 2 +Y,
  3 -Y, 4 +Z, 5 -Z, the Inspector's Positive X ... Negative Z), `load()`, ro `width`, `height` (the source's size:
  layout never changes when Max Size, the texture quality or the budget shrink the GPU image),
  `getStoredWidth()`, `getStoredHeight()` (what the GPU holds), `isCompressed()`,
  `getGpuFormat()` (`"BC7"`, `"ASTC_6x6"`, `"RGBA8"`...), `getData()` (the pixels: empty, with a
  warning once, for a GPU-compressed texture; set Read/Write in its import settings, or reference
  it from a CPU slot such as a terrain height map); ro `ready` (its GPU texture exists). A mesh
  given a texture keeps drawing its old one until the new one is ready. To swap without that
  frame, preload: keep `local t = Texture(path); t:load()` for the scene, and swap once
  `t.ready` (the first draw of it, or `t:getRender()`, makes the GPU texture).
- Texture pixels (Unity's `new Texture2D(w, h)`, `SetPixel(s)`, `GetPixel(s)`, `Apply`):
  `Texture.create(width, height [, id])` (RGBA8, transparent black; an id already in use errors),
  `setPixel(x, y, color)` or `(x, y, r, g, b [, a])`, `getPixel(x, y)` -> `Vector4`,
  `getPixelRGBA(x, y)` -> 4 numbers (no garbage), `setPixels(x, y, w, h, values)` and
  `getPixels(x, y, w, h [, out])` (flat r, g, b, a a texel, rows bottom-up; the rectangle must be
  inside), `fillRect(x, y, w, h, color)` (clipped), `apply()`, ro `writable`. (0, 0) is the
  bottom-left texel; a single pixel outside wraps or clamps by `wrapU`/`wrapV`. Values 0..1 are the
  stored bytes, no colour conversion: on a colour texture 0.5 shows as a PNG's 128 does (sRGB);
  `Color.sRGBToLinear` converts. Writes stay on the CPU until `apply()`, which uploads the whole
  image once before the next draw; a written texture has no mips. A file texture needs Read/Write
  and an uncompressed RGBA8 import; the errors name the fix. Show one with `sprite:setTexture(t)`,
  `image:setTexture(t)` or a material field; a file texture keeps its identity there only when its
  pixels are loaded Read/Write first (`t:load()`), else the Sprite shows the file's
  alpha-border-fixed copy and `apply()` warns. To write what a Sprite or Image already shows (a
  file set in the editor), take it with `sprite:getTexture()` / `image:getTexture()`: that copy is
  shared by every Sprite showing the file (a write shows on all of them), and its reads give the
  border-fixed colours (RGB under alpha 0 changed). Memory: w*h*4 bytes on the CPU while it is held,
  twice that on the GPU after the first `apply()`.
- `Terrain`, `ReflectionProbe`, `Mirror`, `Bone`: editor-configured; see bindings. A Terrain's painted layers (`TerrainSurfaceLayer`) also have `hexTiling` (anti-repetition of the flat projection) and `hexRotation` (0..1).
- `Terrain` queries the surface at world X, Z (`getHeightAt`, `getNormalAt`, `isHoleAt`, `contains`, `raycast`) and, with Allow Runtime Edits on, edits it (`applyOps` with `edit_terrain`'s op tables, `getHeights`, `setHeights`): `docs/scripting/terrain.md`.
- `ObjectRender.getLivePipelineCount()` (static, diagnostics): the render pipelines objects
  made and did not destroy yet (a leak check: the count before creating objects and after
  destroying them, once their loads settled).

### 4.19 HTML/CSS documents: UIDocument, UIElement, UIEvent, data models

Full guide: `jasper://docs/html-ui` ("Scripting"). Browser names and semantics.

- `UIDocument` (GameObject; `UIDocument(scene)` adds the component, `UIDocument(scene, entity)`):
  rw `filename`, `title`, `visible`, `sortOrder`, `updateMode` (`UIDocumentUpdateMode.UNSCALED_TIME`/`GAME_TIME`/`UNSCALED_PAUSABLE`:
  the clock of its animations, applied at once); ro `loaded`, `body`, `documentElement` (the
  `<html>`); `getDiagnostics()` (what the engine does not draw like a browser: a list of
  `{severity, code, name, message, suggestion, file, line, column, text}`),
  `setColorScheme("dark"|"light")`, `setReducedMotion(b)` (the `prefers-*` media queries);
  `addStyleSheet(css[, name])`, `addStyleSheetFile(path)` (`.html` documents: CSS cascading after
  the document's own sheets, kept over reloads; returns a `UIStyleSheet`: rw `enabled`, ro `name`,
  `valid`, `remove()`; its rules' source is `injected:<name>:<line>`);
  `setWorldAnchor(element, gameObjectOrVector3[, offset[, camera]][, options])` or `(element, target,
  options)` (the element's `left` and `top` follow the point through the camera each frame, hidden
  behind it; options `{offscreen = "hide"|"clamp", margin, maxDistance, occlusion, occlusionLayers,
  offset, camera}` clamp it to the screen's edge and give it `data-offscreen`, `data-occluded`,
  `data-in-range`, `--anchor-angle`, `--anchor-distance`: `jasper://docs/html-ui`, "Elements over
  GameObjects"), `getWorldAnchorState(element)` (`{onscreen, offscreen, clamped, hidden, occluded,
  inRange, angle, distance, x, y}` or nil), `clearWorldAnchor(element)`, ro `worldAnchorCount`;
  `load(file)`,
  `reload([{mode = "patch"|"rebuild"}])`, `show()`, `hide()`, `getElementById(id)`, `querySelector(sel)`,
  `querySelectorAll(sel)`, `createElement(tag)`, `createTextNode(text)`,
  `addEventListener(type, fn[, capture|{capture=, once=, passive=}])`, `removeEventListener(...)`,
  `createDataModel(name, table)` (returns the model proxy), `getDataModel(name)`,
  `removeDataModel(name)`, `getTargetTexture()` (TEXTURE mode: a `Framebuffer`, else nil),
  `getUIDocumentComponent()` (rw `filename`, `sortOrder`, `enabled`, `interactive`,
  `renderMode` (`UIDocumentRenderMode.SCREEN`/`TEXTURE`/`WORLD`, applied at the next load: set
  `needReload = true`), `textureWidth`, `textureHeight`, `inputSurface`, `pixelRatio`,
  `updateMode`, `pixelsPerUnit`, `billboard` (WORLD mode's quad),
  `msaaSamples` (TEXTURE mode: 0 = the scene's, 1, 2, 4, 8; next frame), `needReload`; ro `loaded`; events `onLoad`, `onUnload`); events `onLoad`, `onUnload`,
  `onReload` (after an in-place patch, with the report); ro `lastReloadReport` (`{mode, file,
  kept, updated, inserted, removed, replaced, runtimeKept, scriptsRerun, fallbackReason, ms,
  causes}`, nil before a reload); `tooltip` (`visible`, `source`, `element`, `text`,
  `show(el)`, `hide()`, `configure{enabled, delay, hopWindow}`); static
  `UIDocument.markdownToHtml(text)`;
  static `UIDocument.setDebuggerVisible(b)`, `isDebuggerVisible()`, `getLiveLuaRefCount()`.
  Getters load a document that is due, so `init` can query elements.
- Prewarm (made before they show; `jasper://docs/html-ui` "Prewarming text"): `doc:prewarm([{images =
  false}])` (the glyphs of every text, `display: none` parts too, and of `data-warm` attributes, and
  the document's images), `HtmlUI.prewarmText{family, size, weight, style, effect, text}` and
  `HtmlUI.prewarmImage(path or {paths})` (paths as in CSS: an asset path, `#xywh=` or `#sprite=`
  regions too) return a `UIPrewarm`: ro `done`, `progress` (0..1), rw `onDone` (a function, called
  once on the main thread when done; the next frame when already done). Prewarmed images stay
  cached while the `UIPrewarm` lives, then within the image cache's budget. rw
  `HtmlUI.prewarmBudgetMs` (main-thread ms a frame for placing glyphs, default 2).
  `HtmlUI.releaseImage(path)` frees an image file's decoded texture now (every region of it; a
  scene's documents otherwise keep each image they drew until the scene ends) and returns how
  many textures went; an element still showing it decodes it again.
- `<particle-system>` elements (`jasper://docs/html-ui`): `el:play()`, `el:pause()`, `el:stop()`,
  `el:isPlaying()`, `el:clear()` (its live particles go), `el:getParticleSystem()` (the
  `ParticleSystem` of its hidden entity: every particle API works; `nil` before the element's first
  update or when its `src` failed; play/pause/stop before that are queued); event `complete`. Text effects:
  `el.style.textEffect = "wave(0.15em 1.5s)"`, `el:restartTextEffect()`, event `texteffectend`.
- `UIElement` (weak handle; `nil` when a query finds nothing; any use but `isValid()` of a
  dead one raises): rw `id`, `className`, `textContent`, `innerHTML`, `outerHTML` (HTML in an
  `.html` document), `value`, `checked`, `disabled`, `scrollTop`, `scrollLeft`, `scrollVelocity`
  (Vector2 px/s: the drag scroll's inertia or pan, set to fling); ro `tagName`
  (`DIV` in an `.html` document, as in the DOM; lower case in `.rml`), `localName`, `content`
  (a `<template>`'s fragment), `parentElement`, `children`,
  `firstElementChild`, `lastElementChild`, `nextElementSibling`, `previousElementSibling`,
  `childElementCount`, `scrollWidth`, `scrollHeight`, `clientWidth`, `clientHeight`,
  `offsetWidth`, `offsetHeight`, `offsetLeft`, `offsetTop`, `classList`, `style`, `dataset`;
  methods `getAttribute`, `setAttribute`, `hasAttribute`, `removeAttribute`, `getAttributes`,
  `querySelector`, `querySelectorAll`, `closest`, `matches`, `contains`, `appendChild`,
  `insertBefore`, `removeChild`, `replaceChild`, `remove`, `cloneNode([deep])`, `focus`,
  `blur`, `click`, `insertAdjacentHTML(position, html)`, `show()`, `showModal()`,
  `close([returnValue])` (a `<dialog>`), `scrollIntoView`, `scrollTo`, `scrollBy`, `stopScrolling`,
  `getBoundingClientRect` (UIRect),
  `addEventListener`, `removeEventListener`, `dispatchEvent(type[, detail[, bubbles]])`.
  `<lottie>` elements also: `play()`, `pause()`, `stop()`, `seek(seconds)`, `setFrame(f)`,
  `setSpeed(s)`, `setDirection(1|-1)`, `setLoop(b)`, `setLoopCount(n)`,
  `setSegment(from, to)`, `setMarker(name)`, `isPlaying()`, `getCurrentFrame()`,
  `getTotalFrames()`, `getDuration()` (events `load`, `error`, `play`, `pause`, `loop`,
  `complete`).
  `<img>` elements also: `setTexture(framebuffer|nil)` (a camera's target shown live in place of
  `src`, e.g. `img:setTexture(camera:getFramebuffer())`; nil: `src` again; `jasper://docs/html-ui`).
  Every element: `setMarkdown(text)`, `setTooltip(textOrElementOrFunction[, {placement, delay,
  arrow, interactive}])`, `clearTooltip()`; ro `itemsView` (a `<list-view>`, `<grid-view>`,
  `<tree-view>` or `<table-view>`'s `UIItemsView`, else nil).
- `UIItemsView` (1-based indices): ro `element`, `kind`, `count`; rw `activeIndex`;
  `setProvider{count, bind = fn(row, i), unbind, key = fn(i), height = fn(i), children =
  fn(key) (nil: the roots), hasChildren = fn(key)}`, `clearProvider()`, `setCount(n)`, `refresh()`,
  `refreshItems{...}`, `scrollToIndex(i[, "start"|"center"|"end"|"nearest"])`,
  `getVisibleRange()` (first, last), `setSelection{...}`, `getSelection()`,
  `getSelectedKeys()`, `activate(i)`, `keyOf(i)`, `indexOfKey(key)`, `getRow(i)`,
  `indexOf(el)`, `expand(key)`, `collapse(key)`, `toggle(key)`, `isExpanded(key)`,
  `getNode(i)` (`{key, depth, expanded, hasChildren, parent}`), `getColumns()`,
  `setColumnWidth(key, w)`, `sortBy(key[, "asc"|"desc"])`, `getState()`. Events on the view:
  `select` (`detail = {indices, keys}`), `activate`, `expand`, `collapse` (`detail = {index,
  key}`), `sort` (`key`, `direction`), `columnresize`.
- `UIDataTransfer` (`event.dataTransfer` of the drag events, valid until `dragend`):
  `setData(type, value)` (any Lua value), `getData(type)`, ro `types`, `clearData([type])`,
  rw `effectAllowed`, `dropEffect`, `setDragImage(elOrNil[, x, y])`, `isValid()`. `UIDrag`:
  `begin(el[, {data = {type = value}, effectAllowed}])`, `over(el)`, `drop(el)`, `cancel()`,
  `isActive()`, `getDataTransfer()`.
- `classList:add(...)`, `remove(...)`, `toggle(name[, force])`, `contains(name)`;
  `style.fontSize` / `style["font-size"]` (computed value; assign the inline style, `""`/nil
  removes; standard CSS values in an `.html` document), `style.cssText`;
  `dataset.userName` (`data-user-name`). `el.style`, `el.classList` and `el.dataset` give the
  same object at every read of an element, so `el.style.opacity = v` each frame makes no
  garbage. `el:setStyleProperty(name, value)` (-> false when refused) and
  `el:removeStyleProperty(name)` take RCSS property names and values as they are: no camelCase
  and none of the CSS rewrites `style` applies.
- A document's own `<script type="text/lua">` (inline or `src`) runs while playing after every
  load and reload of the document, with `document` (its `UIDocument`) and `anime` bound and its
  own environment (set globals through `_G`).
- `UIEvent` (valid while the listener runs): `type`, `target`, `currentTarget`, `eventPhase`,
  `key`, `code`, `keyCode`, `["repeat"]`, `ctrlKey`, `shiftKey`, `altKey`, `metaKey`,
  `clientX`, `clientY`, `button` (0 left, 1 middle, 2 right), `deltaX`, `deltaY`, `data`,
  `detail`, `defaultPrevented`, `dataTransfer`, `dropIndex`, `dropPosition` (drag events
  over a virtual view: `"before"`, `"after"`, `"on"`); `stopPropagation()`, `stopImmediatePropagation()`,
  `preventDefault()`.
- Data model proxy: fields read/write the model (`model.gold = 1`, `model.items[1].name`,
  `table.insert(model.items, t)`); top-level keys fixed; methods `onChange(name, fn)`,
  `removeOnChange(id)`, `dirty(name)`, `dirtyAll()`, `get(path)`, `set(path, v)`,
  `getName()`, `isValid()`. `data-for` indices are 0-based.
- `anime` (global table, Anime.js v4): `anime.animate(targets, params)`,
  `createTimeline(params)`, `createTimer(params)`, `createSpring(params)`,
  `stagger(value[, params])`, `cubicBezier`, `steps`, `linear`, `irregular`, `anime.eases.*`,
  `anime.utils.*`; targets are selectors (documents of every scene of the game), `UIElement`s,
  plain tables or lists; animations have `play`, `pause`, `resume`, `restart`, `reverse`,
  `seek(ms)`, `cancel`, `revert`, `complete`, `andThen(fn)` and `currentTime`, `progress`,
  `paused`, `completed`, `cancelled`. Full reference: `jasper://docs/html-ui` ("Animation").

---

### 4.19 Lattice (GameObject) - free-form deformation

A box cage of control points that bends, squashes or wobbles the meshes bound to it
(meshes, models, sprites, polygons, tilemaps). Local space is the unit cube -0.5..0.5,
sized and placed by the Transform (`scale` = size). Point `(i, j, k)` counts from 0 per axis,
flat index `i + rx * (j + ry * k)`; offsets are local units from the rest positions, 0 at
rest. Concepts, selectors, presets and recipes: `jasper://docs/lattice`.

```lua
local cage = Lattice(self.scene)           -- entity + Transform + LatticeComponent
cage.entityOwned = false                   -- or keep the wrapper alive in self
cage.position = Vector3(0, 1, 0); cage.scale = Vector3(2, 2, 2)
cage:bind(self.entity)                     -- this mesh follows the cage (weight 1)
cage:setOffset(1, 2, 1, Vector3(0, 0.3, 0)) -- pull the top centre up
cage:savePose("tall"); cage:resetOffsets()
cage:tweenToPose("tall", 0.4, EaseType.BACK_OUT)
```

| Member | Notes |
|---|---|
| `enabled`, `interpolation` (`LatticeInterpolation`), `outside` (`LatticeOutside`), `fadeDistance` | rw; `setInterpolation`, `setOutside`, `setFadeDistance` too |
| `setResolution(x, y, z)` | each 2..16 (default 3); resamples offsets, poses and a running tween |
| `getResolution()` (Vector3), `getResolutionX/Y/Z()`, `getPointCount()`, `getPointIndex(i, j, k)` | |
| `getOffset(i, j, k)`, `setOffset(i, j, k, v)`, `getOffsetAt(index)`, `setOffsetAt(index, v)` | local units; out of range: logged, ignored |
| `getRestPosition(i, j, k)`, `getPointPosition` / `setPointPosition(i, j, k, v)` | local space (rest + offset) |
| `getPointWorldPosition` / `setPointWorldPosition(i, j, k, v)` | world space (last frame's Transform) |
| `resetOffsets()` | all zero |
| `applyPreset(name, axis, amount [, toward])` | `"squash"`, `"stretch"`, `"taper"`, `"twist"`, `"bend"`, `"bulge"`, `"shear"`, `"noise"`; axis `"x"`/`"y"`/`"z"`, toward also `"-x"`...; added to the offsets; bend/twist angles are true in the world (the cage's proportions) |
| `savePose(name)`, `hasPose(name)`, `removePose(name)`, `applyPose(name [, weight])` | `applyPose`: offsets = pose * weight |
| `tweenToPose(name, seconds [, EaseType])`, `tweenToRest(seconds [, EaseType])`, `isTweening()`, `stopTween()` | runs while playing; ends exactly on the target |
| `jiggle` (`setJiggle(b)`), `jiggleStiffness`, `jiggleDamping`, `jiggleInertia`, `jiggleAnchor` (`LatticeJiggleAnchor`), `jiggleMaxOffset` | rw; springs driven by the cage's acceleration, while playing |
| `poke(i, j, k, impulseV3)` (local units/s), `pokeAt(worldPoint, worldImpulse, radius)` | wake the jiggle; `isJiggleSleeping()`, `getJiggleOffset(i, j, k)`, `resetJiggle()` (after a teleport) |
| `deformPoint(worldPoint)` | world in, world out |
| `bind(goOrEntity [, weight])`, `unbind(goOrEntity)` | binding in the target's `LatticeModifierComponent` (added when missing, with `includeChildren` when the target has no mesh); weight 0..2; a child's own binding replaces the one it inherits (weight 0 excludes it) |
| `addFollower(follower, rest [, applyPosition, applyRotation, applyScale, weight])`, `removeFollower(follower)` | the follower is placed where `rest` ends up through the cage each frame (a prop on a squashed surface); refused when the follower is the rest or an ancestor of it |
| `getLatticeComponent()`, `getModifierComponent(entity)`, `getFollowerComponent(entity)` | raw components (nil when missing); their `std::vector` fields read as copies |

Writing offsets stops a running tween. Tweens and jiggle do not run in the editor's edit mode;
offsets, poses and followers show there too. Scripts must not edit `comp.offsets[i]` (a copy):
use the methods. Physics colliders keep the rest shape.

### 4.20 Spline, SplineExtrude, SplineInstantiate, SplineAnimate (EntityHandle)

A GameObject's curve and what it builds (`jasper://docs/splines`). `self.entity:getSpline()`,
`getSplineExtrude()`, `getSplineInstantiate()`, `getSplineAnimate()` add the component when it
is missing. Spline queries are world space: distances and radii are local values times the
GameObject's largest axis scale. Knot indices are 0-based; returned lists are Lua arrays.

```lua
local road = self.scene:findEntity("Road")
local s = GameObject(self.scene, road):getSpline()
local f = s:evaluateAtDistance(12.5)          -- SplineFrame: position, forward, right, up, radius, roll
local hit = s:getClosestPoint(player.position) -- SplineHit: t, distance, position, segment
s:addKnot(Vector3(10, 0, 4)); s:setKnotPosition(1, Vector3(4, 0, 2)); s:removeKnot(3)
local a = cart:getSplineAnimate(); a.speed = 6; a.loop = SplineLoop.PingPong; a:play()
a:setOnComplete(function() Log.print("arrived") end)   -- Once only
```

| Member | Notes |
|---|---|
| Spline `type` (`SplineType`), `closed`, `is3D` (false: up axis Z, the XY plane), `enabled` | rw |
| `getKnotCount()`, `getKnotPositions()`, `getKnotPosition(i)` / `setKnotPosition(i, v)` | world; edits regenerate the consumers within the frame budget |
| `addKnot(v)`, `insertKnot(i, v)`, `removeKnot(i)` (two stay), `clearKnots()` | |
| `getKnotRadius/setKnotRadius(i, r)`, `getKnotRoll/setKnotRoll(i, deg)`, `getKnotTangentIn/Out(i)`, `setKnotTangents(i, in, out)`, `getKnotMode/setKnotMode(i, SplineTangentMode)` | handles local |
| `getLength()`, `evaluate(t)` (t 0-1), `evaluateAtDistance(d)`, `getPosition(t)`, `tToDistance(t)`, `distanceToT(d)` | |
| `getClosestPoint(v)`, `getClosestPointXZ(x, z)`, `getSignedDistance(v)` (to the tube: < 0 inside), `getSignedDistanceXZ(x, z)` (a closed spline's inside is < 0), `getSignedDistanceBandXZ(x, z)` (a ring, never a disc) | |
| `sampleUniform(n)` (frames), `resample(spacing)`, `simplify(tolerance)` (knots removed) | |
| SplineExtrude `shape` (`SplineExtrudeShape`), `widthSource`, `width`, `edgeDrop`, `edgeInset`, `crownRise`, `shoulderWidth`, `shoulderDrop`, `thickness`, `height`, `grade` (`SplineGrade`), `stepHeight`, `tubeSides`, `maxHalfWidth`, `waterEdgeDrop`, `flow`, `flowSpeed`, `tilesPerMetreU/V`, `uvOffset` (Vector2, added after the tiling), `levelCourseV`, `corners` (`SplineCornerStyle`), `endCaps`, `endTaper`, `lateralOffset`, `verticalOffset`, `conform` (`SplineConform`), `slopeBlend`, `stationSpacing`, `collision` (`SplineCollision`) | rw; `vertexCount`, `chunkCount`, `pending` ro; `rebuild()` |
| SplineInstantiate `mode` (`SplineInstantiateMode`), `spacing`, `fit` (`SplineSpacingFit`), `postPitch`, `spanMaxStretch`, `fenceGrade`, `crestPitch`, `lateralOffset`, `verticalOffset`, `spacingJitter`, `yawJitter`, `lateralJitter`, `scaleRange` (Vector2), `dropout`, `seed`, `endTrim`, `plantMode` (`SplinePlantMode`), `maxTilt`, `conform`, `slopeBlend`, `stationSpacing` | rw; `addItem(path, weight)`, `clearItems()`, `itemCount`, `instanceCount`, `pending`, `rebuild()` |
| SplineAnimate `spline` (the GameObject with the Spline), `method` (`SplineAnimateMethod`), `duration`, `speed`, `loop` (`SplineLoop`), `easing` (`SplineEasing`), `alignment` (`SplineAlignment`), `startOffset` (0-1), `lateralOffset`, `verticalOffset`, `playOnAwake` | rw |
| `play()`, `pause()`, `restart()`, `playing`, `completed`, `normalizedTime`, `distance` (rw: moves the follower) | constant world speed along the curve; a 2D spline turns the follower about Z |
| `onComplete` (`FunctionSubscribe`), `setOnComplete(fn)` | Once: called at the end |

### 4.21 Navigation: NavigationSystem, NavMeshQueryFilter, NavMeshAgent

Navmesh queries take and return world positions (`jasper://docs/navigation`). Queries returning
a hit return two values, `found, hit`; paths are plain tables (`NavMeshPath`).

```lua
local nav = self.scene:getNavigationSystem()
local filter = NavMeshQueryFilter{agentType = "Humanoid", areaMask = NavAreas.All}
filter:setAreaCost(3, 5)                      -- area 3 costs 5 per metre for this filter
local path = nav:calculatePath(Vector3(0, 0, 0), Vector3(10, 0, 4), filter, {areaCrossings = true})
local found, point = nav:randomPoint(filter, {center = Vector3(0, 0, 0), radius = 8})
local moved, step = nav:moveAlongSurface(Vector3(0, 0, 0), Vector3(1, 0, 0))
local near, edge = nav:findClosestEdge(Vector3(0, 0, 0), nil, 5.0)
```

| Member | Notes |
|---|---|
| `calculatePath(from, to[, filter[, options]])` | `status`, `corners`, `length`, `cost`, `cornerAreas`, `cornerFlags` (`NavCornerFlags`), `areaLengths[area]`, `corridor`; options `{areaCrossings = true}` |
| `samplePosition(p, maxDistance[, filter])`, `raycast(a, b[, filter])`, `findClosestEdge(p[, filter[, maxDistance]])`, `isReachable(a, b[, filter])` | hit: `position`, `normal`, `distance`, `area`, `mask`, `hit`, `cost` (raycast) |
| `randomPoint([filter[, options]])` | options `center` + `radius` (reachable within it, not uniform), `sameIslandAs`, `seed`; none: anywhere, uniform by area |
| `moveAlongSurface(from, to[, filter])` | one step along the surface: hit `position`, `hit` (a wall stopped it), `distance`, `area` |
| `randomSeed` | rw: restarts the stream (a scene starts at 0x5EED) |
| NavMeshQueryFilter `agentType`, `areaMask`, `setAreaCost(area, cost)`, `getAreaCost(area)`, `resetAreaCost(area)` | costs >= 1; the areas it does not set cost the project's |
| NavMeshAgent `setAreaCost(area, cost)`, `getAreaCost(area)`, `resetAreaCost(area)` | runtime only (gone at Stop) |
| NavMeshAgent `calculatePath(target)`, `setPath(path)`, `path`, `steeringTarget`, `isPathStale` | `setPath` takes a path of `calculatePath` (false, and no path, when refused); `path` starts at the agent |
| NavMeshAgent `nextPosition`, `velocity` (rw) | root motion: `nextPosition = p` moves it along the surface, `velocity = v` holds for the next fixed tick; neither writes the Transform |
| NavMeshAgent `raycast(target)`, `findClosestEdge()`, `samplePathPosition(areaMask, maxDistance)`, `nextOffMeshLinkData` | from where it stands with its filter; two values like the system's queries |
| NavMeshAgent `stuckDetection`, `stuckSpeedRatio`, `stuckTimeout`, `repathWhenStuck` (rw), `stuckTime`, `lastPathFailure` (read), `onStuck(agent)`, `onPathFailed(agent, reason)` | reasons are strings: `"none"`, `"no_surface"`, `"not_baked"`, `"end_off_mesh"`, `"disconnected"`, `"blocked_by_area"`, ... |
| `NavAreas.All`, `Walkable`, `NotWalkable`, `Jump` (masks), `NavAreas.maskOf(area)`, `getAreaFromName(name)`, `getAreaName(area)`, `getAreaCost(area)` | areas are 0-15 |

### 4.22 Navigation: NavMeshObstacle, NavMeshLink, NavMeshModifier, NavAreaOverride

Unity's scripting names over the components (`jasper://docs/navigation`, "Script names"). A door
is a NavMesh Modifier with Volume and Apply At Runtime; a script volume does the same from code.

```lua
local door = NavMeshModifier(self.scene, self.entity)
door.enabled = false                                  -- the runtime volume stops applying: the door opens
local bridge = NavMeshLink(self.scene, self.entity)
bridge.activated = false                              -- paths and agents ignore it
local nav = self.scene:getNavigationSystem()
local gate = nav:setAreaInVolume(Vector3(0, 1, 0), Vector3(2, 3, 1), 1, {rotation = Quaternion()})
gate.area = 0 ; gate:remove()
```

| Member | Notes |
|---|---|
| NavMeshObstacle `enabled`, `shape` (`NavMeshObstacleShape.CAPSULE` / `BOX`), `center`, `size`, `radius`, `height`, `carving`, `carveOnlyStationary`, `carvingMoveThreshold`, `carvingTimeToStationary` | rw; `velocity` read (from its transform each fixed tick) |
| NavMeshLink `enabled`, `agentTypeID`, `startPoint`, `endPoint`, `width`, `costModifier`, `bidirectional`, `area`, `autoUpdate`, `activated` | rw; `occupied` read (an agent is crossing it); `updateLink()` moves its baked connections to its fields |
| NavMeshModifier `enabled`, `area`, `center`, `size` | rw: a runtime volume applies again at once; `useVolume`, `applyAtRuntime`, `overrideArea`, `applyToChildren` read (bake inputs); `appliedPolygons` read |
| NavigationSystem `setAreaInVolume(center, size, area[, {rotation, agentType}])` | a NavAreaOverride (nil for an area outside 0-15): the polygons whose centre lies in the box take `area` until `remove()`; ends at Stop |
| NavAreaOverride `area`, `center`, `size`, `rotation` | rw; `valid`, `handle`, `appliedPolygons` read; `remove()` |

### 4.23 Test (test files only)

`Test` exists only in the chunks of the project's test files (`Tests/**/*.test.lua`), bound in each
file's own environment: a game script never sees it, and a game global named `Test` is untouched.
`Test.case(name, [opts], fn)` registers a case; `Test.config(opts)`, `Test.setup(fn)` and
`Test.teardown(fn)` apply to the file's cases. Checks: `Test.check(cond, msg)` (goes on),
`Test.assert(cond, msg)` and `Test.fail(msg)` (end the case), `Test.equal(actual, expected, msg)`
(deep), `Test.near(a, b, eps, msg)`. Waits (Play Mode only, game time): `Test.waitFrames(n)`,
`Test.waitGameSeconds(s)`, `Test.waitUntil(pred, {frames, gameSeconds, message})`. Also
`Test.capture(name)`, `Test.expectError(pattern)`, `Test.skip(reason)`, `Test.log(...)`,
`Test.target` (`platform`, `backend`, `editor`, `resolution`); the case `t` has `name`, `id`,
`frame`, `gameTime`. A replay case may fix frame-time budgets: `{replay = "Input/boss.input.json",
perf = {p95Ms = 16.6, warmupFrames = 60}}` (`p50Ms`, `p95Ms`, `p99Ms`, `maxMs`, `meanMs`), failed as
`perf_budget`. The workflow: `jasper://docs/testing`.

## 5. Enums (exact Lua spelling; values are integers)

A misspelled member is nil: given for an enum, nil reads as the enum's first value (0) and logs a
warning naming the script line (once per line); a string, a boolean or a table raises an error.

| Namespace | Values |
|---|---|
| `BodyType` | `STATIC`, `KINEMATIC`, `DYNAMIC` |
| `VideoPlayerSource` | `CLIP`, `URL` |
| `VideoTimeUpdateMode` | `GAME_TIME`, `UNSCALED_GAME_TIME` |
| `VideoRenderMode` | `CAMERA_FAR_PLANE`, `CAMERA_NEAR_PLANE`, `RENDER_TEXTURE`, `MATERIAL_OVERRIDE`, `API_ONLY` |
| `VideoAspectRatio` | `NO_SCALING`, `FIT_VERTICALLY`, `FIT_HORIZONTALLY`, `FIT_INSIDE`, `FIT_OUTSIDE`, `STRETCH` |
| `VideoAudioOutputMode` | `NONE`, `AUDIO_SOURCE`, `DIRECT` |
| `Collider2DType` | `POLYGON`, `CIRCLE`, `CAPSULE`, `SEGMENT`, `CHAIN` |
| `Collider3DType` | `SPHERE`, `BOX`, `CAPSULE`, `TAPERED_CAPSULE`, `CYLINDER`, `CONVEX_HULL`, `MESH`, `HEIGHTFIELD` |
| `RigidbodyMotionQuality` | `DISCRETE`, `LINEAR_CAST` |
| `Joint2DType` | `DISTANCE`, `REVOLUTE`, `PRISMATIC`, `MOUSE`, `WHEEL`, `WELD`, `MOTOR` |
| `JointAnchorSpace` | `WORLD`, `LOCAL` |
| `JointBreakAction` | `IGNORE`, `CALLBACK_ONLY`, `DISABLE`, `DESTROY` |
| `JointLimitState2D` | `INACTIVE`, `LOWER`, `UPPER`, `EQUAL` |
| `CollisionDetectionMode2D` | `DISCRETE`, `CONTINUOUS` |
| `RigidbodySleepMode2D` | `NEVER_SLEEP`, `START_AWAKE`, `START_ASLEEP` |
| `PhysicsMaterialCombine` | `AVERAGE`, `GEOMETRIC_MEAN`, `MINIMUM`, `MULTIPLY`, `MAXIMUM` |
| `Joint3DType` | `FIXED`, `DISTANCE`, `POINT`, `HINGE`, `CONE`, `PRISMATIC`, `SWINGTWIST`, `SIXDOF`, `PATH`, `GEAR`, `RACKANDPINON`, `PULLEY` |
| `JointMotion` | `LOCKED`, `LIMITED`, `FREE` |
| `SwingType` | `CONE`, `PYRAMID` |
| `RigidbodyInterpolation` | `SCENE`, `NONE`, `INTERPOLATE`, `EXTRAPOLATE` |
| `CameraType` | `CAMERA_UI`, `CAMERA_ORTHO`, `CAMERA_PERSPECTIVE` |
| `LightType` | `DIRECTIONAL`, `POINT`, `SPOT`, `AREA` |
| `JobLane` | `High`, `Normal`, `Background` |
| `EaseType` | `LINEAR`, `STEP`, `QUAD_IN/OUT/IN_OUT`, `CUBIC_*`, `QUART_*`, `QUINT_*`, `SINE_*`, `EXPO_*`, `CIRC_*`, `ELASTIC_*`, `BACK_*`, `BOUNCE_*` (each `_IN`, `_OUT`, `_IN_OUT`), `CUSTOM`, `CURVE` (the Tween's `curve`) |
| `WrapMode` | `Clamp` (also `ClampForever`, `Constant`), `Loop`, `PingPong`, `Linear`, `LoopWithOffset` (also `CycleWithOffset`) |
| `TangentMode` | `Free`, `Auto`, `Linear`, `Constant`, `ClampedAuto` |
| `GradientMode` | `Blend`, `Fixed` |
| `MinMaxCurveMode` | `Constant`, `TwoConstants`, `Curve`, `TwoCurves` |
| `MinMaxGradientMode` | `Color`, `Gradient`, `TwoColors`, `TwoGradients`, `RandomColor`, `Ramp` |
| `ActionState` | `Running`, `Paused`, `Stopped` |
| `AudioSourceState` | `Playing`, `Paused`, `Stopped` |
| `AudioSourceAttenuation` | `NO_ATTENUATION`, `INVERSE_DISTANCE`, `LINEAR_DISTANCE`, `EXPONENTIAL_DISTANCE` |
| `AudioLoadType` | `Auto`, `DecompressOnLoad`, `CompressedInMemory`, `Streaming` |
| `AudioLoadState` | `Unloaded`, `Loading`, `Loaded`, `Failed` |
| `AnchorPreset` | `NONE`, `TOP_LEFT`, `TOP_RIGHT`, `BOTTOM_LEFT`, `BOTTOM_RIGHT`, `CENTER_LEFT`, `CENTER_TOP`, `CENTER_RIGHT`, `CENTER_BOTTOM`, `CENTER`, `LEFT_WIDE`, `TOP_WIDE`, `RIGHT_WIDE`, `BOTTOM_WIDE`, `VERTICAL_CENTER_WIDE`, `HORIZONTAL_CENTER_WIDE`, `FULL_LAYOUT` |
| `PivotPreset` | `CENTER`, `TOP_CENTER`, `BOTTOM_CENTER`, `LEFT_CENTER`, `RIGHT_CENTER`, `TOP_LEFT`, `BOTTOM_LEFT`, `TOP_RIGHT`, `BOTTOM_RIGHT` |
| `LayoutGroupType` | `VERTICAL`, `HORIZONTAL`, `VERTICAL_WRAP`, `HORIZONTAL_WRAP` |
| `CanvasGroupRenderMode` | `PER_ELEMENT`, `FLATTEN` |
| `AlphaTweenTarget` | `AUTO`, `COLOR`, `CANVAS_GROUP` |
| `ScrollbarType`, `ProgressbarType` | `VERTICAL`, `HORIZONTAL` |
| `SliderDirection` | `LEFT_TO_RIGHT`, `RIGHT_TO_LEFT`, `BOTTOM_TO_TOP`, `TOP_TO_BOTTOM` |
| `OnScreenStickMode` | `FIXED`, `FLOATING`, `DYNAMIC` |
| `OnScreenStickAxes` | `BOTH`, `HORIZONTAL`, `VERTICAL` |
| `OnScreenVisibility` | `ALWAYS`, `TOUCH_DEVICES_ONLY`, `TOUCH_SCHEME` |
| `ParticleEmitterShape` | `Box`, `Sphere`, `Hemisphere`, `Circle`, `Cone` |
| `FogType` | `LINEAR`, `EXPONENTIAL`, `EXPONENTIALSQUARED`, `HEIGHT` |
| `FogColorMode` | `COLOR`, `SKY`, `LIT` |
| `FogVolumeShape` | `BOX`, `SPHERE` |
| `FogZoneShape` | `BOX`, `SPHERE` |
| `PostProcessingVolumeShape` | `GLOBAL`, `BOX`, `SPHERE` |
| `FogVolumeFalloff` | `LINEAR`, `EXPONENTIAL` |
| `CloudsPreset` | `CUSTOM`, `SPARSE`, `CLOUDY`, `OVERCAST`, `STORMY` |
| `CloudsRendering` | `AUTO`, `SKY_MAP`, `SCREEN` |
| `AtmosphereQuality` | `OFF`, `LOW`, `MEDIUM`, `HIGH` |
| `AtmosphereQualityOverride` | `PROJECT`, `LOW`, `MEDIUM` |
| `RotationOrder` | `XYZ`, `XZY`, `YXZ`, `YZX`, `ZXY`, `ZYX` |
| `RayFilter` | `BODY_2D`, `BODY_3D`, `BOUNDS` |
| `Scaling` | `FITWIDTH`, `FITHEIGHT`, `LETTERBOX`, `CROP`, `STRETCH`, `NATIVE`, `INTEGER`, `INTEGER_EXPAND` |
| `PixelUpscaleMode` | `INTEGER`, `INTEGER_EXPAND`, `STRETCH_FILL` |
| `PixelRotation` | `CAMERA`, `STEPS_90`, `ON_GRID` |
| `SpriteSortPoint` | `CENTER`, `PIVOT` |
| `SpriteBatchMode` | `RETAINED`, `CLEAR_EACH_FRAME` |
| `SpriteBatchSpace` | `LOCAL`, `WORLD` |
| `Platform` | `MacOS`, `iOS`, `Web`, `Android`, `Linux`, `Windows` |
| `CursorType` | `ARROW`, `IBEAM`, `CROSSHAIR`, `POINTING_HAND`, `RESIZE_EW`, `RESIZE_NS`, `RESIZE_NWSE`, `RESIZE_NESW`, `RESIZE_ALL`, `NOT_ALLOWED`, `WAIT`, `PROGRESS`, `HELP`, `GRAB`, `GRABBING` |
| `MouseMode` | `NORMAL`, `HIDDEN`, `CAPTURED`, `CONFINED` |
| `UIEventState` | `NOT_SET`, `ENABLED`, `DISABLED` |
| `TouchPhase` | `Began`, `Moved`, `Stationary`, `Ended`, `Canceled` |
| `LogLevel` | `INFO`, `VERBOSE`, `DEBUG`, `WARN`, `ERROR` |
| `UIDocumentRenderMode` | `SCREEN`, `TEXTURE`, `WORLD` |
| `UIDocumentUpdateMode` | `UNSCALED_TIME`, `GAME_TIME` |
| `TextHorizontalAlignment` | `LEFT`, `CENTER`, `RIGHT`, `JUSTIFIED` |
| `TextVerticalAlignment` | `TOP`, `MIDDLE`, `BOTTOM`, `BASELINE` |
| `TextureFilter` | `NEAREST`, `LINEAR`, `NEAREST_MIPMAP_NEAREST`, `NEAREST_MIPMAP_LINEAR`, `LINEAR_MIPMAP_NEAREST`, `LINEAR_MIPMAP_LINEAR` |
| `TextureWrap` | `REPEAT`, `MIRRORED_REPEAT`, `CLAMP_TO_EDGE`, `CLAMP_TO_BORDER` |
| `PrimitiveType` | `TRIANGLES`, `TRIANGLE_STRIP`, `POINTS`, `LINES` |
| `MaterialAlphaMode` | `AUTO`, `ALPHA_OPAQUE`, `MASK`, `BLEND` |
| `MaterialLighting` | `AUTO`, `PIXEL`, `VERTEX`, `MIXED`, `NONE` |
| `LightShading` | `BOTH`, `PIXEL`, `VERTEX` |
| `LightBakeMode` | `REALTIME`, `MIXED` (`light.bakeMode`) |
| `LightBakeState` | `NONE`, `NOT_BAKED`, `BAKED`, `STALE`, `OVERFLOW` (a Mixed light against the scene's bake) |
| `LightEffect` | `NONE`, `PULSE`, `FLICKER`, `RANDOM`, `STROBE`, `CANDLE`, `FIRE`, `GENERATOR`, `LIGHTNING`, `PULSAR`, `FLUORESCENT_STARTER`, `FLUORESCENT_CLICKER`, `FLUORESCENT_RANDOM`, `CLOUDY`, `OVERCAST` (`light.effect`) |
| `LightPattern` | `NONE`, `WAVE`, `INTERFERENCE`, `ROTOR`, `SHOCK`, `DISCO`, `DISCOBALL`, `WATER_SHIMMER`, `FIRE_SHIMMER` (`light.pattern`) |
| `AreaLightShape` | `RECTANGLE`, `DISC` (`light.areaShape`) |
| `LightState` | `OFF`, `ON`, `AUTO` |
| `ShadowQuality` | `NONE`, `LOW`, `MEDIUM`, `HIGH` |
| `LitQuality` | `STANDARD`, `HIGH` (`scene.litQuality`) |
| `AmbientMode` | `COLOR`, `GRADIENT` (`scene.ambientMode`) |
| `LightUnit` | `ENGINE`, `LUX`, `CANDELA`, `LUMEN`, `NITS` (`light.intensityUnit`) |
| `SceneColorScale` | `FULL`, `HALF` |
| `UIRenderMode` | `OVERLAY`, `CAMERA`, `OVERLAY_ABOVE_LAYERS` (`scene.htmlUiRenderMode`) |
| `TonemapMode` | `NONE`, `ACES`, `NEUTRAL`, `REINHARD`, `AGX` (`PostProcessingSettings.tonemap`) |
| `MonochromeMode` | `GRAYSCALE`, `SEPIA` (`PostProcessingSettings.monochromeMode`) |
| `CavityType` | `SCREEN`, `WORLD`, `BOTH` (`PostProcessingSettings.cavityType`) |
| `MaterialBlendMode` | `AUTO`, `NONE` (opaque), `ALPHA`, `PREMULTIPLIED`, `ADDITIVE`, `MULTIPLY` |
| `MaterialCullMode` | `AUTO`, `BACK`, `FRONT`, `OFF` |
| `MaterialDepthWrite` | `AUTO`, `ENABLED`, `DISABLED` |
| `MaterialDepthTest` | `AUTO`, `LESS`, `LESS_EQUAL`, `EQUAL`, `GREATER_EQUAL`, `GREATER`, `NOT_EQUAL`, `ALWAYS` |
| `MaterialPassOrder` | `AFTER`, `BEFORE`, `TRANSPARENT` |
| `MaterialStencilCompare` | `AUTO`, `DISABLED`, `NEVER`, `LESS`, `EQUAL`, `LESS_EQUAL`, `GREATER`, `NOT_EQUAL`, `GREATER_EQUAL`, `ALWAYS` |
| `MaterialStencilOp` | `KEEP`, `ZERO`, `REPLACE`, `INCR_CLAMP`, `DECR_CLAMP`, `INVERT`, `INCR_WRAP`, `DECR_WRAP` |
| `MaterialColorWrite` | `AUTO` (-1), `NONE` (0), `R` (1), `G` (2), `B` (4), `A` (8), `RGB` (7), `ALL` (15); any sum of `R`, `G`, `B`, `A` |
| `ShadowCaster2DShape` | `AUTO_QUAD`, `POLYGON` |
| `TransparencyMode` | `SORTED`, `ORDER_INDEPENDENT` |
| `CameraUpdateMode` | `EVERY_FRAME`, `WHEN_VISIBLE`, `INTERVAL`, `VIA_SCRIPTING` (`Camera.updateMode`) |
| `ShadingModel` | `STANDARD`, `HAIR` |
| `VertexColorUse` | `TINT`, `MASKS`, `OFF` (`Material.vertexColorUse`) |
| `VertexColorTarget` | `NONE`, `OCCLUSION`, `ROUGHNESS_MULTIPLY`, `ROUGHNESS_REPLACE`, `METALLIC`, `EMISSION`, `OPACITY`, `ALBEDO_TINT` |
| `CapsuleCastShadows` | `ON`, `CAPSULES_ONLY` |
| `CapsuleDirection` | `X_AXIS`, `Y_AXIS`, `Z_AXIS` |
| `LightMode` | `AUTOMATIC`, `PER_OBJECT`, `TILED` |
| `ReflectionProbeMode` | `STATIC`, `DYNAMIC`, `BAKED` (captured by the editor's bake: `jasper://docs/lighting`) |
| `LightProbeUsage` | `BLEND_PROBES`, `OFF` |
| `ReflectionProbeUpdateMode` | `ON_LOAD`, `ON_MOVE`, `INTERVAL`, `MANUAL` |
| `FluidOutput` | `SCREEN`, `MATERIAL`, `TEXTURE` (`FluidSimulation.output`) |
| `FrustumPlane` | `FRUSTUM_PLANE_NEAR`, `_FAR`, `_LEFT`, `_RIGHT`, `_TOP`, `_BOTTOM` |
| `GraphicBackend` | `GLCORE`, `GLES3`, `D3D11`, `METAL`, `WGPU` |
| `SystemLanguage` | Unity's names and values: `Afrikaans` (0), `Arabic`, `Basque`, `Belarusian`, `Bulgarian`, `Catalan`, `Chinese`, `Czech`, `Danish`, `Dutch`, `English` (10), `Estonian`, `Faroese`, `Finnish`, `French`, `German`, `Greek`, `Hebrew`, `Hungarian`, `Icelandic`, `Indonesian`, `Italian`, `Japanese`, `Korean`, `Latvian`, `Lithuanian`, `Norwegian`, `Polish`, `Portuguese`, `Romanian`, `Russian`, `SerboCroatian`, `Slovak`, `Slovenian`, `Spanish` (34), `Swedish`, `Thai`, `Turkish`, `Ukrainian`, `Vietnamese`, `ChineseSimplified` (40), `ChineseTraditional`, `Unknown` (42), `Hindi` |
| `ScreenOrientation` | `Portrait` (1), `PortraitUpsideDown` (2), `LandscapeLeft` (3), `LandscapeRight` (4), `AutoRotation` (5) |
| `DeviceOrientation` | `Unknown` (0), `Portrait`, `PortraitUpsideDown`, `LandscapeLeft`, `LandscapeRight`, `FaceUp`, `FaceDown` |
| `DeviceType` | `Unknown`, `Handheld`, `Console`, `Desktop` |
| `NetworkReachability` | `NotReachable`, `ReachableViaCarrierDataNetwork`, `ReachableViaLocalAreaNetwork` |
| `HapticFeedback` | `Light`, `Medium`, `Heavy`, `Selection`, `Success`, `Warning`, `Error` |
| `SleepTimeout` | `NeverSleep` (-1), `SystemSetting` (-2) |
| `ResourceLoadState` | `NotStarted`, `Loading`, `Finished`, `Failed` |
| `LatticeInterpolation` | `SHARP`, `SMOOTH`, `CUBIC` |
| `LatticeOutside` | `EXTEND`, `FADE` |
| `LatticeJiggleAnchor` | `NONE`, `NEGATIVE_X`, `POSITIVE_X`, `NEGATIVE_Y`, `POSITIVE_Y`, `NEGATIVE_Z`, `POSITIVE_Z` |
| `LatticeStage` | `BEFORE_SKINNING`, `AFTER_SKINNING` |
| `LatticeMaskChannel` | `NONE`, `RED`, `GREEN`, `BLUE`, `ALPHA`, `INVERTED_RED`, `INVERTED_GREEN`, `INVERTED_BLUE`, `INVERTED_ALPHA` |
| `SplineType` | `Linear`, `CatmullRom`, `CubicBezier` |
| `SplineTangentMode` | `Mirrored`, `Aligned`, `Broken` |
| `SplineExtrudeShape` | `Flat`, `Bevel`, `Crown`, `Rectangle`, `Tube`, `Custom`, `Fill`, `WaterBanks` |
| `SplineWidthSource` | `Radius`, `Constant` |
| `SplineCornerStyle` | `None`, `Mitre`, `Round` |
| `SplineGrade` | `Racked`, `Stepped` |
| `SplineConform` | `None`, `TerrainHeight`, `TerrainHeightAndSlope` |
| `SplineCollision` | `None`, `Mesh`, `Chain2D` |
| `SplineInstantiateMode` | `Spacing`, `Tile`, `Fence` |
| `SplineSpacingFit` | `FitToLength`, `FixedPitch` |
| `SplinePlantMode` | `BoundsMin`, `Pivot` |
| `SplineAnimateMethod` | `Duration`, `Speed` |
| `SplineLoop` | `Once`, `Loop`, `PingPong` |
| `SplineEasing` | `None`, `EaseIn`, `EaseOut`, `EaseInOut` |
| `SplineAlignment` | `None`, `SplineTangent`, `SplineTangentAndUp`, `World` |
| `LineRendererMode` | `Segments`, `Polyline` (`LineRenderer.mode`) |
| `LineWidthUnit` | `World`, `Pixels` |
| `LineAlignment` | `View`, `TransformZ` |
| `LineTextureMode` | `Stretch`, `Tile`, `DistributePerSegment`, `RepeatPerSegment` |

There is no separate Rigidbody2D type enum: both Rigidbody2D and Rigidbody use `BodyType`.
There is no `Collider2D`/`Collider3D` class: colliders are created/queried through the
Rigidbody wrappers by index.

---

## 6. Pitfalls

1. **Colon vs dot.** Methods use `:` (`sound:play()`, `go:setPosition(1, 2)`). Static
   functions and properties use `.` (`GameObject.instantiate(...)`, `Engine.deltatime`,
   `Input.isKeyPressed(...)`, `Log.print(...)`, `Vector3.ZERO`). `Engine:deltatime()` or
   `Input:isKeyPressed(k)` are wrong.
2. **Properties are not methods.** A getter bound with `addProperty` is a field:
   `sprite.width`, `go.position`, `text.text`, `body.linearVelocity`, `Engine.canvasWidth`.
   `sprite:getWidth()`, `go:getPosition()`, `text:getText()`, `Engine.getCanvasWidth()`
   do NOT exist and raise "attempt to call a nil value". Conversely, some things are only
   methods: `body2d:getMass()`, `sound:isPlaying()`, `sound:getLength()`,
   `tilemap:getWidth()`, `go:getWorldPosition()`.
3. **Mass spelling differs.** 2D: `rb2d:getMass()` (method, read-only). 3D: `rb.mass`
   (property, read/write).
4. **Property values are copies.** `go.position.x = 5` changes a temporary copy and has no
   effect. Read, modify, assign back: `local p = go.position; p.x = 5; go.position = p`.
5. **`self.entity` is a number**, not an object. Wrap it: `GameObject(self.scene, self.entity)`,
   `Sprite(self.scene, self.entity)`, ... Calling `self.entity:setPosition` errors.
6. **One-argument constructors create entities.** `Sprite(self.scene)` makes a NEW sprite
   entity every call. Do not call it in `onUpdate` to "get" an existing object.
7. **`GameObject:getRigidbody2D()` creates the component** if it is missing; use
   `Rigidbody2D(self.scene, self.entity)` to wrap an existing body.
8. **Angles are degrees** by default (`Engine.useDegrees == true`): `go:setRotation(0, 0, 45)`,
   `Quaternion(0, 0, 45)`, `rb2d.angle`, `Quaternion:getRoll()`. Lua `math.sin/cos/atan`
   use radians: convert with `math.rad`/`math.deg` or `Angle.degToRad`/`Angle.radToDeg`.
9. **Forces in `onFixedUpdate`, without deltatime.** Forces are applied per physics step;
   do not multiply by `Engine.deltatime` (which is the frame delta even inside
   `onFixedUpdate`; the fixed step is `Engine.updateTime`, `Time.fixedDeltaTime`, and
   `Time.deltaTime` is the fixed step there). Impulses are one-off and can be
   applied anywhere. 2D forces/impulses are in Box2D units (kg, meters); positions and
   velocities read/written through Rigidbody2D are in points (`scene.physics2DPointsPerMeter`,
   default 64: set it in the scene, not from a script at start).
10. **Pass every argument the reference does not mark optional.** A missing trailing `bool`
    reads as `false` unless the reference gives it a default (`[, wake]` of the Rigidbody2D forces
    and `[, newRun]` default to true: `applyForceToCenter(f)` wakes the body); a missing
    number/vector raises an error. Write `tween:setAction(a, b, 1.0, false)`.
11. **Teleporting physics bodies**: set the body (`rb2d.position = Vector2(...)`,
    `rb.position = Vector3(...)`) rather than the GameObject transform; also reset
    `linearVelocity` if needed.
12. **Vector arithmetic**: `v * 2`, `2 * v`, `v / 2` and `v + w` work; `v + 1` does not (no
    vector + number). Use the bound `Vector3(...)` constructor, not plain tables, when an API
    needs a vector (plain tables are only for `default` values in `properties`).
13. **Event methods must exist before registering**, and the name passed to
    `RegisterEngineEvent` must be an Engine event name (`"onUpdate"`, not `"update"`).
    Define the handler on the module table (`function M:onUpdate() ... end`).
14. **Do not assign Engine events** (`Engine.onUpdate = function() end`): it bypasses the
    per-script subscription (not removed when the script is destroyed, survives play
    sessions). Always use `RegisterEngineEvent`.
15. **A 3D ray from inside a collider does not hit it** (Unity): `Physics.raycast` from a body's
    centre skips that body's collider. Pass `{hitFromInside = true}` for the old result (the
    collider at distance 0), or `{ignore = {self.gameObject}}` to skip a body wherever the ray
    starts. 2D rays never hit from inside unless `startInColliders`.
16. **Held vs pressed**: `Input.isKeyPressed` / `isMousePressed` / `getKey` report the held
    state; "pressed this frame" is `Input.getKeyDown`, `getMouseButtonDown`, `getButtonDown`
    (read edges in `onUpdate`: every fixed step of a frame sees them). Prefer input actions
    (`Input.getAxis("Horizontal")`) to raw keys: they add the gamepad and on-screen controls.
17. **Per-object contact callbacks** (`onCollisionEnter`, `onTriggerEnter2D`...) need no flag and
    come only to the GameObjects involved; the global events (`beginContact2D`,
    `onContactAdded3D`...) fire for every pair of the scene (compare `bodyA.entity` /
    `bodyB.entity` with `self.entity`) and 2D ones need the collider's event flags. A filter that
    was a Lua `shouldCollide3D` is `Physics.ignoreCollision(a, b)` (or layers) now.
18. **Unassigned references are `nil`**: an entity-reference or Prefab property not set in
    the Inspector is `nil`; guard (`if self.target then ... end`).
19. **Scripts by class name, not `getComponent`**: `go:getScript("Enemy")` (same GameObject:
    `self:getScript(...)`), `getScriptInChildren/InParent`, or across scenes
    `GameObject.findObjectOfType("Enemy")`. A property typed with the script's class name
    (`type = "Enemy"`) assigned in the Inspector is the cheapest; `GameObject.instantiate(scriptSelf, ...)`
    also returns the copy's script.
20. **`Log.*` join their arguments with tabs** like `print` (`Log.warn("hp", hp)`); use
    `string.format` for other layouts.
21. **Animation Player callbacks take one value**: `player.onEvent = function(event) ... end`
    (`event.functionName`, `event.args[1]`), not `function(name, args)`; `onFinish` gets the
    state name. `GameObject:getAnimationPlayer()` is `nil` without the component (unlike
    `getRigidbody2D`, it never adds one).
22. **`onDestroy` runs on every end**: `GameObject.destroy`, a scene unload (`SceneManager.loadScene`,
    also of the same scene) and Play stop / quit (after `onApplicationQuit` and `onDisable`), only
    for scripts whose `init` ran. Do not create objects there. Event subscriptions are cleaned up
    automatically.
23. **Colors** on wrappers (`setColor`, `color`, Button colors) are sRGB 0..1 values;
    raw component fields (`UIComponent.color`, `ButtonComponent.colorNormal`) are linear.
24. **Integers**: entity ids, indices and enum values are integers; do not pass fractional
    numbers to them (`math.floor` first).
25. **Json: an empty table is `[]`.** Use `Json.object()` (or `{emptyTable = "object"}`) for an
    empty object. A table with `nil` in the middle is not an array (`{1, nil, 3}` encodes as an
    object `{"1":1,"3":3}`): store `Json.null` to keep a place. `Json.decode` gives integers for
    `1` and floats for `1.0`; compare JSON nulls with `Json.null`, never `nil`.
26. **Saves go to `data://`.** `asset://` and `lua://` are read-only (and inside the APK on
    Android); `File.*` and `Json.*File` return `nil, message` on file problems instead of
    raising: check the first result. On Web, Lua `io` writes need `System.syncFileSystem()`.
27. **`self.enabled` and the reserved names**: `self.enabled = false` disables the script
    (`onDisable`, its registered updates stop) but not what it started; it takes only `true` /
    `false`. `enabled`, `isActiveAndEnabled` and `gameObject` cannot be `properties` names, and
    `isActiveAndEnabled` / `gameObject` cannot be assigned. A disabled script's `init` still runs.
28. **Unity method names are not called**: `Awake` -> `init`, `Start` -> `start`, `OnEnable` ->
    `onEnable`, `Update` -> `onUpdate` registered with `RegisterEngineEvent(self, "onUpdate")`
    (`FixedUpdate` -> `onFixedUpdate`, `LateUpdate` -> `onPostUpdate`). `check_script` warns.
29. **Singletons: module tables are per instance** (unless `scripting.shared_script_modules`, 1.1.1).
    A Unity `static Instance` has no direct equivalent (each attached script runs its file again):
    use `GameObject.persistSingleton(self)` for a persistent manager, or keep shared state in a
    `require`d module table that no GameObject has attached: `require` of an attached script's file
    returns a copy of its own, not the attached instance.
30. **After `DontDestroyOnLoad`**, wrappers of the object kept outside the script's own fields
    name the old scene once it moved: use `self.gameObject` or wrap again (2.8.1).
31. **Event handlers cannot wait.** `onUpdate`, input events, `init`, `onEnable`, `onDisable`
    and `onDestroy` are called from C: `Coroutine.wait` there raises "not inside an engine
    coroutine" (`start` may wait: it runs as a coroutine). Start a coroutine
    (`self:startCoroutine(function() ... end)`). Waits inside a `table.sort` comparator, a
    metamethod or another C callback raise too ("waits cannot cross a C function").
32. **Realtime stops when paused.** `Coroutine.waitRealtime` and unscaled timers run at
    `timeScale = 0` but not while the app is in the background or the editor's Play is paused
    (unlike Unity's wall clock).
33. **Timers outlive deactivation; coroutines do not.** `self:invoke` keeps firing while the
    GameObject is inactive (Unity); coroutines stop when it is deactivated and do not come back
    on reactivation: start them again (in `onEnable`, or where you reactivate).
34. **Pass `owner = self` to `Timer.*`**: a timer without an owner outlives its script (until
    Play stops) and calls into a script that is gone. With `owner = self` it dies with the
    script, like the script's event subscriptions.
35. **Inspector fields come from the saved file.** A script whose saved file no longer has a
    `properties` table has no fields; while you edit it in the code editor, a missing table keeps
    them until you save (cutting and pasting the table loses no value).
36. **The fixed-step cap follows `Time.maximumDeltaTime`.** A long frame (up to
    `Time.maximumDeltaTime`) at time scale 1 runs all its fixed steps; the old cap of 100 steps a
    frame is now `ceil(maximumDeltaTime / fixedDeltaTime) + 1` (16 at 60 Hz), which a time scale does
    not raise. A game at a high `Time.timeScale` that drops steps (`Time.droppedFixedSteps`) raises
    `Time.maximumDeltaTime`; `Time.maximumFixedStepsPerFrame` only lowers the cap.

## 7. Hot reload and editor scripts

Saving a script while the game plays reloads it in place (Preferences > Scripting > Script
Changes While Playing, MCP `set_script_settings changes_while_playing`). Every live instance keeps
its table and fields. Its functions become the new ones, and events registered by name are
registered again. `init` does not run again, and anonymous callbacks and timers created by the
old code are dropped. A file that does not compile or fails at load keeps the old code running
(`reload_scripts` `kept_old` with `{path, line}`). Define `onReload` to redo what `init`
derived:

```lua
local Spinner = { properties = { { name = "speed", type = "float", default = 90 } } }

function Spinner:init()
    self.angle = 0
    RegisterEngineEvent(self, "onUpdate")
end

function Spinner:onUpdate()
    self.angle = self.angle + self.speed * Engine.deltatime
end

function Spinner:onReload(info)
    Log.print("reloaded " .. info.path)
end

return Spinner
```

Properties: a property that keeps its type keeps its runtime value. int <-> float, bool,
string and vector types convert. A property whose type changed in another way, and a new
property, gets its default. A removed property is cleared. Modules from `require` are patched in
place, so their local variables start over: keep state in fields.

Editor scripts (`---@menu` / `---@toolbar` / `---@validate` annotations in a `.lua` under a
folder named `Editor`) run in an editor-only state with the math classes and the `Editor`
table (`Editor.call(tool, args)` -> `{ok, text, data}`, `Editor.selection()`,
`Editor.select(ids)`, `Editor.log(...)`). They are never part of the game, so `require`
refuses them and exports leave them out. MCP: `list_editor_menus`, `run_editor_menu` (one undo
step per run). User docs: `docs/scripting.md`.

The math classes, checked at runtime by the doc test (a ```` ```lua run ```` block runs in a Play
fixture through `eval_lua`):

```lua run
local a = Vector3(1, 2, 3)
local b = a * 2 + Vector3.UNIT_X
assert(b.x == 3 and b.y == 4 and b.z == 6)
assert(math.abs(Vector3(3, 4, 0):length() - 5) < 1e-6)
local q = Quaternion(0, 0, 45)
assert(math.abs(q:getRoll() - 45) < 1e-3)
```

## Noise and NoiseGraph

Module `noise`: naming `Noise` or `NoiseGraph` makes the project carry it. Same bits as the editor's
generation on every target. `NoiseGraph.load` returns nil for a graph with an erosion or Terrain Height
node, and `sample` errors on a grid-only one. Details: `jasper://docs/noise-graphs`.

```lua
local v = Noise.perlin(1.5, 2.5, 7)
assert(v >= -1 and v <= 1)
local r = Noise.ridged(1.5, 2.5, 7, 4)
assert(r >= 0 and r <= 1)
```
