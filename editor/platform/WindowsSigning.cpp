// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "WindowsSigning.h"

#include "Out.h"
#include "io/AtomicFile.h"
#include "platform/ExternalTools.h"
#include "util/CommandRunner.h"
#include "util/FileUtils.h"

#include "json.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>

namespace jasperengine::editor::platform {

namespace fs = std::filesystem;

namespace {

    std::string signingUtf8(const fs::path& path) { return FileUtils::pathToUtf8(path); }

    std::string signingExtension(const fs::path& path) {
        std::string ext = path.extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return ext;
    }

    bool signingStartsWith(const std::string& text, const char* prefix) { return text.rfind(prefix, 0) == 0; }

    // the command as one line of the log, each argument quoted when it holds a space
    std::string signingCommandLine(const std::vector<std::string>& args) {
        std::string line;
        for (const std::string& arg : args) {
            if (!line.empty()) line += ' ';
            line += arg.find_first_of(" \t") == std::string::npos && !arg.empty() ? arg : "\"" + arg + "\"";
        }
        return line;
    }

    void addSigningOption(std::vector<std::string>& args, const char* flag, const std::string& value) {
        if (value.empty()) return;
        args.push_back(flag);
        args.push_back(value);
    }

    // a signing tool's run: its output in the build log; on a failure the error ends with its last lines
    bool runSigningTool(const std::vector<std::string>& args, const std::string& logged, const fs::path& dir, std::string& output) {
        Out::build("%s", logged.c_str());
        output.clear();
        CommandRunner runner;
        int code = -1;
        runner.runArgs(args, dir, [&output](const std::string& line) {
            Out::build("%s", line.c_str());
            output += line + "\n";
            if (output.size() > 4000) output.erase(0, output.size() - 4000);
        }, &code);
        if (code == 0) return true;
        output = "exit " + std::to_string(code) + (output.empty() ? std::string() : ":\n" + output);
        return false;
    }

    // osslsigncode's -readpass file: created empty first, so it is owner-only before the password goes in
    // (a temporary sibling would hold it with default permissions); removed with this
    struct PasswordFile {
        fs::path path;
        ~PasswordFile() {
            std::error_code ec;
            if (!path.empty()) fs::remove(path, ec);
        }
        bool write(const fs::path& file, const std::string& value) {
            path = file;
            std::error_code ec;
            fs::remove(path, ec);
            {
                std::ofstream out(path, std::ios::binary);
                if (!out) return false;
            }
            fs::permissions(path, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace, ec);
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            out << value;
            return static_cast<bool>(out);
        }
    };

    // the password and what the log says instead; false when nothing gives it
    bool resolveSigningPassword(const SigningRequest& request, std::string& password, std::string& source) {
        if (request.passwordGiven) {
            password = request.password;
            source = "<the password entered in Build Settings>";
            return true;
        }
        const char* value = request.settings.passwordEnv.empty() ? nullptr : std::getenv(request.settings.passwordEnv.c_str());
        if (!value) return false;
        password = value;
        source = "<$" + request.settings.passwordEnv + ">";
        return true;
    }

