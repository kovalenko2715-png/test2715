# Writing Lua scripts

The agent guide (`jasper://guide`) has the short version; this is the whole of it, with a
complete script. The bound classes, their properties and methods and the enums are in
`jasper://docs/lua-api` (an index: read only the sections you need); the project's own stubs
are in `.jasperengine/engine-api/lua/`.

## A script

A Lua script returns a module table; attach it to a GameObject through its Script component.
self.scene is the Scene, self.entity the GameObject's numeric id (NOT an object: never call
self.entity:...). Wrap it: GameObject(self.scene, self.entity), Sprite(...), Text(...),
Rigidbody2D(...), AudioSource(...); a constructor given only self.scene CREATES a new
GameObject. Declare the module `---@class Name : ScriptInstance` (Name = the file name): lua-language-server
then types self and its properties and catches typos.

```lua
---@class Player : ScriptInstance
local Player = {
    properties = {
        { name = "speed", displayName = "Speed", type = "float", default = 300.0 },
        { name = "label", displayName = "Label", type = "Text" },      -- GameObject reference
        { name = "bullet", displayName = "Bullet", type = "Prefab" },  -- PrefabAsset
    }
}

function Player:init()
    self.go = GameObject(self.scene, self.entity)
    RegisterEngineEvent(self, "onUpdate")
end

function Player:onUpdate()
    local dx = 0
    if Input.isKeyPressed(Input.KEY_RIGHT) then dx = dx + 1 end
    if Input.isKeyPressed(Input.KEY_LEFT) then dx = dx - 1 end
    local p = self.go.position                          -- a copy: assign it back
    self.go.position = Vector3(p.x + dx * self.speed * Engine.deltatime, p.y, p.z)
    if Input.isKeyPressed(Input.KEY_SPACE) and not self.fired then
        GameObject.instantiate(self.bullet, self.scene, self.go.position, Quaternion.IDENTITY)
        Log.print("fired at " .. tostring(p.x))
    end
    self.fired = Input.isKeyPressed(Input.KEY_SPACE)
end

return Player
```

## Rules

- Many copies of one sprite (bullets, coins): one Sprite Batch filled from the script, not a GameObject
  or Prefab instance each (jasper://docs/rendering-2d).
- Thousands of GameObjects moved every frame: one script moves them all with Scene:setPositions /
  setRotations / setScales, not an onUpdate on each (Many moving objects, below).
- Property types: bool, int, float, string, vector2/3/4, color3/color4, prefab, entity, any
  wrapper class name (Sprite, Text, Image, Button, AudioSource, Rigidbody2D, ...), or another
  Lua script's class name (you get that script's self). Values are read as self.<name>.
- Events: RegisterEngineEvent(self, "onUpdate" | "onFixedUpdate" | "onPostUpdate" |
  "onKeyDown" | "onMouseDown" | "onTouchStart" | ...); define the method first. Component
  events: RegisterEvent(self, Button(self.scene, self.entity):getButtonComponent().onPress,
  "onPress"). No manual unregister. onDestroy runs on GameObject.destroy. A button click is the
  UI event onClick (Image(...):getUIComponent().onClick); Button onRelease fires on every release.
- Bound getters are often PROPERTIES, not methods: go.position, sprite.width, body.mass,
  Engine.deltatime. A non-existent method fails at runtime ("attempt to call a nil value").
  Check jasper://docs/lua-api (an index: read only the sections you need), the Lua stubs or
  search_engine_api before using a name you have not seen there.
- Input.isKeyPressed (getKey) is the held state; Input.getKeyDown / getKeyUp are this frame's
  press and release (both true for a tap inside one frame; one fixed step sees each in
  onFixedUpdate). Mouse delta: Input.getMouseDelta(). More: jasper://docs/input. Log.print/warn/error take ONE string (use ..).
- Time: Time.deltaTime, Time.fixedDeltaTime (the fixed step), Time.timeScale, Time.time and
  Time.frameCount. Engine.fixedDeltatime is NOT the fixed step: capture frame time, 0 in a game.
