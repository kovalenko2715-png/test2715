// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "ShaderWarmup.h"

#include "Engine.h"
#include "Log.h"
#include "io/AtomicFile.h"
#include "io/File.h"
#include "io/FileData.h"
#include "pool/ShaderPool.h"
#include "render/ShaderRender.h"
#include "render/SystemRender.h"

#include "json.hpp"

#include <algorithm>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <tuple>
#include <utility>

using namespace jasperengine;
using json = nlohmann::json;

namespace {

    constexpr int WARMUP_VERSION = 1;
    // variants a replay requests per frame (each may start a load or a compile)
    constexpr size_t REQUESTS_PER_FRAME = 8;

    struct WarmShader {
        std::string key;        // the storage key's text (no session id)
        std::string custom;     // a fork's or library shader's name, "" for built-in
    };

    struct WarmPipeline {
        size_t shader = 0;
        std::string family;     // "gl" or "modern": the backend family it was recorded on
        std::string desc;       // SokolPipelineRecord's JSON, as dumped (compared as text)
    };

    enum class ReplayState : uint8_t { Waiting, Requested, Ready, Failed };

    struct State {
        std::vector<WarmShader> shaders;
        std::vector<WarmPipeline> pipelines;
        std::map<std::pair<std::string, std::string>, size_t> shaderIndex;
        std::set<std::pair<size_t, std::string>> pipelineSet;
        size_t skipped = 0;

        // recording: what the recorder queued (any thread)
        bool recording = false;
        std::mutex queueMutex;
        std::vector<std::pair<uint32_t, std::string>> queued;

        // replay
        bool active = false;
        std::vector<ShaderKey> keys;
        std::vector<bool> keyValid;
        std::vector<ReplayState> shaderStates;
        std::vector<uint8_t> pipelineDone;          // 0 waiting, 1 held, 2 settled
        std::vector<std::vector<uint32_t>> held;
        size_t ready = 0;
        bool logged = false;
    };

    State& state(){
        static State s;
        return s;
    }

    const char* currentFamily(){
        return Engine::isOpenGL() ? "gl" : "modern";
    }

    size_t addShader(State& s, const std::string& key, const std::string& custom){
        const auto id = std::make_pair(key, custom);
        auto it = s.shaderIndex.find(id);
        if (it != s.shaderIndex.end())
            return it->second;
        s.shaders.push_back(WarmShader{key, custom});
        s.shaderIndex[id] = s.shaders.size() - 1;
        return s.shaders.size() - 1;
    }

    bool addPipeline(State& s, size_t shader, const std::string& family, const std::string& desc){
        if (!s.pipelineSet.insert(std::make_pair(shader, family + "|" + desc)).second)
            return false;
        s.pipelines.push_back(WarmPipeline{shader, family, desc});
        return true;
    }

    // the key of an entry in this session: its fork registered again
    bool sessionKey(const WarmShader& entry, ShaderKey& key){
        if (!ShaderPool::parseShaderKeyText(entry.key, key))
            return false;
        key.customId = entry.custom.empty() ? 0 : ShaderPool::registerCustomShader(entry.custom);
        return true;
    }

    // A G-buffer pipeline recorded before the SSR G-buffer took its fourth attachment (the
    // occlusion), or while that one was R8 (before it held the normal's fine bits, RGBA8): the
    // desc the engine asks for now, its other colours as recorded
    void upgradeGBufferDesc(json& desc){
        if (!desc.contains("color_count") || !desc["color_count"].is_number_integer())
            return;
        json& colors = desc["colors"];
        if (!colors.is_array())
            return;
        if (desc["color_count"].get<int>() == 4){
            for (json& color : colors){
                if (color.is_object() && color.value("slot", -1) == 3 && color.value("format", std::string()) == "r8")
                    color["format"] = "rgba8";
            }
            return;
        }
        if (desc["color_count"].get<int>() != 3)
            return;
        json occlusion;
        for (const json& color : colors){
            if (color.is_object() && color.value("slot", -1) == 2)
                occlusion = color;
        }
        if (!occlusion.is_object())
            return;
        occlusion["slot"] = 3;
        occlusion["format"] = "rgba8";
        // after the attachments in use (the list keeps them in slot order)
        json upgraded = json::array();
        bool placed = false;
        for (const json& color : colors){
            if (!placed && color.is_object() && color.value("slot", -1) >= 3){
                upgraded.push_back(occlusion);
                placed = true;
            }
            if (!(color.is_object() && color.value("slot", -1) == 3))
                upgraded.push_back(color);
        }
        if (!placed)
            upgraded.push_back(occlusion);
        colors = upgraded;
        desc["color_count"] = 4;
    }