    fs::path signingToolOr(const fs::path& given, const ToolLocation& found) { return given.empty() ? found.path : given; }

}

std::string defaultTimestampUrl(const std::string& method) {
    // Artifact Signing's certificates live three days: Microsoft's own authority stamps them
    return method == "artifact_signing" ? "http://timestamp.acs.microsoft.com" : "http://timestamp.digicert.com";
}

std::string timestampUrlOf(const WindowsCodeSigning& settings) {
    if (settings.timestampUrl == "none") return "";
    return settings.timestampUrl.empty() ? defaultTimestampUrl(settings.method) : settings.timestampUrl;
}

bool isEnvironmentName(const std::string& name) {
    if (name.empty() || std::isdigit(static_cast<unsigned char>(name[0]))) return false;
    return std::all_of(name.begin(), name.end(), [](unsigned char c) { return std::isalnum(c) || c == '_'; });
}

fs::path certificatePath(const WindowsCodeSigning& settings, const fs::path& projectDir) {
    if (settings.certificate.empty() || settings.certificate.is_absolute()) return settings.certificate.lexically_normal();
    return (projectDir / settings.certificate).lexically_normal();
}

std::string certificateRefusal(const fs::path& certificate, const fs::path& projectDir) {
    if (certificate.empty() || projectDir.empty()) return "";
    std::error_code ec;
    const fs::path file = fs::weakly_canonical(fs::absolute(certificate, ec), ec);
    const fs::path project = fs::weakly_canonical(fs::absolute(projectDir, ec), ec);
    const fs::path inside = file.lexically_relative(project);
    if (inside.empty() || *inside.begin() == "..") return "";
    return "the certificate " + signingUtf8(certificate) + " is inside the project: move it out of the project folder (there it would be "
           "committed with the project, or shipped in the game)";
}

std::string settingsProblem(const WindowsCodeSigning& settings, const fs::path& projectDir) {
    const std::string where = "Build Settings > Windows > Code Signing";
    if (settings.method != "pfx" && settings.method != "artifact_signing")
        return "the method \"" + settings.method + "\" is unknown: set " + where + " > Method (windows.signing.method: pfx or artifact_signing)";
    const std::string& stamp = settings.timestampUrl;
    if (!stamp.empty() && stamp != "none" && !signingStartsWith(stamp, "http://") && !signingStartsWith(stamp, "https://"))
        return "the timestamp server \"" + stamp + "\" is no http(s) URL: fix " + where + " > Timestamp Server (windows.signing.timestamp_url)";
    if (settings.method == "pfx") {
        if (settings.certificate.empty())
            return "no certificate is set: set " + where + " > Certificate (windows.signing.certificate) to your .pfx file";
        const fs::path certificate = certificatePath(settings, projectDir);
        if (const std::string refusal = certificateRefusal(certificate, projectDir); !refusal.empty()) return refusal;
        std::error_code ec;
        if (!fs::is_regular_file(certificate, ec))
            return "the certificate " + signingUtf8(certificate) + " does not exist: fix " + where + " > Certificate (windows.signing.certificate)";
        if (!isEnvironmentName(settings.passwordEnv))
            return "\"" + settings.passwordEnv + "\" is no environment variable name: set " + where +
                   " > Password Variable (windows.signing.password_env) to the variable that holds the password, never the password";
        return "";
    }
    if (!signingStartsWith(settings.endpoint, "https://"))
        return "Azure Artifact Signing needs its account's endpoint: set " + where +
               " > Endpoint (windows.signing.endpoint), the https:// URI of the account's region, e.g. https://eus.codesigning.azure.net";
    if (settings.accountName.empty())
        return "Azure Artifact Signing needs the account name: set " + where + " > Account Name (windows.signing.account_name)";
    if (settings.certificateProfile.empty())
        return "Azure Artifact Signing needs the certificate profile: set " + where + " > Certificate Profile (windows.signing.certificate_profile)";
    return "";
}

std::vector<fs::path> signTargets(const fs::path& root) {
    std::vector<fs::path> out;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(root, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file(ec) || it->is_symlink(ec)) continue;
        const std::string ext = signingExtension(it->path());
        if (ext == ".exe" || ext == ".dll") out.push_back(it->path().lexically_relative(root));
    }
    std::sort(out.begin(), out.end());
    return out;
}

