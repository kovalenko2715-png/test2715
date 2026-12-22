// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef BUNDLE_BUNDLECATALOG_H
#define BUNDLE_BUNDLECATALOG_H

// The catalog of exported bundles (docs/specs/content-bundles.md R65) and its comparison with
// what a device has (R66). These are the plain JSON bytes: the signature and the encryption
// around them are the caller's.

#include "Export.h"

#include "json.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace jasperengine::bundle {

    struct CatalogEntry {
        std::string name;
        int64_t stamp = 0;
        std::string version;                    // the project's display version
        std::string file;                       // <name>-<platform>[-<backend>].jbundle
        uint64_t downloadSize = 0;
        uint64_t unpackedSize = 0;
        std::string sha256;                     // of the file, lowercase hex
        std::string contentFormat;              // "<major>.<minor>", as a content manifest's
        std::vector<std::string> modules;       // player modules its content needs
        std::vector<std::string> cppClasses;    // C++ script classes its scenes use
        std::vector<std::string> textureFamilies;  // absent in older catalogs
        bool ownKey = false;                    // R54: opened by a key of its own, not the project's
        std::map<std::string, std::string> data;
        nlohmann::json extra = nlohmann::json::object();   // keys of a newer minor, kept
    };

    struct JASPERENGINE_API BundleCatalog {
        // a newer minor only adds keys; a newer major is refused
        static constexpr int SCHEMA_MAJOR = 1;
        static constexpr int SCHEMA_MINOR = 0;

        std::string platform;
        std::string backend;                    // empty where the platform has one
        std::string shaderLanguage;
        std::vector<CatalogEntry> entries;      // sorted by name
        nlohmann::json extra = nlohmann::json::object();

        std::string toJson() const;
        static bool fromJson(std::string_view bytes, BundleCatalog& out, std::string& error);
    };

    // bundles-<platform>[-<backend>].jcatalog
    JASPERENGINE_API std::string catalogFileName(const std::string& platform, const std::string& backend);

    // R65: exporting a bundle replaces its entry and keeps the others. True when it replaced one
    JASPERENGINE_API bool mergeEntry(BundleCatalog& catalog, const CatalogEntry& entry);

    // What the device has of one bundle name
    enum class InstalledFileState : uint8_t {
        Active,
        PendingRestart,
        Disabled,
        Locked,         // installed, waiting for its own key (R54)
        Unusable,       // on the device and refused: needs_update, corrupt, bad_signature ... (its status says)
        Other,          // superseded: on the device, not in use
    };
    struct InstalledFile {
        int64_t stamp = 0;
        InstalledFileState state = InstalledFileState::Other;
        // Unusable: the file's status word and why
        std::string status;
        std::string reason;
    };
    struct InstalledBundle {
        std::string name;
        int64_t stampInUse = 0;                 // 0: none of that name is in use
        bool embedded = false;                  // the one in use is the build's
        std::vector<InstalledFile> files;       // its files in data://bundles/
        std::string status;                     // the status of the device's build of that name ("" none)
    };

    // Whether this player can mount an entry (R25 decides; the caller supplies it)
    struct Compatibility {
        enum class Code : uint8_t {
            Ok,
            NeedsAppUpdate,
            WrongPlatform,
        };
        Code code = Code::Ok;
        std::string reason;
    };
    using CompatibilityCheck = std::function<Compatibility(const CatalogEntry&)>;

    enum class CompareStatus : uint8_t {
        NotInstalled,
        UpdateAvailable,
        UpToDate,
        InstalledNewer,
        Disabled,
        Incompatible,
        // the catalog's build is on the device and refused there (its status in fileStatus): not
        // to download again (a deviation from R66's list, recorded in the spec)
        InstalledUnusable,
    };
    JASPERENGINE_API const char* compareStatusName(CompareStatus status);
    // needs_app_update or wrong_platform; empty for Ok
    JASPERENGINE_API const char* compatibilityCodeName(Compatibility::Code code);

    struct CompareRow {
        std::string name;
        std::string file;
        std::string version;
        uint64_t downloadSize = 0;
        uint64_t unpackedSize = 0;
        std::string sha256;
        std::map<std::string, std::string> data;
        int64_t installedStamp = 0;             // the newest in use or waiting for a restart; 0 none
        int64_t catalogStamp = 0;
        bool ownKey = false;
        CompareStatus status = CompareStatus::NotInstalled;
        Compatibility::Code code = Compatibility::Code::Ok;   // set when Incompatible
        std::string fileStatus;                 // InstalledUnusable: the device file's status word
        std::string reason;
        std::string installedStatus;            // the device's build of that name ("" none)
        // where to download it in data://bundles/: unique per build, so the file in use (and the
        // one startup protection falls back to, R31) is never overwritten
        std::string downloadFile;
    };

    // "<name>-<stamp>.jbundle"
    JASPERENGINE_API std::string downloadFileName(const std::string& name, int64_t stamp);

    struct CompareTarget {
        std::string platform;
        std::string backend;
    };

    // R66: one row per entry, in the catalog's order. A catalog of another platform or backend
    // gives no rows and false with `error`. A null `check` takes every entry as mountable. When a
    // file of the catalog's exact build is on the device the row is never not_installed or
    // update_available: up_to_date when it is in use, waits for a restart or for its key,
    // disabled when startup protection disabled it, installed_unusable when it is refused.
    JASPERENGINE_API bool compare(const BundleCatalog& catalog, const CompareTarget& target,
                                  const std::vector<InstalledBundle>& installed, const CompatibilityCheck& check,
                                  std::vector<CompareRow>& rows, std::string& error);

}

#endif // BUNDLE_BUNDLECATALOG_H
