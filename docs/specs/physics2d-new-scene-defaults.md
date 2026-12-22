# Physics 2D: the New Scenes defaults of a project

Owner decision 2026-12-05: the 2D world settings Continuous Chains and Continuous Pairs
(`physics2DContinuousChains`, `physics2DContinuousPairs`, S96 REQ-34 Deviations) are on in new projects.

## Decisions

- **D1 Where.** A project setting, Project Settings > Physics 2D > New Scenes: Continuous Chains and Continuous
  Pairs (`Physics2DNewSceneSettings`, editor/Project.h). It is the value a scene created in the project starts
  with. The scene's own World settings stay as they were; a scene keeps its value once made.
- **D2 Stored.** project.yaml `physics2DNewScenes: {continuousChains, continuousPairs}`, written only when one is
  on. An optional key: missing means both off, every project before it. No format version bump, no migration.
- **D3 Old projects.** Their scenes have no keys (off) and their new scenes start off too, so a new level in an old
  project plays as its existing levels.
- **D4 New projects.** Project creation (`createProjectInDirectory`: File > New Project, the hub's empty project,
  `mcp --create`) writes both on before its first scene is made. The built-in templates are projects the
  editor made (tools/templates/make_project_templates.py), so their project.yaml and scenes carry both on.
- **D5 Scene creation.** Every editor path that makes a new scene goes through `Project::createNewSceneInternal`
  (New Scene menu, create_scene / overwrite, a new project's first scene), which applies the project's values.
- **D6 Surfaces.** Project Settings rows with undo (`ProjectSettingsValuesCmd`); MCP `set_project_settings` /
  `get_project_settings` keys `physics2d.new_scene_continuous_chains` and `physics2d.new_scene_continuous_pairs`;
  the physics guide's World settings row. The values reach builds through the scenes (scene file and the cooked
  record's field table), not through the project.

## Every path that makes a scene

- **D7 Runtime scenes.** A `Scene` a game makes at runtime (Lua `Scene()`, a C++ script's `new Scene`) starts
  with the project's New Scenes values. They reach the runtime by the route the other project-level physics
  settings take (Queries Hit Triggers, the layer matrix): the editor sets them on the engine from the open
  project (`Physics2D::setNewSceneSweeps`, reset when the project closes); a build carries them in game.json
  (`new_scene_continuous_chains`, `new_scene_continuous_pairs`: optional, written only when on, absent = off; no
  version bump) and `player::applySettings` sets them, in the prebuilt player and a Compile build alike.
  `Scene::init` applies them; a scene read from a file or a cooked record then takes the file's values, so an
  old level stays off in any project.
- **D8 Importers.** The map importers (Tiled .tmj/.tmx, LDtk) write into an existing scene or into prefabs and
  never make a scene; the Unity importer (`import_unity_particles`) makes prefabs. None touches a scene's World
  settings, so an imported map keeps its scene's values (made by D5), a re-import does not change them and a
  value set by hand stays. There is no importer that turns a whole Unity project into a JasperEngine project.
- **D9 Copies.** A duplicated scene (Project window copy, AssetOps) is a copy: it keeps its source's values.
  Scene files are not written by the generic file tools (write_files refuses .scene).
