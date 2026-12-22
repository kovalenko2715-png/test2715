# Prefab import off the main thread (proposal)

Follow-up of #1371. Draft: nothing here is implemented.

## 1. Goal

After Play, the editor cooks every closed scene the project's build lacks, one scene a frame.
#1371 moved each scene's file read, parse and migration to a Background job. The decode stays on the
main thread, because the decode builds every prefab instance through `Project::importPrefab`. On
scenes full of prefab instances that import is most of the frame: 343 of 407 ms per scene, measured
on a generated project with 28 nested prefabs and 30 instances per scene. This spec moves the decode,
prefab instances included, to a job, so that only the publish (the cooked file's write) stays on
the main thread.

## 2. Scope

In scope:
- Decoding a closed scene, with its prefab instances, for the cook pass, on a job.
- The cook pass's prefab bakes (`bakePrefabForExport`), on the same kind of job.

Out of scope:
- Loading a scene into the editor: it stays on the main thread.
- Play's runtime copies: `preparePlayStartup` stays a single main-thread task (7303b5d7a5).
- The export's cook (`SceneCooker::cookProject`).

## 3. Current state

- `Project::createRuntimeCloneFromNode` (`editor/Project.cpp`) → `Stream::decodeSceneProjectEntities`
  → `Stream::decodePrefabInstance` (`editor/StreamPrefab.cpp`) → `Project::importPrefab`
  (`editor/project/ProjectPrefabImport.cpp`).
- `importPrefab` reads and writes the project's prefab registry while it builds an instance:
  - the `nextImport*` members;
  - `prefabAssets`, which `loadPrefabAsset` fills;
  - each `Prefab`'s `nextInstanceId` and `instances`;
  - the missing-prefab table (`setMissingPrefab`).
- Open scenes, the Inspector, Prefab Mode and MCP use that registry on the main thread.
- `cleanupPrefabsForScene` drops the probe's instances afterwards, also on the main thread.

## 4. Reference

None outside JasperEngine. Two places in our own code to look at:
- `Scene::init` and `Scene::~Scene` (`engine/core/Scene.cpp`) already support a Scene built by a
  loading thread.
- The cook's write (`FileUtils::writeIfChanged`, Cache durability) is safe on any thread given
  `safewrite::Scope` and `EditorInternal` on that thread.

## 5. Requirements

Functional:
- R1. A closed scene's decode for the cook pass, prefab instances included, runs on a job. It reads a
  snapshot of the prefabs the scene uses (their registries, GUIDs and variant chains), taken on the
  main thread when the job is queued.
- R2. The job writes nothing of the project's prefab registry. Its instances are registered in a
  registry of its own, which goes away with the job.
- R3. The cooked bytes equal those of the main-thread decode, for every scene of the test projects.

Performance:
- R4. After Stop, the cook pass of a project of prefab-heavy scenes keeps every main-thread frame
  under 50 ms. The baseline is about 400 ms, on the project of section 1.

Data & compatibility:
- R5. No format change. Old projects cook as today.

## 6. Design constraints & decisions

- D1. Split `importPrefab` into a core that takes a prefab context (the registry the instance reads
  and the one it writes), and the editor's entry point, which passes the project's registry.
  Editor loads keep using the entry point.
- D2. The snapshot copies only the prefabs the scene's `prefabs` list names, and what those nest. A
  prefab edited after the snapshot makes the job's result stale. The pass then decodes again, as
  its bakes already do after a prefab cook (`cookedPrefabWrites`).
- D3. The publish stays on the main thread: the write, `cookedAny`, and the probe's deletion.

## 7. Acceptance criteria

- AC1. A unit test in `ProjectCookCacheTest`: the decode's prefab import runs off the calling thread,
  and the files equal those of `prepareScriptBuild`'s cook.
- AC2. An MCP case in `test_lifecycle.py`: the main thread's longest stall while a prefab-heavy
  project cooks after Stop, reported through `harness.over_budget` against R4.

## 8. Dependencies & conflicts

- Touches `ProjectPrefabImport.cpp`, `StreamPrefab.cpp` and `Stream.cpp`. Prefab work changes
  these files often.

## 9. Risks & defaults

- `importPrefab` is about 1,500 lines, and some of its paths reach into other project state
  (`resolvePrefabReference`, the asset database). Default: the job resolves references through a
  read-only view taken with the snapshot. A path the view cannot answer falls back to the
  main-thread decode for that scene.