    // a list's entries added to s (true), or why the text is not a list
    bool readInto(State& s, const std::string& text, std::string* error){
        const json root = json::parse(text, nullptr, false);
        if (root.is_discarded() || !root.is_object()){
            if (error) *error = "not a JSON object";
            return false;
        }
        const json version = root.value("version", json());
        if (!version.is_number_integer() || version.get<int>() != WARMUP_VERSION){
            if (error) *error = "unsupported version (this engine reads version " + std::to_string(WARMUP_VERSION) + ")";
            return false;
        }
        const json shaders = root.value("shaders", json::array());
        const json pipelines = root.value("pipelines", json::array());
        if (!shaders.is_array() || !pipelines.is_array()){
            if (error) *error = "shaders and pipelines must be arrays";
            return false;
        }
        // the indices of this text's shaders in s, and which are G-buffer variants
        std::vector<long long> remap;
        std::vector<bool> gbuffer;
        for (const json& entry : shaders){
            ShaderKey key;
            if (!entry.is_object() || !entry.contains("key") || !entry["key"].is_string() ||
                    !ShaderPool::parseShaderKeyText(entry["key"].get<std::string>(), key) ||
                    (entry.contains("custom") && !entry["custom"].is_string())){
                s.skipped++;
                remap.push_back(-1);
                gbuffer.push_back(false);
                continue;
            }
            remap.push_back((long long)addShader(s, entry["key"].get<std::string>(), entry.value("custom", std::string())));
            gbuffer.push_back(key.type == (uint16_t)ShaderType::GBUFFER);
        }
        for (const json& entry : pipelines){
            if (!entry.is_object() || !entry.contains("shader") || !entry["shader"].is_number_unsigned() ||
                    !entry.contains("desc") || !entry["desc"].is_object()){
                s.skipped++;
                continue;
            }
            const size_t index = entry["shader"].get<size_t>();
            if (index >= remap.size() || remap[index] < 0){
                s.skipped++;
                continue;
            }
            const std::string family = entry.value("family", std::string(currentFamily()));
            json desc = entry["desc"];
            if (gbuffer[index])
                upgradeGBufferDesc(desc);
            addPipeline(s, (size_t)remap[index], family == "gl" ? "gl" : "modern", desc.dump());
        }
        return true;
    }

    // shaders by key (numerically: the hex text without leading zeros, shorter first) and custom name
    bool shaderBefore(const WarmShader& a, const WarmShader& b){
        if (a.key.size() != b.key.size())
            return a.key.size() < b.key.size();
        if (a.key != b.key)
            return a.key < b.key;
        return a.custom < b.custom;
    }

    std::string writeList(const State& s, const std::vector<bool>* keepShader){
        json root;
        root["version"] = WARMUP_VERSION;
        root["engine"] = "jasperengine";
        // sorted, so a list that gained nothing writes the same bytes whatever order its entries
        // were found in (a committed ShaderWarmup.json changes only with a new entry)
        std::vector<size_t> order;
        for (size_t i = 0; i < s.shaders.size(); i++){
            if (!keepShader || (*keepShader)[i])
                order.push_back(i);
        }
        std::sort(order.begin(), order.end(), [&s](size_t a, size_t b){ return shaderBefore(s.shaders[a], s.shaders[b]); });
        json shaders = json::array();
        std::vector<long long> remap(s.shaders.size(), -1);
        for (size_t index : order){
            remap[index] = (long long)shaders.size();
            shaders.push_back(json{{"key", s.shaders[index].key}, {"custom", s.shaders[index].custom}});
        }
        std::vector<std::tuple<long long, std::string, std::string>> kept;
        for (const WarmPipeline& p : s.pipelines){
            if (remap[p.shader] >= 0)
                kept.emplace_back(remap[p.shader], p.family, p.desc);
        }
        std::sort(kept.begin(), kept.end());
        json pipelines = json::array();
        for (const auto& [shader, family, desc] : kept)
            pipelines.push_back(json{{"shader", shader}, {"family", family}, {"desc", json::parse(desc)}});
        root["shaders"] = shaders;
        root["pipelines"] = pipelines;
        return root.dump(1);
    }

