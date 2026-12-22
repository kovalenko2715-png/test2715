// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "BundleSwitch.h"
#if JASPERENGINE_BUNDLES_ENABLED

#include "ApkSignature.h"

#include "util/Sha256.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <span>

using namespace jasperengine;

namespace {

    // https://source.android.com/docs/security/features/apksigning/v2 ("APK Signing Block") and v3
    constexpr uint32_t apkSchemeV2 = 0x7109871a;
    constexpr uint32_t apkSchemeV3 = 0xf05368c0;
    constexpr uint32_t apkSchemeV31 = 0x1b93ad61;
    constexpr char apkSigBlockMagic[16] = {'A', 'P', 'K', ' ', 'S', 'i', 'g', ' ', 'B', 'l', 'o', 'c', 'k', ' ', '4', '2'};
    constexpr uint64_t apkEocdSize = 22;
    constexpr uint64_t apkMaxCommentSize = 0xffff;
    // a signing block holds signatures, certificates and padding: kilobytes. A larger size is read
    // as a hostile file rather than allocated
    constexpr uint64_t apkMaxSigningBlockSize = 64ull << 20;

    bool apkFail(std::string* error, const std::string& message) {
        if (error) {
            *error = message;
        }
        return false;
    }

    uint16_t apkLe16(const uint8_t* p) {
        return static_cast<uint16_t>(p[0] | (p[1] << 8));
    }

    uint32_t apkLe32(const uint8_t* p) {
        return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
               (static_cast<uint32_t>(p[3]) << 24);
    }

    uint64_t apkLe64(const uint8_t* p) {
        return static_cast<uint64_t>(apkLe32(p)) | (static_cast<uint64_t>(apkLe32(p + 4)) << 32);
    }

    bool apkReadAt(std::ifstream& file, uint64_t offset, uint8_t* out, uint64_t size) {
        file.clear();
        file.seekg(static_cast<std::streamoff>(offset));
        file.read(reinterpret_cast<char*>(out), static_cast<std::streamsize>(size));
        return static_cast<uint64_t>(file.gcount()) == size;
    }

    // A cursor over one length-prefixed slice: every take is checked against what is left of it
    class ApkSlice {
    public:
        ApkSlice() = default;
        explicit ApkSlice(std::span<const uint8_t> source): bytes(source) {}

        bool empty() const { return at == bytes.size(); }

        bool u32(uint32_t& value) {
            if (bytes.size() - at < 4) {
                return false;
            }
            value = apkLe32(bytes.data() + at);
            at += 4;
            return true;
        }

        // a uint32 length, then that many bytes
        bool prefixed(ApkSlice& out) {
            uint32_t size = 0;
            if (!u32(size) || bytes.size() - at < size) {
                return false;
            }
            out = ApkSlice(bytes.subspan(at, size));
            at += size;
            return true;
        }

        std::span<const uint8_t> whole() const { return bytes; }

    private:
        std::span<const uint8_t> bytes;
        size_t at = 0;
    };

    // one v2 / v3 / v3.1 block's signers: a sequence of length-prefixed signers, each starting with
    // its length-prefixed signed data (digests, certificates, ...); v3's signers then carry their
    // API range
    bool apkParseSchemeBlock(uint32_t scheme, std::span<const uint8_t> value, std::vector<bundle::ApkSigner>& signers,
                             std::string& problem) {
        ApkSlice block(value);
        ApkSlice signerList;
        if (!block.prefixed(signerList) || !block.empty()) {
            problem = "its signer list overruns the block";
            return false;
        }
        if (signerList.empty()) {
            problem = "it has no signer";
            return false;
        }
        while (!signerList.empty()) {
            ApkSlice signer;
            ApkSlice signedData;
            ApkSlice digests;
            ApkSlice certificates;
            ApkSlice certificate;
            if (!signerList.prefixed(signer) || !signer.prefixed(signedData) || !signedData.prefixed(digests) ||
                !signedData.prefixed(certificates)) {
                problem = "a signer's signed data overruns its length";
                return false;
            }
            if (certificates.empty() || !certificates.prefixed(certificate) || certificate.empty()) {
                problem = "a signer has no certificate";
                return false;
            }
            bundle::ApkSigner entry;
            entry.scheme = scheme;
            if (scheme != apkSchemeV2) {
                if (!signer.u32(entry.minSdk) || !signer.u32(entry.maxSdk)) {
                    problem = "a signer has no API range";
                    return false;
                }
            }
            Sha256 hash;
            hash.update(certificate.whole().data(), certificate.whole().size());
            entry.certificateSha256 = hash.finish();
            signers.push_back(entry);
        }
        return true;
    }