long long peCertificateTableSize(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    unsigned char head[4096] = {};
    in.read(reinterpret_cast<char*>(head), sizeof head);
    const size_t got = static_cast<size_t>(in.gcount());
    auto u16 = [&](size_t at) { return at + 2 <= got ? static_cast<uint32_t>(head[at] | (head[at + 1] << 8)) : 0u; };
    auto u32 = [&](size_t at) { return at + 4 <= got ? u16(at) | (u16(at + 2) << 16) : 0u; };
    if (got < 64 || head[0] != 'M' || head[1] != 'Z') return -1;
    const size_t pe = u32(0x3C);
    if (pe + 24 > got || head[pe] != 'P' || head[pe + 1] != 'E' || head[pe + 2] != 0 || head[pe + 3] != 0) return -1;
    const size_t optional = pe + 24;
    const uint32_t magic = u16(optional);
    // the data directories (the certificate table is the fifth) of PE32 and PE32+
    const size_t directories = magic == 0x10b ? optional + 96 : magic == 0x20b ? optional + 112 : 0;
    if (!directories || u32(directories - 4) < 5) return -1;
    return static_cast<long long>(u32(directories + 4 * 8 + 4));
}

SigningCommand signtoolPfxCommand(const std::string& signtool, const WindowsCodeSigning& settings, const fs::path& certificate,
                                  const std::string& password, const std::string& passwordSource, const fs::path& file) {
    SigningCommand command;
    std::vector<std::string>& args = command.args;
    args = {signtool, "sign", "/fd", "SHA256", "/f", signingUtf8(certificate)};
    std::vector<std::string> logged = args;
    if (!password.empty()) {
        args.insert(args.end(), {"/p", password});
        logged.insert(logged.end(), {"/p", passwordSource});
    }
    std::vector<std::string> rest;
    if (const std::string stamp = timestampUrlOf(settings); !stamp.empty()) rest.insert(rest.end(), {"/tr", stamp, "/td", "SHA256"});
    addSigningOption(rest, "/d", settings.description);
    addSigningOption(rest, "/du", settings.descriptionUrl);
    rest.push_back(signingUtf8(file));
    args.insert(args.end(), rest.begin(), rest.end());
    logged.insert(logged.end(), rest.begin(), rest.end());
    command.logged = signingCommandLine(logged);
    return command;
}

SigningCommand signtoolArtifactCommand(const std::string& signtool, const WindowsCodeSigning& settings, const fs::path& dlib,
                                       const fs::path& metadata, const fs::path& file) {
    SigningCommand command;
    command.args = {signtool, "sign", "/fd", "SHA256"};
    if (const std::string stamp = timestampUrlOf(settings); !stamp.empty()) command.args.insert(command.args.end(), {"/tr", stamp, "/td", "SHA256"});
    command.args.insert(command.args.end(), {"/dlib", signingUtf8(dlib), "/dmdf", signingUtf8(metadata)});
    addSigningOption(command.args, "/d", settings.description);
    addSigningOption(command.args, "/du", settings.descriptionUrl);
    command.args.push_back(signingUtf8(file));
    command.logged = signingCommandLine(command.args);
    return command;
}

SigningCommand osslsigncodeCommand(const std::string& osslsigncode, const WindowsCodeSigning& settings, const fs::path& certificate,
                                   const fs::path& passwordFile, const fs::path& in, const fs::path& out) {
    SigningCommand command;
    command.args = {osslsigncode, "sign", "-pkcs12", signingUtf8(certificate), "-readpass", signingUtf8(passwordFile), "-h", "sha256"};
    addSigningOption(command.args, "-n", settings.description);
    addSigningOption(command.args, "-i", settings.descriptionUrl);
    addSigningOption(command.args, "-ts", timestampUrlOf(settings));
    command.args.insert(command.args.end(), {"-in", signingUtf8(in), "-out", signingUtf8(out)});
    command.logged = signingCommandLine(command.args);
    return command;
}

std::vector<std::string> signtoolVerifyCommand(const std::string& signtool, const fs::path& file) {
    // the Authenticode policy (/pa): what Windows checks when the game starts
    return {signtool, "verify", "/pa", signingUtf8(file)};
}