    void releaseHeld(State& s){
        for (std::vector<uint32_t>& pipelines : s.held){
            for (uint32_t pipeline : pipelines)
                SystemRender::releaseWarmPipeline(pipeline);
            pipelines.clear();
        }
    }

    void resolveRecorded(State& s){
        std::vector<std::pair<uint32_t, std::string>> queued;
        {
            std::lock_guard<std::mutex> lock(s.queueMutex);
            queued.swap(s.queued);
        }
        for (const auto& [shaderId, record] : queued){
            ShaderKey key;
            // a pipeline of a shader that is not the pool's (the engine's own passes made apart)
            if (!ShaderPool::findKeyOfHandle(shaderId, key))
                continue;
            const std::string custom = ShaderPool::getCustomShaderName(key.customId);
            const size_t index = addShader(s, ShaderPool::getShaderKeyText(ShaderPool::getStorageKey(key)), custom);
            addPipeline(s, index, currentFamily(), json::parse(record).dump());
        }
    }

    void replayStep(State& s){
        // what the list gained since the replay began (a recording merged) joins it
        while (s.keys.size() < s.shaders.size()){
            ShaderKey key;
            const bool valid = sessionKey(s.shaders[s.keys.size()], key);
            s.keys.push_back(key);
            s.keyValid.push_back(valid);
            s.shaderStates.push_back(valid ? ReplayState::Waiting : ReplayState::Failed);
        }
        while (s.pipelineDone.size() < s.pipelines.size()){
            s.pipelineDone.push_back(0);
            s.held.emplace_back();
        }

        size_t requests = 0;
        for (size_t i = 0; i < s.keys.size(); i++){
            ReplayState& st = s.shaderStates[i];
            if (st == ReplayState::Ready || st == ReplayState::Failed)
                continue;
            if (st == ReplayState::Waiting){
                if (requests >= REQUESTS_PER_FRAME)
                    continue;
                requests++;
                st = ReplayState::Requested;
            }
            const ShaderKey key = s.keys[i];
            if (ShaderPool::warmUp(key)){
                st = ReplayState::Ready;
            }else if (ShaderPool::getShaderState(key) == ResourceLoadState::Failed){
                st = ReplayState::Failed;
            }
        }

        for (size_t p = 0; p < s.pipelines.size(); p++){
            if (s.pipelineDone[p] == 2)
                continue;
            const WarmPipeline& entry = s.pipelines[p];
            const ReplayState shader = s.shaderStates[entry.shader];
            if (shader == ReplayState::Failed){
                s.pipelineDone[p] = 2;
                continue;
            }
            if (shader != ReplayState::Ready)
                continue;
            if (s.pipelineDone[p] == 0){
                const ShaderKey key = s.keys[entry.shader];
                std::shared_ptr<ShaderRender> render = ShaderPool::get(ShaderPool::getShaderTypeFromKey(key),
                    ShaderPool::getPropertiesFromKey(key), ShaderPool::getCustomIdFromKey(key));
                std::string error;
                if (!SystemRender::warmPipeline(render.get(), entry.desc, entry.family != currentFamily(), s.held[p], &error)){
                    Log::warn("Shader warm-up: a pipeline of %s is skipped: %s", s.shaders[entry.shader].key.c_str(), error.c_str());
                    s.skipped++;
                    s.pipelineDone[p] = 2;
                    continue;
                }
                s.pipelineDone[p] = 1;
            }
            bool settled = true;
            for (uint32_t pipeline : s.held[p])
                settled = settled && SystemRender::isPipelineSettled(pipeline);
            if (settled)
                s.pipelineDone[p] = 2;
        }

        size_t ready = 0;
        for (ReplayState st : s.shaderStates)
            ready += (st == ReplayState::Ready || st == ReplayState::Failed) ? 1 : 0;
        for (uint8_t done : s.pipelineDone)
            ready += done == 2 ? 1 : 0;
        s.ready = ready;
        if (!s.logged && ready == s.shaderStates.size() + s.pipelineDone.size()){
            s.logged = true;
            // a failed variant, and the pipelines it took with it, settled but are not warm
            size_t failed = 0;
            std::string names;
            for (size_t i = 0; i < s.shaderStates.size(); i++){
                if (s.shaderStates[i] != ReplayState::Failed)
                    continue;
                failed++;
                const ShaderKey key = s.keys[i];
                names += (names.empty() ? "" : ", ") + ShaderPool::getShaderStr(ShaderPool::getShaderTypeFromKey(key),
                    ShaderPool::getPropertiesFromKey(key), ShaderPool::getCustomIdFromKey(key));
            }
            for (const WarmPipeline& entry : s.pipelines)
                failed += s.shaderStates[entry.shader] == ReplayState::Failed ? 1 : 0;
            if (failed == 0)
                Log::print("[gpu] warm-up done %zu/%zu", ready, ready);
            else
                Log::warn("[gpu] warm-up done %zu/%zu, %zu failed: %s", ready - failed, ready, failed, names.c_str());
        }
    }

}

