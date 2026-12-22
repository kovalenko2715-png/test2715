// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "ContentFiles.h"

#include "Data.h"
#include "FileData.h"
#include "System.h"
#include "watch/FileWatcher.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <system_error>
#ifndef _WIN32
#include <sys/types.h>
#endif

using namespace jasperengine;

namespace {

    bool seekContentEnd(FILE* file, uint64_t& size) {
#ifdef _WIN32
        if (_fseeki64(file, 0, SEEK_END) != 0) return false;
        const __int64 end = _ftelli64(file);
#else
        if (fseeko(file, 0, SEEK_END) != 0) return false;
        const off_t end = ftello(file);
#endif
        if (end < 0) return false;
        size = static_cast<uint64_t>(end);
        return true;
    }

    // sorted by name, each name once (a folder wins over a file of its name)
    void mergeContentEntries(std::vector<ContentFiles::Entry>& found, std::vector<ContentFiles::Entry>& out) {
        std::sort(found.begin(), found.end(), [](const ContentFiles::Entry& a, const ContentFiles::Entry& b) { return a.name < b.name; });
        for (size_t i = 0; i < found.size(); i++) {
            if (i > 0 && found[i].name == out.back().name) {
                out.back().folder = out.back().folder || found[i].folder;
                continue;
            }
            out.push_back(std::move(found[i]));
        }
    }

}

bool ContentFiles::exists(const std::string& path) {
    if (ResourcePack::contains(path)) return true;
    // a file only a bundle that is not active holds: its loose copy is not there either
    if (ResourcePack::hidden(path)) return false;
    const std::string systemPath = FileData::getSystemPath(path);
#if defined(__ANDROID__)
    // an APK asset is no file of the file system: only an open finds it
    FILE* file = System::instance().platformFopen(systemPath.c_str(), "rb");
    if (!file) return false;
    std::fclose(file);
    return true;
#else
    std::error_code ec;
    return std::filesystem::is_regular_file(watch::pathFromUtf8(systemPath), ec);
#endif
}

bool ContentFiles::size(const std::string& path, uint64_t& outSize) {
    if (ResourcePack::size(path, outSize)) return true;
    if (ResourcePack::hidden(path)) return false;
    // through the platform's open, as File reads it (APK assets, UTF-8 paths on Windows)
    FILE* file = System::instance().platformFopen(FileData::getSystemPath(path).c_str(), "rb");
    if (!file) return false;
    const bool ok = seekContentEnd(file, outSize);
    std::fclose(file);
    return ok;
}

bool ContentFiles::read(const std::string& path, std::vector<unsigned char>& out) {
    if (ResourcePack::contains(path)) return ResourcePack::read(path, out);
    Data data;
    if (data.open(path.c_str()) != FileErrors::FILEDATA_OK) {
        out.clear();
        return false;
    }
    out.assign(data.getMemPtr(), data.getMemPtr() + data.length());
    return true;
}

bool ContentFiles::view(const std::string& path, std::span<const uint8_t>& out) {
    return ResourcePack::view(path, out);
}

bool ContentFiles::list(const std::string& dir, std::vector<Entry>& out) {
    std::vector<Entry> found;
    bool any = ResourcePack::list(dir, found);
#if !defined(__ANDROID__)
    const std::filesystem::path folder = watch::pathFromUtf8(FileData::getSystemPath(dir));
    std::error_code ec;
    if (std::filesystem::is_directory(folder, ec)) {
        any = true;
        const bool layer = ResourcePack::contentLayer() != nullptr;
        const std::string parent = dir.empty() || dir.back() == '/' ? dir : dir + "/";
        for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code typeError;
            Entry entry;
            entry.name = watch::pathToUtf8(it->path().filename());
            entry.folder = it->is_directory(typeError);
            if (layer && !entry.folder && ResourcePack::hidden(parent + entry.name)) continue;
            found.push_back(std::move(entry));
        }
    }
#endif
    if (!any) return false;
    mergeContentEntries(found, out);
    return true;
}

size_t ContentFiles::readIndex(const std::string& path, const std::function<void(const std::string& text)>& each) {
    // with bundles mounted, each active bundle's copy, oldest first (content bundles R26)
    if (const ResourcePack::ContentLayer* layer = ResourcePack::contentLayer()) {
        const std::string key = ResourcePack::packKey(path);
        const long copies = key.empty() ? -1 : layer->readIndex(key, each);
        if (copies >= 0) return static_cast<size_t>(copies);
    }
    Data data;
    if (data.open(path.c_str()) != FileErrors::FILEDATA_OK) return 0;
    each(std::string(reinterpret_cast<const char*>(data.getMemPtr()), data.length()));
    return 1;
}
