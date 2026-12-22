# Editor tools for agents: colours, curves, templates, recording, presets, Scene Check

Served as `jasper://docs/editor-tools`. The user documentation is `docs/editor/color-picker.md`,
`curves.md`, `project-hub.md` and `recorder.md`; the design is
`docs/specs/S27-editor-tools.md`. `record_game`, `sample_view_color`, `edit_swatches`,
`list_curve_presets` and `evaluate_curve` are the `editor_tools` group (`tool_groups` enable
`["editor_tools"]` lists them), with `clear_project_leftovers`; `create_project {template}`,
`list_project_templates` and `import_project` are core.

## Colours

Any colour property (`set_properties`, `create_entity` values, `set_scene_settings`, material
values) takes:

- `[r, g, b(, a)]`: the field's own space, unchanged (stored colours are linear, UI ones too:
  `get_entity` shows what is stored).
- `"#RRGGBB"` / `"#RRGGBBAA"`: sRGB, converted to linear for a linear field.
- `{"srgb": [r, g, b(, a)]}` or `{"linear": [...]}`: say the space; converted to the field's.
- `"intensity": stops` with any of the forms above (`{"hex": "#FF8000", "intensity": 2}`):
  multiplies by 2^stops; HDR fields only (light colours, emission), else an error.

`sample_view_color {view, x, y}` reads one pixel of the Game or Scene view (screenshot's pixel
coordinates, from the top left) as `{hex, srgb, linear}`: what the eyedropper takes. Use it to
check a colour on screen exactly instead of guessing from a screenshot.

`edit_swatches` lists and edits the Color window's swatch libraries: `scope` user (this
computer) or project (`EditorSettings/Swatches/*.colors`, in version control).

## Curves and gradients

A curve value is JSON: `[[time, value, inTangent, outTangent, mode?], ...]`. `null` for a tangent
is a step (Constant). With a wrap: `{"keys": [...], "preWrapMode": "loop", "postWrapMode":
"pingPong"}` (clamp, loop, pingPong, linear, loopWithOffset). `mode` is `clampedAuto`, `auto`,
`free` (the default, omitted), `linear`, `constant`, or `in:<mode>,out:<mode>[,broken]`; Auto
and Clamped Auto keys get their tangents computed, whatever you send. A gradient is
`{"colorKeys": [[t, r, g, b]], "alphaKeys": [[t, a]], "mode": "blend"|"fixed", "linear": bool}`
with sRGB 0-1 colours, at most 8 keys of each. Errors name the path (`keys[2][4]`).

- Tween ease along a curve: `set_properties` `{"tween": {"function": "curve", "curve": [...]}}`
  (the value over the normalized time 0-1; overshoot above 1 is fine).
- Particle modules take the particle effect JSON (`jasper://docs/particles`): min-max values
  `{mode, ...}` with these curves and gradients.
- `evaluate_curve {entity, component, property, times, random}` evaluates the stored value as
  the runtime does (a curve, a min-max curve or gradient at `random`, or a particle field such as
  `sizeOverLifetime.size`): check a curve before playing.
- `list_curve_presets`: the Curve window's presets (over 0-1 x 0-1), to start from.

## Projects from templates

- `list_project_templates`: `empty`, `3d`, `2d`, `ui` and the user's own (File > Save Project as
  Template). `create_project {path, name, template}` copies one, opens it on its start scene and
  returns its scenes. Without `template` the project is empty with one untitled 3D scene, as
  before.
- `import_project {source, path}`: a `.zip` or a Git URL (`https://`, `ssh://`,
  `user@host:path`) into the folder `path`, then opens it. A refused archive (absolute paths,
  `..`, links, too big) or a failed clone leaves nothing behind.
- A stopped editor's `<name>.importing` staging folders go by themselves at the next start, and a
  running editor's are never touched. One with no owner marker may hold a user's files: results list
  it in `leftovers`, and `clear_project_leftovers {remove}` deletes it once the user agrees.
- While the editor shows the Project Hub without a project, project tools answer "No project is
  open"; `create_project`, `open_project`, `import_project` and `clear_project_leftovers` work.

