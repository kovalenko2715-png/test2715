// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The bundle catalog (docs/specs/content-bundles.md R65) and Bundles.compare's statuses (R66),
// from a catalog and the picture of what a device has.

#include "bundle/BundleCatalog.h"
#include "serialization/CookedScene.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace BundleCatalogTest_cpp {

using namespace jasperengine;
using namespace jasperengine::bundle;

namespace {

    CatalogEntry catalogEntry(const std::string& name, int64_t stamp) {
        CatalogEntry entry;
        entry.name = name;
        entry.stamp = stamp;
        entry.version = "1.4.2";
        entry.file = name + "-linux.jbundle";
        entry.downloadSize = 26u << 20;
        entry.unpackedSize = 38u << 20;
        entry.sha256 = std::string(64, 'a');
        entry.contentFormat = cook::contentFormatVersion();
        entry.modules = {"physics3d", "video"};
        entry.cppClasses = {"HatSpinner"};
        entry.data = {{"title", "AQUA MOTOR"}, {"order", "2"}};
        return entry;
    }

    BundleCatalog linuxCatalog(const std::vector<CatalogEntry>& entries) {
        BundleCatalog catalog;
        catalog.platform = "linux";
        catalog.backend = "glcore";
        catalog.shaderLanguage = "glsl410";
        for (const CatalogEntry& entry : entries) mergeEntry(catalog, entry);
        return catalog;
    }

    const CompareTarget kLinux{"linux", "glcore"};

    // R25 as the player would apply it to the content format; the rest of R25 is not this test's
    Compatibility formatCheck(const CatalogEntry& entry) {
        if (!cook::readsContentFormat(cook::contentFormatVersion(), entry.contentFormat))
            return {Compatibility::Code::NeedsAppUpdate, "content format " + entry.contentFormat + ", this player reads " + cook::contentFormatVersion()};
        return {};
    }

    CompareRow compareOne(const CatalogEntry& entry, const std::vector<InstalledBundle>& installed,
                          const CompatibilityCheck& check = formatCheck) {
        std::vector<CompareRow> rows;
        std::string error;
        EXPECT_TRUE(compare(linuxCatalog({entry}), kLinux, installed, check, rows, error)) << error;
        EXPECT_EQ(rows.size(), 1u);
        return rows.empty() ? CompareRow{} : rows[0];
    }

}

TEST(BundleCatalog, RoundTripsEveryField) {
    CatalogEntry own = catalogEntry("minigame-n", 1765000200);
    own.ownKey = true;
    own.textureFamilies = {"desktop"};
    const BundleCatalog catalog = linuxCatalog({catalogEntry("aqua-motor", 1765000100), own});
    BundleCatalog back;
    std::string error;
    ASSERT_TRUE(BundleCatalog::fromJson(catalog.toJson(), back, error)) << error;
    EXPECT_EQ(back.toJson(), catalog.toJson());
    EXPECT_EQ(back.platform, "linux");
    EXPECT_EQ(back.backend, "glcore");
    EXPECT_EQ(back.shaderLanguage, "glsl410");
    ASSERT_EQ(back.entries.size(), 2u);
    const CatalogEntry& n = back.entries[1];
    EXPECT_EQ(n.name, "minigame-n");
    EXPECT_EQ(n.stamp, 1765000200);
    EXPECT_EQ(n.version, "1.4.2");
    EXPECT_EQ(n.file, "minigame-n-linux.jbundle");
    EXPECT_EQ(n.downloadSize, 26u << 20);
    EXPECT_EQ(n.unpackedSize, 38u << 20);
    EXPECT_EQ(n.sha256, std::string(64, 'a'));
    EXPECT_EQ(n.contentFormat, cook::contentFormatVersion());
    EXPECT_EQ(n.modules, (std::vector<std::string>{"physics3d", "video"}));
    EXPECT_EQ(n.cppClasses, std::vector<std::string>{"HatSpinner"});
    EXPECT_EQ(n.textureFamilies, own.textureFamilies);
    EXPECT_TRUE(back.entries[0].textureFamilies.empty());
    EXPECT_TRUE(n.ownKey);
    EXPECT_FALSE(back.entries[0].ownKey);
    EXPECT_EQ(n.data.at("title"), "AQUA MOTOR");
    const nlohmann::json json = nlohmann::json::parse(catalog.toJson());
    EXPECT_EQ(json["schemaMajor"], BundleCatalog::SCHEMA_MAJOR);
    EXPECT_EQ(json["bundles"][1]["key"], "own");
    EXPECT_EQ(json["bundles"][0]["key"], "project");
}

