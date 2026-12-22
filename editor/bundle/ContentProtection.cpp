// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "bundle/ContentProtection.h"

#include "bundle/LuaBytecode.h"
#include "io/AtomicFile.h"
#include "io/watch/SharedFileReader.h"
#include "script/LuaReload.h"
#include "util/FileUtils.h"

#include <algorithm>

namespace jasperengine::editor {

// R58: what protection does, what it does not, and what protects better. The anti-goal "the
// editor or the docs let a developer believe protected content cannot be taken" is the bar.
const char* const PROTECT_CONTENT_TEXT =
    "Protect Content encrypts what release builds and bundles ship and turns their Lua into bytecode, so taking the content "
    "needs reverse engineering instead of an unzip. It does not make taking it impossible: the key ships inside the game, so "
    "someone able to analyse the binary or to copy the game's memory while it runs can still take it. A Compile build hides "
    "the key better than a prebuilt one, and a bundle with its own key from your server better than both.";

ProtectionLevel protectionLevel(bool protectContent, bool developmentBuild, BuildMethod method) {
    if (!protectContent || developmentBuild) return ProtectionLevel::None;
    return method == BuildMethod::Compile ? ProtectionLevel::Stronger : ProtectionLevel::Basic;
}

const char* protectionLevelName(ProtectionLevel level) {
    switch (level) {
        case ProtectionLevel::Basic: return "basic";
        case ProtectionLevel::Stronger: return "stronger";
        case ProtectionLevel::None: break;
    }
    return "none";
}

const char* protectionLevelLabel(ProtectionLevel level) {
    switch (level) {
        case ProtectionLevel::Basic: return "Basic";
        case ProtectionLevel::Stronger: return "Stronger";
        case ProtectionLevel::None: break;
    }
    return "None";
}

std::string protectionLevelText(ProtectionLevel level, bool protectContent, bool developmentBuild) {
    switch (level) {
        case ProtectionLevel::Basic:
            return "The prebuilt player rebuilds the key with a routine every game shares: it stops tools that do not know the "
                   "engine, and someone who reads the engine's source can rebuild the key. Build Method Compile makes a routine "
                   "for each build.";
        case ProtectionLevel::Stronger:
            return "This compiled build rebuilds the key with a routine generated for this build alone, which has to be analysed "
                   "in this binary itself.";
        case ProtectionLevel::None: break;
    }
    if (protectContent && developmentBuild)
        return "A Development Build is never protected, so you can read what you ship; a release build gets the protection.";
    return "Anyone can unzip this build and read its scripts and assets. Project Settings > Player > Build > Protect Content "
           "encrypts them.";
}

bool compileLuaTree(const std::filesystem::path& luaDir, bool stripLineNumbers, std::string& error) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::is_directory(luaDir, ec)) return true;
    std::vector<fs::path> files;
    for (fs::recursive_directory_iterator it(luaDir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code fileError;
        if (it->is_regular_file(fileError) && it->path().extension() == ".lua") files.push_back(it->path());
    }
    if (ec) {
        error = "cannot list " + FileUtils::pathToGenericUtf8(luaDir) + ": " + ec.message();
        return false;
    }
    std::sort(files.begin(), files.end());
    const lua_bytecode::DebugInfo mode = stripLineNumbers ? lua_bytecode::DebugInfo::StripAll : lua_bytecode::DebugInfo::KeepLineNumbers;
    for (const fs::path& file : files) {
        const std::string relative = FileUtils::pathToGenericUtf8(file.lexically_relative(luaDir));
        // read and closed before the bytecode replaces it: Windows refuses to replace a file this
        // process still holds open for reading (a sharing violation)
        std::string source;
        if (!SharedFileReader::readAll(file, source)) {
            error = "cannot read " + relative;
            return false;
        }
        // a file shipped as bytecode already is the project's own choice: it stays as it is
        if (lua_bytecode::isBinaryChunk(source)) continue;
        std::vector<uint8_t> bytecode;
        if (!lua_bytecode::compile(source, lua_reload::chunkName(relative), mode, bytecode, error)) return false;
        const io::WriteResult written = io::writeFileAtomic(file, std::string_view(reinterpret_cast<const char*>(bytecode.data()), bytecode.size()));
        if (!written.ok()) {
            error = relative + ": " + io::describeWriteError(written);
            return false;
        }
    }
    return true;
}

bool parseCertificateDigests(const std::vector<std::string>& entries, std::vector<jasperengine::bundle::CertificateDigest>& out, std::string& error) {
    out.clear();
    for (const std::string& entry : entries) {
        std::string digits;
        for (const char c : entry)
            if (c != ':' && c != ' ' && c != '\t') digits += c;
        jasperengine::bundle::CertificateDigest digest{};
        if (!bundlekeys::parseHex(digits, digest.data(), digest.size())) {
            error = "Allowed Signing Certificates: \"" + entry + "\" is not a SHA-256 digest (64 hex digits, colons allowed: the Play Console's "
                    "App signing key certificate, SHA-256)";
            return false;
        }
        if (std::find(out.begin(), out.end(), digest) == out.end()) out.push_back(digest);
    }
    return true;
}

}
