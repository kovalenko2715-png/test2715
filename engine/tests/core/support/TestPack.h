// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef TESTS_TESTPACK_H
#define TESTS_TESTPACK_H

// A resources.pak in the exporter's format (editor/Exporter.cpp writeResourcePack) holding
// one entry, so tests read through ResourcePack as an exported game does. ResourcePack finds
// it in the working directory (the checkout's root under tools/build.sh), where .gitignore
// keeps it out of git and out of the build servers' sync, which deleted it mid-run.
// And .jpak content packs (JPak.h), mounted for one test.

#include "io/JPak.h"
#include "io/ResourcePack.h"
#include "util/Fnv.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace testsupport {

    // a .jpak of these files written by the format in JPak.h (independent of the editor's
    // writer); `corrupt` flips a byte of the last blob after its hash was taken
    inline std::vector<uint8_t> makeTestJPak(const std::vector<std::pair<std::string, std::string>>& files, bool corrupt = false,
                                             uint32_t version = jasperengine::JPak::VERSION) {
        using jasperengine::JPak;
        auto put32 = [](std::vector<uint8_t>& out, uint32_t v) {
            for (int i = 0; i < 4; i++) out.push_back(static_cast<uint8_t>(v >> (i * 8)));
        };
        auto put64 = [](std::vector<uint8_t>& out, uint64_t v) {
            for (int i = 0; i < 8; i++) out.push_back(static_cast<uint8_t>(v >> (i * 8)));
        };
        std::vector<uint8_t> index;
        uint64_t indexBytes = 0;
        for (const auto& [path, data] : files) indexBytes += 4 + path.size() + 24;
        uint64_t offset = JPak::HEADER_BYTES + indexBytes;
        std::vector<uint64_t> offsets;
        for (const auto& [path, data] : files) {
            offset = (offset + 15) / 16 * 16;
            offsets.push_back(offset);
            put32(index, static_cast<uint32_t>(path.size()));
            index.insert(index.end(), path.begin(), path.end());
            put64(index, offset);
            put64(index, data.size());
            put64(index, jasperengine::fnv1a64(data.data(), data.size()));
            offset += data.size();
        }
        std::vector<uint8_t> pack(JPak::MAGIC, JPak::MAGIC + 8);
        put32(pack, version);
        put32(pack, static_cast<uint32_t>(files.size()));
        put64(pack, indexBytes);
        pack.insert(pack.end(), index.begin(), index.end());
        for (size_t i = 0; i < files.size(); i++) {
            pack.resize(offsets[i], 0);
            pack.insert(pack.end(), files[i].second.begin(), files[i].second.end());
        }
        if (corrupt && !files.empty() && !files.back().second.empty()) pack[offsets.back()] ^= 0xFF;
        return pack;
    }

    // A content pack mounted (ResourcePack::mountContentPack) while this lives, the only holder
    // of its files: what reads them reads the pack. Gone at the end, so the binary's later tests
    // read their own files.
    class ScopedContentPack {
    public:
        // the files are given as Files{{path, bytes}, ...}: a bare braced list also reads as a copy
        // or as the pack-file constructor, and does not compile
        using Files = std::vector<std::pair<std::string, std::string>>;

        // in memory, as the web player mounts it
        explicit ScopedContentPack(const std::vector<std::pair<std::string, std::string>>& files): bytes(makeTestJPak(files)) {
            std::string error;
            EXPECT_TRUE(jasperengine::ResourcePack::mountContentPack(bytes, &error)) << error;
        }
        // a file (positional reads), as a desktop player mounts content.jpak
        ScopedContentPack(const std::vector<std::pair<std::string, std::string>>& files, const std::string& file) {
            const std::vector<uint8_t> pack = makeTestJPak(files);
            if (FILE* out = std::fopen(file.c_str(), "wb")) {
                EXPECT_EQ(std::fwrite(pack.data(), 1, pack.size(), out), pack.size());
                std::fclose(out);
            }
            std::string error;
            EXPECT_TRUE(jasperengine::ResourcePack::mountContentPack(file, &error)) << error;
        }
        ~ScopedContentPack() {
            jasperengine::ResourcePack::unmountContentPack();
        }
        ScopedContentPack(const ScopedContentPack&) = delete;
        ScopedContentPack& operator=(const ScopedContentPack&) = delete;

    private:
        std::vector<uint8_t> bytes;
    };

    // the packed entry: an asset-relative path and its content
    inline const char* testPackPath(){ return "packed/hello.txt"; }
    inline const char* testPackContent(){ return "hello from the resource pack"; }

    inline void writeTestPack(const char* filename){
        const std::string key = std::string("assets/") + testPackPath();
        std::vector<unsigned char> body(testPackContent(), testPackContent() + std::string(testPackContent()).size());
        const uint8_t xorKey = 0x5A;
        const uint32_t shift = 3;
        // Exporter::obfuscate: rotate right, then XOR
        std::rotate(body.begin(), body.end() - (shift % body.size()), body.end());
        for (unsigned char& byte : body)
            byte ^= xorKey;

        std::vector<unsigned char> out = {'D', 'X', 'P', 'K', '1'};
        auto putU = [&out](uint64_t value, int bytes){
            for (int i = 0; i < bytes; i++)
                out.push_back((unsigned char)((value >> (8 * i)) & 0xff));
        };
        putU(1, 4);
        putU(key.size(), 2);
        out.insert(out.end(), key.begin(), key.end());
        const uint64_t offset = out.size() + 8 + 8 + 1 + 4;
        putU(offset, 8);
        putU(body.size(), 8);
        putU(xorKey, 1);
        putU(shift, 4);
        out.insert(out.end(), body.begin(), body.end());

        // written beside and renamed over: a second test process of the same checkout, starting
        // while this one reads the pack, never sees a truncated file
        const std::string temporary = std::string(filename) + ".tmp" + std::to_string(std::random_device{}()) + "-" +
            std::to_string((long long)std::chrono::steady_clock::now().time_since_epoch().count());
        if (FILE* file = std::fopen(temporary.c_str(), "wb")){
            const bool written = std::fwrite(out.data(), 1, out.size(), file) == out.size();
            // (Windows' rename does not replace an existing file: the old pack goes first there)
            bool renamed = std::fclose(file) == 0 && written && std::rename(temporary.c_str(), filename) == 0;
            if (!renamed && written){
                std::remove(filename);
                renamed = std::rename(temporary.c_str(), filename) == 0;
            }
            if (!renamed)
                std::remove(temporary.c_str());
        }
    }

}

#endif // TESTS_TESTPACK_H
