// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "bundle/BundlePackWriter.h"

#include "io/AtomicFile.h"
#include "io/JPak.h"
#include "jobs/JobSystem.h"

#include "zstd.h"

#include <algorithm>
#include <fstream>
#include <map>

namespace jasperengine::editor {

    namespace {

        using jasperengine::bundle::BundlePack;
        using jasperengine::bundle::PackMethod;

        // the bytes a streamed file is read, encrypted and hashed in at a time
        constexpr size_t PACK_WRITE_CHUNK = 1 << 20;

        void packPut16(std::vector<uint8_t>& out, uint16_t v) {
            out.push_back(static_cast<uint8_t>(v));
            out.push_back(static_cast<uint8_t>(v >> 8));
        }
        void packPut32(std::vector<uint8_t>& out, uint32_t v) {
            for (int i = 0; i < 4; i++) out.push_back(static_cast<uint8_t>(v >> (i * 8)));
        }
        void packPut64(std::vector<uint8_t>& out, uint64_t v) {
            for (int i = 0; i < 8; i++) out.push_back(static_cast<uint8_t>(v >> (i * 8)));
        }
        void packPutText(std::vector<uint8_t>& out, const std::string& text) {
            packPut16(out, static_cast<uint16_t>(text.size()));
            out.insert(out.end(), text.begin(), text.end());
        }

        uint64_t packAlignUp(uint64_t offset) {
            return (offset + BundlePack::ALIGNMENT - 1) / BundlePack::ALIGNMENT * BundlePack::ALIGNMENT;
        }

        // Zstandard when it saves at least 5% (R49); false keeps the bytes as they are
        bool packCompress(const std::vector<uint8_t>& in, int level, std::vector<uint8_t>& out) {
            if (in.empty() || in.size() > BundlePack::MAX_ZSTD_UNPACKED_BYTES) return false;
            out.resize(ZSTD_compressBound(in.size()));
            const size_t written = ZSTD_compress(out.data(), out.size(), in.data(), in.size(), std::clamp(level, 1, ZSTD_maxCLevel()));
            if (ZSTD_isError(written) || (uint64_t)written * 100 > (uint64_t)in.size() * 95) return false;
            out.resize(written);
            return true;
        }

        bool packReadWhole(const std::filesystem::path& path, std::vector<uint8_t>& out) {
            std::ifstream in(path, std::ios::binary);
            if (!in) return false;
            out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
            return !in.bad();
        }

        // Reads `path` in chunks, each encrypted from its offset when `cipher` is set, and hands
        // the stored bytes to `sink`; false when the file cannot be read or is not `size` bytes.
        template<class Sink>
        bool packStreamFile(const std::filesystem::path& path, uint64_t size, const jasperengine::bundle::PackCipher* cipher,
                            const jasperengine::bundle::PackNonce& nonce, Sink&& sink) {
            std::ifstream in(path, std::ios::binary);
            if (!in) return false;
            std::vector<uint8_t> chunk(PACK_WRITE_CHUNK);
            uint64_t done = 0;
            while (done < size) {
                const size_t take = static_cast<size_t>(std::min<uint64_t>(chunk.size(), size - done));
                in.read(reinterpret_cast<char*>(chunk.data()), static_cast<std::streamsize>(take));
                if (static_cast<size_t>(in.gcount()) != take) return false;
                const std::span<uint8_t> piece(chunk.data(), take);
                if (cipher) cipher->apply(nonce, done, piece);
                if (!sink(piece)) return false;
                done += take;
            }
            // longer than when it was sized
            return in.peek() == std::ifstream::traits_type::eof();
        }

    }

    struct BundlePackWriter::Item {
        std::string path;
        std::filesystem::path source;
        bool readInRanges = false;
        // streamed: read from `source` again at write; else `stored` holds the stored bytes
        bool streamed = false;
        std::vector<uint8_t> stored;
        uint64_t unpackedBytes = 0;
        PackMethod method = PackMethod::Stored;
        Sha256::Digest plainSha{};
        Sha256::Digest storedSha{};
        jasperengine::bundle::PackNonce nonce{};
        std::string error;
    };

    BundlePackWriter::BundlePackWriter(BundlePackOptions opts) : options(std::move(opts)) {}

    BundlePackWriter::~BundlePackWriter() = default;

