// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "BundleSwitch.h"
#if JASPERENGINE_BUNDLES_ENABLED

#include "BundleCatalog.h"

#include <algorithm>
#include <iterator>
#include <stdexcept>

namespace jasperengine::bundle {

using nlohmann::json;

namespace {

    const char* const kEntryKeys[] = {"name", "stamp", "version", "file", "downloadSize", "unpackedSize", "sha256",
                                      "contentFormat", "modules", "cppClasses", "textureFamilies", "key", "data"};
    const char* const kCatalogKeys[] = {"schemaMajor", "schemaMinor", "platform", "backend", "shaderLanguage", "bundles"};

    bool bundleCatalogKnownKey(const std::string& key, const char* const* begin, const char* const* end) {
        return std::any_of(begin, end, [&](const char* known) { return key == known; });
    }

    json bundleCatalogEntryJson(const CatalogEntry& entry) {
        json out = entry.extra;
        out["name"] = entry.name;
        out["stamp"] = entry.stamp;
        out["version"] = entry.version;
        out["file"] = entry.file;
        out["downloadSize"] = entry.downloadSize;
        out["unpackedSize"] = entry.unpackedSize;
        out["sha256"] = entry.sha256;
        out["contentFormat"] = entry.contentFormat;
        out["modules"] = entry.modules;
        out["cppClasses"] = entry.cppClasses;
        if (!entry.textureFamilies.empty()) out["textureFamilies"] = entry.textureFamilies;
        out["key"] = entry.ownKey ? "own" : "project";
        out["data"] = entry.data;
        return out;
    }

    CatalogEntry bundleCatalogEntryFrom(const json& in) {
        CatalogEntry entry;
        entry.name = in.at("name").get<std::string>();
        if (entry.name.empty()) throw std::runtime_error("an entry has no name");
        entry.stamp = in.at("stamp").get<int64_t>();
        entry.version = in.value("version", std::string());
        entry.file = in.at("file").get<std::string>();
        entry.downloadSize = in.value("downloadSize", uint64_t(0));
        entry.unpackedSize = in.value("unpackedSize", uint64_t(0));
        entry.sha256 = in.at("sha256").get<std::string>();
        entry.contentFormat = in.at("contentFormat").get<std::string>();
        entry.modules = in.value("modules", std::vector<std::string>{});
        entry.cppClasses = in.value("cppClasses", std::vector<std::string>{});
        entry.textureFamilies = in.value("textureFamilies", std::vector<std::string>{});
        const std::string key = in.value("key", std::string("project"));
        if (key != "project" && key != "own") throw std::runtime_error("bundle " + entry.name + " has key '" + key + "'");
        entry.ownKey = key == "own";
        entry.data = in.value("data", std::map<std::string, std::string>{});
        for (const auto& [name, value] : in.items())
            if (!bundleCatalogKnownKey(name, std::begin(kEntryKeys), std::end(kEntryKeys))) entry.extra[name] = value;
        return entry;
    }

