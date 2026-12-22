# No camera (Unity's "No cameras rendering")

Owner decision 2026-12-05: a scene with no camera behaves as in Unity, the same in the editor and in
an exported game.

## Reference (Unity)

- The Game view never supplies a camera. With no camera rendering to the display it shows
  "Display 1 No cameras rendering" (Game view menu: Warn if No Cameras Rendering, on by default).
- A built player with no camera draws no world. A Screen Space - Overlay canvas draws without one.
- No build warning.

## Rule

`Scene::resolveDisplayCamera(own)`: the display is drawn through the scene's own camera (the main
camera a build wrote), else through the scene's default camera, a UI camera made when needed.
`Scene::drawsWorldThrough(camera)` is false for that default camera only. One rule, read by:

- the renderer: the main camera pass through the default camera is UI-only. It draws no mesh, terrain,
  particle, trail, effect, world-space UI document, sky or camera-plane video. It runs none of the
  world's passes either: shadow maps, culled instance lists, SSR, SSAO, cavity, post-processing, atmosphere.
  Screen-space UI and HTML UI draw as before. A camera of its own pays one comparison per pass;
- a game loading a scene (`Scene::load`);
- the editor's Game view (`Project::getGameCamera`, `isNoCameraRendering`): its notice, and the `next`
  of `screenshot` and `record_game`.

The editor no longer draws the Game view of a 3D scene through the Scene view's camera, and no longer
supplies a 2D scene's default orthographic camera (the build no longer writes it). A UI scene keeps
its UI camera.

## Migration (scene format 11 -> 12)

The old build wrote the default orthographic camera into every 2D scene of the build whose main camera
was not valid, the start scene and the child scenes alike. Not valid meant: none set, a GameObject that
is gone, or one without a Camera component. A disabled or inactive camera was valid. Such a scene now
gets a "Main Camera" GameObject with exactly that camera's values: orthographic, no depth test, no
transparent sort, at (0, 0, 1), every other value the component's default. It becomes the scene's main
camera, so the picture does not change. A main camera that is a prefab instance's member cannot be told
from the scene file: the migration leaves such a scene alone and says so. 3D and UI scenes are left alone.

## New scenes

File > New Scene (3D, 2D) and the 3d, 2d and empty templates start with a "Main Camera". The 3D one
has Unity's pose and lens: (0, 1, -10) facing the origin, 60 degrees, 0.3 to 1000. The 2D one is the
editor's 2D camera (orthographic in canvas pixels). The MCP `create_scene` result is unchanged, since
tests add their own cameras.

## A camera that is off

Owner decision 2026-12-05, Unity-exact: a camera that is disabled, or on an inactive GameObject (the
engine's "active and enabled" rule), renders nothing. `Scene::drawsWorldThrough` is false for it, and
`Scene::getDisplayCamera` hands the display to the default camera (the UI only, laid out for it) until
it is on again; the change shows on the next frame, in a game and in the editor. The scene keeps it as
its camera: `scene.camera` still names it, so a script turns it on again; `Camera.rendering` says whether
it renders. What reads the scene camera:

- follows the display camera (it draws, or decides what is drawn): the render passes and their culled
  lists, shadow maps and post effects; the UI's layout and flip;
- keeps the scene's camera (a position or an owner): the audio listener (no sudden silence; Unity mutes
  a listener on an inactive GameObject), Lua's `scene.camera` and `Camera(...)`, camera shake and
  follow, moving GameObjects between scenes, screen-to-world queries, culling groups, LOD and particle
  updates.

A main camera that renders to a texture draws its texture and nothing to the display, as Unity's: the
display gets the default camera (the UI only) and the notice. Before, the exported game showed black and
the editor's Game view the camera's world (probed).