    bool BundlePackWriter::add(std::vector<BundlePackInput> inputs, std::string& error) {
        if (options.cipher && !options.nonces) {
            error = "an encrypted bundle pack needs a nonce source";
            return false;
        }
        std::map<std::string, std::string> folded;
        for (const auto& item : items) folded.emplace(JPak::foldCase(item->path), item->path);
        for (const BundlePackInput& input : inputs) {
            const std::string illegal = JPak::checkPath(input.path);
            if (!illegal.empty()) {
                error = "\"" + input.path + "\" cannot be packed: " + illegal;
                return false;
            }
            if (input.path.size() > UINT16_MAX) {
                error = "\"" + input.path.substr(0, 64) + "...\" cannot be packed: the path is too long";
                return false;
            }
            const auto [clash, fresh] = folded.emplace(JPak::foldCase(input.path), input.path);
            if (!fresh) {
                error = clash->second == input.path
                            ? "\"" + input.path + "\" is packed twice"
                            : "\"" + clash->second + "\" and \"" + input.path + "\" differ only in case (a pack needs them unique)";
                return false;
            }
        }

        std::vector<std::unique_ptr<Item>> added;
        added.reserve(inputs.size());
        for (BundlePackInput& input : inputs) {
            auto item = std::make_unique<Item>();
            item->path = std::move(input.path);
            item->source = std::move(input.source);
            item->readInRanges = input.readInRanges;
            item->stored = std::move(input.bytes);
            added.push_back(std::move(item));
        }

        // the plain bytes' hashes (the nonces need them) and the compression, a file per job
        jobs::parallelFor(added.size(), [&](size_t i) {
            Item& item = *added[i];
            if (!item.source.empty()) {
                std::error_code ec;
                const uint64_t size = std::filesystem::file_size(item.source, ec);
                if (ec) {
                    item.error = "cannot read " + item.source.string() + ": " + ec.message();
                    return;
                }
                item.unpackedBytes = size;
                item.streamed = item.readInRanges || size > BundlePack::MAX_ZSTD_UNPACKED_BYTES;
                if (item.streamed) {
                    Sha256 hasher;
                    const bool read = packStreamFile(item.source, size, nullptr, item.nonce, [&](std::span<uint8_t> piece) {
                        hasher.update(piece.data(), piece.size());
                        return true;
                    });
                    if (!read) {
                        item.error = "cannot read " + item.source.string();
                        return;
                    }
                    item.plainSha = hasher.finish();
                    return;
                }
                if (!packReadWhole(item.source, item.stored) || item.stored.size() != size) {
                    item.error = "cannot read " + item.source.string();
                    return;
                }
            }
            item.unpackedBytes = item.stored.size();
            Sha256 hasher;
            hasher.update(item.stored.data(), item.stored.size());
            item.plainSha = hasher.finish();
            std::vector<uint8_t> compressed;
            if (!item.readInRanges && packCompress(item.stored, options.compressionLevel, compressed)) {
                item.stored = std::move(compressed);
                item.method = PackMethod::Zstd;
            }
        });
        for (const auto& item : added) {
            if (!item->error.empty()) {
                error = "\"" + item->path + "\": " + item->error;
                return false;
            }
        }

        // the caller's nonce source is asked on this thread only
        if (options.cipher) {
            for (auto& item : added) item->nonce = options.nonces(item->path, item->plainSha);
        }

        jobs::parallelFor(added.size(), [&](size_t i) {
            Item& item = *added[i];
            if (!item.streamed) {
                if (options.cipher) options.cipher->apply(item.nonce, 0, item.stored);
                Sha256 hasher;
                hasher.update(item.stored.data(), item.stored.size());
                item.storedSha = hasher.finish();
            } else if (!options.cipher) {
                item.storedSha = item.plainSha;
            } else {
                Sha256 hasher;
                const bool read = packStreamFile(item.source, item.unpackedBytes, options.cipher.get(), item.nonce, [&](std::span<uint8_t> piece) {
                    hasher.update(piece.data(), piece.size());
                    return true;
                });
                if (!read) item.error = "cannot read " + item.source.string() + " (did it change while exporting?)";
                item.storedSha = hasher.finish();
            }
        });
        for (const auto& item : added) {
            if (!item->error.empty()) {
                error = "\"" + item->path + "\": " + item->error;
                return false;
            }
        }
        for (auto& item : added) items.push_back(std::move(item));
        return true;
    }

    std::vector<BundlePackEntryStats> BundlePackWriter::entries() const {
        std::vector<BundlePackEntryStats> out;
        out.reserve(items.size());
        for (const auto& item : items) {
            const uint64_t storedBytes = item->streamed ? item->unpackedBytes : item->stored.size();
            out.push_back({item->path, storedBytes, item->unpackedBytes, item->method, item->storedSha});
        }
        std::sort(out.begin(), out.end(), [](const BundlePackEntryStats& a, const BundlePackEntryStats& b) { return a.path < b.path; });
        return out;
    }

