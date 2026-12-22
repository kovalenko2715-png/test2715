// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "ImportedAssets.h"

#include "Log.h"
#include "io/ContentFiles.h"
#include "sprite/SpriteSheetPool.h"
#include "texture/CookedTextures.h"

#include "json.hpp"

#include <mutex>
#include <unordered_map>

using namespace jasperengine;

namespace {

    struct ImportedState {
        std::mutex mutex;
        ImportedAssets::Provider provider;
        ImportedAssets::Provider sheetProvider;
        bool loaded = false;
        // the content generation the index was read at: a mount reads it again
        uint64_t generation = 0;
        std::unordered_map<std::string, std::string> files;
    };

    ImportedState& importedState(){
        static ImportedState* s = new ImportedState();
        return *s;
    }

    // one copy of the index into the files, over those of the copies before it
    void parseImportedIndex(ImportedState& s, const std::string& dir, const std::string& text){
        const nlohmann::json index = nlohmann::json::parse(text, nullptr, false);
        if (index.is_discarded() || !index.is_object() || index.value("format", std::string()) != ImportedAssets::kIndexFormat ||
            !index.contains("files") || !index["files"].is_object()){
            Log::error("Imported asset index %sindex.json is not valid", dir.c_str());
            return;
        }
        if (index.value("version", 0) > ImportedAssets::kIndexVersion){
            Log::error("Imported asset index %sindex.json is version %d, newer than this engine reads (%d)", dir.c_str(),
                       index.value("version", 0), ImportedAssets::kIndexVersion);
            return;
        }
        for (const auto& [ref, value] : index["files"].items()){
            if (value.is_string())
                s.files[ref] = value.get<std::string>();
        }
    }

    void ensureIndex(ImportedState& s){
        if (s.loaded && s.generation == ContentFiles::generation())
            return;
        s.loaded = true;
        s.generation = ContentFiles::generation();
        s.files.clear();
        const std::string dir = std::string(ImportedAssets::kImportedDir) + "/";
        // none: a game without imported assets
        ContentFiles::readIndex(dir + "index.json", [&](const std::string& text){ parseImportedIndex(s, dir, text); });
    }

}

std::string ImportedAssets::normalize(const std::string& sourceRef){
    const size_t hash = sourceRef.find('#');
    if (hash == std::string::npos)
        return CookedTextures::normalize(sourceRef);
    const std::string source = CookedTextures::normalize(sourceRef.substr(0, hash));
    if (source.empty())
        return std::string();
    return source + sourceRef.substr(hash);
}

std::string ImportedAssets::reference(const std::string& source, const std::string& key){
    return source + "#" + key;
}

bool ImportedAssets::find(const std::string& sourceRef, std::string& fileOut){
    const std::string key = normalize(sourceRef);
    if (key.empty() || key.find('#') == std::string::npos)
        return false;
    ImportedState& s = importedState();
    Provider provider;
    Provider sheetProvider;
    {
        std::lock_guard<std::mutex> lock(s.mutex);
        sheetProvider = s.sheetProvider;
    }
    if (sheetProvider && sheetProvider(key, fileOut))
        return true;
    {
        std::lock_guard<std::mutex> lock(s.mutex);
        if (!s.provider){
            ensureIndex(s);
            auto it = s.files.find(key);
            if (it == s.files.end())
                return false;
            fileOut = it->second;
            return true;
        }
        provider = s.provider;
    }
    // outside the lock: the editor's provider takes its own
    return provider(key, fileOut);
}

void ImportedAssets::setProvider(Provider provider){
    ImportedState& s = importedState();
    {
        std::lock_guard<std::mutex> lock(s.mutex);
        s.provider = std::move(provider);
    }
    // what the pool loaded through the previous answers (a texture's single frame, a failure it
    // remembers) is not what this provider answers: loaded again on its next use (#1015)
    SpriteSheetPool::clear();
}

void ImportedAssets::setSheetProvider(Provider provider){
    ImportedState& s = importedState();
    {
        std::lock_guard<std::mutex> lock(s.mutex);
        s.sheetProvider = std::move(provider);
    }
    SpriteSheetPool::clear();
}

bool ImportedAssets::hasProvider(){
    ImportedState& s = importedState();
    std::lock_guard<std::mutex> lock(s.mutex);
    return (bool)s.provider;
}

void ImportedAssets::reset(){
    ImportedState& s = importedState();
    std::lock_guard<std::mutex> lock(s.mutex);
    s.loaded = false;
    s.files.clear();
}
