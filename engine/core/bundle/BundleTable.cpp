// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "BundleSwitch.h"
#if JASPERENGINE_BUNDLES_ENABLED

#include "BundleTable.h"

#include <algorithm>
#include <map>

namespace jasperengine::bundle {

namespace {

    bool tableHas(const std::vector<std::string>& list, std::string_view value) {
        return std::find(list.begin(), list.end(), value) != list.end();
    }

    std::string tableJoin(const std::vector<std::string>& names) {
        std::string out;
        for (const std::string& name : names) out += (out.empty() ? "" : ", ") + name;
        return out;
    }

    std::string tableWho(const BundleManifest& manifest) {
        return "bundle '" + manifest.name + "' (build " + std::to_string(manifest.buildStamp) + ")";
    }

    // the priority order of the header: true when `a` comes before `b`
    bool tableBefore(const BundleCandidate& a, const BundleCandidate& b) {
        const BundleManifest& ma = *a.manifest;
        const BundleManifest& mb = *b.manifest;
        if (ma.buildStamp != mb.buildStamp) return ma.buildStamp > mb.buildStamp;
        if (ma.name != mb.name) return ma.name < mb.name;
        if (a.source != b.source) return a.source == BundleSource::Embedded;
        if (a.path != b.path) return a.path < b.path;
        return a.handle < b.handle;
    }

    bool tableSameBuild(const BundleCandidate& a, const BundleCandidate& b) {
        return a.manifest->name == b.manifest->name && a.manifest->buildStamp == b.manifest->buildStamp && a.source == b.source &&
               a.path == b.path;
    }

    bool tableIsLua(std::string_view key) {
        return key.size() >= 4 && key.substr(key.size() - 4) == ".lua";
    }

    // two served copies hold the same bytes (an unknown hash is never the same)
    bool tableSameBytes(const BundleFile* a, const BundleFile* b) {
        if (a == b) return true;
        if (!a || !b) return false;
        return !a->sha256.empty() && a->sha256 == b->sha256;
    }

    const LuaFile* tableLuaOf(const BundleManifest& manifest, std::string_view key) {
        const auto it = manifest.lua.find(std::string(key));
        return it == manifest.lua.end() ? nullptr : &it->second;
    }

    const BundleFile* tableFileOf(const BundleManifest& manifest, std::string_view key) {
        const auto it = manifest.files.find(std::string(key));
        return it == manifest.files.end() ? nullptr : &it->second;
    }

    struct TableNeed {
        std::vector<std::string_view> names;                     // sorted, once each
        const std::vector<ScriptProperty>* properties = nullptr;
    };

    // what a bundle uses from each module: the union over its Lua files, and the properties its
    // scenes set on each script (keys point into the manifest)
    std::map<std::string_view, TableNeed> tableNeedsOf(const BundleManifest& m) {
        std::map<std::string_view, TableNeed> needs;
        for (const auto& [file, info] : m.lua) {
            for (const auto& [module, names] : info.uses) {
                TableNeed& need = needs[module];
                for (const std::string& name : names) need.names.push_back(name);
            }
        }
        for (const auto& [script, properties] : m.scriptProperties) needs[script].properties = &properties;
        for (auto& [key, need] : needs) {
            std::sort(need.names.begin(), need.names.end());
            need.names.erase(std::unique(need.names.begin(), need.names.end()), need.names.end());
        }
        return needs;
    }

    struct TableBreak {
        std::vector<std::string> missing;
        int ownCompat = 0;
        int newestCompat = 0;
        bool compatDiffers = false;
        bool singleCopy = false;
        bool hasOwn = false;
        bool broken() const { return !missing.empty() || compatDiffers; }
    };