    bool BundlePackWriter::write(const std::filesystem::path& output, BundlePackStats& stats, std::string& error) {
        const jasperengine::bundle::PackEnvelope& envelope = options.envelope;
        if (!options.cipher && envelope.keyId != jasperengine::bundle::PackKeyId{}) {
            error = "a clear bundle pack names no key (the envelope has a key id but no cipher was given)";
            return false;
        }
        std::vector<uint8_t> envelopeBytes;
        packPut64(envelopeBytes, envelope.buildStamp);
        envelopeBytes.insert(envelopeBytes.end(), envelope.keyId.begin(), envelope.keyId.end());
        for (const std::string* text : {&envelope.name, &envelope.platform, &envelope.shaderLanguage}) {
            if (text->size() > UINT16_MAX) {
                error = "a bundle pack envelope field is too long";
                return false;
            }
            packPutText(envelopeBytes, *text);
        }
        if (envelopeBytes.size() > BundlePack::MAX_ENVELOPE_BYTES) {
            error = "the bundle pack envelope (name, platform, shader language) is too long";
            return false;
        }
        if (items.size() > UINT32_MAX) {
            error = "too many files for one bundle pack";
            return false;
        }

        std::vector<Item*> order;
        order.reserve(items.size());
        for (const auto& item : items) order.push_back(item.get());
        std::sort(order.begin(), order.end(), [](const Item* a, const Item* b) { return a->path < b->path; });

        if (!options.clearBlock.empty() && (options.sign || options.clearBlock.size() > BundlePack::MAX_CLEAR_BLOCK_BYTES)) {
            error = "a clear block goes only into an unsigned pack, and holds at most 64 KiB";
            return false;
        }

        // the layout: the clear block and the blobs from after the envelope, each aligned, then the index
        const uint64_t dataStart = packAlignUp(BundlePack::HEADER_BYTES + envelopeBytes.size());
        std::vector<uint64_t> offsets;
        offsets.reserve(order.size());
        uint64_t at = options.clearBlock.empty() ? dataStart : dataStart + 12 + options.clearBlock.size();
        for (const Item* item : order) {
            at = packAlignUp(at);
            offsets.push_back(at);
            at += item->streamed ? item->unpackedBytes : item->stored.size();
        }
        const uint64_t indexOffset = packAlignUp(at);

        std::vector<uint8_t> plainIndex;
        packPut32(plainIndex, static_cast<uint32_t>(order.size()));
        for (size_t i = 0; i < order.size(); i++) {
            const Item& item = *order[i];
            packPutText(plainIndex, item.path);
            packPut64(plainIndex, offsets[i]);
            packPut64(plainIndex, item.streamed ? item.unpackedBytes : item.stored.size());
            packPut64(plainIndex, item.unpackedBytes);
            plainIndex.push_back(static_cast<uint8_t>(item.method));
            plainIndex.insert(plainIndex.end(), item.nonce.begin(), item.nonce.end());
            plainIndex.insert(plainIndex.end(), item.storedSha.begin(), item.storedSha.end());
        }
        if (plainIndex.size() > BundlePack::MAX_INDEX_BYTES) {
            error = "the bundle pack index is too large (too many files)";
            return false;
        }
        jasperengine::bundle::PackNonce indexNonce{};
        if (options.cipher) {
            Sha256 hasher;
            hasher.update(plainIndex.data(), plainIndex.size());
            indexNonce = options.nonces("", hasher.finish());
            // a nonce used twice under one key leaks the XOR of two files
            std::map<jasperengine::bundle::PackNonce, std::string> seen;
            seen.emplace(indexNonce, "the index");
            for (const Item* item : order) {
                const auto [other, fresh] = seen.emplace(item->nonce, "\"" + item->path + "\"");
                if (!fresh) {
                    error = "the nonce source gave " + other->second + " and \"" + item->path + "\" the same nonce";
                    return false;
                }
            }
        }
        // a clear pack's index stays uncompressed so tools/jpak.py lists it with Python's standard
        // library alone; an encrypted one's is compressed (its size then says less about the paths)
        std::vector<uint8_t> payload;
        const bool indexCompressed = options.cipher && packCompress(plainIndex, options.compressionLevel, payload);
        if (!indexCompressed) payload = plainIndex;
        std::vector<uint8_t> storedIndex(BundlePack::INDEX_CHECK, BundlePack::INDEX_CHECK + sizeof(BundlePack::INDEX_CHECK));
        storedIndex.insert(storedIndex.end(), payload.begin(), payload.end());
        if (options.cipher) options.cipher->apply(indexNonce, 0, storedIndex);

        std::vector<uint8_t> header(BundlePack::MAGIC, BundlePack::MAGIC + sizeof(BundlePack::MAGIC));
        packPut32(header, BundlePack::VERSION);
        packPut32(header, (options.cipher ? BundlePack::FLAG_ENCRYPTED : 0u) | (options.sign ? BundlePack::FLAG_SIGNED : 0u));
        packPut32(header, static_cast<uint32_t>(envelopeBytes.size()));
        packPut32(header, static_cast<uint32_t>(indexCompressed ? PackMethod::Zstd : PackMethod::Stored));
        packPut64(header, indexOffset);
        packPut64(header, storedIndex.size());
        packPut64(header, plainIndex.size());
        header.insert(header.end(), indexNonce.begin(), indexNonce.end());

        Sha256 digestHasher;
        digestHasher.update(header.data(), header.size());
        digestHasher.update(envelopeBytes.data(), envelopeBytes.size());
        digestHasher.update(storedIndex.data(), storedIndex.size());
        const Sha256::Digest digest = digestHasher.finish();
        std::vector<uint8_t> trailer;
        if (options.sign) {
            jasperengine::bundle::PackSignature signature;
            std::string signError;
            if (!options.sign(digest, signature, signError)) {
                error = "cannot sign the bundle pack: " + signError;
                return false;
            }
            trailer.assign(BundlePack::TRAILER_MAGIC, BundlePack::TRAILER_MAGIC + sizeof(BundlePack::TRAILER_MAGIC));
            packPut32(trailer, BundlePack::TRAILER_VERSION);
            trailer.insert(trailer.end(), signature.keyId.begin(), signature.keyId.end());
            trailer.insert(trailer.end(), signature.signature.begin(), signature.signature.end());
        }

        io::AtomicFileWriter out;
        if (!out.open(output)) {
            error = io::describeWriteError(out.result());
            return false;
        }
        Sha256 fileHasher;
        uint64_t written = 0;
        auto put = [&](const uint8_t* data, size_t size) {
            fileHasher.update(data, size);
            written += size;
            return out.write(data, size);
        };
        const std::vector<uint8_t> zeros(BundlePack::ALIGNMENT, 0);
        auto padTo = [&](uint64_t offset) { return put(zeros.data(), static_cast<size_t>(offset - written)); };
        bool ok = put(header.data(), header.size()) && put(envelopeBytes.data(), envelopeBytes.size());
        if (ok && !options.clearBlock.empty()) {
            std::vector<uint8_t> blockHead(BundlePack::CLEAR_BLOCK_MAGIC, BundlePack::CLEAR_BLOCK_MAGIC + sizeof(BundlePack::CLEAR_BLOCK_MAGIC));
            packPut32(blockHead, static_cast<uint32_t>(options.clearBlock.size()));
            ok = padTo(dataStart) && put(blockHead.data(), blockHead.size()) && put(options.clearBlock.data(), options.clearBlock.size());
        }
        for (size_t i = 0; ok && i < order.size(); i++) {
            const Item& item = *order[i];
            ok = padTo(offsets[i]);
            if (!ok) break;
            if (!item.streamed) {
                ok = put(item.stored.data(), item.stored.size());
                continue;
            }
            Sha256 hasher;
            bool sinkOk = true;
            const bool read = packStreamFile(item.source, item.unpackedBytes, options.cipher.get(), item.nonce, [&](std::span<uint8_t> piece) {
                hasher.update(piece.data(), piece.size());
                sinkOk = put(piece.data(), piece.size());
                return sinkOk;
            });
            if (sinkOk && (!read || hasher.finish() != item.storedSha)) {
                error = "\"" + item.path + "\": " + item.source.string() + " changed while exporting";
                return false;
            }
            ok = sinkOk;
        }
        ok = ok && padTo(indexOffset) && put(storedIndex.data(), storedIndex.size()) && put(trailer.data(), trailer.size());
        const io::WriteResult result = ok ? out.commit() : out.result();
        if (!ok || !result.ok()) {
            error = io::describeWriteError(result);
            return false;
        }
        stats.entries = entries();
        stats.fileBytes = written;
        stats.signedDigest = digest;
        stats.fileSha256 = fileHasher.finish();
        return true;
    }

}