## Recording the game

`record_game` records the Game view as a job: it enters Play when needed, runs the game at
exactly 1/fps per frame (frame k is game time k/fps; `Time.time`, `Time.frameCount` and the
shader clock start at 0 with Play, so two takes of a scene see the same clocks) and writes:

- `format: "png"`: a sequence `Recordings/<Scene>_<Take>/frame_0000.png...` (no FFmpeg needed);
- `"mp4"` (H.264) or `"mov"` (ProRes 422 HQ): through the user's FFmpeg (`JASPER_FFMPEG`,
  Preferences > External Tools, or PATH). Without one the call fails saying so: use png.

`frames` or `seconds`, from `start_frame` (0 = Play's first frame); `width`/`height` (default:
the Recorder window's resolution); `audio: true` mixes the game's sound in (from Play's start
only). The result is the sidecar (`frames, fps, width, height, encoder, scene, take,
startFrame, warnings, wallSeconds`) with `files` or `movie`; `<output>.recording.json` holds the
same. `report` compares the time taken with the `estimate` the job got at submit and lists its
`fallbacks` (another encoder than libx264, a clamped size or fps, audio dropped, `output`: the
movie's name was taken): tell the user. A movie whose name exists becomes `<name> (2)` unless
`overwrite: true`. `get_job` reports `progress` (frames recorded of those asked). `cancel_job`
stops early and still finalises. A `play` `fixed_fps` is replaced while recording and restored
after (`overrode_fixed_fps`).

The take fails when Play ends before its last frame (a script crash): the text names the last
error, the frames recorded stay in the output. Recording a paused Play records the frozen game
with its UI going on (a warning); `play action resume` first to record gameplay. A Lua file saved
during a take reloads in it (at a frame the sidecar does not record). `shadows_debug_view:
"shadow_factor"` records the main light's lit fraction as grey (a shadow mask); `"cascades"` tints
each cascade, as the Scene view's debug view.

Fresh recordings restart the recorded stack's HTML UI documents at the current UI epoch
before Play initializes scripts. CSS and `anime` begin at their relative time zero, hold
during loading and advance by exactly 1/fps for each game frame; other documents keep their
clock origin. `anime`'s `clock = "game"` follows the fixed scaled game delta. Recording
mid-Play preserves the current UI origin; finishing releases the UI clock at its last
recorded time so playback continues smoothly, or restores a clock that was already pinned.

From a shell: `jasperengine-editor call --project P record_game --frames 90 --format mp4 --output out.mp4`.

Check a recording by reading back a frame (`view_asset` on a PNG) or the sidecar's frame count;
don't compare movie bytes (encoders differ).

## Presets and default presets

A **Preset** (`.preset`) holds one component's values. `copy_component {save_preset: "Presets/Sun.preset", exclude: [...]}`
saves one (GameObject references are left out, asset references kept); `paste_component {preset, exclude}` applies it to
GameObjects that have that component, as one undo step, and lists the properties it `changed`. A GameObject without the
component fails naming the preset's component: `add_component` first. Excluded properties keep each GameObject's value.

Default presets are the Preset Manager's rows, `set_project_settings {"values": {"editor.preset_manager": [{component,
preset, filter}]}}`: `add_component` and `create_entity` apply the first row of each component whose `filter` (a name glob)
matches, in the same undo step (`presets_applied` in the result); what a `create_entity` type sets itself (a point light's
type) stays. Edit a preset by saving it again from a GameObject, or with `write_file` (YAML: `preset: {component,
excluded, values}`).

## Scene Check

`check_level` without `entity` checks the whole scene (Window > General > Scene Check for people): dead and unset
references, missing assets, stacked duplicates (same parent, components, values, children and transform), zero scales;
`empty_objects` when listed. `fix: ["all"]` previews, `output: true` applies as one undo step. A copy that something
references, or that sits inside a prefab instance, is reported but not fixed (`cant_fix` says what to do). Rules and the
tilemap checks: `jasper://docs/tilemaps`.