    const char* apkSchemeName(uint32_t scheme) {
        return scheme == apkSchemeV2 ? "v2" : scheme == apkSchemeV3 ? "v3" : "v3.1";
    }

}

bool bundle::apkSigners(const std::filesystem::path& apk, std::vector<bundle::ApkSigner>& signers, std::string* error) {
    signers.clear();
    std::error_code ec;
    const uint64_t fileSize = std::filesystem::file_size(apk, ec);
    if (ec) {
        return apkFail(error, "cannot read " + apk.string() + ": " + ec.message());
    }
    std::ifstream file(apk, std::ios::binary);
    if (!file) {
        return apkFail(error, "cannot open " + apk.string());
    }
    if (fileSize < apkEocdSize) {
        return apkFail(error, apk.string() + " is not a ZIP file: too short");
    }

    // the End of Central Directory record: the last one whose comment ends at the end of the file
    const uint64_t tailSize = std::min(fileSize, apkEocdSize + apkMaxCommentSize);
    std::vector<uint8_t> tail(static_cast<size_t>(tailSize));
    if (!apkReadAt(file, fileSize - tailSize, tail.data(), tailSize)) {
        return apkFail(error, "cannot read " + apk.string());
    }
    size_t eocd = SIZE_MAX;
    for (size_t at = static_cast<size_t>(tailSize - apkEocdSize) + 1; at-- > 0;) {
        if (apkLe32(tail.data() + at) == 0x06054b50 && at + apkEocdSize + apkLe16(tail.data() + at + 20) == tailSize) {
            eocd = at;
            break;
        }
    }
    if (eocd == SIZE_MAX) {
        return apkFail(error, apk.string() + " is not a ZIP file: no End of Central Directory record");
    }
    const uint64_t centralDirectorySize = apkLe32(tail.data() + eocd + 12);
    const uint64_t centralDirectory = apkLe32(tail.data() + eocd + 16);
    if (centralDirectory == 0xffffffffu || centralDirectorySize == 0xffffffffu) {
        return apkFail(error, apk.string() + " is a ZIP64 file, which no APK is");
    }
    const uint64_t eocdOffset = fileSize - tailSize + eocd;
    if (centralDirectory > eocdOffset || centralDirectorySize > eocdOffset - centralDirectory) {
        return apkFail(error, apk.string() + ": the Central Directory lies outside the file");
    }

    // the APK Signing Block ends where the Central Directory starts: its size (uint64) and magic
    uint8_t footer[24];
    if (centralDirectory < sizeof(footer) || !apkReadAt(file, centralDirectory - sizeof(footer), footer, sizeof(footer)) ||
        std::memcmp(footer + 8, apkSigBlockMagic, sizeof(apkSigBlockMagic)) != 0) {
        return apkFail(error, apk.string() + " has no APK Signing Block (signed with JAR signing only, or not at all)");
    }
    const uint64_t blockSize = apkLe64(footer);
    if (blockSize < sizeof(footer) || blockSize > apkMaxSigningBlockSize || blockSize > centralDirectory - 8) {
        return apkFail(error, apk.string() + ": the APK Signing Block's size is out of range");
    }
    // [uint64 size][pairs][uint64 size][magic], the leading size counting all but itself
    const uint64_t blockStart = centralDirectory - blockSize - 8;
    std::vector<uint8_t> block(static_cast<size_t>(blockSize + 8));
    if (!apkReadAt(file, blockStart, block.data(), block.size())) {
        return apkFail(error, "cannot read the APK Signing Block of " + apk.string());
    }
    if (apkLe64(block.data()) != blockSize) {
        return apkFail(error, apk.string() + ": the APK Signing Block's two sizes differ");
    }

    // the ID-value pairs: uint64 length (of the id and the value), uint32 id, value
    const std::span<const uint8_t> pairs(block.data() + 8, block.size() - 8 - sizeof(footer));
    std::span<const uint8_t> schemes[3];
    const uint32_t schemeIds[3] = {apkSchemeV2, apkSchemeV3, apkSchemeV31};
    size_t at = 0;
    while (at < pairs.size()) {
        if (pairs.size() - at < 12) {
            return apkFail(error, apk.string() + ": an APK Signing Block entry overruns the block");
        }
        const uint64_t length = apkLe64(pairs.data() + at);
        if (length < 4 || length > pairs.size() - at - 8) {
            return apkFail(error, apk.string() + ": an APK Signing Block entry overruns the block");
        }
        const uint32_t id = apkLe32(pairs.data() + at + 8);
        for (int i = 0; i < 3; i++) {
            if (id == schemeIds[i]) {
                schemes[i] = pairs.subspan(at + 12, static_cast<size_t>(length - 4));
            }
        }
        at += static_cast<size_t>(length) + 8;
    }

    bool found = false;
    for (int i = 0; i < 3; i++) {
        if (schemes[i].data() == nullptr) {
            continue;
        }
        found = true;
        std::string problem;
        if (!apkParseSchemeBlock(schemeIds[i], schemes[i], signers, problem)) {
            signers.clear();
            return apkFail(error, apk.string() + ": its signature scheme " + apkSchemeName(schemeIds[i]) + " block is malformed: " +
                                      problem);
        }
    }
    if (!found) {
        return apkFail(error, apk.string() + " has no signature scheme v2, v3 or v3.1 block");
    }
    return true;
}

