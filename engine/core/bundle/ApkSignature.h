// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// The signing certificates of an APK file, read from its APK Signing Block (signature schemes v2,
// v3 and v3.1): what an Android game reads of its own installed APK to bind its content key to the
// certificate it was installed with (docs/specs/content-bundles.md R61). Plain file parsing, no
// Android API, so no hook on the platform can answer for it. The signatures themselves are not
// verified here: the package manager verified the installed file when it installed it.

#include "Export.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace jasperengine::bundle {

    struct ApkSigner {
        // the block it came from: 0x7109871a (v2), 0xf05368c0 (v3), 0x1b93ad61 (v3.1)
        uint32_t scheme = 0;
        // the API levels the signer is for (v3, v3.1); v2 states none: 0 to UINT32_MAX
        uint32_t minSdk = 0;
        uint32_t maxSdk = UINT32_MAX;
        // SHA-256 of the signer's first certificate, its DER bytes as stored
        std::array<uint8_t, 32> certificateSha256{};
    };

    // Every signer of every v2, v3 and v3.1 block, in that order. False, with a message, when the
    // file cannot be read, is no ZIP, has no APK Signing Block (a JAR-signed-only APK) or none of
    // those schemes, or anything in them is malformed: every length is checked against what holds
    // it, and nothing is read outside the file.
    JASPERENGINE_API bool apkSigners(const std::filesystem::path& apk, std::vector<ApkSigner>& signers,
                                     std::string* error = nullptr);

    // The signer Android verifies an install with on that API level: a v3.1 signer covering it
    // (API 33 and later), else a v3 one (API 28 and later), else the first v2 signer; null when none
    // applies. Binding to this one, not to any signer listed, keeps a block the platform ignores
    // (an added v3.1 block on an older device) from vouching for a re-signed APK.
    JASPERENGINE_API const ApkSigner* apkSignerForApiLevel(const std::vector<ApkSigner>& signers, uint32_t apiLevel);

    // The distinct certificate digests of apkSigners, in its order
    JASPERENGINE_API bool apkSigningCertificateDigests(const std::filesystem::path& apk,
                                                       std::vector<std::array<uint8_t, 32>>& sha256OfCertificates,
                                                       std::string* error = nullptr);

    // This app's installed base APK, among the files `maps` (the text of /proc/self/maps) shows
    // mapped. `ownCodePath` is the file of this library's code (dladdr): a library Android
    // extracted, `<install>/lib/<abi>/<name>.so`, or one it loads from one of the app's APKs,
    // `<install>/<apk>!/lib/<abi>/<name>.so`. The answer is the mapping that is `<install>/base.apk`,
    // the whole path compared: other packages' APKs are mapped into the process too (a WebView's,
    // Play services' once an SDK installs its Cronet) and may come first. Empty when the code path
    // has neither form or that APK is not mapped: never another package's APK.
    JASPERENGINE_API std::string installedApkPath(std::string_view maps, std::string_view ownCodePath);

}
