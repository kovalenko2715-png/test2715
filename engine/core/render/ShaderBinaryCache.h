// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef ShaderBinaryCache_h
#define ShaderBinaryCache_h

#include "Export.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace jasperengine {

    // Both the hash of the stages' sources and their total length are checked on read.
    struct ShaderCacheKey {
        uint64_t hash = 0;
        uint64_t length = 0;

        bool operator<(const ShaderCacheKey& other) const {
            return hash != other.hash ? hash < other.hash : length < other.length;
        }
        bool operator==(const ShaderCacheKey& other) const { return hash == other.hash && length == other.length; }
    };

    // The on-device cache of compiled shader programs (spec S32 deviation 10): what a driver made of
    // a program (a GL program binary), kept so the next launch on the same device loads it instead
    // of compiling. One directory per backend and device key (driver, device, number of binary
    // formats and cache layout) under the cache path. A changed key gets a new
    // directory and the old ones are removed. One file per program, written atomically (S03,
    // Durability::Cache), with a header the read verifies (key, length, checksum). The total stays
    // under a cap: the oldest entries go first.
    //
    // File operations run one at a time on the creation worker or the cache IO thread.
    // The render thread can look up published entries while a file operation is in flight.
    class JASPERENGINE_API ShaderBinaryCache {
    public:
        // its total, unless the caller gives another
        static constexpr uint64_t DEFAULT_CAP_BYTES = 64ull << 20;

        // <root>/shadercache/<backend>-<hash of device>; nothing is read or written yet
        void open(const std::string& root, const std::string& backend, const std::string& device, uint64_t capBytes = DEFAULT_CAP_BYTES);
        void close();
        bool isOpen() const;

        // Lists the directory (the entries contains() then knows), removes the backend's other
        // devices' directories and a write's leftover temporaries, and keeps the total under the cap
        void scan();
        bool isScanned() const;

        bool contains(const ShaderCacheKey& key) const;
        // The entry's data and the driver's format for it; false when it is not there, damaged or
        // another program's (a damaged or foreign entry is removed)
        bool read(const ShaderCacheKey& key, uint32_t& format, std::vector<uint8_t>& data);
        // false when the cache is closed or the write failed (logged once)
        bool write(const ShaderCacheKey& key, uint32_t format, const uint8_t* data, size_t size);
        void remove(const ShaderCacheKey& key);
        // every entry of this device's directory
        void clear();

        size_t getEntryCount() const;
        uint64_t getBytes() const;
        std::string getDirectory() const;

        static ShaderCacheKey makeKey(const std::vector<std::string_view>& parts);
        static uint64_t hash64(std::string_view text, uint64_t seed = 14695981039346656037ull);

    private:
        struct Entry {
            uint64_t bytes = 0;
            uint64_t order = 0;     // the scan's age order, then each write's
        };

        void trim(std::unique_lock<std::mutex> index);

        // Writers take files first, then mutex to publish changes. Readers of the in-memory
        // index take only mutex. No filesystem call holds it.
        std::mutex files;
        mutable std::mutex mutex;
        std::string root;
        std::string backend;
        std::string directory;
        uint64_t capBytes = DEFAULT_CAP_BYTES;
        bool opened = false;
        bool scanned = false;
        bool writeFailureLogged = false;
        std::map<ShaderCacheKey, Entry> entries;
        uint64_t totalBytes = 0;
        uint64_t nextOrder = 0;
    };

}

#endif /* ShaderBinaryCache_h */