    bool bundleCatalogByName(const CatalogEntry& a, const CatalogEntry& b) { return a.name < b.name; }

}

std::string BundleCatalog::toJson() const {
    json out = extra;
    out["schemaMajor"] = SCHEMA_MAJOR;
    out["schemaMinor"] = SCHEMA_MINOR;
    out["platform"] = platform;
    out["backend"] = backend;
    out["shaderLanguage"] = shaderLanguage;
    // sorted, so the same entries always give the same bytes (R10)
    std::vector<const CatalogEntry*> sorted;
    for (const CatalogEntry& entry : entries) sorted.push_back(&entry);
    std::sort(sorted.begin(), sorted.end(), [](const CatalogEntry* a, const CatalogEntry* b) { return a->name < b->name; });
    json list = json::array();
    for (const CatalogEntry* entry : sorted) list.push_back(bundleCatalogEntryJson(*entry));
    out["bundles"] = std::move(list);
    return out.dump(2);
}

bool BundleCatalog::fromJson(std::string_view bytes, BundleCatalog& out, std::string& error) {
    const json in = json::parse(bytes.begin(), bytes.end(), nullptr, false);
    if (in.is_discarded() || !in.is_object()) {
        error = "the bundle catalog is not valid JSON";
        return false;
    }
    try {
        const int major = in.value("schemaMajor", 0);
        if (major < 1) {
            error = "the bundle catalog has no schemaMajor";
            return false;
        }
        if (major > SCHEMA_MAJOR) {
            error = "the bundle catalog is schema " + std::to_string(major) + ", this player reads " + std::to_string(SCHEMA_MAJOR) +
                    ": the game needs an app update to read it";
            return false;
        }
        BundleCatalog catalog;
        catalog.platform = in.at("platform").get<std::string>();
        catalog.backend = in.value("backend", std::string());
        catalog.shaderLanguage = in.value("shaderLanguage", std::string());
        for (const json& item : in.value("bundles", json::array())) {
            CatalogEntry entry = bundleCatalogEntryFrom(item);
            for (const CatalogEntry& seen : catalog.entries)
                if (seen.name == entry.name) throw std::runtime_error("bundle " + entry.name + " is listed twice");
            catalog.entries.push_back(std::move(entry));
        }
        std::sort(catalog.entries.begin(), catalog.entries.end(), bundleCatalogByName);
        for (const auto& [key, value] : in.items())
            if (!bundleCatalogKnownKey(key, std::begin(kCatalogKeys), std::end(kCatalogKeys))) catalog.extra[key] = value;
        out = std::move(catalog);
        return true;
    } catch (const std::exception& e) {
        error = std::string("the bundle catalog is damaged: ") + e.what();
        return false;
    }
}

std::string catalogFileName(const std::string& platform, const std::string& backend) {
    return "bundles-" + platform + (backend.empty() ? "" : "-" + backend) + ".jcatalog";
}

bool mergeEntry(BundleCatalog& catalog, const CatalogEntry& entry) {
    for (CatalogEntry& existing : catalog.entries) {
        if (existing.name == entry.name) {
            existing = entry;
            return true;
        }
    }
    catalog.entries.insert(std::upper_bound(catalog.entries.begin(), catalog.entries.end(), entry, bundleCatalogByName), entry);
    return false;
}

const char* compareStatusName(CompareStatus status) {
    switch (status) {
        case CompareStatus::NotInstalled: return "not_installed";
        case CompareStatus::UpdateAvailable: return "update_available";
        case CompareStatus::UpToDate: return "up_to_date";
        case CompareStatus::InstalledNewer: return "installed_newer";
        case CompareStatus::Disabled: return "disabled";
        case CompareStatus::Incompatible: return "incompatible";
        case CompareStatus::InstalledUnusable: return "installed_unusable";
    }
    return "";
}

const char* compatibilityCodeName(Compatibility::Code code) {
    switch (code) {
        case Compatibility::Code::Ok: return "";
        case Compatibility::Code::NeedsAppUpdate: return "needs_app_update";
        case Compatibility::Code::WrongPlatform: return "wrong_platform";
    }
    return "";
}

std::string downloadFileName(const std::string& name, int64_t stamp) {
    return name + "-" + std::to_string(stamp) + ".jbundle";
}

bool compare(const BundleCatalog& catalog, const CompareTarget& target, const std::vector<InstalledBundle>& installed,
             const CompatibilityCheck& check, std::vector<CompareRow>& rows, std::string& error) {
    rows.clear();
    if (catalog.platform != target.platform || (!catalog.backend.empty() && catalog.backend != target.backend)) {
        const std::string theirs = catalog.platform + (catalog.backend.empty() ? "" : "-" + catalog.backend);
        error = "the bundle catalog is for " + theirs + ", this player is " + target.platform + "-" + target.backend +
                ": compare " + catalogFileName(target.platform, target.backend) + " instead";
        return false;
    }

    for (const CatalogEntry& entry : catalog.entries) {
        CompareRow row;
        row.name = entry.name;
        row.file = entry.file;
        row.version = entry.version;
        row.downloadSize = entry.downloadSize;
        row.unpackedSize = entry.unpackedSize;
        row.sha256 = entry.sha256;
        row.data = entry.data;
        row.catalogStamp = entry.stamp;
        row.ownKey = entry.ownKey;
        row.downloadFile = downloadFileName(entry.name, entry.stamp);

        const InstalledBundle* bundle = nullptr;
        for (const InstalledBundle& candidate : installed)
            if (candidate.name == entry.name) bundle = &candidate;

        bool present = false;
        const InstalledFile* exact = nullptr;
        int64_t newest = 0;
        if (bundle) {
            present = bundle->stampInUse > 0 || !bundle->files.empty();
            newest = bundle->stampInUse;
            for (const InstalledFile& file : bundle->files) {
                if (file.stamp == entry.stamp) exact = &file;
                if (file.state == InstalledFileState::Active || file.state == InstalledFileState::PendingRestart)
                    newest = std::max(newest, file.stamp);
            }
        }
        row.installedStamp = newest;
        if (bundle) row.installedStatus = bundle->status;

        // in this order: a build the device disabled must not be downloaded again in a loop, and
        // what the device already has needs no compatibility verdict
        if (exact && exact->state == InstalledFileState::Disabled) {
            row.status = CompareStatus::Disabled;
            rows.push_back(std::move(row));
            continue;
        }
        if (newest == entry.stamp && newest > 0) {
            row.status = CompareStatus::UpToDate;
            rows.push_back(std::move(row));
            continue;
        }
        if (newest > entry.stamp) {
            row.status = CompareStatus::InstalledNewer;
            rows.push_back(std::move(row));
            continue;
        }
        // the build is here already: downloading it again changes nothing
        if (exact && exact->state == InstalledFileState::Locked) {
            row.status = CompareStatus::UpToDate;
            rows.push_back(std::move(row));
            continue;
        }
        if (exact && exact->state == InstalledFileState::Unusable) {
            row.status = CompareStatus::InstalledUnusable;
            row.fileStatus = exact->status;
            row.reason = exact->reason;
            rows.push_back(std::move(row));
            continue;
        }
        const Compatibility compatibility = check ? check(entry) : Compatibility{};
        if (compatibility.code != Compatibility::Code::Ok) {
            row.status = CompareStatus::Incompatible;
            row.code = compatibility.code;
            row.reason = compatibility.reason;
        } else if (!present) {
            row.status = CompareStatus::NotInstalled;
        } else {
            row.status = CompareStatus::UpdateAvailable;
        }
        rows.push_back(std::move(row));
    }
    return true;
}

}  // namespace jasperengine::bundle

#endif  // JASPERENGINE_BUNDLES_ENABLED
