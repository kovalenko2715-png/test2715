// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "render/ShaderBinaryCache.h"

#include "Log.h"
#include "io/AtomicFile.h"

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <utility>

using namespace jasperengine;

namespace {

    namespace shadercachefs = std::filesystem;

    // the file: this header, then the data
    struct ShaderCacheFileHeader {
        char magic[4];          // "JESC"
        uint32_t version;
        uint32_t format;        // the driver's format of the data (GL: the program binary format)
        uint32_t reserved;
        uint64_t keyHash;
        uint64_t keyLength;
        uint64_t dataSize;
        uint64_t checksum;      // of the data
    };
    constexpr uint32_t SHADER_CACHE_FILE_VERSION = 1;
    // a program larger than this is not a program binary any driver makes: a damaged header
    constexpr uint64_t SHADER_CACHE_MAX_ENTRY_BYTES = 64ull << 20;

    std::string shaderCacheHex(uint64_t value){
        char text[17];
        std::snprintf(text, sizeof(text), "%016" PRIx64, value);
        return text;
    }

    // "<hash>-<length>.bin"
    std::string shaderCacheFileName(const ShaderCacheKey& key){
        return shaderCacheHex(key.hash) + "-" + std::to_string(key.length) + ".bin";
    }

    bool shaderCacheParseFileName(const std::string& name, ShaderCacheKey& key){
        if (name.size() < 22 || name.compare(name.size() - 4, 4, ".bin") != 0 || name[16] != '-')
            return false;
        char* end = nullptr;
        const std::string hash = name.substr(0, 16);
        key.hash = std::strtoull(hash.c_str(), &end, 16);
        if (!end || *end != '\0')
            return false;
        const std::string length = name.substr(17, name.size() - 21);
        key.length = std::strtoull(length.c_str(), &end, 10);
        return end && *end == '\0' && !length.empty();
    }

}

uint64_t ShaderBinaryCache::hash64(std::string_view text, uint64_t seed){
    uint64_t h = seed;
    for (unsigned char c : text){
        h ^= c;
        h *= 1099511628211ull;
    }
    return h;
}

ShaderCacheKey ShaderBinaryCache::makeKey(const std::vector<std::string_view>& parts){
    ShaderCacheKey key;
    key.hash = 14695981039346656037ull;
    for (std::string_view part : parts){
        key.hash = hash64(part, key.hash);
        // a separator, so ("ab", "c") and ("a", "bc") differ
        key.hash = hash64(std::string_view("\0", 1), key.hash);
        key.length += part.size() + 1;
    }
    return key;
}

void ShaderBinaryCache::open(const std::string& rootPath, const std::string& backendName, const std::string& device, uint64_t cap){
    std::lock_guard<std::mutex> fileLock(files);
    std::lock_guard<std::mutex> lock(mutex);
    root = rootPath.empty() ? std::string(".") : rootPath;
    backend = backendName;
    directory = (shadercachefs::path(root) / "shadercache" / (backend + "-" + shaderCacheHex(hash64(device)))).generic_string();
    capBytes = cap;
    opened = true;
    scanned = false;
    writeFailureLogged = false;
    entries.clear();
    totalBytes = 0;
    nextOrder = 0;
}

void ShaderBinaryCache::close(){
    std::lock_guard<std::mutex> fileLock(files);
    std::lock_guard<std::mutex> lock(mutex);
    opened = false;
    scanned = false;
    entries.clear();
    totalBytes = 0;
}

bool ShaderBinaryCache::isOpen() const{
    std::lock_guard<std::mutex> lock(mutex);
    return opened;
}

void ShaderBinaryCache::scan(){
    std::lock_guard<std::mutex> fileLock(files);
    if (!opened)
        return;
    std::error_code error;
    // the backend's other devices and driver versions
    const shadercachefs::path parent = shadercachefs::path(directory).parent_path();
    const std::string prefix = backend + "-";
    const std::string own = shadercachefs::path(directory).filename().string();
    for (shadercachefs::directory_iterator it(parent, error), end; !error && it != end; it.increment(error)){
        const std::string name = it->path().filename().string();
        if (name != own && name.compare(0, prefix.size(), prefix) == 0){
            std::error_code removeError;
            shadercachefs::remove_all(it->path(), removeError);
        }
    }
    error.clear();
    struct Found {
        ShaderCacheKey key;
        uint64_t bytes;
        shadercachefs::file_time_type time;
    };
    std::vector<Found> found;
    for (shadercachefs::directory_iterator it(directory, error), end; !error && it != end; it.increment(error)){
        const std::string name = it->path().filename().string();
        ShaderCacheKey key;
        std::error_code entryError;
        if (!shaderCacheParseFileName(name, key)){
            // a write's temporary left by a crash, or anything else that is not an entry
            shadercachefs::remove(it->path(), entryError);
            continue;
        }
        const uint64_t bytes = (uint64_t)shadercachefs::file_size(it->path(), entryError);
        const shadercachefs::file_time_type time = shadercachefs::last_write_time(it->path(), entryError);
        if (!entryError)
            found.push_back(Found{key, bytes, time});
    }
    std::sort(found.begin(), found.end(), [](const Found& a, const Found& b){ return a.time < b.time; });
    std::map<ShaderCacheKey, Entry> indexed;
    uint64_t bytes = 0;
    for (const Found& entry : found){
        indexed[entry.key] = Entry{entry.bytes, nextOrder++};
        bytes += entry.bytes;
    }
    std::unique_lock<std::mutex> index(mutex);
    entries.swap(indexed);
    totalBytes = bytes;
    scanned = true;
    trim(std::move(index));
}

