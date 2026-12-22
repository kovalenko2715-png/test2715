// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "ToolchainArchive.h"

#include "util/FileUtils.h"
#include "util/ZipArchive.h"

#include "miniz.h"
#include "zstd.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <vector>

using namespace jasperengine::editor;

namespace jasperengine::editor::toolchains {

namespace fs = std::filesystem;

namespace {

    bool endsWith(const std::string& text, const std::string& suffix) {
        return text.size() >= suffix.size() && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
    }

    bool cancelled(const UnpackOptions& options) {
        return options.cancel && options.cancel->load();
    }

    // The entry's name below the destination, or "" with `why` when it is refused; `skip` for the top folder itself
    std::string relativeName(std::string name, const std::string& strip, bool& skip, std::string& why) {
        skip = false;
        while (name.rfind("./", 0) == 0) name.erase(0, 2);
        if (name.empty() || name == ".") {
            skip = true;
            return "";
        }
        if (!strip.empty()) {
            if (name == strip || name == strip + "/") {
                skip = true;
                return "";
            }
            if (name.rfind(strip + "/", 0) != 0) {
                why = "outside the archive's folder " + strip;
                return "";
            }
            name.erase(0, strip.size() + 1);
        }
        while (!name.empty() && name.back() == '/') name.pop_back();
        if (name.empty()) {
            skip = true;
            return "";
        }
        why = ZipReader::checkName(name);
        return why.empty() ? name : "";
    }

    // a link at `relative` pointing at `target` stays inside the destination
    bool linkStaysInside(const std::string& relative, const std::string& target) {
        if (target.empty() || target.front() == '/' || target.find('\\') != std::string::npos ||
            (target.size() > 1 && target[1] == ':'))
            return false;
        int depth = 0;
        // the folders the link is in
        for (char c : relative)
            if (c == '/') depth++;
        size_t start = 0;
        while (start <= target.size()) {
            const size_t end = target.find('/', start);
            const std::string part = target.substr(start, end == std::string::npos ? std::string::npos : end - start);
            if (part == "..") {
                if (--depth < 0) return false;
            } else if (!part.empty() && part != ".") {
                depth++;
            }
            if (end == std::string::npos) break;
            start = end + 1;
        }
        return true;
    }

    bool makeLink(const fs::path& link, const std::string& target, std::string& error) {
        std::error_code ec;
        fs::create_directories(link.parent_path(), ec);
        fs::remove(link, ec);
        fs::create_symlink(FileUtils::pathFromUtf8(target), link, ec);
        if (!ec) return true;
#ifdef _WIN32
        // Windows creates links only with Developer Mode or elevation: a copy of what it points at does
        const fs::path source = link.parent_path() / FileUtils::pathFromUtf8(target);
        ec.clear();
        if (fs::is_regular_file(source, ec) && fs::copy_file(source, link, fs::copy_options::overwrite_existing, ec)) return true;
#endif
        error = "cannot create the link " + link.string() + ": " + ec.message();
        return false;
    }

    // ---- the decompressed byte stream of a .tar

    class Stream {
    public:
        virtual ~Stream() = default;
        // up to `size` bytes; 0 at the end; -1 on a damaged stream (error set)
        virtual long long read(uint8_t* out, size_t size, std::string& error) = 0;
        uint64_t consumed() const { return inputBytes; }

    protected:
        uint64_t inputBytes = 0;
    };

    class FileStream : public Stream {
    public:
        explicit FileStream(std::ifstream& file) : in(file) {}
        long long read(uint8_t* out, size_t size, std::string& error) override {
            in.read(reinterpret_cast<char*>(out), static_cast<std::streamsize>(size));
            const std::streamsize got = in.gcount();
            if (got <= 0 && in.bad()) {
                error = "cannot read the archive";
                return -1;
            }
            inputBytes += static_cast<uint64_t>(got);
            return got;
        }

    private:
        std::ifstream& in;
    };