- A Simulation Culling component skips the update callbacks of a far GameObject: its scripts get
  onSimulationCulled(reason) and onSimulationResumed() (stop NavMesh Agents, sounds there).
- Lua has no C++ default arguments: pass every argument (e.g. the wake flag).
- Lua has no on_start, getComponent or setProperty (timers: Timer.after/every). Never put
  editor property paths (submeshes[0]...) in scripts.
- During play a saved Lua script reloads in place and keeps its instances (the next result's
  external_changes.script_reload; a file that fails keeps its old code running). C++ waits for
  Stop unless set_script_settings reload_cpp_during_play.

## Many moving objects

Thousands of GameObjects updated every frame (a field of coins, a crowd, debris): one script moves
them all with `self.scene:setPositions(ids, xyz)`, `setRotations(ids, eulerDegrees)` and
`setScales(ids, xyz)`, flat tables of x, y, z per object in the order of `ids`. Do not give each
object a script with its own `onUpdate`. A per-object handler costs about 3.5 us on a desktop CPU
(the dispatch, then each bound call: `setRotation`, `position = Vector3(...)`, `Time.time`), so
10,000 of them take about 35 ms a frame before anything is drawn. One script that computes the same
10,000 positions and rotations and sets them with `setPositions` and `setRotations` takes about 2.4 ms.

Measured in editor Play on a desktop with an RTX 3080 Ti, 10,000 moving cubes, a shadowed sun, the mean
of 300 frames:

| 10,000 moving objects | scripts (Lua) | whole frame |
|---|---:|---:|
| an `onUpdate` per object | 35 ms | 86 ms (12 FPS) |
| one script, `setPositions` + `setRotations` | 2.4 ms | 54 ms (19 FPS) |
| one script, `setPositions` + `setRotations`, no shadows | 2.4 ms | 36 ms (28 FPS) |

A complete script: a field of 10,000 cubes from a prefab, made 1,000 a frame (10,000 instantiations in
one call run past the hang watchdog), then bobbing and turning every frame from this script alone.

```lua
---@class CubeField : ScriptInstance
local CubeField = {
    properties = {
        { name = "cube", displayName = "Cube", type = "prefab" },
        { name = "count", displayName = "Count", type = "int", default = 10000 },
    }
}

function CubeField:init()
    self.ids, self.pos, self.rot, self.phase = {}, {}, {}, {}
    self.side = math.ceil(math.sqrt(self.count))
    RegisterEngineEvent(self, "onUpdate")
end

function CubeField:spawn()
    local from = #self.ids
    for i = from, math.min(from + 999, self.count - 1) do
        local x, z = (i % self.side) * 1.5, math.floor(i / self.side) * 1.5
        local go = GameObject.instantiate(self.cube, Vector3(x, 0, z), Quaternion.IDENTITY)
        local k = 3 * i
        self.ids[i + 1] = go.entity
        self.pos[k + 1], self.pos[k + 2], self.pos[k + 3] = x, 0, z
        self.rot[k + 1], self.rot[k + 2], self.rot[k + 3] = 0, 0, 0
        self.phase[i + 1] = (x + z) * 0.1
    end
end

function CubeField:onUpdate()
    if #self.ids < self.count then
        self:spawn()
        return
    end
    local t = Time.time
    local pos, rot, phase = self.pos, self.rot, self.phase
    for i = 1, #self.ids do
        pos[3 * i - 1] = math.sin(t * 2 + phase[i]) * 0.5   -- y
        rot[3 * i - 1] = t * 90                             -- yaw, degrees
    end
    self.scene:setPositions(self.ids, pos)
    self.scene:setRotations(self.ids, rot)
end

return CubeField
```

Keep the tables in the script (they are reused, so no garbage once they have grown), and read
positions back with `getPositions(ids, out)` only when something else moves the objects too. To see
what scripts cost: `capture_profile`, then `get_cpu_profile`. The scope `Engine onUpdate` is every
`onUpdate` of the frame, and `Lua` is one script callback each (its `calls` is the number of handlers).

