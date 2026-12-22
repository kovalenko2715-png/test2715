// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "LightBakeCook.h"

#include "DocumentFile.h"
#include "Scene.h"
#include "component/LightComponent.h"
#include "io/AtomicFile.h"
#include "texture/TextureEncoders.h"

#include <algorithm>
#include <cctype>
#include <iterator>
#include <mutex>
#include <string_view>

namespace fs = std::filesystem;
using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    // R24: fixed, so the same bake writes the same bytes; low, because a bake writes the file every
    // time it lands (R63's few seconds for a dirty bake)
    constexpr int kLightBakeZstdLevel = 3;

    std::mutex unbakedLightsMutex;
    editor::cook::UnbakedLightsFn unbakedLightsProvider;

    // The lights of a scene that may ship with baked data: Mixed point and spot lights (R10, R13),
    // less those the editor's staleness names
    std::set<Entity> lightsShippingBaked(const Scene& scene) {
        std::set<Entity> baked;
        auto lights = scene.getComponentArray<LightComponent>();
        for (size_t i = 0; i < lights->size(); i++) {
            const LightComponent& light = lights->getComponentFromIndex(i);
            if (light.bakeMode != LightBakeMode::MIXED) continue;
            if (light.type != LightType::POINT && light.type != LightType::SPOT) continue;
            baked.insert(lights->getEntity(i));
        }
        editor::cook::UnbakedLightsFn provider;
        {
            std::lock_guard<std::mutex> lock(unbakedLightsMutex);
            provider = unbakedLightsProvider;
        }
        if (provider) {
            for (Entity entity : provider(scene)) baked.erase(entity);
        }
        return baked;
    }

}

bool editor::cook::isLightBakeFile(const fs::path& path) {
    std::string ext = path.extension().string();
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext == bakedlighting::FILE_EXTENSION;
}

bool editor::cook::compressLightBakePayload(std::span<const uint8_t> raw, std::vector<uint8_t>& packed) {
    return zstdCompress(raw, packed, kLightBakeZstdLevel, nullptr);
}

bool editor::cook::writeLightBake(const fs::path& file, const BakedLightingData& data, std::string& error) {
    return bakedlighting::writeFile(file, data, bakedlighting::FileForm::Editor, &compressLightBakePayload, error);
}

void editor::cook::setUnbakedLightsProvider(UnbakedLightsFn provider) {
    std::lock_guard<std::mutex> lock(unbakedLightsMutex);
    unbakedLightsProvider = std::move(provider);
}

std::map<std::string, editor::cook::LightBakeShipment> editor::cook::planLightBakes(const std::vector<LightBakeScene>& scenes) {
    std::map<std::string, LightBakeShipment> plan;
    for (const LightBakeScene& entry : scenes) {
        if (!entry.scene || entry.lightBake.empty()) continue;
        const std::set<Entity> baked = lightsShippingBaked(*entry.scene);
        const bool first = plan.find(entry.lightBake) == plan.end();
        LightBakeShipment& shipment = plan[entry.lightBake];
        shipment.scenes.push_back(entry.name);
        // two scenes sharing one bake: a light keeps its data only where both say it is baked
        if (first) {
            shipment.baked = baked;
        } else {
            std::set<Entity> both;
            std::set_intersection(shipment.baked.begin(), shipment.baked.end(), baked.begin(), baked.end(), std::inserter(both, both.end()));
            shipment.baked = std::move(both);
        }
        auto lights = entry.scene->getComponentArray<LightComponent>();
        for (size_t i = 0; i < lights->size(); i++) {
            shipment.names.emplace(lights->getEntity(i), entry.scene->getEntityName(lights->getEntity(i)));
        }
    }
    return plan;
}

bool editor::cook::cookLightBake(std::span<const uint8_t> source, const LightBakeShipment& shipment, std::vector<uint8_t>& out,
                                 std::vector<Entity>& withoutData, std::string& error) {
    BakedLightingData data;
    if (!bakedlighting::decode(source, data, error)) return false;
    std::set<Entity> drop;
    for (const BakedLight& light : data.lights) {
        if (!shipment.baked.count(light.entity)) drop.insert(light.entity);
    }
    withoutData = bakedlighting::dropLights(data, drop);
    return bakedlighting::encode(data, bakedlighting::FileForm::Player, &compressLightBakePayload, out, error);
}

bool editor::cook::cookLightBakeFile(const fs::path& source, const fs::path& destination, const LightBakeShipment& shipment,
                                     std::vector<Entity>& withoutData, std::string& error) {
    std::string text;
    if (!DocumentFiles::readBytes(source, text)) {
        error = "cannot read the file";
        return false;
    }
    std::vector<uint8_t> cooked;
    if (!cookLightBake(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(text.data()), text.size()), shipment, cooked, withoutData, error)) {
        return false;
    }
    io::AtomicWriteOptions write;
    write.skipIfUnchanged = true;       // a re-export keeps the build cache's file time
    write.durability = io::Durability::Cache;
    const io::WriteResult written = io::writeFileAtomic(destination, std::string_view(reinterpret_cast<const char*>(cooked.data()), cooked.size()), write);
    if (!written.ok()) {
        error = io::describeWriteError(written);
        return false;
    }
    return true;
}
