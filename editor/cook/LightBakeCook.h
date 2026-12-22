// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// A scene's .lightbake in the editor and in a build (docs/specs/S105-baked-dynamic-lighting.md R29,
// R86): the editor's writer (zstd at a fixed level, so the same bake gives the same bytes on every
// machine), and the cook. A .lightbake ships only while a shipped scene references it; it ships in
// the player form (no hashes, no statistics), the same file on every target, and without the
// entries of the lights that are not BAKED as the build runs, so a game draws them as the editor
// does: as Realtime lights (R13).

#include "ecs/Entity.h"
#include "lighting/BakedLightingData.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace jasperengine {
    class Scene;
}

namespace jasperengine::editor::cook {

    bool isLightBakeFile(const std::filesystem::path& path);

    // The editor's bakedlighting::PayloadCompressor
    bool compressLightBakePayload(std::span<const uint8_t> raw, std::vector<uint8_t>& packed);

    // R29: a bake as the editor keeps it (the editor form, compressed, written atomically and left
    // untouched when unchanged)
    bool writeLightBake(const std::filesystem::path& file, const BakedLightingData& data, std::string& error);

    // R86's hook: the lights of `scene` that are Mixed but not BAKED right now (stale, overflowed,
    // not baked), by entity. The editor's staleness sets it; without one only the cook's own check
    // runs (a light ships with data while it is a Mixed point or spot light)
    using UnbakedLightsFn = std::function<std::set<Entity>(const Scene& scene)>;
    void setUnbakedLightsProvider(UnbakedLightsFn provider);

    // One shipped scene, and the .lightbake its reference resolves to (assets-relative; "" none)
    struct LightBakeScene {
        std::string name;
        const Scene* scene = nullptr;
        std::string lightBake;
    };

    // What the build does with one .lightbake that a shipped scene references
    struct LightBakeShipment {
        std::vector<std::string> scenes;        // the shipped scenes referencing it
        std::set<Entity> baked;                 // the lights that ship with their data (in every one of them)
        std::map<Entity, std::string> names;    // a light's GameObject, for the build report
    };

    // By assets-relative path: a .lightbake not in it ships not at all (R86)
    std::map<std::string, LightBakeShipment> planLightBakes(const std::vector<LightBakeScene>& scenes);

    // The player form of `source` at `destination`, without the lights `shipment` does not keep;
    // `withoutData` gets those (the build report lists them)
    bool cookLightBake(std::span<const uint8_t> source, const LightBakeShipment& shipment, std::vector<uint8_t>& out,
                       std::vector<Entity>& withoutData, std::string& error);
    bool cookLightBakeFile(const std::filesystem::path& source, const std::filesystem::path& destination, const LightBakeShipment& shipment,
                           std::vector<Entity>& withoutData, std::string& error);

}
