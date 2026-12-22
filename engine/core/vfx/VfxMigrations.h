// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef VFX_VFXMIGRATIONS_H
#define VFX_VFXMIGRATIONS_H

// Contract (docs/specs/VFX-visual-effects.md R102)
// - Purpose: the `.vfx` migration table: an ordered chain of `vN -> vN+1` steps run on the parsed
//   JSON before decode (VfxCodec::fromJson), pure, so the engine, the CLI and the tests run it.
// - Rules every step follows: an optional new member, layer kind, field or enum token gets a
//   default and no bump. Renaming, moving or re-typing a member, or changing what a value means,
//   bumps the version, appends one step here and adds its fixture to
//   engine/tests/core/fixtures/vfx/ (VfxMigrationsTest loads every one). A member a step introduces
//   gets the value that keeps old files looking as they did. Every step is idempotent; no step is
//   ever removed.
// - v1 is the first version: the table is empty.
// - Thread-safety: the table is built once; add() at startup or from a test.

#include "Export.h"
#include "vfx/VfxDocument.h"

#include <string>
#include <vector>

namespace jasperengine { namespace vfx {

    // what the steps of one run did
    struct JASPERENGINE_API VfxMigrationLog {
        std::vector<std::string> applied;   // "v1->v2 <name>" per step run
        std::vector<std::string> notes;     // a step's notes, reported as warnings by the codec

        void note(const std::string& text) { notes.push_back(text); }
    };

    struct VfxMigrationStep {
        int from = 0;
        int to = 0;                         // from + 1
        const char* name = "";
        void (*apply)(Json& root, VfxMigrationLog& log) = nullptr;
    };

    class JASPERENGINE_API VfxMigrations {
    public:
        explicit VfxMigrations(int firstVersion = 1);

        // appends a step; false (nothing added) when it does not continue the chain (`from` is not
        // latestVersion()), `to` is not `from + 1`, or `apply` is null
        bool add(VfxMigrationStep step);
        // tests: drops the last step (only steps a test added)
        void removeLast();

        // the newest version the steps reach (firstVersion when there are none)
        int latestVersion() const;
        int firstVersion() const { return first; }
        const std::vector<VfxMigrationStep>& steps() const { return chain; }

        // runs the steps from `fromVersion` up to `toVersion` on `root` and sets its "version";
        // false with `error` when `fromVersion` is older than the table or a step is missing
        bool run(Json& root, int fromVersion, int toVersion, VfxMigrationLog& log, std::string* error) const;

    private:
        int first = 1;
        std::vector<VfxMigrationStep> chain;
    };

    // the `.vfx` table (empty at v1); its latestVersion() is the version the codec writes
    JASPERENGINE_API VfxMigrations& vfxMigrations();

}}

#endif // VFX_VFXMIGRATIONS_H
