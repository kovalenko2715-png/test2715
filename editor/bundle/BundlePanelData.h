// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// What Build Settings > Bundles and the MCP build tools show of the project's bundles
// (docs/specs/content-bundles.md R13, R27, R38, R39, R44): each bundle's computed contents, and the
// signing key's state. The one seam between those surfaces and the bundle export: describe() runs
// the closure here; signing() and createKey() are the export's key functions (the public key list
// in EditorSettings/BundleSigning.yaml, the secret key file outside the project).

#include "ShippingTypes.h"
#include "bundle/BundleClosure.h"
#include "bundle/BundleDefinition.h"
#include "bundle/BundleKeys.h"
#include "bundle/BundlePlay.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace jasperengine::editor {

    class Project;

    struct BundlePanelFile {
        std::string path;                   // project-relative
        uint64_t bytes = 0;                 // the source file's size
        std::string reason;                 // why the bundle holds it, in words
        std::vector<std::string> alsoIn;    // the other bundles that hold it, base first
    };

    struct BundlePanelInfo {
        std::string name;                   // "base" first
        std::vector<std::string> scenes;    // project-relative paths
        size_t extraPaths = 0;
        bool includeInBuild = false;        // base: always
        BundleKey key = BundleKey::Project;
        // the closure's files with their source sizes: an estimate of what the export cooks, which
        // differs per platform (textures, shaders) and is compressed (R49)
        uint64_t bytes = 0;
        uint64_t alsoInBytes = 0;           // of those, the files another bundle holds too
        std::vector<BundlePanelFile> files; // by path
        std::vector<BundleDiagnostic> warnings;
        // what stops its export, each naming its fix: the definition's findings, then the closure's
        std::vector<BundleDiagnostic> errors;
        // R40: this user's Simulate Not Installed (never base)
        bool simulateNotInstalled = false;
        // R41: what its scenes opened in Play that it does not hold now (the Play trace), by path
        std::vector<PlayTraceEntry> playTraceMissing;
    };

    struct BundleSigningInfo {
        bool hasKey = false;                // false: no bundle can be exported
        std::string fingerprint;            // the signing public key's
        std::string keyId;                  // its id in EditorSettings/BundleSigning.yaml
        std::string contentKeyId;           // the content key's id (R53, R64), "" none
        std::string secretKeyFrom;          // where the secret key file is read from, in words
        std::filesystem::path secretKeyFile;
        // R27, R39, R64: every listed key, the signing one and the current content key marked, and
        // whether this computer's secret key file holds it (only those can sign or encrypt)
        std::vector<BundleKeyInfo> keys;
        std::vector<BundleContentKeyInfo> contentKeys;
    };

    namespace bundlepanel {

        // Every bundle the project defines, base first, for `platform` (main thread: the closure
        // reads the dependency index and the scenes, and every text file it reaches once)
        std::vector<BundlePanelInfo> describe(Project& project, BuildPlatform platform);

        BundleSigningInfo signing(const Project& project);
        // Writes a new key pair: the public key into the project's list as the signing key, the
        // secret key file at `secretKeyFile` (outside the project). False with why.
        // With a key listed already this is a rotation (bundlekeys::ROTATION_WARNING): `activate`
        // false lists the new key without signing with it. `content`: a content key instead
        bool createKey(Project& project, const std::filesystem::path& secretKeyFile, std::string& error, bool activate = true, bool content = false);
        // Where Create Key proposes to save the secret key file: outside the project
        std::filesystem::path defaultSecretKeyFile(const Project& project);

        // Where an export of bundles goes when no folder is named: beside the player build's folder,
        // so a player build (which replaces its folder) never deletes them
        std::filesystem::path outputDirFor(const std::filesystem::path& playerOutputDir);

        // A reason as the Bundles panel and get_build_info word it ("scene", "texture of scenes/A.scene")
        std::string reasonText(const BundleReason& reason);
    }

}