bool ShaderWarmup::loadFromString(const std::string& text, std::string* error){
    State& s = state();
    end();
    State fresh;
    if (!readInto(fresh, text, error))
        return false;
    s.shaders = std::move(fresh.shaders);
    s.pipelines = std::move(fresh.pipelines);
    s.shaderIndex = std::move(fresh.shaderIndex);
    s.pipelineSet = std::move(fresh.pipelineSet);
    s.skipped = fresh.skipped;
    return true;
}

bool ShaderWarmup::load(const std::string& path, std::string* error){
    // through File: shader:// is inside the package on Android and the web
    File file;
    if (file.open(path.c_str()) != FileErrors::FILEDATA_OK){
        if (error) *error = "cannot read " + path;
        return false;
    }
    const std::string text = file.readString();
    if (!loadFromString(text, error)){
        Log::warn("Shader warm-up list %s ignored: %s", path.c_str(), error ? error->c_str() : "");
        return false;
    }
    return true;
}

std::string ShaderWarmup::saveToString(){
    return writeList(state(), nullptr);
}

bool ShaderWarmup::save(const std::string& path, std::string* error){
    const io::WriteResult result = io::writeFileAtomic(FileData::getSystemPath(path), saveToString() + "\n");
    if (!result.ok()){
        if (error) *error = result.message;
        return false;
    }
    return true;
}

bool ShaderWarmup::mergeFromString(const std::string& text, std::string* error){
    return readInto(state(), text, error);
}

size_t ShaderWarmup::addShaderKeys(const std::vector<ShaderKey>& keys){
    State& s = state();
    size_t added = 0;
    for (ShaderKey key : keys){
        const ShaderKey normalized = ShaderPool::normalizeKey(key);
        const std::string custom = ShaderPool::getCustomShaderName(normalized.customId);
        // a fork this session has no name for would be listed as the built-in shader
        if (normalized.customId != 0 && custom.empty())
            continue;
        const size_t before = s.shaders.size();
        addShader(s, ShaderPool::getShaderKeyText(ShaderPool::getStorageKey(normalized)), custom);
        added += s.shaders.size() - before;
    }
    return added;
}

void ShaderWarmup::clear(){
    State& s = state();
    end();
    s.shaders.clear();
    s.pipelines.clear();
    s.shaderIndex.clear();
    s.pipelineSet.clear();
    s.skipped = 0;
}

size_t ShaderWarmup::getShaderCount(){
    return state().shaders.size();
}

size_t ShaderWarmup::getPipelineCount(){
    return state().pipelines.size();
}