TEST(BundleCatalog, KeepsTheKeysOfANewerMinor) {
    nlohmann::json json = nlohmann::json::parse(linuxCatalog({catalogEntry("base", 10)}).toJson());
    json["schemaMinor"] = BundleCatalog::SCHEMA_MINOR + 3;
    json["mirrors"] = {"https://cdn.example/"};
    json["bundles"][0]["minPlayer"] = "2.1";
    BundleCatalog catalog;
    std::string error;
    ASSERT_TRUE(BundleCatalog::fromJson(json.dump(), catalog, error)) << error;
    mergeEntry(catalog, catalogEntry("minigame-n", 20));
    const nlohmann::json written = nlohmann::json::parse(catalog.toJson());
    EXPECT_EQ(written["mirrors"][0], "https://cdn.example/");
    EXPECT_EQ(written["bundles"][0]["minPlayer"], "2.1");
}

TEST(BundleCatalog, RefusesANewerMajorAndDamagedBytes) {
    BundleCatalog catalog;
    std::string error;
    nlohmann::json json = nlohmann::json::parse(linuxCatalog({catalogEntry("base", 10)}).toJson());
    json["schemaMajor"] = BundleCatalog::SCHEMA_MAJOR + 1;
    EXPECT_FALSE(BundleCatalog::fromJson(json.dump(), catalog, error));
    EXPECT_NE(error.find("schema " + std::to_string(BundleCatalog::SCHEMA_MAJOR + 1)), std::string::npos) << error;
    EXPECT_NE(error.find("app update"), std::string::npos) << error;

    const std::vector<std::string> damaged = {
        "{not json",
        "[]",
        "{\"platform\": \"linux\"}",
        R"({"schemaMajor": 1, "platform": "linux", "bundles": [{"stamp": 1, "file": "f", "sha256": "x", "contentFormat": "1.0"}]})",
        R"({"schemaMajor": 1, "platform": "linux", "bundles": [{"name": "a", "stamp": 1, "file": "f", "sha256": "x", "contentFormat": "1.0", "key": "theirs"}]})",
        R"({"schemaMajor": 1, "platform": "linux", "bundles": [{"name": "a", "stamp": 1, "file": "f", "sha256": "x", "contentFormat": "1.0"},
                                                               {"name": "a", "stamp": 2, "file": "g", "sha256": "y", "contentFormat": "1.0"}]})",
    };
    for (const std::string& bytes : damaged) {
        SCOPED_TRACE(bytes);
        error.clear();
        EXPECT_FALSE(BundleCatalog::fromJson(bytes, catalog, error));
        EXPECT_FALSE(error.empty());
    }
}

TEST(BundleCatalog, ExportingABundleAgainReplacesItsEntryAndKeepsTheOthers) {
    BundleCatalog catalog = linuxCatalog({});
    EXPECT_FALSE(mergeEntry(catalog, catalogEntry("minigame-n", 10)));
    EXPECT_FALSE(mergeEntry(catalog, catalogEntry("aqua-motor", 10)));
    ASSERT_EQ(catalog.entries.size(), 2u);
    EXPECT_EQ(catalog.entries[0].name, "aqua-motor");

    CatalogEntry again = catalogEntry("minigame-n", 30);
    again.sha256 = std::string(64, 'b');
    EXPECT_TRUE(mergeEntry(catalog, again));
    ASSERT_EQ(catalog.entries.size(), 2u);
    EXPECT_EQ(catalog.entries[0].stamp, 10);
    EXPECT_EQ(catalog.entries[1].stamp, 30);
    EXPECT_EQ(catalog.entries[1].sha256, std::string(64, 'b'));

    // the bytes do not depend on the order the bundles were exported in
    BundleCatalog other = linuxCatalog({});
    mergeEntry(other, catalogEntry("aqua-motor", 10));
    mergeEntry(other, again);
    EXPECT_EQ(other.toJson(), catalog.toJson());
}

TEST(BundleCatalog, FileNameNamesPlatformAndBackend) {
    EXPECT_EQ(catalogFileName("android", ""), "bundles-android.jcatalog");
    EXPECT_EQ(catalogFileName("windows", "d3d11"), "bundles-windows-d3d11.jcatalog");
}

TEST(BundleCatalog, CompareNotInstalled) {
    const CompareRow row = compareOne(catalogEntry("minigame-n", 100), {{"base", 50, true, {}}});
    EXPECT_EQ(row.status, CompareStatus::NotInstalled);
    EXPECT_STREQ(compareStatusName(row.status), "not_installed");
    EXPECT_EQ(row.installedStamp, 0);
}