    // gzip (RFC 1952) through miniz's raw inflate; several members follow each other
    class GzipStream : public Stream {
    public:
        explicit GzipStream(std::ifstream& file) : in(file), buffer(1 << 16) { std::memset(&z, 0, sizeof(z)); }
        ~GzipStream() override {
            if (open) mz_inflateEnd(&z);
        }
        long long read(uint8_t* out, size_t size, std::string& error) override {
            while (true) {
                if (!open) {
                    if (finished) return 0;
                    if (!startMember(error)) return error.empty() ? 0 : -1;
                }
                if (z.avail_in == 0 && !refill()) {
                    error = "the gzip stream ends early (a damaged archive)";
                    return -1;
                }
                z.next_out = out;
                z.avail_out = static_cast<unsigned>(size);
                const int status = mz_inflate(&z, MZ_NO_FLUSH);
                const size_t produced = size - z.avail_out;
                crc = static_cast<uint32_t>(mz_crc32(crc, out, produced));
                length += produced;
                if (status == MZ_STREAM_END) {
                    mz_inflateEnd(&z);
                    open = false;
                    // the member's CRC32 and ISIZE: a damaged member never passes as whole
                    uint8_t trailer[8];
                    for (uint8_t& b : trailer)
                        if (!byte(b)) {
                            error = "the gzip stream ends early (a damaged archive)";
                            return -1;
                        }
                    const uint32_t expectedCrc = uint32_t(trailer[0]) | uint32_t(trailer[1]) << 8 | uint32_t(trailer[2]) << 16 | uint32_t(trailer[3]) << 24;
                    const uint32_t expectedSize = uint32_t(trailer[4]) | uint32_t(trailer[5]) << 8 | uint32_t(trailer[6]) << 16 | uint32_t(trailer[7]) << 24;
                    if (expectedCrc != crc || expectedSize != static_cast<uint32_t>(length)) {
                        error = "the gzip stream's CRC does not match (a damaged archive)";
                        return -1;
                    }
                } else if (status != MZ_OK && status != MZ_BUF_ERROR) {
                    error = "the gzip stream is damaged (" + std::string(mz_error(status)) + ")";
                    return -1;
                }
                if (produced > 0) return static_cast<long long>(produced);
            }
        }

    private:
        bool refill() {
            in.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(buffer.size()));
            const std::streamsize got = in.gcount();
            if (got <= 0) return false;
            inputBytes += static_cast<uint64_t>(got);
            z.next_in = buffer.data();
            z.avail_in = static_cast<unsigned>(got);
            return true;
        }
        bool byte(uint8_t& value) {
            if (z.avail_in == 0 && !refill()) return false;
            value = *z.next_in++;
            z.avail_in--;
            return true;
        }
        // false with error empty: the end of the file
        bool startMember(std::string& error) {
            uint8_t b = 0;
            uint8_t header[10];
            for (int i = 0; i < 10; i++) {
                if (!byte(header[i])) {
                    if (i == 0 && members > 0) {
                        finished = true;
                        return false;
                    }
                    error = "not a gzip stream";
                    return false;
                }
            }
            if (header[0] != 0x1f || header[1] != 0x8b || header[2] != 8) {
                // padding after the last member (zeros) ends it
                if (members > 0) {
                    finished = true;
                    return false;
                }
                error = "not a gzip stream";
                return false;
            }
            const uint8_t flags = header[3];
            if (flags & 4) {   // FEXTRA
                uint8_t lo = 0, hi = 0;
                if (!byte(lo) || !byte(hi)) return error = "a damaged gzip header", false;
                for (unsigned n = lo | (hi << 8u); n > 0; n--)
                    if (!byte(b)) return error = "a damaged gzip header", false;
            }
            for (uint8_t bit : {uint8_t(8), uint8_t(16)}) {   // FNAME, FCOMMENT: zero-terminated
                if (!(flags & bit)) continue;
                do {
                    if (!byte(b)) return error = "a damaged gzip header", false;
                } while (b != 0);
            }
            if (flags & 2) {   // FHCRC
                if (!byte(b) || !byte(b)) return error = "a damaged gzip header", false;
            }
            if (mz_inflateInit2(&z, -MZ_DEFAULT_WINDOW_BITS) != MZ_OK) return error = "cannot start inflating", false;
            open = true;
            crc = static_cast<uint32_t>(mz_crc32(MZ_CRC32_INIT, nullptr, 0));
            length = 0;
            members++;
            return true;
        }

        std::ifstream& in;
        std::vector<uint8_t> buffer;
        mz_stream z;
        bool open = false;
        bool finished = false;
        int members = 0;
        uint32_t crc = 0;
        uint64_t length = 0;
    };

