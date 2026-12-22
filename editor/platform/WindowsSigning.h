// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// Authenticode signing of a Windows build (Build Settings > Windows > Code Signing, docs/shipping.md
// "Signing Windows builds"): every .exe and .dll the build ships, after its last change, each signature
// verified before the build counts as done. A certificate file (.pfx) is signed with signtool on Windows
// and osslsigncode elsewhere; Azure Artifact Signing with signtool and Microsoft's dlib, on Windows only
// (Microsoft documents no other host). No secret reaches a command the log shows: the log names where the
// password came from, osslsigncode reads it from an owner-only file, and signtool, which takes it on its
// command line only, gets it there and nowhere else.

#include "platform/WindowsCodeSigning.h"

#include <filesystem>
#include <string>
#include <vector>

namespace jasperengine::editor::platform {

    // a tool's arguments, and the same command as the build log shows it (the secret replaced)
    struct SigningCommand {
        std::vector<std::string> args;
        std::string logged;
    };

    // what a build signs with
    struct SigningRequest {
        WindowsCodeSigning settings;
        std::filesystem::path projectDir;   // resolves a relative certificate
        std::filesystem::path workDir;      // the password file and Artifact Signing's metadata, removed after
        // the PFX password entered in the editor for this build (never saved); otherwise the variable
        // settings.passwordEnv names
        bool passwordGiven = false;
        std::string password;
        // tests: the host the commands are for (default: this one) and the tools (default: found as
        // Preferences > External Tools, PATH and the Windows SDK find them)
        bool windowsHost =
#ifdef _WIN32
            true;
#else
            false;
#endif
        std::filesystem::path signtool, osslsigncode, dlib;
    };

    struct SigningOutcome {
        std::string tool;                     // "signtool" or "osslsigncode"
        std::vector<std::string> files;       // signed and verified, relative to the build, '/'-separated
        std::vector<std::string> kept;        // already signed (a vendor's DLL): left as they were
    };

    // the RFC 3161 server a method stamps with when the setting is "" ("none": no timestamp)
    std::string defaultTimestampUrl(const std::string& method);
    std::string timestampUrlOf(const WindowsCodeSigning& settings);
    // a name an environment variable can have (letters, digits, '_', not starting with a digit)
    bool isEnvironmentName(const std::string& name);
    // the certificate as the build opens it: relative to the project
    std::filesystem::path certificatePath(const WindowsCodeSigning& settings, const std::filesystem::path& projectDir);
    // "" or why a certificate must not be used there: inside the project it would be committed with it,
    // or shipped in the game
    std::string certificateRefusal(const std::filesystem::path& certificate, const std::filesystem::path& projectDir);
    // "" or what the settings lack (the certificate, Artifact Signing's endpoint...), naming the fix
    std::string settingsProblem(const WindowsCodeSigning& settings, const std::filesystem::path& projectDir);

    // every .exe and .dll below `root` (any case), relative to it, sorted
    std::vector<std::filesystem::path> signTargets(const std::filesystem::path& root);
    // the size of a PE's certificate table: > 0 when it is signed already; -1 when it is no PE
    long long peCertificateTableSize(const std::filesystem::path& file);

    // signtool's and osslsigncode's commands. passwordSource is what the log says instead of the
    // password ("$JASPER_SIGN_PFX_PASSWORD")
    SigningCommand signtoolPfxCommand(const std::string& signtool, const WindowsCodeSigning& settings, const std::filesystem::path& certificate,
                                      const std::string& password, const std::string& passwordSource, const std::filesystem::path& file);
    SigningCommand signtoolArtifactCommand(const std::string& signtool, const WindowsCodeSigning& settings, const std::filesystem::path& dlib,
                                           const std::filesystem::path& metadata, const std::filesystem::path& file);
    SigningCommand osslsigncodeCommand(const std::string& osslsigncode, const WindowsCodeSigning& settings, const std::filesystem::path& certificate,
                                       const std::filesystem::path& passwordFile, const std::filesystem::path& in, const std::filesystem::path& out);
    std::vector<std::string> signtoolVerifyCommand(const std::string& signtool, const std::filesystem::path& file);
    // osslsigncode checks the chain against caFile (it has no default) and a timestamp's against tsaCaFile:
    // the system's CA certificates (systemCaBundle), or JASPER_SIGN_VERIFY_CAFILE's PEM of roots for the
    // signer (a certificate a company's own CA issued)
    std::vector<std::string> osslsigncodeVerifyCommand(const std::string& osslsigncode, const std::filesystem::path& file,
                                                       const std::filesystem::path& caFile = {}, const std::filesystem::path& tsaCaFile = {});
    // the system's CA certificate bundle (Debian, Fedora, macOS, Homebrew, Alpine paths); empty when none is there
    std::filesystem::path systemCaBundle();
    // the dlib's metadata.json: the account's endpoint, name and certificate profile
    std::string artifactSigningMetadata(const WindowsCodeSigning& settings);

    // "" or why `request` cannot sign on this host now (a tool missing, the password not given), naming
    // what to install or set; what signWindowsFiles checks before it signs anything
    std::string signingBlocker(const SigningRequest& request);
    // Signs `files` (relative to `root`) and verifies each: false with the error, naming the file and the
    // tool's output, at the first that fails
    bool signWindowsFiles(const SigningRequest& request, const std::filesystem::path& root, const std::vector<std::filesystem::path>& files,
                          SigningOutcome& outcome, std::string& error);

}
