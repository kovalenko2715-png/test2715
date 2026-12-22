// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// Content bundles in the editor's Play, the session (docs/specs/content-bundles.md R40, R41, D26).
// In Play the game runs from the project, not from a build: every bundle's content is the
// project's. Project's Play calls begin() at its start (before the scenes register), sceneLoading()
// at each scene load and end() at its stop; the editor runs the game's own work in a GameScope.
//
// The Bundles API in Play (engine BundlePlayHost), call by call:
// - list(), get(name): base and each .bundle, by name, status active, source "embedded", stamp the
//   Play's start (UTC seconds), the project's version, the bundle's Data and scenes. A bundle
//   Simulate Not Installed marks is not there until the game mounts a file of its name (then
//   source "file", its path and the file's stamp).
// - mount(path, options, callback): a .jbundle of the Play data folder's bundles/ (data:// in
//   Play: .jasperengine/user/rundata, or the Play Data session folder). Checked for real, off the
//   main thread: its envelope, its signature against the project's public keys
//   (EditorSettings/BundleSigning.yaml), its manifest against the pack; with Key Own the key the
//   game gives (options.key). Not checked, since the content is the project's: the platform,
//   shader language, texture families, content format, modules and C++ classes (R25); an encrypted
//   file of the project's content key is taken on its signature (Play has no content key). A file
//   of a bundle Simulate Not Installed marks installs it: its scenes register, its files open; the
//   content still comes from the project (nothing of the file is read beyond its envelope and
//   manifest). A file of an installed bundle changes nothing; one of a bundle the project does not
//   define is refused (not_available). Both Apply Updates modes behave alike.
// - info(path): a file of data:// checked as mount checks it; compatible when the project defines
//   that bundle.
// - compare(catalog): a real catalog file, its signature checked against the project's public keys
//   (an encrypted one answers locked: Play has no content key); a bundle not installed is
//   not_installed, an installed one is in use at the Play's stamp (a mounted one at its file's), and
//   an entry the project does not define is incompatible. The catalog's platform is not checked.
//   Each row's path is where a player downloads that build (data://bundles/<name>-<stamp>.jbundle)
//   and its installedStatus "active" for an installed bundle, "" for one not installed. A row is
//   never installed_unusable: a file Play refuses never joins it.
// - unlock(name, key, options, callback): the newest locked file of that name in bundles/, opened
//   with the key and mounted at once under either apply (the callback gets that same result);
//   remember is not kept (Play writes no key). forget(name): nothing to forget, done.
// - remove(name): deletes that name's files from bundles/ (a mounted bundle stays until Stop).
// - enable(name): not_available (Play has no startup protection, R30); markHealthy(): false.
//
// Stop ends the session: a new Play starts with the marked bundles not installed again. The files
// in bundles/ stay as Play's data:// does between sessions: kept in the project's rundata, gone
// with a Clean or snapshot session folder. A file left there is mounted only when the game
// mounts it (a player would find it at its start).
//
// Files only a not installed bundle holds (per the closure: held by it and by no installed bundle)
// do not open for the game: "<path> is in bundle 'x', which is not installed". The closure is
// computed once at begin, before the game's first frame, and only when a bundle is marked; reads of
// the editor's own (no jobs::threadMark) are never refused.
//
// The Play trace (R41), while the project defines a bundle: every content file the game opens
// (ContentReads, the jobs::threadMark of a GameScope) is recorded against the bundle of the scene
// stack loaded at the time. end() compares them with the closure: the files a bundle does not
// hold go to the Console (one warning per bundle) and into PlayTrace, which the Bundles pane and
// get_build_info show.

#include <cstdint>

namespace jasperengine::editor {

    class Project;

    namespace bundleplay {

        // Play starts (preparePlayStartup, main thread, before the scenes register with SceneManager)
        void begin(Project& project, uint32_t playedSceneId);
        // whether Play registers the scene with SceneManager (false: its bundle is not installed)
        bool registers(uint32_t sceneId);
        // a load of this scene's stack starts: what the game opens from now on is its bundle's
        void sceneLoading(Project& project, uint32_t sceneId);
        // Play stopped (main thread): the Play trace compared and kept; nothing of the session stays
        void end(Project& project);

        // The main thread runs the game's own work (its frame, its scripts' start): what it opens,
        // and what the jobs it submits open, is the game's (jobs::threadMark)
        class GameScope {
        public:
            GameScope();
            ~GameScope();
            GameScope(const GameScope&) = delete;
            GameScope& operator=(const GameScope&) = delete;

        private:
            bool previous;
        };

    }

}