    class ZstdStream : public Stream {
    public:
        explicit ZstdStream(std::ifstream& file) : in(file), buffer(ZSTD_DStreamInSize()), context(ZSTD_createDStream()) {
            input.src = buffer.data();
            input.size = 0;
            input.pos = 0;
        }
        ~ZstdStream() override { ZSTD_freeDStream(context); }
        long long read(uint8_t* out, size_t size, std::string& error) override {
            ZSTD_outBuffer output{out, size, 0};
            while (output.pos == 0) {
                if (input.pos == input.size) {
                    in.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(buffer.size()));
                    const std::streamsize got = in.gcount();
                    if (got <= 0) {
                        if (lastResult != 0) {
                            error = "the zstd stream ends early (a damaged archive)";
                            return -1;
                        }
                        return 0;
                    }
                    inputBytes += static_cast<uint64_t>(got);
                    input.size = static_cast<size_t>(got);
                    input.pos = 0;
                }
                lastResult = ZSTD_decompressStream(context, &output, &input);
                if (ZSTD_isError(lastResult)) {
                    error = std::string("the zstd stream is damaged (") + ZSTD_getErrorName(lastResult) + ")";
                    return -1;
                }
            }
            return static_cast<long long>(output.pos);
        }

    private:
        std::ifstream& in;
        std::vector<uint8_t> buffer;
        ZSTD_DStream* context;
        ZSTD_inBuffer input{};
        size_t lastResult = 0;
    };

    bool readFully(Stream& stream, uint8_t* out, size_t size, std::string& error) {
        size_t done = 0;
        while (done < size) {
            const long long got = stream.read(out + done, size - done, error);
            if (got < 0) return false;
            if (got == 0) {
                error = "the tar stream ends early (a damaged archive)";
                return false;
            }
            done += static_cast<size_t>(got);
        }
        return true;
    }

    std::string field(const uint8_t* header, size_t offset, size_t length) {
        const char* begin = reinterpret_cast<const char*>(header + offset);
        size_t n = 0;
        while (n < length && begin[n] != '\0') n++;
        return std::string(begin, n);
    }

    bool number(const uint8_t* header, size_t offset, size_t length, uint64_t& value) {
        value = 0;
        if (header[offset] & 0x80) {   // base-256 (GNU, sizes of 8 GiB and more)
            for (size_t i = 1; i < length; i++) value = (value << 8) | header[offset + i];
            return true;
        }
        bool digits = false;
        for (size_t i = 0; i < length; i++) {
            const char c = static_cast<char>(header[offset + i]);
            if (c == '\0' || c == ' ') {
                if (digits) break;
                continue;   // leading blanks (old tars)
            }
            if (c < '0' || c > '7') return false;
            value = value * 8 + static_cast<uint64_t>(c - '0');
            digits = true;
        }
        return true;
    }

    // pax "<length> <key>=<value>\n" records: path and linkpath
    void paxRecords(const std::string& data, std::string& path, std::string& linkPath) {
        size_t pos = 0;
        while (pos < data.size()) {
            const size_t space = data.find(' ', pos);
            if (space == std::string::npos) return;
            const size_t length = static_cast<size_t>(std::strtoull(data.c_str() + pos, nullptr, 10));
            if (length == 0 || pos + length > data.size()) return;
            const std::string record = data.substr(space + 1, pos + length - space - 2);
            const size_t eq = record.find('=');
            if (eq != std::string::npos) {
                const std::string key = record.substr(0, eq);
                if (key == "path") path = record.substr(eq + 1);
                if (key == "linkpath") linkPath = record.substr(eq + 1);
            }
            pos += length;
        }
    }

    bool unpackTar(Stream& stream, uint64_t total, const fs::path& destination, const UnpackOptions& options, std::string& error) {
        std::vector<uint8_t> chunk(1 << 16);
        uint8_t header[512];
        std::string longName, longLink, paxPath, paxLink;
        struct Link { std::string relative, target; bool hard; };
        std::vector<Link> links;   // made after the files, so a link never redirects a later write
        int zeroBlocks = 0;
        while (true) {
            if (cancelled(options)) {
                error = "cancelled";
                return false;
            }
            const long long got = [&]() -> long long {
                size_t done = 0;
                while (done < 512) {
                    const long long n = stream.read(header + done, 512 - done, error);
                    if (n < 0) return -1;
                    if (n == 0) break;
                    done += static_cast<size_t>(n);
                }
                return static_cast<long long>(done);
            }();
            if (got < 0) return false;
            if (got == 0) break;   // no end blocks: tolerated, as tar does
            if (got < 512) {
                error = "the tar stream ends early (a damaged archive)";
                return false;
            }
            bool zero = true;
            for (uint8_t b : header)
                if (b != 0) zero = false;
            if (zero) {
                if (++zeroBlocks == 2) break;
                continue;
            }
            zeroBlocks = 0;
            unsigned sum = 0;
            for (size_t i = 0; i < 512; i++) sum += (i >= 148 && i < 156) ? ' ' : header[i];
            uint64_t stored = 0, size = 0, mode = 0;
            if (!number(header, 148, 8, stored) || stored != sum || !number(header, 124, 12, size) || !number(header, 100, 8, mode)) {
                error = "a damaged tar header";
                return false;
            }
            const char type = static_cast<char>(header[156]);
            std::string name = field(header, 0, 100);
            if (std::memcmp(header + 257, "ustar", 5) == 0) {
                const std::string prefix = field(header, 345, 155);
                if (!prefix.empty()) name = prefix + "/" + name;
            }
            std::string linkName = field(header, 157, 100);
            const uint64_t padded = (size + 511) / 512 * 512;

            if (type == 'L' || type == 'K' || type == 'x' || type == 'g') {
                if (size > (16u << 20)) {
                    error = "a tar metadata entry of " + std::to_string(size) + " bytes";
                    return false;
                }
                std::string data(static_cast<size_t>(padded), '\0');
                if (!readFully(stream, reinterpret_cast<uint8_t*>(data.data()), data.size(), error)) return false;
                data.resize(static_cast<size_t>(size));
                if (type == 'L') longName = std::string(data.c_str());
                if (type == 'K') longLink = std::string(data.c_str());
                if (type == 'x') paxRecords(data, paxPath, paxLink);
                continue;
            }
            if (!longName.empty()) name = longName;
            if (!paxPath.empty()) name = paxPath;
            if (!longLink.empty()) linkName = longLink;
            if (!paxLink.empty()) linkName = paxLink;
            longName.clear();
            longLink.clear();
            paxPath.clear();
            paxLink.clear();

            bool skip = false;
            std::string why;
            const std::string relative = relativeName(name, options.strip, skip, why);
            if (!skip && relative.empty()) {
                error = "refused archive entry \"" + name + "\": " + why;
                return false;
            }
            const fs::path target = destination / FileUtils::pathFromUtf8(relative);
            std::error_code ec;
            if (type == '0' || type == '\0' || type == '7') {
                if (skip) {
                    error = "refused archive entry \"" + name + "\": a file in place of the archive's folder";
                    return false;
                }
                fs::create_directories(target.parent_path(), ec);
                std::ofstream out(target, std::ios::binary | std::ios::trunc);
                if (!out) {
                    error = "cannot write " + target.string();
                    return false;
                }
                uint64_t left = padded;
                uint64_t keep = size;
                while (left > 0) {
                    const size_t n = static_cast<size_t>(std::min<uint64_t>(left, chunk.size()));
                    if (!readFully(stream, chunk.data(), n, error)) return false;
                    const size_t write = static_cast<size_t>(std::min<uint64_t>(keep, n));
                    out.write(reinterpret_cast<const char*>(chunk.data()), static_cast<std::streamsize>(write));
                    keep -= write;
                    left -= n;
                    if (options.progress) options.progress(stream.consumed(), total);
                    if (cancelled(options)) {
                        error = "cancelled";
                        return false;
                    }
                }
                out.close();
                if (!out) {
                    error = "cannot write " + target.string() + " (is the disk full?)";
                    return false;
                }
                if (mode & 0111)
                    fs::permissions(target, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec, fs::perm_options::add, ec);
                continue;
            }
            // nothing else has data we keep: skip it
            for (uint64_t left = padded; left > 0;) {
                const size_t n = static_cast<size_t>(std::min<uint64_t>(left, chunk.size()));
                if (!readFully(stream, chunk.data(), n, error)) return false;
                left -= n;
            }
            if (skip) continue;
            if (type == '5') {
                fs::create_directories(target, ec);
            } else if (type == '2') {
                if (!linkStaysInside(relative, linkName)) {
                    error = "refused archive entry \"" + name + "\": a link to " + linkName + ", outside the archive";
                    return false;
                }
                links.push_back({relative, linkName, false});
            } else if (type == '1') {
                bool linkSkip = false;
                std::string linkWhy;
                const std::string linkRelative = relativeName(linkName, options.strip, linkSkip, linkWhy);
                if (linkRelative.empty()) {
                    error = "refused archive entry \"" + name + "\": a hard link to " + linkName + " (" + linkWhy + ")";
                    return false;
                }
                links.push_back({relative, linkRelative, true});
            }
            // devices, FIFOs and the rest: a toolchain has none worth making
        }
        for (const Link& link : links) {
            const fs::path at = destination / FileUtils::pathFromUtf8(link.relative);
            if (link.hard) {
                std::error_code ec;
                fs::create_directories(at.parent_path(), ec);
                fs::remove(at, ec);
                fs::copy_file(destination / FileUtils::pathFromUtf8(link.target), at, ec);
                if (ec) {
                    error = "cannot make " + at.string() + ": " + ec.message();
                    return false;
                }
                const fs::perms perms = fs::status(destination / FileUtils::pathFromUtf8(link.target), ec).permissions();
                fs::permissions(at, perms, ec);
            } else if (!makeLink(at, link.target, error)) {
                return false;
            }
        }
        return true;
    }

    bool unpackZip(const fs::path& archive, const fs::path& destination, const UnpackOptions& options, std::string& error) {
        ZipReader zip;
        if (!zip.open(archive, error)) return false;
        const std::vector<ZipEntryInfo>& entries = zip.entries();
        std::vector<std::string> names(entries.size());
        uint64_t total = 0;
        // every name is checked before anything is written
        for (size_t i = 0; i < entries.size(); i++) {
            bool skip = false;
            std::string why;
            names[i] = relativeName(entries[i].name, options.strip, skip, why);
            if (!skip && names[i].empty()) {
                error = "refused archive entry \"" + entries[i].name + "\": " + why;
                return false;
            }
            total += entries[i].compressedSize;
        }
        std::error_code ec;
        fs::create_directories(destination, ec);
        uint64_t done = 0;
        struct Link { std::string relative, target; };
        std::vector<Link> links;
        for (size_t i = 0; i < entries.size(); i++) {
            if (cancelled(options)) {
                error = "cancelled";
                return false;
            }
            const ZipEntryInfo& entry = entries[i];
            done += entry.compressedSize;
            if (names[i].empty()) continue;
            const fs::path target = destination / FileUtils::pathFromUtf8(names[i]);
            if (entry.directory) {
                fs::create_directories(target, ec);
                continue;
            }
            if (entry.symlink) {
                std::vector<uint8_t> bytes;
                if (!zip.readEntry(i, bytes, error)) return false;
                const std::string linkTarget(bytes.begin(), bytes.end());
                if (!linkStaysInside(names[i], linkTarget)) {
                    error = "refused archive entry \"" + entry.name + "\": a link to " + linkTarget + ", outside the archive";
                    return false;
                }
                links.push_back({names[i], linkTarget});
                continue;
            }
            fs::create_directories(target.parent_path(), ec);
            if (!zip.extractEntry(i, target, error)) return false;
            if (entry.executable)
                fs::permissions(target, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec, fs::perm_options::add, ec);
            if (options.progress) options.progress(done, total);
        }
        for (const Link& link : links)
            if (!makeLink(destination / FileUtils::pathFromUtf8(link.relative), link.target, error)) return false;
        return true;
    }

}

