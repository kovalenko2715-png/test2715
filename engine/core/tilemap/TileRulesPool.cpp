// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "tilemap/TileRulesPool.h"

#include "Log.h"
#include "asset/AssetMap.h"
#include "io/Data.h"
#include "sprite/SpriteSheetPool.h"
#include "tilemap/TilesetPool.h"

#include <map>
#include <mutex>

using namespace jasperengine;

namespace {

    struct TileRulesPoolState{
        std::mutex mutex;
        std::map<std::string, std::shared_ptr<const TileRulesRuntime>> entries;
        std::map<std::string, uint64_t> epochs;      // bumped by invalidate: in-flight loads are not cached
        std::map<std::string, uint64_t> failed;      // key -> the epoch whose load failed
        std::map<std::string, std::string> errors;
        uint64_t generationCounter = 0;
        uint64_t clearEpoch = 0;
        uint64_t revision = 0;
    };

    // never destroyed: layers may release their runtime during static destruction
    TileRulesPoolState& tileRulesPoolState(){
        static TileRulesPoolState* pool = new TileRulesPoolState();
        return *pool;
    }

    // Runs without the pool's lock: tilesets load through their own pool. Names resolve against
    // each rule layer's own tileset; a layer whose tileset does not load keeps its names (the
    // solver draws nothing for them, R25) and says so.
    std::shared_ptr<TileRulesRuntime> tileRulesResolve(const std::string& path, std::shared_ptr<const TileRulesData> data){
        auto runtime = std::make_shared<TileRulesRuntime>();
        runtime->path = path;
        std::shared_ptr<TileRulesData> resolved;
        for (size_t l = 0; l < data->layers.size(); l++){
            if (!tilerules::hasTileNames(*data, (int)l))
                continue;
            if (!resolved)
                resolved = std::make_shared<TileRulesData>(*data);
            const AssetRef& ref = resolved->layers[l].tileset;
            const std::shared_ptr<const TilesetRuntime> tileset = TileRulesPool::pathOf(ref).empty() ? nullptr : TilesetPool::get(TileRulesPool::pathOf(ref));
            if (!tileset || !tileset->data){
                runtime->warnings.push_back("layers[" + std::to_string(l) + "].tileset: \"" + ref.path + "\" does not load, so its rules' tile names stay unresolved");
                continue;
            }
            std::vector<TilesetProblem> problems;
            tilerules::resolveTileNames(*resolved, (int)l, *tileset->data, problems);
            for (const TilesetProblem& problem : problems)
                runtime->warnings.push_back(problem.field + ": " + problem.message);
        }
        runtime->data = resolved ? std::shared_ptr<const TileRulesData>(resolved) : data;
        return runtime;
    }

    std::shared_ptr<const TileRulesData> tileRulesLoadFile(const std::string& path, std::vector<std::string>& warnings, std::string& error){
        Data file;
        if (file.open(path.c_str()) != FileErrors::FILEDATA_OK){
            error = "cannot read the file";
            return nullptr;
        }
        const std::string_view text(reinterpret_cast<const char*>(file.getMemPtr()), file.length());
        auto data = std::make_shared<TileRulesData>();
        std::vector<TilesetProblem> problems;
        const bool parsed = tilerules::parse(text, *data, problems);
        for (const TilesetProblem& problem : problems)
            warnings.push_back(problem.field + ": " + problem.message);
        if (!parsed){
            error = problems.empty() ? std::string("not a Tile Rules asset") : problems.back().field + ": " + problems.back().message;
            return nullptr;
        }
        return data;
    }

    std::shared_ptr<const TileRulesRuntime> tileRulesPublish(TileRulesPoolState& pool, const std::string& key, std::shared_ptr<TileRulesRuntime> runtime, bool cache){
        runtime->generation = ++pool.generationCounter;
        std::shared_ptr<const TileRulesRuntime> shared = std::move(runtime);
        if (cache){
            pool.entries[key] = shared;
            pool.failed.erase(key);
            pool.errors.erase(key);
            pool.revision++;
        }
        return shared;
    }

}

std::string TileRulesPool::pathOf(const AssetRef& ref){
    std::string found;
    if (!ref.guid.isNull() && AssetMap::findPath(ref.guid, found) && !found.empty())
        return found;
    return ref.path;
}