std::vector<std::string> osslsigncodeVerifyCommand(const std::string& osslsigncode, const fs::path& file, const fs::path& caFile,
                                                   const fs::path& tsaCaFile) {
    std::vector<std::string> args = {osslsigncode, "verify", "-in", signingUtf8(file)};
    if (!caFile.empty()) args.insert(args.end(), {"-CAfile", signingUtf8(caFile)});
    if (!tsaCaFile.empty()) args.insert(args.end(), {"-TSA-CAfile", signingUtf8(tsaCaFile)});
    return args;
}

fs::path systemCaBundle() {
    for (const char* candidate : {"/etc/ssl/certs/ca-certificates.crt", "/etc/pki/tls/certs/ca-bundle.crt", "/etc/ssl/cert.pem",
                                  "/opt/homebrew/etc/ca-certificates/cert.pem", "/usr/local/etc/ca-certificates/cert.pem",
                                  "/etc/ssl/ca-bundle.pem"}) {
        std::error_code ec;
        if (fs::is_regular_file(candidate, ec)) return candidate;
    }
    return {};
}

std::string artifactSigningMetadata(const WindowsCodeSigning& settings) {
    nlohmann::ordered_json metadata;
    metadata["Endpoint"] = settings.endpoint;
    metadata["CodeSigningAccountName"] = settings.accountName;
    metadata["CertificateProfileName"] = settings.certificateProfile;
    return metadata.dump(2) + "\n";
}

std::string signingBlocker(const SigningRequest& request) {
    const WindowsCodeSigning& settings = request.settings;
    if (const std::string problem = settingsProblem(settings, request.projectDir); !problem.empty()) return problem;
    if (settings.method == "artifact_signing") {
        if (!request.windowsHost)
            return "Azure Artifact Signing signs on a Windows host only (Microsoft's signtool dlib runs on Windows): build on Windows, or sign "
                   "with a certificate file (Method: Certificate file)";
        const ToolLocation signtool = ExternalTools::signtool();
        if (signingToolOr(request.signtool, signtool).empty()) return "signing needs SignTool: install " + signtool.hint + ", or set Preferences > External Tools > SignTool";
        const ToolLocation dlib = ExternalTools::artifactSigningDlib();
        if (signingToolOr(request.dlib, dlib).empty()) return "Azure Artifact Signing needs its dlib: install " + dlib.hint;
        return "";
    }
    if (request.windowsHost) {
        const ToolLocation signtool = ExternalTools::signtool();
        if (signingToolOr(request.signtool, signtool).empty()) return "signing needs SignTool: install " + signtool.hint + ", or set Preferences > External Tools > SignTool";
    } else {
        const ToolLocation osslsigncode = ExternalTools::osslsigncode();
        if (signingToolOr(request.osslsigncode, osslsigncode).empty())
            return "signing on this computer needs osslsigncode: install " + osslsigncode.hint + ", or set Preferences > External Tools > osslsigncode";
    }
    std::string password, source;
    if (!resolveSigningPassword(request, password, source))
        return "the certificate " + signingUtf8(certificatePath(settings, request.projectDir)) + " needs its password: set the environment variable " +
               settings.passwordEnv + " (Build Settings > Windows > Code Signing > Password Variable; it is never saved), or build in the "
               "editor, which asks for it";
    return "";
}