TEST(BundleCatalog, CompareUpdateAvailableOverAnOlderFile) {
    const CompareRow row = compareOne(catalogEntry("minigame-n", 100),
                                      {{"minigame-n", 60, false, {{60, InstalledFileState::Active}, {40, InstalledFileState::Other}}}});
    EXPECT_EQ(row.status, CompareStatus::UpdateAvailable);
    EXPECT_STREQ(compareStatusName(row.status), "update_available");
    EXPECT_EQ(row.installedStamp, 60);
    EXPECT_EQ(row.catalogStamp, 100);
}

TEST(BundleCatalog, CompareUpdateAvailableOverAnOlderEmbeddedBundle) {
    const CompareRow row = compareOne(catalogEntry("base", 100), {{"base", 50, true, {}}});
    EXPECT_EQ(row.status, CompareStatus::UpdateAvailable);
    EXPECT_EQ(row.installedStamp, 50);
}

TEST(BundleCatalog, CompareUpToDateInUseOrWaitingForARestart) {
    EXPECT_EQ(compareOne(catalogEntry("base", 100), {{"base", 100, true, {}}}).status, CompareStatus::UpToDate);
    EXPECT_EQ(compareOne(catalogEntry("base", 100), {{"base", 100, false, {{100, InstalledFileState::Active}}}}).status,
              CompareStatus::UpToDate);
    const CompareRow pending = compareOne(catalogEntry("base", 100),
                                          {{"base", 50, true, {{100, InstalledFileState::PendingRestart}}}});
    EXPECT_EQ(pending.status, CompareStatus::UpToDate);
    EXPECT_STREQ(compareStatusName(pending.status), "up_to_date");
    EXPECT_EQ(pending.installedStamp, 100);
}

TEST(BundleCatalog, CompareInstalledNewerForAnOldCatalogPlayedBack) {
    const CompareRow row = compareOne(catalogEntry("base", 100), {{"base", 150, false, {{150, InstalledFileState::Active}}}});
    EXPECT_EQ(row.status, CompareStatus::InstalledNewer);
    EXPECT_STREQ(compareStatusName(row.status), "installed_newer");
    // newer than the catalog's, waiting for a restart
    EXPECT_EQ(compareOne(catalogEntry("base", 100), {{"base", 50, true, {{150, InstalledFileState::PendingRestart}}}}).status,
              CompareStatus::InstalledNewer);
}

TEST(BundleCatalog, CompareDisabledBuildIsNotOfferedAgain) {
    const CompareRow row = compareOne(catalogEntry("base", 100),
                                      {{"base", 50, true, {{100, InstalledFileState::Disabled}}}});
    EXPECT_EQ(row.status, CompareStatus::Disabled);
    EXPECT_STREQ(compareStatusName(row.status), "disabled");
    EXPECT_EQ(row.installedStamp, 50);
    // a disabled newer build is not "installed": the catalog's build is still an update
    EXPECT_EQ(compareOne(catalogEntry("base", 100), {{"base", 50, true, {{200, InstalledFileState::Disabled}}}}).status,
              CompareStatus::UpdateAvailable);
}

TEST(BundleCatalog, CompareIncompatibleCarriesTheCodeAndTheReason) {
    CatalogEntry newerFormat = catalogEntry("minigame-n", 100);
    newerFormat.contentFormat = "99.0";
    const CompareRow row = compareOne(newerFormat, {});
    EXPECT_EQ(row.status, CompareStatus::Incompatible);
    EXPECT_STREQ(compareStatusName(row.status), "incompatible");
    EXPECT_EQ(row.code, Compatibility::Code::NeedsAppUpdate);
    EXPECT_STREQ(compatibilityCodeName(row.code), "needs_app_update");
    EXPECT_NE(row.reason.find("99.0"), std::string::npos) << row.reason;

    // an installed older build does not make an unusable one an update
    const CompareRow overOld = compareOne(newerFormat, {{"minigame-n", 50, false, {{50, InstalledFileState::Active}}}});
    EXPECT_EQ(overOld.status, CompareStatus::Incompatible);

    const CompareRow wrong = compareOne(catalogEntry("minigame-n", 100), {}, [](const CatalogEntry&) {
        return Compatibility{Compatibility::Code::WrongPlatform, "shader language glsl300es, this player runs glsl410"};
    });
    EXPECT_EQ(wrong.status, CompareStatus::Incompatible);
    EXPECT_STREQ(compatibilityCodeName(wrong.code), "wrong_platform");
    EXPECT_EQ(wrong.reason, "shader language glsl300es, this player runs glsl410");
}

