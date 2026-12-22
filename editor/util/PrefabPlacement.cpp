// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "util/PrefabPlacement.h"

using namespace jasperengine;
using namespace jasperengine::editor;

const char* editor::prefabplacement::snapName(ObjectSnap snap) {
    switch (snap) {
        case ObjectSnap::CellCenter: return "cellcenter";
        case ObjectSnap::CellBottom: return "cellbottom";
        case ObjectSnap::CellCorner: return "cellcorner";
        case ObjectSnap::None: return "none";
    }
    return "cellcenter";
}

bool editor::prefabplacement::snapFromName(const std::string& name, ObjectSnap& out) {
    for (ObjectSnap snap : {ObjectSnap::CellCenter, ObjectSnap::CellBottom, ObjectSnap::CellCorner, ObjectSnap::None}) {
        if (name == snapName(snap)) {
            out = snap;
            return true;
        }
    }
    return false;
}

const char* editor::prefabplacement::limitName(PlacementLimit limit) {
    return limit == PlacementLimit::Prevent ? "prevent" : "moveexisting";
}

bool editor::prefabplacement::limitFromName(const std::string& name, PlacementLimit& out) {
    if (name == "moveexisting") {
        out = PlacementLimit::MoveExisting;
        return true;
    }
    if (name == "prevent") {
        out = PlacementLimit::Prevent;
        return true;
    }
    return false;
}

YAML::Node editor::prefabplacement::encode(const PrefabPlacement& placement) {
    YAML::Node node(YAML::NodeType::Map);
    YAML::Node color(YAML::NodeType::Sequence);
    color.SetStyle(YAML::EmitterStyle::Flow);
    for (float channel : {placement.color.x, placement.color.y, placement.color.z, placement.color.w}) color.push_back(channel);
    node["color"] = color;
    if (placement.snap) node["snap"] = snapName(*placement.snap);
    node["maxPerLevel"] = placement.maxPerLevel;
    node["limit"] = limitName(placement.limit);
    if (!placement.chain.empty()) node["chain"] = placement.chain;
    return node;
}

bool editor::prefabplacement::decode(const YAML::Node& node, PrefabPlacement& out) {
    if (!node || !node.IsMap()) return false;
    out = PrefabPlacement();
    const YAML::Node color = node["color"];
    if (color && color.IsSequence() && color.size() >= 3) {
        float channels[4] = {out.color.x, out.color.y, out.color.z, 1.0f};
        bool ok = true;
        for (size_t i = 0; i < color.size() && i < 4; i++) ok = ok && YAML::convert<float>::decode(color[i], channels[i]);
        if (ok) out.color = Vector4(channels[0], channels[1], channels[2], channels[3]);
    }
    std::string text;
    ObjectSnap snap = ObjectSnap::CellCenter;
    if (node["snap"] && YAML::convert<std::string>::decode(node["snap"], text) && snapFromName(text, snap)) out.snap = snap;
    int32_t maxPerLevel = 0;
    if (node["maxPerLevel"] && YAML::convert<int32_t>::decode(node["maxPerLevel"], maxPerLevel) && maxPerLevel >= 0) out.maxPerLevel = maxPerLevel;
    PlacementLimit limit = PlacementLimit::MoveExisting;
    if (node["limit"] && YAML::convert<std::string>::decode(node["limit"], text) && limitFromName(text, limit)) out.limit = limit;
    if (node["chain"] && YAML::convert<std::string>::decode(node["chain"], text)) out.chain = text;
    return true;
}

std::optional<PrefabPlacement> editor::prefabplacement::fromFile(const YAML::Node& root) {
    if (!root || !root.IsMap()) return std::nullopt;
    PrefabPlacement placement;
    if (!decode(root[KEY], placement)) return std::nullopt;
    return placement;
}