bool signWindowsFiles(const SigningRequest& request, const fs::path& root, const std::vector<fs::path>& files, SigningOutcome& outcome,
                      std::string& error) {
    outcome = SigningOutcome();
    error = signingBlocker(request);
    if (!error.empty()) return false;
    const WindowsCodeSigning& settings = request.settings;
    const bool artifact = settings.method == "artifact_signing";
    const bool signtool = request.windowsHost;
    const fs::path tool = signtool ? signingToolOr(request.signtool, ExternalTools::signtool()) : signingToolOr(request.osslsigncode, ExternalTools::osslsigncode());
    outcome.tool = signtool ? "signtool" : "osslsigncode";
    const fs::path certificate = certificatePath(settings, request.projectDir);
    std::error_code ec;
    fs::create_directories(request.workDir, ec);

    std::string password, passwordSource;
    PasswordFile passwordFile;
    fs::path metadata;
    struct RemoveAfter {
        fs::path path;
        ~RemoveAfter() {
            std::error_code ignored;
            if (!path.empty()) fs::remove(path, ignored);
        }
    } metadataFile;
    if (artifact) {
        metadata = request.workDir / "artifact-signing-metadata.json";
        io::AtomicWriteOptions options;
        options.durability = io::Durability::Cache;
        const io::WriteResult written = io::writeFileAtomic(metadata, artifactSigningMetadata(settings), options);
        if (!written.ok()) {
            error = "cannot write Artifact Signing's metadata: " + written.message;
            return false;
        }
        metadataFile.path = metadata;
    } else {
        resolveSigningPassword(request, password, passwordSource);
        if (!signtool && !passwordFile.write(request.workDir / ".pfx-pass", password)) {
            error = "cannot pass the certificate's password to osslsigncode (" + signingUtf8(request.workDir) + " is not writable)";
            return false;
        }
    }

    // (osslsigncode has no default CA file: the signer's chain and the timestamp's are checked against these)
    const fs::path systemBundle = signtool ? fs::path() : systemCaBundle();
    const char* caFile = std::getenv("JASPER_SIGN_VERIFY_CAFILE");
    const fs::path verifyCaFile = caFile && *caFile ? FileUtils::pathFromUtf8(caFile) : systemBundle;
    for (const fs::path& relative : files) {
        const fs::path file = root / relative;
        const std::string name = FileUtils::pathToGenericUtf8(relative);
        // a vendor's signed DLL keeps its own signature
        if (peCertificateTableSize(file) > 0) {
            Out::build("Signing: %s is signed already: kept as it is", name.c_str());
            outcome.kept.push_back(name);
            continue;
        }
        std::string output;
        if (signtool) {
            const SigningCommand command = artifact ? signtoolArtifactCommand(signingUtf8(tool), settings, signingToolOr(request.dlib, ExternalTools::artifactSigningDlib()), metadata, file)
                                                    : signtoolPfxCommand(signingUtf8(tool), settings, certificate, password, passwordSource, file);
            if (!runSigningTool(command.args, command.logged, root, output)) {
                error = "signtool could not sign " + name + " (" + output + ")";
                return false;
            }
        } else {
            // osslsigncode writes a new file: it replaces the old one once it is complete
            fs::path signedFile = file;
            signedFile += ".signing";
            const SigningCommand command = osslsigncodeCommand(signingUtf8(tool), settings, certificate, passwordFile.path, file, signedFile);
            const bool ok = runSigningTool(command.args, command.logged, root, output);
            if (ok) fs::rename(signedFile, file, ec);
            if (!ok || ec) {
                const std::string why = ok ? "cannot replace it: " + ec.message() : output;
                fs::remove(signedFile, ec);
                error = "osslsigncode could not sign " + name + " (" + why + ")";
                return false;
            }
        }
        const std::vector<std::string> verify = signtool ? signtoolVerifyCommand(signingUtf8(tool), file)
                                                         : osslsigncodeVerifyCommand(signingUtf8(tool), file, verifyCaFile, systemBundle);
        if (!runSigningTool(verify, signingCommandLine(verify), root, output)) {
            error = "the signature of " + name + " does not verify (" + outcome.tool + " verify, " + output + ")";
            if (!signtool)
                error += verifyCaFile.empty() ? "; no CA certificates were found to check its chain with: set JASPER_SIGN_VERIFY_CAFILE to a PEM "
                                                "of trusted roots"
                                              : "; its chain was checked against " + signingUtf8(verifyCaFile) + " (a certificate your own CA "
                                                "issued: set JASPER_SIGN_VERIFY_CAFILE to that CA's PEM)";
            return false;
        }
        outcome.files.push_back(name);
    }
    return true;
}

}  // namespace jasperengine::editor::platform
