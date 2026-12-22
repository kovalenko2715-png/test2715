// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "VfxMigrations.h"

using namespace jasperengine;

namespace jasperengine::vfx {

VfxMigrations::VfxMigrations(int firstVersion)
    : first(firstVersion) {
}

bool VfxMigrations::add(VfxMigrationStep step) {
    if (!step.apply || step.to != step.from + 1) return false;
    if (step.from != latestVersion()) return false;
    chain.push_back(step);
    return true;
}

void VfxMigrations::removeLast() {
    if (!chain.empty()) chain.pop_back();
}

int VfxMigrations::latestVersion() const {
    return chain.empty() ? first : chain.back().to;
}

bool VfxMigrations::run(Json& root, int fromVersion, int toVersion, VfxMigrationLog& log, std::string* error) const {
    if (fromVersion < first) {
        if (error) *error = "a .vfx version " + std::to_string(fromVersion) + " is older than any this build reads (" + std::to_string(first) + ")";
        return false;
    }
    int version = fromVersion;
    for (const VfxMigrationStep& step : chain) {
        if (version >= toVersion) break;
        if (step.from != version) continue;
        step.apply(root, log);
        log.applied.push_back("v" + std::to_string(step.from) + "->v" + std::to_string(step.to) + " " + step.name);
        version = step.to;
    }
    if (version != toVersion) {
        if (error) *error = "no .vfx migration from version " + std::to_string(version) + " to " + std::to_string(toVersion);
        return false;
    }
    if (root.is_object()) root["version"] = toVersion;
    return true;
}

// The .vfx table: v1 is the first version, so it has no steps. A step a later format change needs
// is appended here, with its fixture in engine/tests/core/fixtures/vfx/.
VfxMigrations& vfxMigrations() {
    static VfxMigrations* table = new VfxMigrations(1);
    return *table;
}

}  // namespace jasperengine::vfx