const bundle::ApkSigner* bundle::apkSignerForApiLevel(const std::vector<bundle::ApkSigner>& signers, uint32_t apiLevel) {
    // the order Android's ApkSignatureVerifier tries the schemes in
    const uint32_t order[2][2] = {{apkSchemeV31, 33}, {apkSchemeV3, 28}};
    for (const auto& [scheme, firstApi] : order) {
        if (apiLevel < firstApi) {
            continue;
        }
        for (const bundle::ApkSigner& signer : signers) {
            if (signer.scheme == scheme && signer.minSdk <= apiLevel && apiLevel <= signer.maxSdk) {
                return &signer;
            }
        }
    }
    for (const bundle::ApkSigner& signer : signers) {
        if (signer.scheme == apkSchemeV2) {
            return &signer;
        }
    }
    return nullptr;
}

bool bundle::apkSigningCertificateDigests(const std::filesystem::path& apk,
                                          std::vector<std::array<uint8_t, 32>>& sha256OfCertificates, std::string* error) {
    sha256OfCertificates.clear();
    std::vector<bundle::ApkSigner> signers;
    if (!apkSigners(apk, signers, error)) {
        return false;
    }
    for (const bundle::ApkSigner& signer : signers) {
        if (std::find(sha256OfCertificates.begin(), sha256OfCertificates.end(), signer.certificateSha256) ==
            sha256OfCertificates.end()) {
            sha256OfCertificates.push_back(signer.certificateSha256);
        }
    }
    return true;
}

namespace {

    // the path up to its last '/', empty when it has none past the root
    std::string_view apkParentOf(std::string_view path) {
        const size_t slash = path.rfind('/');
        return slash == std::string_view::npos || slash == 0 ? std::string_view() : path.substr(0, slash);
    }

    // the directory Android installed the app in, from the file of its native code; empty when the
    // path has neither form installedApkPath names
    std::string_view apkInstallDirectory(std::string_view code) {
        const size_t inApk = code.find(".apk!/");
        if (inApk != std::string_view::npos) {
            return apkParentOf(code.substr(0, inApk + 4));
        }
        const std::string_view libs = apkParentOf(apkParentOf(code));
        if (!libs.ends_with("/lib")) {
            return {};
        }
        return apkParentOf(libs);
    }

}

std::string bundle::installedApkPath(std::string_view maps, std::string_view ownCodePath) {
    const std::string_view install = apkInstallDirectory(ownCodePath);
    if (install.empty() || install.front() != '/') {
        return {};
    }
    const std::string apk = std::string(install) + "/base.apk";
    size_t at = 0;
    while (at < maps.size()) {
        size_t end = maps.find('\n', at);
        if (end == std::string_view::npos) {
            end = maps.size();
        }
        const std::string_view line = maps.substr(at, end - at);
        at = end + 1;
        const size_t slash = line.find('/');
        // lengths first and no substr: GCC 11 at -O3 misreads the bound of a compare after substr
        // (-Wstringop-overread)
        if (slash != std::string_view::npos && line.size() - slash == apk.size() &&
                std::char_traits<char>::compare(line.data() + slash, apk.data(), apk.size()) == 0) {
            return apk;
        }
    }
    return {};
}

#endif  // JASPERENGINE_BUNDLES_ENABLED
