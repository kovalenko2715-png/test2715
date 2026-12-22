# Excluded Folders

A project setting that keeps whole folders of a project out of every editor scan (issue #515).

## 1. Problem

A project folder holds more than assets: notes, screenshots, tools, reference material. The
editor walks the whole project tree in many places (the asset database, the file watcher, the
MCP auto-sync, search, the code editor's file list, project checks, the exporters) and skips only
fixed names: folders starting with `.`, `build`, a nested project, and at the root `Recordings`,
`EditorSettings` and a `Tests` folder holding `tests.yaml` (S27 R31, `Project::isNonAssetDir`).
Everything else gets walked, watched and indexed, and every image in it gets asset identity (a
`.meta` file written next to it). The JasperDev Arcade port keeps 9,493 files (974 MB) in `docs/`
and 1,327 in `tools/` at its root: the editor wrote 4,234 `.meta` files into `docs/` and 235 into
`tools/`, and walked them on project open and in the walks that followed.

## 2. The setting

- **Excluded Folders**, Project Settings > Editor: a list of project-relative globs, with the
  syntax of Exclude From Build (`*` within a folder, `**` across folders, `?` one character; a
  plain folder path names that folder and everything below it). Added and removed like Exclude
  From Build's list; each change is one undo step (`ProjectSettingsValuesCmd`).
- Stored in `project.yaml` as the root key `excludedFolders` (a list), written only when not
  empty. An optional field: old projects load unchanged (none excluded), no version bump.
- MCP: `set_project_settings` / `get_project_settings` key `editor.excluded_folders` (a list of
  globs, validated as Exclude From Build's).
- Invalid entries (empty, absolute, `..`, a backslash) are refused with the fix, as Exclude From
  Build's are.

## 3. One predicate

`ExcludedFolders` (`editor/asset/ExcludedFolders.h`) holds the open project's globs, process-wide
(thread-safe: walkers run on worker threads). `Project` sets it when a project opens and when
the setting changes, and clears it when the project closes.

- `isExcluded(path)`: `path` absolute, or relative to the project root. False for any path outside
  the project, so a walker of another tree (build output, an SDK) can call it safely.
- A folder is excluded when a glob matches its project-relative path or names everything below it
  (`docs`, `docs/**`). A file is excluded when a glob matches it or a folder above it.
- The shared predicates call it, so their callers need nothing more: `Project::isNonAssetDir`,
  `ProjectChecks::isSkippedDir` and `isInSkippedDir`, `AssetTypes::isSkippedDirectoryAt` and
  `AssetTypes::isExcludedFile`. The walkers with an inline name check call it next to that check.
  The PR lists every walker of the project tree and what it does now.

What honours it:

| Part | Effect inside an excluded folder |
|---|---|
| Asset database | Not walked; no file gets identity: no `.meta` written, none read, nothing indexed |
| File watcher | No watch registered inside (inotify watches saved); events from inside dropped |
| MCP auto-sync | Not stat-scanned; journal entries from inside ignored |
| Search index, Project window, folder pickers | Not listed, not searched |
| Code editor, script tools, project checks, MCP asset tools | Not listed, not scanned |
| Exporters and export scans | Never walked, never shipped |

## 4. Decisions

- **References into an excluded folder.** An asset there has no identity, so a reference by GUID
  resolves to nothing (a missing reference, as today). The Missing Assets tracker names it once in
  the Console: the referrer, the path and the Excluded Folders entry that covers it, and
  `list_missing_assets` gives that entry as `excluded_by`. The editor does not intercept a load by
  path (the engine opens files by path everywhere), so such a file may still draw in the editor
  while it exists; it never ships, so a build reports it like any missing file.
- **Exclude From Build** stays the build-only control. An excluded folder also never ships
  (docs/shipping.md says so).
- **Existing `.meta` files** inside a folder that becomes excluded are left as they are: never
  deleted, never read. Nothing is offered automatically; remove them by hand if wanted.
- **Changing the setting** takes effect at once, without restarting: the asset database rescans
  (what became excluded drops out, what became included gets identity), the search index and the
  Project window refresh, the file watcher restarts on the new set, the auto-sync takes a new
  baseline. A walk the poll started before the change can still list the folder's files: its
  refresh drops them as it drops deleted files.
- **Unity's conventions.** A folder whose name starts with `.` is skipped already. A folder whose
  name ends with `~` is not added: projects that hold assets in such folders would lose them on
  update (old projects must load unchanged). An `excludedFolders` entry covers that case.
- **Files the settings name directly** (the Android launcher icon `android.launcherIcon`, the
  window icon): read by path by the exporters, not through the asset database, so they still work
  inside an excluded folder (the PR verifies the launcher icon case).

## 5. Acceptance

- Unit tests: the predicate (globs, folder vs file, paths outside the project, thread safety of
  replacing the set), and each shared walker on a fixture project with an excluded folder holding
  images, a scene and a script: none identified, no `.meta` written, nothing listed by the Project
  window's folder listing or the search index, nothing returned by `findProjectFiles`, no watch.
- MCP test: `set_project_settings editor.excluded_folders` excludes a folder at once (its assets
  leave `list_assets` and `search_assets`, no `.meta` appears, an export does not ship it), and
  clearing the setting brings them back.
- Measured on a copy of the Arcade port, before and after excluding `docs` and `tools`: project
  open, the asset database's first scan, the walks' visits, hang reports, watches.

## 6. Measured

A copy of the Arcade port, a headless editor: open, idle, then three rounds of the MCP calls
`tools/je/je.py` makes (status, console, scenes, Play, input, a Game view screenshot, Lua, Stop).
The same build both times (with temporary walk counters), nothing excluded and then `docs` and
`tools`:

| | nothing excluded | `docs`, `tools` excluded |
|---|---|---|
| Entries per project walk | 17,831 | 6,577 |
| `Project::findProjectFiles` (847 walks) | 104.2 s | 40.7 s |
| `ProjectChecks::findProjectFiles` (126 walks) | 12.8 s | 4.1 s |
| Asset database walks | 2.2 s | 0.5 s |
| File watcher watches | 945 | 493 |
| MCP auto-sync baseline | 945 folders, 7,816 files | 493 folders, 2,927 files |
| New `.meta` files in `docs` | 3 | 0 |
| "Not responding" reports (longest) | 17 (33 s) | 8 (23 s) |
| Play start, three rounds | 284 s | 155 s |

The host was shared with other builds: the times move by tens of percent from run to run (main's
build, nothing excluded: 209 s of Play start); the counts do not.

The stalls left are not walks: the hang reports' stacks show cooking the scenes and prefabs after
open (`Project::writeMissingCookedScenes`), the model usage index (`ModelUsageIndex::refresh`),
and collecting the shader keys after Stop (`Project::collectRequiredShaderKeys` parsing every
prefab, and walking the project once per call through `scriptsMention` and
`scriptsPostProcessingFields`).
