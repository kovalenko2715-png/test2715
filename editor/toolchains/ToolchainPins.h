// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// The shapes of ToolchainHashes.gen.h's tables (tools/toolchains/gen_toolchain_hashes.py writes them from
// tools/toolchains/*.json, which record where each hash came from).

#include <cstdint>
#include <vector>

namespace jasperengine::editor::toolchains::pins {

    struct PinnedArchive {
        const char* tool;       // a tool id (Toolchains.h)
        const char* version;    // the tool's version; an SDK package's path ("platforms;android-36")
        const char* part;       // a tool of several archives: emsdk's "emsdk" "wasm-binaries" "node" "python", the Linux
                                // toolchain's "toolchain" "sysroot"; "" for one
        const char* host;       // "linux-x64" "macos-x64" "macos-arm64" "windows-x64", or "any"
        const char* url;
        const char* sha256;     // "" when not published yet (the Linux toolchain before its release)
        uint64_t size;
        const char* strip;      // the archive's one top-level folder, left out when unpacking ("" for none)
        const char* file;       // emsdk: the name in its downloads/ folder; Gradle: the wrapper's dists/ folder
    };

    struct PinnedSdkPackage {
        const char* tool;
        const char* path;       // sdkmanager's package path
        const char* dir;        // below the SDK
        unsigned int api;       // a platform's API level (0 otherwise)
        const char* licence;    // the licence id it uses
        const char* packageXml; // what sdkmanager writes in package.xml after its namespaces and <license> element
    };

    struct PinnedLicence {
        const char* id;
        const char* acceptedHash; // the line <sdk>/licenses/<id> holds once the user accepted it
        const char* text;
    };

    struct PinTables {
        std::vector<PinnedArchive> archives;
        std::vector<PinnedSdkPackage> sdkPackages;
        std::vector<PinnedLicence> licences;
    };
    // ToolchainHashes.gen.h's tables, or the ones a test put in their place (synthetic archives on a local server)
    const PinTables& tables();
    // nullptr: the compiled-in tables again. The caller keeps `replacement` alive while it is in place.
    void overrideTables(const PinTables* replacement);
    // the compiled-in tables, for a test to copy and change
    const PinTables& compiledTables();

}