    // R21: how bundle `m`, needing `need` of `key`, stands against the newest copy, `newest` in
    // `holder`. Copies of the same bytes, or of the same source, never break; a file the export did not
    // analyse is open (R20)
    TableBreak tableBreakOf(const BundleManifest& m, std::string_view key, const TableNeed& need, const BundleManifest& holder,
                            const BundleFile* newest) {
        TableBreak out;
        const BundleFile* own = tableFileOf(m, key);
        out.hasOwn = own != nullptr;
        if (tableSameBytes(own, newest)) return out;
        const LuaFile* newestInfo = tableLuaOf(holder, key);
        const LuaFile* ownInfo = tableLuaOf(m, key);
        // the same source stored two ways (a build's raw file, a .jbundle's compressed one)
        if (own && ownInfo && newestInfo && !ownInfo->sha256.empty() && ownInfo->sha256 == newestInfo->sha256) return out;
        if (newestInfo && !newestInfo->exportsOpen) {
            for (const std::string_view name : need.names)
                if (!tableHas(newestInfo->exports, name)) out.missing.emplace_back(name);
        }
        if (need.properties) {
            for (const ScriptProperty& property : *need.properties) {
                const bool declared = newestInfo && std::find(newestInfo->properties.begin(), newestInfo->properties.end(), property) !=
                                                        newestInfo->properties.end();
                if (!declared) out.missing.push_back(property.name + " (" + property.kind + ")");
            }
        }
        out.ownCompat = ownInfo ? ownInfo->compat : 0;
        out.newestCompat = newestInfo ? newestInfo->compat : 0;
        out.compatDiffers = own && out.ownCompat != out.newestCompat;
        out.singleCopy = (ownInfo && ownInfo->singleCopy) || (newestInfo && newestInfo->singleCopy);
        return out;
    }

    // " lacks a, b and has compat 2 where <own> has 1"
    std::string tableBreakText(const TableBreak& b, const std::string& own) {
        std::string out;
        if (!b.missing.empty()) out += " lacks " + tableJoin(b.missing);
        if (b.compatDiffers) {
            out += std::string(b.missing.empty() ? "" : " and") + " has compat " + std::to_string(b.newestCompat) + " where " + own +
                   " has " + std::to_string(b.ownCompat);
        }
        return out;
    }