std::shared_ptr<const TileRulesRuntime> TileRulesPool::find(const std::string& path){
    const std::string key = SpriteSheetPool::getKey(path);
    TileRulesPoolState& pool = tileRulesPoolState();
    std::lock_guard<std::mutex> lock(pool.mutex);
    auto it = pool.entries.find(key);
    return it == pool.entries.end() ? nullptr : it->second;
}

std::shared_ptr<const TileRulesRuntime> TileRulesPool::get(const AssetRef& ref){
    return get(pathOf(ref));
}

std::shared_ptr<const TileRulesRuntime> TileRulesPool::get(const std::string& path){
    if (path.empty())
        return nullptr;
    const std::string key = SpriteSheetPool::getKey(path);
    TileRulesPoolState& pool = tileRulesPoolState();
    uint64_t epoch = 0, clearEpoch = 0;
    {
        std::lock_guard<std::mutex> lock(pool.mutex);
        auto it = pool.entries.find(key);
        if (it != pool.entries.end())
            return it->second;
        epoch = pool.epochs[key];
        clearEpoch = pool.clearEpoch;
        auto failed = pool.failed.find(key);
        if (failed != pool.failed.end() && failed->second == epoch)
            return nullptr;
    }

    std::vector<std::string> warnings;
    std::string error;
    std::shared_ptr<const TileRulesData> data = tileRulesLoadFile(path, warnings, error);
    std::shared_ptr<TileRulesRuntime> runtime;
    if (data){
        runtime = tileRulesResolve(path, data);
        runtime->warnings.insert(runtime->warnings.begin(), warnings.begin(), warnings.end());
    }

    std::lock_guard<std::mutex> lock(pool.mutex);
    const bool current = pool.epochs[key] == epoch && pool.clearEpoch == clearEpoch;
    if (!runtime){
        if (current){
            if (!pool.failed.count(key))
                Log::warn("Tile Rules %s: %s", path.c_str(), error.c_str());
            pool.failed[key] = epoch;
            pool.errors[key] = error;
        }
        return nullptr;
    }
    // two threads can load one file at once: the first one published wins
    if (current){
        auto it = pool.entries.find(key);
        if (it != pool.entries.end())
            return it->second;
    }
    return tileRulesPublish(pool, key, std::move(runtime), current);
}

std::shared_ptr<const TileRulesRuntime> TileRulesPool::resolve(const std::string& path, std::shared_ptr<const TileRulesData> data){
    if (!data)
        return nullptr;
    std::shared_ptr<TileRulesRuntime> runtime = tileRulesResolve(path, std::move(data));
    TileRulesPoolState& pool = tileRulesPoolState();
    std::lock_guard<std::mutex> lock(pool.mutex);
    return tileRulesPublish(pool, std::string(), std::move(runtime), false);
}

void TileRulesPool::set(const std::string& path, std::shared_ptr<const TileRulesData> data){
    if (path.empty() || !data)
        return;
    const std::string key = SpriteSheetPool::getKey(path);
    std::shared_ptr<TileRulesRuntime> runtime = tileRulesResolve(path, std::move(data));
    TileRulesPoolState& pool = tileRulesPoolState();
    std::lock_guard<std::mutex> lock(pool.mutex);
    // a load already running reads the file this write replaced
    pool.epochs[key]++;
    tileRulesPublish(pool, key, std::move(runtime), true);
}

void TileRulesPool::invalidate(const std::string& path){
    const std::string key = SpriteSheetPool::getKey(path);
    TileRulesPoolState& pool = tileRulesPoolState();
    std::lock_guard<std::mutex> lock(pool.mutex);
    pool.entries.erase(key);
    pool.failed.erase(key);
    pool.errors.erase(key);
    pool.epochs[key]++;
    pool.revision++;
}

void TileRulesPool::clear(){
    TileRulesPoolState& pool = tileRulesPoolState();
    std::lock_guard<std::mutex> lock(pool.mutex);
    pool.entries.clear();
    pool.failed.clear();
    pool.errors.clear();
    pool.clearEpoch++;
    pool.revision++;
}

uint64_t TileRulesPool::revision(){
    TileRulesPoolState& pool = tileRulesPoolState();
    std::lock_guard<std::mutex> lock(pool.mutex);
    return pool.revision;
}

std::string TileRulesPool::lastError(const std::string& path){
    const std::string key = SpriteSheetPool::getKey(path);
    TileRulesPoolState& pool = tileRulesPoolState();
    std::lock_guard<std::mutex> lock(pool.mutex);
    auto it = pool.errors.find(key);
    return it == pool.errors.end() ? std::string() : it->second;
}
