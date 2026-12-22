// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#pragma once

// A prefab's placement block (docs/specs/S106-level-design.md R49, §6.3; editor/project/PREFABS.md
// "Placement block"): what the Tile Palette's Objects tab and the place operation need to put the
// prefab on a Grid. Editor-only data of the prefab asset: the file's optional top-level
// `placement:` key, next to the header. A file without it is a prefab no palette lists, and nothing
// else about it changes (no prefab version bump). A variant without one uses its base's
// (tilemap/ObjectPlacement.h, placementOf).

#include "component/ObjectLayerComponent.h"
#include "math/Vector4.h"

#include "yaml-cpp/yaml.h"

#include <cstdint>
#include <optional>
#include <string>

namespace jasperengine::editor {

    // R51: what placing one past maxPerLevel does
    enum class PlacementLimit { MoveExisting, Prevent };

    struct PrefabPlacement {
        // the object's frame in the editor when it has no sprite (sRGB)
        Vector4 color = Vector4(0.36f, 0.62f, 0.95f, 1.0f);
        // overrides the Object Layer's snap; unset: the layer's
        std::optional<ObjectSnap> snap;
        // 0: no limit
        int32_t maxPerLevel = 0;
        PlacementLimit limit = PlacementLimit::MoveExisting;
        // R52: an entity reference property each new instance is assigned to on the one placed before
        std::string chain;

        bool operator==(const PrefabPlacement& other) const {
            return color == other.color && snap == other.snap && maxPerLevel == other.maxPerLevel && limit == other.limit &&
                   chain == other.chain;
        }
        bool operator!=(const PrefabPlacement& other) const { return !(*this == other); }
    };

    namespace prefabplacement {

        // the file's key, and the names its fields are written with (§6.3)
        constexpr const char* KEY = "placement";
        const char* snapName(ObjectSnap snap);
        bool snapFromName(const std::string& name, ObjectSnap& out);
        const char* limitName(PlacementLimit limit);
        bool limitFromName(const std::string& name, PlacementLimit& out);

        // {color, snap?, maxPerLevel, limit, chain?}: every field written but an unset snap and an
        // empty chain, so the block reads back as it was
        YAML::Node encode(const PrefabPlacement& placement);
        // a map with any subset of the keys (omitted ones take the defaults); false for a node that
        // is no map. A value of the wrong shape keeps its default
        bool decode(const YAML::Node& node, PrefabPlacement& out);
        // the block of a prefab file's root node; none when the file has no `placement` map
        std::optional<PrefabPlacement> fromFile(const YAML::Node& root);

    }

}