    // the refusal of the bundle that supplies the copy `base` cannot use (the base rule of
    // BundleTable.h)
    CandidateStatus tableBaseRefusal(const BundleManifest& supplier, const BundleManifest& base, std::string_view key, TableBreak b) {
        CandidateStatus status;
        status.status = BundleStatus::NeedsUpdate;
        status.module = std::string(key);
        status.reason = tableWho(supplier) + " supplies " + std::string(key) + ", a single-copy module that " + tableWho(base) +
                        " cannot use: its copy" + tableBreakText(b, "base's own") + ": export base again, or '" + supplier.name +
                        "' against the current base";
        status.missing = std::move(b.missing);
        return status;
    }

}

const char* statusName(BundleStatus status) {
    switch (status) {
    case BundleStatus::Active: return "active";
    case BundleStatus::Superseded: return "superseded";
    case BundleStatus::PendingRestart: return "pending_restart";
    case BundleStatus::Disabled: return "disabled";
    case BundleStatus::Locked: return "locked";
    case BundleStatus::NeedsUpdate: return "needs_update";
    case BundleStatus::NeedsAppUpdate: return "needs_app_update";
    case BundleStatus::WrongPlatform: return "wrong_platform";
    }
    return "superseded";
}

// R25, R30, R54: what a candidate is on its own, before any other is looked at
bool BundleTable::usable(int bundle, const PlayerCapabilities& capabilities) {
    const BundleCandidate& candidate = candidateList[size_t(bundle)];
    const BundleManifest& m = *candidate.manifest;
    CandidateStatus& status = statusList[size_t(bundle)];
    const std::string who = tableWho(m);

    std::vector<std::string> missing;
    if (!capabilities.platform.empty() && !m.platform.empty() && m.platform != capabilities.platform) {
        status.status = BundleStatus::WrongPlatform;
        status.reason = who + " was exported for " + m.platform + ", this player runs on " + capabilities.platform + ": export it for " +
                        capabilities.platform;
        return false;
    }
    if (!capabilities.shaderLanguage.empty() && !m.shaderLanguage.empty() && m.shaderLanguage != capabilities.shaderLanguage) {
        status.status = BundleStatus::WrongPlatform;
        status.reason = who + " has " + m.shaderLanguage + " shaders, this player renders with " + capabilities.shaderLanguage +
                        ": export it for this player's graphics backend";
        return false;
    }
    if (!m.textureFamilies.empty()) {
        bool any = false;
        for (const std::string& family : m.textureFamilies) any = any || tableHas(capabilities.textureFamilies, family);
        if (!any) {
            status.status = BundleStatus::WrongPlatform;
            status.reason = who + " has textures for " + tableJoin(m.textureFamilies) + ", this device loads " +
                            tableJoin(capabilities.textureFamilies) + ": export it for this platform";
            return false;
        }
    }
    const std::string format = std::to_string(m.contentMajor) + "." + std::to_string(m.contentMinor);
    const std::string reads = std::to_string(capabilities.contentMajor) + ".x";
    if (m.contentMajor > capabilities.contentMajor) {
        status.status = BundleStatus::NeedsAppUpdate;
        status.reason = who + " is content format " + format + ", this player reads " + reads + ": update the app";
        return false;
    }
    if (m.contentMajor < capabilities.contentMajor) {
        status.status = BundleStatus::NeedsUpdate;
        status.reason = who + " is content format " + format + ", this player reads " + reads +
                        ": export the bundle again with the editor of this player's version";
        return false;
    }
    for (const std::string& module : m.modules)
        if (!tableHas(capabilities.modules, module)) missing.push_back(module);
    if (!missing.empty()) {
        status.status = BundleStatus::NeedsAppUpdate;
        status.reason = who + " needs the player modules " + tableJoin(missing) + ", which this player leaves out: update the app";
        return false;
    }
    for (const std::string& name : m.scriptClasses)
        if (!capabilities.hasScriptClass || !capabilities.hasScriptClass(name)) missing.push_back(name);
    if (!missing.empty()) {
        status.status = BundleStatus::NeedsAppUpdate;
        status.reason = who + " uses the C++ script classes " + tableJoin(missing) + ", which this player does not have: update the app";
        return false;
    }
    if (candidate.disabled) {
        status.status = BundleStatus::Disabled;
        status.reason = who + " made the game fail to start twice and is disabled: Bundles.enable('" + m.name + "') tries it again";
        return false;
    }
    if (candidate.locked) {
        status.status = BundleStatus::Locked;
        status.reason = who + " has a key of its own: the game gives it with Bundles.unlock('" + m.name + "', key)";
        return false;
    }
    return true;
}

// R21, R22: the bundle's view of every module it requires and every script its scenes set
// properties on, against what `served` holds now. False when a single-copy break refuses it (its
// status says why), or, with `supplier`, when the bundle is the base and the copy it cannot use
// comes from another bundle: then `supplier` and `supplierStatus` name that bundle's refusal.
// `keep` instead keeps an active bundle's earlier view (When Mounted)
bool BundleTable::checkLua(int bundle, const std::vector<char>* keep, const BundleTable* previous, std::vector<ViewEntry>& view,
                           std::vector<int>* kept, int* supplier, CandidateStatus* supplierStatus) {
    const BundleManifest& m = manifest(bundle);
    CandidateStatus& status = statusList[size_t(bundle)];
    if (m.lua.empty() && m.scriptProperties.empty()) return true;

    for (const auto& [key, need] : tableNeedsOf(m)) {
        const auto it = served.find(key);
        if (it == served.end() || it->second.bundle == bundle) continue;   // its own copy is the newest
        const int holder = it->second.bundle;
        const BundleManifest& holderManifest = manifest(holder);
        TableBreak b = tableBreakOf(m, key, need, holderManifest, it->second.file);
        if (!b.broken()) continue;

        const std::string detail = "the newest copy, in " + tableWho(holderManifest) + "," + tableBreakText(b, "its own");
        if (!b.singleCopy && b.hasOwn) {
            view.push_back({key, bundle});
            status.privateModules.push_back({std::string(key), tableWho(m) + " uses its own copy of " + std::string(key) + ": " + detail});
            continue;
        }
        if (b.singleCopy && supplier && m.name == "base" && holderManifest.name != "base") {
            *supplier = holder;
            *supplierStatus = tableBaseRefusal(holderManifest, m, key, std::move(b));
            return false;
        }
        const std::string refusal = b.singleCopy ? tableWho(m) + " uses " + std::string(key) + ", a single-copy module, and " + detail
                                                 : tableWho(m) + " holds no copy of " + std::string(key) + " of its own, and " + detail;
        if (keep && (*keep)[size_t(bundle)]) {
            // R19: an active bundle a mount would refuse stays as it was for this session
            const ServedFile before = previous ? previous->resolveLua(bundle, key) : ServedFile{};
            view.push_back({key, before ? before.bundle : bundle});
            status.reason += (status.reason.empty() ? "" : "; ") + refusal + ": it keeps the copy it runs until the next start";
            if (kept && (kept->empty() || kept->back() != bundle)) kept->push_back(bundle);
            continue;
        }
        status.status = BundleStatus::NeedsUpdate;
        status.module = std::string(key);
        status.missing = std::move(b.missing);
        status.reason = refusal;
        status.privateModules.clear();
        return false;
    }
    return true;
}

void BundleTable::accept(int bundle) {
    const BundleManifest& m = manifest(bundle);
    statusList[size_t(bundle)].status = BundleStatus::Active;
    for (const auto& [key, file] : m.files) served.try_emplace(std::string_view(key), Served{bundle, &file});
    for (const BundleScene& scene : m.scenes) sceneList.push_back({bundle, &scene});
    for (const BundlePrefab& prefab : m.prefabs) prefabList.push_back({bundle, &prefab});
    for (const auto& [name, files] : m.stringTables) tableList.push_back({name, bundle, &files});
    if (baseOwner < 0 && m.name == "base") baseOwner = bundle;
}

// each list by its key, the first pushed of a key (the newest) kept
void BundleTable::sortServed() {
    std::stable_sort(sceneList.begin(), sceneList.end(), [](const ServedScene& a, const ServedScene& b) { return a.scene->id < b.scene->id; });
    sceneList.erase(std::unique(sceneList.begin(), sceneList.end(),
                                [](const ServedScene& a, const ServedScene& b) { return a.scene->id == b.scene->id; }),
                    sceneList.end());
    std::stable_sort(prefabList.begin(), prefabList.end(),
                     [](const ServedPrefab& a, const ServedPrefab& b) { return a.prefab->guid < b.prefab->guid; });
    prefabList.erase(std::unique(prefabList.begin(), prefabList.end(),
                                 [](const ServedPrefab& a, const ServedPrefab& b) { return a.prefab->guid == b.prefab->guid; }),
                     prefabList.end());
    std::stable_sort(tableList.begin(), tableList.end(), [](const ServedStringTable& a, const ServedStringTable& b) { return a.name < b.name; });
    tableList.erase(std::unique(tableList.begin(), tableList.end(),
                                [](const ServedStringTable& a, const ServedStringTable& b) { return a.name == b.name; }),
                    tableList.end());
}

void BundleTable::compute(const PlayerCapabilities& capabilities, const std::vector<char>* keep, const BundleTable* previous,
                          std::vector<int>* kept) {
    const size_t count = candidateList.size();
    // the bundles refused because the base cannot use a single-copy module they supply: each
    // found refusal starts the pass again without that bundle, so the next newest copy is tried
    std::vector<char> refusedForBase(count, 0);
    std::vector<CandidateStatus> baseRefusals(count);
    for (;;) {
        statusList.assign(count, CandidateStatus{});
        views.assign(count, {});
        served.clear();
        sceneList.clear();
        prefabList.clear();
        tableList.clear();
        settingsOwner = -1;
        baseOwner = -1;
        if (kept) kept->clear();

        std::vector<int> order;
        order.reserve(count);
        size_t files = 0;
        for (size_t i = 0; i < count; i++) {
            if (!usable(int(i), capabilities)) continue;
            order.push_back(int(i));
            files += candidateList[i].manifest->files.size();
        }
        std::sort(order.begin(), order.end(), [this](int a, int b) { return tableBefore(candidateList[size_t(a)], candidateList[size_t(b)]); });
        served.reserve(files);

        int supplier = -1;
        CandidateStatus supplierStatus;
        for (const int bundle : order) {
            const BundleManifest& m = manifest(bundle);
            if (const int active = activeOf(m.name); active >= 0) {
                CandidateStatus& status = statusList[size_t(bundle)];
                status.status = BundleStatus::Superseded;
                const BundleCandidate& winner = candidateList[size_t(active)];
                status.reason = "build " + std::to_string(winner.manifest->buildStamp) + " of '" + m.name + "' (" +
                                (winner.source == BundleSource::Embedded ? std::string("embedded") : winner.path) + ") is active";
                continue;
            }
            if (refusedForBase[size_t(bundle)]) {
                statusList[size_t(bundle)] = baseRefusals[size_t(bundle)];
                continue;
            }
            std::vector<ViewEntry> view;
            if (!checkLua(bundle, keep, previous, view, kept, &supplier, &supplierStatus)) {
                if (supplier >= 0) break;
                statusList[size_t(bundle)].reason += ": export '" + m.name + "' again against the newest copy";
                continue;
            }
            views[size_t(bundle)] = std::move(view);
            accept(bundle);
            // R18: the newest active bundle's settings (a locked one is not active, R54)
            if (settingsOwner < 0 && !m.settings.is_null()) settingsOwner = bundle;
        }
        if (supplier < 0) break;
        refusedForBase[size_t(supplier)] = 1;
        baseRefusals[size_t(supplier)] = std::move(supplierStatus);
    }
    sortServed();
}

BundleTable BundleTable::build(std::vector<BundleCandidate> candidates, const PlayerCapabilities& capabilities) {
    BundleTable table;
    if (candidates.empty()) return table;
    table.candidateList = std::move(candidates);
    table.compute(capabilities, nullptr, nullptr, nullptr);
    return table;
}

BundleTable::Rebuild BundleTable::rebuild(const BundleTable& current, std::vector<BundleCandidate> candidates,
                                          const PlayerCapabilities& capabilities) {
    Rebuild out;
    out.table.candidateList = std::move(candidates);
    std::vector<char> keep(out.table.candidateList.size(), 0);
    for (size_t i = 0; i < keep.size() && i < current.statusList.size(); i++)
        keep[i] = current.statusList[i].status == BundleStatus::Active ? 1 : 0;
    std::vector<int> kept;
    out.table.compute(capabilities, &keep, &current, &kept);
    out.diff = diff(current, out.table);
    out.diff.keptRefused = std::move(kept);
    std::sort(out.diff.keptRefused.begin(), out.diff.keptRefused.end());
    return out;
}

BundleTable::Rebuild BundleTable::mountWhenMounted(const BundleTable& current, BundleCandidate candidate,
                                                   const PlayerCapabilities& capabilities) {
    std::vector<BundleCandidate> candidates = current.candidateList;
    int index = -1;
    for (size_t i = 0; i < candidates.size(); i++)
        if (tableSameBuild(candidates[i], candidate)) index = int(i);
    if (index < 0) {
        index = int(candidates.size());
        candidates.push_back(std::move(candidate));
    } else {
        candidates[size_t(index)] = std::move(candidate);
    }
    Rebuild out = rebuild(current, std::move(candidates), capabilities);
    out.candidate = index;
    return out;
}

NextStartMount BundleTable::mountAtNextStart(BundleCandidate candidate, const PlayerCapabilities& capabilities) {
    NextStartMount out;
    int index = -1;
    for (size_t i = 0; i < candidateList.size(); i++)
        if (tableSameBuild(candidateList[i], candidate)) index = int(i);
    if (index >= 0 && statusList[size_t(index)].status == BundleStatus::Active) {
        out.candidate = index;
        out.status = BundleStatus::Active;
        out.reason = tableWho(manifest(index)) + " is already active";
        return out;
    }
    if (index < 0) {
        index = int(candidateList.size());
        candidateList.push_back(std::move(candidate));
        statusList.emplace_back();
        views.emplace_back();
    } else {
        candidateList[size_t(index)] = std::move(candidate);
        statusList[size_t(index)] = CandidateStatus{};
        views[size_t(index)].clear();
    }
    out.candidate = index;
    CandidateStatus& status = statusList[size_t(index)];
    const BundleManifest& m = manifest(index);
    if (!usable(index, capabilities)) {
        out.status = status.status;
        out.reason = status.reason;
        return out;
    }
    if (const int active = activeOf(m.name); active >= 0) {
        const BundleManifest& running = manifest(active);
        if (tableBefore(candidateList[size_t(index)], candidateList[size_t(active)])) {
            status.status = BundleStatus::PendingRestart;
            status.reason = tableWho(m) + " replaces the running build " + std::to_string(running.buildStamp) + " at the next start";
        } else {
            status.status = BundleStatus::Superseded;
            status.reason = "build " + std::to_string(running.buildStamp) + " of '" + m.name + "' is active";
        }
        out.status = status.status;
        out.reason = status.reason;
        return out;
    }
    // the base rule: a copy the running base could not use, newer than the one it runs, would
    // refuse this bundle at the next start; it is refused now
    if (baseOwner >= 0 && m.name != "base") {
        const BundleManifest& base = manifest(baseOwner);
        for (const auto& [key, need] : tableNeedsOf(base)) {
            const BundleFile* copy = tableFileOf(m, key);
            const auto it = served.find(key);
            if (!copy || (it != served.end() && !tableBefore(candidateList[size_t(index)], candidateList[size_t(it->second.bundle)]))) continue;
            TableBreak b = tableBreakOf(base, key, need, m, copy);
            if (!b.broken() || !b.singleCopy) continue;
            status = tableBaseRefusal(m, base, key, std::move(b));
            out.status = status.status;
            out.reason = status.reason;
            return out;
        }
    }
    std::vector<ViewEntry> view;
    if (!checkLua(index, nullptr, nullptr, view, nullptr, nullptr, nullptr)) {
        // R19, R22: the running copy of a single-copy module stays; this bundle waits for a start
        status.status = BundleStatus::PendingRestart;
        status.reason += ": restart the game to use it";
        out.status = status.status;
        out.restartRequired = true;
        out.reason = status.reason;
        return out;
    }
    for (const auto& [key, file] : m.files)
        if (!served.count(key)) out.addedPaths.push_back(key);
    for (const BundleScene& scene : m.scenes)
        if (!findScene(scene.id)) out.addedScenes.push_back(scene.id);
    for (const BundlePrefab& prefab : m.prefabs)
        if (!findPrefab(prefab.guid)) out.addedPrefabs.push_back(prefab.guid);
    for (const auto& [name, files] : m.stringTables) {
        const bool known = std::any_of(tableList.begin(), tableList.end(), [&](const ServedStringTable& table) { return table.name == name; });
        if (!known) out.addedStringTables.push_back(name);
    }
    std::sort(out.addedScenes.begin(), out.addedScenes.end());
    out.addedScenes.erase(std::unique(out.addedScenes.begin(), out.addedScenes.end()), out.addedScenes.end());
    std::sort(out.addedPrefabs.begin(), out.addedPrefabs.end());
    out.addedPrefabs.erase(std::unique(out.addedPrefabs.begin(), out.addedPrefabs.end()), out.addedPrefabs.end());
    // try_emplace and the stable sort keep every entry already served; settings wait (R19)
    views[size_t(index)] = std::move(view);
    accept(index);
    sortServed();
    out.status = BundleStatus::Active;
    return out;
}

std::string_view BundleTable::luaHash(std::string_view key, ServedFile copy) const {
    if (!copy || !copy.file) return {};
    const LuaFile* lua = tableLuaOf(manifest(copy.bundle), key);
    if (lua && !lua->sha256.empty()) return lua->sha256;
    return copy.file->sha256;
}

TableDiff BundleTable::diff(const BundleTable& before, const BundleTable& after) {
    TableDiff out;
    auto sameLua = [&](std::string_view key, ServedFile was, ServedFile now) {
        if (tableSameBytes(was.file, now.file)) return true;
        const std::string_view hash = before.luaHash(key, was);
        return !hash.empty() && hash == after.luaHash(key, now);
    };
    for (const auto& [key, now] : after.served) {
        const auto it = before.served.find(key);
        if (it == before.served.end()) {
            out.addedPaths.emplace_back(key);
        } else if (tableIsLua(key)) {
            const Served& was = it->second;
            if (!sameLua(key, {was.bundle, was.file}, {now.bundle, now.file})) out.changedLua.emplace_back(key);
        } else if (!tableSameBytes(it->second.file, now.file)) {
            out.changedFiles.emplace_back(key);
        }
    }
    for (const auto& [key, was] : before.served)
        if (!after.served.count(key)) out.removedPaths.emplace_back(key);
    for (std::vector<std::string>* list : {&out.addedPaths, &out.changedLua, &out.changedFiles, &out.removedPaths})
        std::sort(list->begin(), list->end());

    const size_t common = std::min(before.candidateList.size(), after.candidateList.size());
    for (size_t i = 0; i < common; i++) {
        const bool was = before.statusList[i].status == BundleStatus::Active;
        const bool is = after.statusList[i].status == BundleStatus::Active;
        if (was && !is) out.stoppedBeingActive.push_back(int(i));
        if (!was && is) out.becameActive.push_back(int(i));
        if (!was || !is) continue;
        std::vector<std::string_view> keys;
        for (const ViewEntry& entry : before.views[i]) keys.push_back(entry.key);
        for (const ViewEntry& entry : after.views[i]) keys.push_back(entry.key);
        std::sort(keys.begin(), keys.end());
        keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
        for (const std::string_view key : keys)
            if (!sameLua(key, before.resolveLua(int(i), key), after.resolveLua(int(i), key)))
                out.changedViews.push_back({int(i), std::string(key)});
    }
    for (size_t i = common; i < after.candidateList.size(); i++)
        if (after.statusList[i].status == BundleStatus::Active) out.becameActive.push_back(int(i));

    for (const ServedScene& scene : after.sceneList) {
        const ServedScene* was = before.findScene(scene.scene->id);
        if (!was) {
            out.addedScenes.push_back(scene.scene->id);
        } else if (!(*was->scene == *scene.scene) ||
                   !tableSameBytes(tableFileOf(before.manifest(was->bundle), was->scene->file), tableFileOf(after.manifest(scene.bundle), scene.scene->file))) {
            out.replacedScenes.push_back(scene.scene->id);
        }
    }
    for (const ServedPrefab& prefab : after.prefabList) {
        const ServedPrefab* was = before.findPrefab(prefab.prefab->guid);
        if (!was) {
            out.addedPrefabs.push_back(prefab.prefab->guid);
        } else if (!(*was->prefab == *prefab.prefab) || !tableSameBytes(tableFileOf(before.manifest(was->bundle), was->prefab->file),
                                                                        tableFileOf(after.manifest(prefab.bundle), prefab.prefab->file))) {
            out.replacedPrefabs.push_back(prefab.prefab->guid);
        }
    }
    for (const ServedStringTable& table : after.tableList) {
        const auto was = std::find_if(before.tableList.begin(), before.tableList.end(),
                                      [&](const ServedStringTable& other) { return other.name == table.name; });
        bool same = was != before.tableList.end() && *was->files == *table.files;
        for (size_t f = 0; same && f < table.files->size(); f++) {
            const std::string& file = (*table.files)[f];
            same = tableSameBytes(tableFileOf(before.manifest(was->bundle), file), tableFileOf(after.manifest(table.bundle), file));
        }
        if (!same) out.changedStringTables.emplace_back(table.name);
    }
    static const nlohmann::json none;
    const nlohmann::json& settingsBefore = before.settingsOwner >= 0 ? before.manifest(before.settingsOwner).settings : none;
    const nlohmann::json& settingsAfter = after.settingsOwner >= 0 ? after.manifest(after.settingsOwner).settings : none;
    out.settingsChanged = settingsBefore != settingsAfter;
    return out;
}

int BundleTable::activeOf(std::string_view name) const {
    for (size_t i = 0; i < candidateList.size(); i++)
        if (statusList[i].status == BundleStatus::Active && candidateList[i].manifest->name == name) return int(i);
    return -1;
}

ServedFile BundleTable::find(std::string_view key) const {
    const auto it = served.find(key);
    if (it == served.end()) return {};
    return {it->second.bundle, it->second.file};
}

ServedFile BundleTable::servedCopy(int bundle, std::string_view key) const {
    const BundleFile* file = tableFileOf(manifest(bundle), key);
    if (!file) return {};
    return {bundle, file};
}

ServedFile BundleTable::resolveLua(int bundle, std::string_view key) const {
    if (bundle >= 0 && size_t(bundle) < views.size()) {
        const std::vector<ViewEntry>& view = views[size_t(bundle)];
        const auto it = std::lower_bound(view.begin(), view.end(), key, [](const ViewEntry& entry, std::string_view k) { return entry.key < k; });
        if (it != view.end() && it->key == key) return servedCopy(it->bundle, key);
    }
    return find(key);
}

std::vector<std::string_view> BundleTable::servedKeys() const {
    std::vector<std::string_view> keys;
    keys.reserve(served.size());
    for (const auto& [key, copy] : served) keys.push_back(key);
    std::sort(keys.begin(), keys.end());
    return keys;
}

const ServedScene* BundleTable::findScene(uint32_t id) const {
    const auto it = std::lower_bound(sceneList.begin(), sceneList.end(), id, [](const ServedScene& scene, uint32_t value) { return scene.scene->id < value; });
    return it != sceneList.end() && it->scene->id == id ? &*it : nullptr;
}

const ServedPrefab* BundleTable::findPrefab(std::string_view guid) const {
    const auto it = std::lower_bound(prefabList.begin(), prefabList.end(), guid,
                                     [](const ServedPrefab& prefab, std::string_view value) { return prefab.prefab->guid < value; });
    return it != prefabList.end() && it->prefab->guid == guid ? &*it : nullptr;
}

uint32_t BundleTable::startScene() const {
    return baseOwner >= 0 ? manifest(baseOwner).startScene : 0;
}

}  // namespace jasperengine::bundle

#endif  // JASPERENGINE_BUNDLES_ENABLED
