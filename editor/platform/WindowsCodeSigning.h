// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include <filesystem>
#include <string>

namespace jasperengine::editor {

    // Build Settings > Windows > Code Signing (windows.signing): Authenticode with the developer's own
    // certificate, so a game shipped outside Steam does not show "unknown publisher". Off by default.
    // No secret is stored: the PFX password is read from the environment variable named here (the
    // editor asks for it at build time when that is not set), and Azure Artifact Signing authenticates
    // through Azure's own credential chain (environment, az login)
    struct WindowsCodeSigning {
        static constexpr const char* kDefaultPasswordEnv = "JASPER_SIGN_PFX_PASSWORD";
        bool enabled = false;
        std::string method = "pfx";                  // "pfx" or "artifact_signing"
        std::filesystem::path certificate;           // the .pfx (absolute, or relative to the project)
        std::string passwordEnv = kDefaultPasswordEnv;
        // Azure Artifact Signing: the account's regional endpoint, the account and its certificate profile
        std::string endpoint;
        std::string accountName;
        std::string certificateProfile;
        std::string timestampUrl;                    // "": the method's default RFC 3161 server; "none": no timestamp
        // optional: the signature's program name and its web page (signtool /d /du)
        std::string description;
        std::string descriptionUrl;

        bool operator==(const WindowsCodeSigning&) const = default;
    };

}