bool ShaderBinaryCache::isScanned() const{
    std::lock_guard<std::mutex> lock(mutex);
    return scanned;
}

bool ShaderBinaryCache::contains(const ShaderCacheKey& key) const{
    std::lock_guard<std::mutex> lock(mutex);
    return opened && entries.count(key) > 0;
}

bool ShaderBinaryCache::read(const ShaderCacheKey& key, uint32_t& format, std::vector<uint8_t>& data){
    std::lock_guard<std::mutex> fileLock(files);
    data.clear();
    if (!opened)
        return false;
    const shadercachefs::path path = shadercachefs::path(directory) / shaderCacheFileName(key);
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return false;
    ShaderCacheFileHeader header = {};
    bool valid = (bool)file.read(reinterpret_cast<char*>(&header), sizeof(header)) &&
                 std::memcmp(header.magic, "JESC", 4) == 0 && header.version == SHADER_CACHE_FILE_VERSION &&
                 header.keyHash == key.hash && header.keyLength == key.length &&
                 header.dataSize > 0 && header.dataSize <= SHADER_CACHE_MAX_ENTRY_BYTES;
    if (valid){
        data.resize((size_t)header.dataSize);
        valid = (bool)file.read(reinterpret_cast<char*>(data.data()), (std::streamsize)data.size()) &&
                hash64(std::string_view(reinterpret_cast<const char*>(data.data()), data.size())) == header.checksum;
    }
    file.close();
    if (!valid){
        // damaged or another program's: it goes, and the program is compiled
        data.clear();
        std::error_code error;
        shadercachefs::remove(path, error);
        std::lock_guard<std::mutex> lock(mutex);
        auto it = entries.find(key);
        if (it != entries.end()){
            totalBytes -= std::min(totalBytes, it->second.bytes);
            entries.erase(it);
        }
        return false;
    }
    format = header.format;
    return true;
}

bool ShaderBinaryCache::write(const ShaderCacheKey& key, uint32_t format, const uint8_t* data, size_t size){
    std::lock_guard<std::mutex> fileLock(files);
    if (!opened || !data || size == 0 || size > SHADER_CACHE_MAX_ENTRY_BYTES)
        return false;
    ShaderCacheFileHeader header = {};
    std::memcpy(header.magic, "JESC", 4);
    header.version = SHADER_CACHE_FILE_VERSION;
    header.format = format;
    header.keyHash = key.hash;
    header.keyLength = key.length;
    header.dataSize = size;
    header.checksum = hash64(std::string_view(reinterpret_cast<const char*>(data), size));
    std::string bytes(sizeof(header) + size, '\0');
    std::memcpy(&bytes[0], &header, sizeof(header));
    std::memcpy(&bytes[sizeof(header)], data, size);
    std::error_code error;
    shadercachefs::create_directories(directory, error);
    io::AtomicWriteOptions options;
    options.durability = io::Durability::Cache;
    const io::WriteResult result = io::writeFileAtomic(shadercachefs::path(directory) / shaderCacheFileName(key), bytes, options);
    if (!result.ok()){
        if (!writeFailureLogged){
            writeFailureLogged = true;
            Log::warn("[gpu] compiled-shader cache: an entry was not saved (%s); programs are compiled as before", result.message.c_str());
        }
        return false;
    }
    std::unique_lock<std::mutex> index(mutex);
    auto it = entries.find(key);
    if (it != entries.end())
        totalBytes -= std::min(totalBytes, it->second.bytes);
    entries[key] = Entry{(uint64_t)bytes.size(), nextOrder++};
    totalBytes += bytes.size();
    trim(std::move(index));
    return true;
}

void ShaderBinaryCache::remove(const ShaderCacheKey& key){
    std::lock_guard<std::mutex> fileLock(files);
    if (!opened)
        return;
    std::error_code error;
    shadercachefs::remove(shadercachefs::path(directory) / shaderCacheFileName(key), error);
    std::lock_guard<std::mutex> lock(mutex);
    auto it = entries.find(key);
    if (it != entries.end()){
        totalBytes -= std::min(totalBytes, it->second.bytes);
        entries.erase(it);
    }
}

void ShaderBinaryCache::clear(){
    std::lock_guard<std::mutex> fileLock(files);
    if (!opened)
        return;
    std::error_code error;
    shadercachefs::remove_all(directory, error);
    std::lock_guard<std::mutex> lock(mutex);
    entries.clear();
    totalBytes = 0;
}

size_t ShaderBinaryCache::getEntryCount() const{
    std::lock_guard<std::mutex> lock(mutex);
    return entries.size();
}

uint64_t ShaderBinaryCache::getBytes() const{
    std::lock_guard<std::mutex> lock(mutex);
    return totalBytes;
}

std::string ShaderBinaryCache::getDirectory() const{
    std::lock_guard<std::mutex> lock(mutex);
    return directory;
}

void ShaderBinaryCache::trim(std::unique_lock<std::mutex> index){
    std::vector<ShaderCacheKey> expired;
    while (totalBytes > capBytes && !entries.empty()){
        auto oldest = entries.begin();
        for (auto it = entries.begin(); it != entries.end(); ++it){
            if (it->second.order < oldest->second.order)
                oldest = it;
        }
        expired.push_back(oldest->first);
        totalBytes -= std::min(totalBytes, oldest->second.bytes);
        entries.erase(oldest);
    }
    index.unlock();
    for (const ShaderCacheKey& key : expired){
        std::error_code error;
        shadercachefs::remove(shadercachefs::path(directory) / shaderCacheFileName(key), error);
    }
}
