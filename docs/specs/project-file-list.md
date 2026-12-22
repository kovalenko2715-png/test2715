# The project file list, and the work that read the whole project (issue #515)

The hang reports of an editor on a big project (the Arcade port: 17,831 entries, 41 scenes, 80
prefabs) named three sources once its walks of notes and tools were gone (Excluded Folders):

- collecting the shader keys: `Project::findProjectFiles` walked the whole project about a dozen
  times per scene (each `scriptsMention` read every script again), and every prefab was parsed
  again for every scene: 847 walks, 85 to 104 s, in one session;
- cooking every scene without its cooked file in one frame after the project opened (23 to 33 s),
  each scene followed by a cook of every prefab;
- `ModelUsageIndex::refresh` walking and stating the project every two seconds while models
  waited to cook, and reading every scene and prefab in one frame the first time.

The rule for all of it: the answers do not change, only when they come. The main thread does not
walk the project tree or parse every prefab in one frame.

## 1. The file list

`ProjectFileList` (`editor/project/ProjectFileList.h`) holds what `findProjectFiles` lists. It is
walked once on a worker when the project opens; then each call takes the file watcher's barrier
(`FileWatchService::flushJournal`: every change that completed before it is in the journal) and
applies the journal since the last call: files added, written, removed, renamed, folders renamed
and added. `findProjectFiles` on the main thread filters it, in the order the walk gives.

It walks again, as before, whenever nothing vouches for the journal: no native watcher running on
the project (off, polling, another root), a flush that timed out, a Rescan in the journal (an
overflow, a restart), a `project.yaml` or `tests.yaml` below the root added or removed (they decide
which folders the walk enters), the Excluded Folders changed, or a link met by the walk (its
events come under another path). The walk leaves out what the watcher does (`watch::isExcludedName`:
hidden names, `build` and `node_modules` as written, at any depth), so the journal covers every
folder it lists. A thread other than the main one walks, as before.

Each file has a serial, changed by every event about it: what reads a file keeps what it read
while the serial is the same.

`ProjectChecks::findProjectFiles` (about forty callers, the shader keys' Lua and HTML UI scans
among them) walks by looser rules: it also enters a nested project and the root's Recordings,
EditorSettings and Tests folders. On the main thread, for the open project, it answers from the
list and walks only those folders (`ProjectFileList::checksFiles`), else it walks as before.

### Deviation

The issue asked to reuse the MCP auto-sync's file list. That list tracks code and image files
only (no scenes or prefabs), by its own folder rules, and exists only once an MCP call has taken
its baseline, so it cannot answer `findProjectFiles`. The new list reads the same feed the
auto-sync reads (the watcher's journal, behind the same barrier); the auto-sync is unchanged.

## 2. The shader keys

- The project scripts' text is read once and again only for a file whose serial changed;
  `scriptsMention` answers from it (its answers kept until a script changes).
- The build's prefabs (`collectAllPrefabs` and their contents) are the same for every scene:
  `collectBuildShaderKeys` and `refreshClosedSceneShaderKeys` gather them once per pass, again
  only after a scene's file changed the list.
- What `collectAllPrefabs` reads of a prefab file it has not loaded (its nested prefabs, its
  scripts' prefab properties and C++ scripts) is kept by the file's size and time; the registry
  the keys read of it (linked `.material` files applied) by its serial and the serials of every
  `.material` file.

## 3. The cooked scenes

`updateGeneratedSources` runs a pass: the scenes without their cooked file, the selected and open
scenes first, then the build's, then the rest, one scene per frame (more while 20 ms of the frame
last), then the build's prefabs once, then `game.json` and the build files. The pass is the MCP job
`cook_scenes` (done/total in `editor_status` and `get_job`; `cancel_job` stops it) and the status
bar's "Cooking scenes 3/41" with Cancel. Play and exports do not read these files (Play runs the
scenes in the editor, an export cooks its own); the script build does (`prepareScriptBuild`): it
cooks what the pass has left at once, and says so in the Console. Old cache contents stay valid.

## 4. The model usage index

`ModelUsageIndex` lists the files from the project file list and reads a document or a script
only when its serial changed (without the list: when its size or time changed, as before), with
each model filename resolved once per refresh. The cook queue and the Inspector read on a worker
(`refreshInBackground`): no model cook starts before the index is current, so the cook inputs are
those a refresh on the main thread gives. The MCP tools and the Mesh Audit window refresh at once.

It now lists the files `findProjectFiles` lists: a scene in a hidden folder, a `build` folder below
the root or a nested project, which no build ships, no longer counts.

## 5. Measured

A copy of the Arcade port, the session of #721 (open, idle, three rounds of the calls
`tools/je/je.py` makes, each with Play and Stop), with temporary walk counters:

| | main | #721, nothing excluded | this, nothing excluded | this, `docs` + `tools` excluded |
|---|---|---|---|---|
| "Not responding" reports (longest) | 11 (23 s) | 17 (33 s) | 0 | 0 |
| Whole-project walks of `findProjectFiles` and `ProjectChecks` | 973 | 973 | 4 (1 on a worker) | 4 (1 on a worker) |
| ... after the load | 973 | 973 | 0 | 0 |
| Play start, three rounds | 209 s | 284 s | 85 s | 76 s |
| Stop to idle | | | 0.4 s | 0.4 s |
| First answer after the open (the load) | | | 10.4 s | 9.0 s |
| Open to idle (the cook pass ended) | | | 30.2 s | 28.3 s |
| Slowest answer during the cook pass | | | 1.8 s | 2.1 s |

The four walks left on the main thread: two of the list and one of `ProjectChecks` while the
project loads (the editor's menus and the engine API's Lua stubs ask before the watcher can vouch
for its journal), and the MCP auto-sync's baseline at the first call. Folders named `Trash` in
the port's assets (the watcher leaves them out by name) are walked on each call of the list:
about a millisecond each. The asset database's walks run on workers.

## 6. Tests

- `ProjectFileListTest.TheJournalAnswersAsAColdWalkDoes`: after files added, written, deleted,
  renamed, a folder renamed and one copied in, an Excluded Folder and `node_modules` written to, the
  list, an open scene's shader keys, the build's keys and the model usage equal a cold walk's
  (the watcher stopped, a new index), and no walk was made.
- `ProjectFileListShaderKeys.ClosedScenesReadTogetherAsOneByOne`: the closed scenes' keys read in
  one pass equal those read a scene per call.
- `ProjectCookPassTest.AScenePerFrameWritesWhatOneFrameDid`: the pass writes the files the script
  build's cook writes, the selected scene first; a cancelled pass's rest is cooked by the script
  build.
- `ModelUsage.AReadOnAWorkerGivesTheSameIndex`.

The red control (the list walking every call, the cook pass in one frame, the index read at once)
fails the first, the third and the fourth.
