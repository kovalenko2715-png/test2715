// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// What Protect Content gives a build (docs/specs/content-bundles.md R50, R58, R59, R64): the level
// Build Settings and build_project name, and the one text that says what protection does and does
// not do. Every surface (Build Settings, Project Settings, the docs) quotes PROTECT_CONTENT_TEXT
// rather than its own wording, so no surface claims more than the others.

#include "ShippingTypes.h"
#include "bundle/BundleKeys.h"
#include "bundle/ContentKeyVault.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace jasperengine::editor {

    enum class ProtectionLevel {
        None,       // Protect Content off, or a Development Build
        Basic,      // a prebuilt player: the key's routine is the same in every game (R59)
        Stronger    // a Compile build: a key routine generated for this build (R59)
    };

    // R58, word for word where the editor shows it
    extern const char* const PROTECT_CONTENT_TEXT;

    // `method` is the one the build uses (Auto counts as Prebuilt: it is Auto's usual answer)
    ProtectionLevel protectionLevel(bool protectContent, bool developmentBuild, BuildMethod method);
    const char* protectionLevelName(ProtectionLevel level);    // "none", "basic", "stronger"
    const char* protectionLevelLabel(ProtectionLevel level);   // "None", "Basic", "Stronger"
    // What the level means for this build, one or two sentences; with Protect Content on, the
    // surfaces show PROTECT_CONTENT_TEXT after it
    std::string protectionLevelText(ProtectionLevel level, bool protectContent, bool developmentBuild);

    // What Protect Content gives one release build or bundle export, decided once at its start
    // (R50 to R62): the project's content keys (the current one first, R53), the stamp its content
    // pack and its key routine are made for (R10), the certificates a bound Android build accepts
    // (R61), and how its Lua ships (R55)
    struct BuildProtection {
        ProtectionLevel level = ProtectionLevel::None;
        uint64_t stamp = 0;
        bool stripLuaLineNumbers = false;
        std::vector<BundleContentKey> keys;
        std::vector<jasperengine::bundle::CertificateDigest> certificates;
    };

    // R55: every .lua below `luaDir` replaced by its bytecode, compiled as the chunk the runtime
    // names it ("@<path below luaDir>", so errors keep path:line); other files stay as they are.
    // False with Lua's "path:line: message" for a file that does not compile.
    bool compileLuaTree(const std::filesystem::path& luaDir, bool stripLineNumbers, std::string& error);

    // R61: Allowed Signing Certificates' entries (SHA-256 digests in hex, colons and spaces allowed);
    // false with the entry that is not one
    bool parseCertificateDigests(const std::vector<std::string>& entries, std::vector<jasperengine::bundle::CertificateDigest>& out,
                                 std::string& error);

}