size_t ShaderWarmup::getSkippedCount(){
    return state().skipped;
}

std::vector<ShaderKey> ShaderWarmup::getShaderKeys(){
    std::vector<ShaderKey> keys;
    for (const WarmShader& entry : state().shaders){
        ShaderKey key;
        if (sessionKey(entry, key))
            keys.push_back(key);
    }
    return keys;
}

bool ShaderWarmup::readShaderKeys(const std::string& text, std::vector<ShaderKey>& keys, std::string* error){
    State list;
    if (!readInto(list, text, error))
        return false;
    for (const WarmShader& entry : list.shaders){
        ShaderKey key;
        if (sessionKey(entry, key))
            keys.push_back(key);
    }
    return true;
}

bool ShaderWarmup::filterString(const std::string& text, const std::vector<ShaderKey>& keep, std::string& out, std::string* error){
    State list;
    if (!readInto(list, text, error))
        return false;
    std::set<ShaderKey> kept(keep.begin(), keep.end());
    std::vector<bool> keepShader(list.shaders.size(), false);
    for (size_t i = 0; i < list.shaders.size(); i++){
        ShaderKey key;
        keepShader[i] = sessionKey(list.shaders[i], key) && kept.count(ShaderPool::normalizeKey(key)) > 0;
    }
    out = writeList(list, &keepShader);
    return true;
}

void ShaderWarmup::startRecording(){
    State& s = state();
    if (s.recording)
        return;
    s.recording = true;
    SystemRender::setPipelineRecorder([](uint32_t shaderId, const std::string& record){
        State& st = state();
        std::lock_guard<std::mutex> lock(st.queueMutex);
        st.queued.emplace_back(shaderId, record);
    });
}

void ShaderWarmup::stopRecording(){
    State& s = state();
    if (!s.recording)
        return;
    SystemRender::setPipelineRecorder(nullptr);
    s.recording = false;
    resolveRecorded(s);
}

bool ShaderWarmup::isRecording(){
    return state().recording;
}

bool ShaderWarmup::beginShipped(){
    std::string error;
    const std::string embedded = ShaderPool::getEmbeddedData("warmup");
    bool loaded = false;
    if (!embedded.empty()){
        loaded = loadFromString(embedded, &error);
        if (!loaded)
            Log::warn("Shader warm-up list (embedded) ignored: %s", error.c_str());
    }else{
        // absent from builds without a recorded list: not an error
        File probe;
        if (probe.open("shader://warmup.json") == FileErrors::FILEDATA_OK){
            probe.close();
            loaded = load("shader://warmup.json", &error);
        }
    }
    if (loaded)
        begin();
    return loaded;
}

void ShaderWarmup::begin(){
    State& s = state();
    end();
    s.active = true;
    s.logged = false;
    s.ready = 0;
    Log::print("[gpu] warm-up of %zu shaders and %zu pipelines", s.shaders.size(), s.pipelines.size());
}

bool ShaderWarmup::isActive(){
    return state().active;
}

bool ShaderWarmup::isDone(){
    const State& s = state();
    return !s.active || s.ready >= s.shaders.size() + s.pipelines.size();
}

float ShaderWarmup::getProgress(){
    const State& s = state();
    const size_t total = s.shaders.size() + s.pipelines.size();
    if (!s.active || total == 0)
        return 1.0f;
    return std::min(1.0f, (float)s.ready / (float)total);
}

size_t ShaderWarmup::getReadyCount(){
    return state().ready;
}

size_t ShaderWarmup::getEntryCount(){
    const State& s = state();
    return s.shaders.size() + s.pipelines.size();
}

void ShaderWarmup::end(){
    State& s = state();
    releaseHeld(s);
    s.active = false;
    s.keys.clear();
    s.keyValid.clear();
    s.shaderStates.clear();
    s.pipelineDone.clear();
    s.held.clear();
    s.ready = 0;
}

void ShaderWarmup::update(){
    State& s = state();
    if (s.recording)
        resolveRecorded(s);
    if (s.active && Engine::isViewLoaded())
        replayStep(s);
}
