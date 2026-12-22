# Visual Effect component

A **Visual Effect** (`.vfx`) is a timeline of layers, not a graph: ribbons, meshes, particles,
lettering, screen flashes and overlays, each starting at a time or a marker and placed on a path.
The **Visual Effect** component plays one at its GameObject. The Visual Effect Designer authors the
asset; this page is about playing it in a game. Spec: `docs/specs/VFX-visual-effects.md` (R24 to
R38, R100).

## Adding one

- GameObject > Effects > Visual Effect, then pick the effect in the Inspector.
- Or drop a `.vfx` from the Project window on the Scene view or the Hierarchy: a GameObject named
  after it plays it.
- Or Add Component > Effects > Visual Effect.

## Fields

| Field | What it does |
| --- | --- |
| Effect | The `.vfx` it plays. |
| Play On Awake | Plays when the scene starts or the GameObject is enabled. |
| Loop | Asset (as the effect says), On or Off. |
| Speed | Multiplies how fast it plays (0 to 10). |
| Time | The effect's time. With Drive Time on, a clip, an Animator or a script sets it and the effect shows that time. |
| Drive Time | The effect does not advance by itself; it follows Time. |
| Use Unscaled Time | Plays on real time: `Time.timeScale` and hit-stop do not slow it. |
| Auto Random Seed | Each play gets a new seed, so repeated plays differ. Off: every play uses Seed (0: the effect's own). |
| Stop Action | When a non-looping play ends: None, Disable or Destroy the GameObject, or Callback (`onFinished` only). |
| Screen Effects | Off drops this instance's flashes, shakes and screen overlays. |
| Render Mode | Live draws the layers. Baked plays the effect's bake as one sprite. Auto picks Baked on low-end devices when a bake is current. |
| Path Bindings | Per path of the effect: Authored, Endpoints (the path is moved, turned and scaled so its ends land on From and To) or Spline (it follows a GameObject's Spline). |

The Inspector also lists the effect's exposed **Parameters**: tick one to override it on this
GameObject (a prefab variant can override one parameter alone), untick it to reset it. The test
strip under them (Play, Stop and a time slider) plays or scrubs the effect in the Scene view
without entering Play; it saves nothing.

## Time, hit-stop and culling

- The effect advances by the GameObject's hit-stop delta: a hit-stop freezes it, unless the
  GameObject has Hit Stop Exempt or Use Unscaled Time is on.
- An animation clip can key `visualeffect.time` and `visualeffect.enabled`; a keyed time seeks the
  effect, in Edit mode too.
- Outside every camera an effect keeps its time and fires its markers, but prepares nothing to
  draw. A Simulation Culling that culls the GameObject freezes it.
- A marker crossed going forward plays its Sound Event at the effect and calls `onMarker`; a seek
  fires nothing.

## Lua

```lua
local fx = self.gameObject:getVisualEffect()
fx:setFloat("power", 1.5)
fx:setPathEndpoints("flight", Vector3(0, 1, 0), Vector3(8, 1, 0))
fx:onMarker("impact", function(name) print("marker " .. name) end)
fx:onFinished(function() print("done") end)
fx:play()
```

`VisualEffect.spawn` plays an effect with no GameObject. The handle stops it and tells whether it
plays; the instance is recycled when it ends, and freed when its scene unloads. With `parent` it
follows that GameObject and ends with it.

```lua
local h = VisualEffect.spawn("Effects/blast.vfx", {position = Vector3(2, 0, 0), scale = 1.5, overrides = {power = 2}})
if h and h.isPlaying then h:stop() end
VisualEffect.reduceFlashing = 0.5
```

`VisualEffect.reduceFlashing` (0 to 1, default 1) scales every flash and Impact Frame; 0 removes
them. The full reference is in the Lua guide (jasper://docs/lua-api, section 4.16.1).

## Players

The runtime is the `vfx` player module. Every prebuilt player has it; a compiled game whose
project has no Visual Effect, no `.vfx` and no script naming `VisualEffect` leaves it out. A scene
with a Visual Effect still loads without it, and the calls log once and do nothing. An export
ships each `.vfx` without its preview and library members, with its bake files beside it.