TEST(BundleCatalog, CompareRowsCarryWhatTheGameDecidesWith) {
    CatalogEntry entry = catalogEntry("minigame-n", 100);
    entry.ownKey = true;
    std::vector<CompareRow> rows;
    std::string error;
    const BundleCatalog catalog = linuxCatalog({catalogEntry("base", 100), entry});
    ASSERT_TRUE(compare(catalog, kLinux, {{"base", 100, true, {}}}, nullptr, rows, error)) << error;
    ASSERT_EQ(rows.size(), 2u);
    EXPECT_EQ(rows[0].name, "base");
    const CompareRow& row = rows[1];
    EXPECT_EQ(row.name, "minigame-n");
    EXPECT_EQ(row.file, "minigame-n-linux.jbundle");
    EXPECT_EQ(row.version, "1.4.2");
    EXPECT_EQ(row.downloadSize, 26u << 20);
    EXPECT_EQ(row.unpackedSize, 38u << 20);
    EXPECT_EQ(row.sha256, std::string(64, 'a'));
    EXPECT_EQ(row.data.at("title"), "AQUA MOTOR");
    EXPECT_EQ(row.catalogStamp, 100);
    EXPECT_EQ(row.installedStamp, 0);
    EXPECT_TRUE(row.ownKey);
    EXPECT_FALSE(rows[0].ownKey);
    // one file per build, so a download never replaces the file in use (R31)
    EXPECT_EQ(row.downloadFile, "minigame-n-100.jbundle");
    EXPECT_EQ(downloadFileName("base", 4000), "base-4000.jbundle");
    EXPECT_TRUE(row.installedStatus.empty());
}

// R66: the catalog's exact build on the device is never offered for download again: waiting for
// its key it is up to date, refused there it says why (installed_unusable)
TEST(BundleCatalog, CompareTheExactBuildOnTheDeviceIsNeverAnUpdate) {
    InstalledBundle locked{"minigame-n", 50, false, {{50, InstalledFileState::Active}, {100, InstalledFileState::Locked}}, "active"};
    const CompareRow waiting = compareOne(catalogEntry("minigame-n", 100), {locked});
    EXPECT_EQ(waiting.status, CompareStatus::UpToDate);
    EXPECT_EQ(waiting.installedStatus, "active");

    InstalledFile refused{100, InstalledFileState::Unusable, "needs_update", "'minigame-n' uses lua/shared/Economy.lua ...: export it again"};
    const CompareRow unusable = compareOne(catalogEntry("minigame-n", 100), {{"minigame-n", 0, false, {refused}, "needs_update"}});
    EXPECT_EQ(unusable.status, CompareStatus::InstalledUnusable);
    EXPECT_STREQ(compareStatusName(unusable.status), "installed_unusable");
    EXPECT_EQ(unusable.fileStatus, "needs_update");
    EXPECT_EQ(unusable.reason, refused.reason);
    EXPECT_EQ(unusable.installedStatus, "needs_update");

    refused.status = "corrupt";
    const CompareRow corrupt = compareOne(catalogEntry("minigame-n", 100), {{"minigame-n", 50, false, {{50, InstalledFileState::Active}, refused}}});
    EXPECT_EQ(corrupt.status, CompareStatus::InstalledUnusable);
    EXPECT_EQ(corrupt.fileStatus, "corrupt");
    // another build refused is no reason not to offer this one
    refused.stamp = 80;
    EXPECT_EQ(compareOne(catalogEntry("minigame-n", 100), {{"minigame-n", 50, false, {{50, InstalledFileState::Active}, refused}}}).status,
              CompareStatus::UpdateAvailable);
}

TEST(BundleCatalog, CompareRefusesACatalogOfAnotherPlatform) {
    BundleCatalog android = linuxCatalog({catalogEntry("base", 100)});
    android.platform = "android";
    android.backend = "";
    std::vector<CompareRow> rows = {CompareRow{}};
    std::string error;
    EXPECT_FALSE(compare(android, kLinux, {}, nullptr, rows, error));
    EXPECT_TRUE(rows.empty());
    EXPECT_NE(error.find("android"), std::string::npos) << error;
    EXPECT_NE(error.find("bundles-linux-glcore.jcatalog"), std::string::npos) << error;

    // the same platform, another backend
    BundleCatalog vulkan = linuxCatalog({catalogEntry("base", 100)});
    vulkan.backend = "vulkan";
    error.clear();
    EXPECT_FALSE(compare(vulkan, kLinux, {}, nullptr, rows, error));
    EXPECT_NE(error.find("linux-vulkan"), std::string::npos) << error;

    // a platform with one backend names none
    BundleCatalog web = linuxCatalog({catalogEntry("base", 100)});
    web.platform = "web";
    web.backend = "";
    EXPECT_TRUE(compare(web, {"web", "gles3"}, {}, nullptr, rows, error)) << error;
    EXPECT_EQ(rows.size(), 1u);
}

}