std::string archiveKind(const std::string& fileName) {
    std::string name;
    for (char c : fileName) name += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (endsWith(name, ".zip") || endsWith(name, ".jar")) return "zip";
    if (endsWith(name, ".tar.gz") || endsWith(name, ".tgz")) return "tar.gz";
    if (endsWith(name, ".tar.zst") || endsWith(name, ".tzst")) return "tar.zst";
    if (endsWith(name, ".tar")) return "tar";
    return "";
}

bool unpackArchive(const fs::path& archive, const std::string& kind, const fs::path& destination, const UnpackOptions& options,
                   std::string& error) {
    if (kind == "zip") return unpackZip(archive, destination, options, error);
    std::ifstream in(archive, std::ios::binary);
    if (!in) {
        error = "cannot read " + archive.string();
        return false;
    }
    std::error_code ec;
    const uint64_t total = fs::file_size(archive, ec);
    fs::create_directories(destination, ec);
    std::unique_ptr<Stream> stream;
    if (kind == "tar") stream = std::make_unique<FileStream>(in);
    else if (kind == "tar.gz") stream = std::make_unique<GzipStream>(in);
    else if (kind == "tar.zst") stream = std::make_unique<ZstdStream>(in);
    else {
        error = archive.filename().string() + ": not a .zip, .tar, .tar.gz or .tar.zst archive";
        return false;
    }
    if (!unpackTar(*stream, total, destination, options, error)) {
        if (error != "cancelled") error = archive.filename().string() + ": " + error;
        return false;
    }
    return true;
}

}  // namespace jasperengine::editor::toolchains
