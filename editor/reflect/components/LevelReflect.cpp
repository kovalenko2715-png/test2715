// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Levels (docs/specs/S106-level-design.md R48, R55, R56, R60, D12, §6.3): the Level, Level World,
// Object Layer and Map Import components on the generic codec. Field order is the YAML key order.
// A scene without them is unchanged (R133): new components, no version bump.

#include "reflect/Components.h"

#include "component/LevelComponent.h"
#include "component/LevelWorldComponent.h"
#include "component/MapImportComponent.h"
#include "component/ObjectLayerComponent.h"

namespace jasperengine::editor::reflect {

namespace enums {

    namespace {
        constexpr int levelValue(LevelLayout v) { return static_cast<int>(v); }
        constexpr int levelValue(LevelStreaming v) { return static_cast<int>(v); }
        constexpr int levelValue(ObjectSnap v) { return static_cast<int>(v); }
        constexpr int levelValue(MapAutoLayers v) { return static_cast<int>(v); }

        constexpr EnumItem kLevelLayoutItems[] = {
            {levelValue(LevelLayout::Free), "free", "Free", "LevelLayout::Free"},
            {levelValue(LevelLayout::Grid), "grid", "Grid", "LevelLayout::Grid"},
            {levelValue(LevelLayout::Horizontal), "horizontal", "Horizontal", "LevelLayout::Horizontal"},
            {levelValue(LevelLayout::Vertical), "vertical", "Vertical", "LevelLayout::Vertical"},
        };
        constexpr EnumItem kLevelStreamingItems[] = {
            {levelValue(LevelStreaming::Off), "off", "Off", "LevelStreaming::Off"},
            {levelValue(LevelStreaming::Neighbours), "neighbours", "Neighbours", "LevelStreaming::Neighbours"},
        };
        constexpr EnumItem kObjectSnapItems[] = {
            {levelValue(ObjectSnap::CellCenter), "cellcenter", "Cell Center", "ObjectSnap::CellCenter"},
            {levelValue(ObjectSnap::CellBottom), "cellbottom", "Cell Bottom", "ObjectSnap::CellBottom"},
            {levelValue(ObjectSnap::CellCorner), "cellcorner", "Cell Corner", "ObjectSnap::CellCorner"},
            {levelValue(ObjectSnap::None), "none", "None", "ObjectSnap::None"},
        };
        constexpr EnumItem kMapAutoLayersItems[] = {
            {levelValue(MapAutoLayers::Baked), "baked", "Baked", "MapAutoLayers::Baked"},
            {levelValue(MapAutoLayers::Rules), "rules", "Rules", "MapAutoLayers::Rules"},
        };
    }

    const EnumDesc kLevelLayout{"LevelLayout", kLevelLayoutItems, levelValue(LevelLayout::Free)};
    const EnumDesc kLevelStreaming{"LevelStreaming", kLevelStreamingItems, levelValue(LevelStreaming::Off)};
    const EnumDesc kObjectSnap{"ObjectSnap", kObjectSnapItems, levelValue(ObjectSnap::CellCenter)};
    const EnumDesc kMapAutoLayers{"MapAutoLayers", kMapAutoLayersItems, levelValue(MapAutoLayers::Baked)};

}

namespace {

    constexpr FieldDesc kMapImportIdFields[] = {
        JE_FIELD(MapImportId, id, .tooltip = "The item's id in the map file (an LDtk iid, a Tiled object id)."),
        JE_FIELD(MapImportId, entity, .ops = &ops::Entity, .label = "GameObject", .tooltip = "What the import made of it."),
    };

}

JE_REFLECT_STRUCT_TRAITS(MapImportId, kMapImportIdStruct);
const StructDesc kMapImportIdStruct = JE_STRUCT_DESC(MapImportId, "MapImportId", kMapImportIdFields);

namespace {

    bool levelWorldIsGrid(const void* owner) {
        return static_cast<const LevelWorldComponent*>(owner)->layout == LevelLayout::Grid;
    }

    bool levelWorldIsLinear(const void* owner) {
        const LevelLayout layout = static_cast<const LevelWorldComponent*>(owner)->layout;
        return layout == LevelLayout::Horizontal || layout == LevelLayout::Vertical;
    }

    bool levelWorldStreams(const void* owner) {
        return static_cast<const LevelWorldComponent*>(owner)->streaming == LevelStreaming::Neighbours;
    }

    constexpr FieldDesc kLevelFields[] = {
        JE_FIELD(LevelComponent, size, .min = 0.0f,
                 .tooltip = "Width and height in world units: the rectangle runs right and up from this GameObject's position."),
        JE_FIELD(LevelComponent, depth,
                 .tooltip = "Levels at other depths may share a rectangle; neighbours are found at the same depth."),
        JE_FIELD(LevelComponent, color, .flags = ColorSRGB, .tooltip = "Its frame in the Scene view."),
    };

    constexpr FieldDesc kLevelWorldFields[] = {
        JE_FIELD(LevelWorldComponent, layout, .enumDesc = &enums::kLevelLayout,
                 .tooltip = "Free: anywhere. Grid: positions and sizes in whole cells. Horizontal / Vertical: one after the other in Hierarchy order."),
        JE_FIELD(LevelWorldComponent, cellSize, .min = 0.0f, .label = "Cell Size", .tooltip = "Grid: the step positions and sizes snap to.",
                 .visibleIf = &levelWorldIsGrid),
        JE_FIELD(LevelWorldComponent, spacing, .min = 0.0f, .tooltip = "Horizontal / Vertical: the gap between consecutive Levels.",
                 .visibleIf = &levelWorldIsLinear),
        JE_FIELD(LevelWorldComponent, streaming, .enumDesc = &enums::kLevelStreaming,
                 .tooltip = "Neighbours: in Play, only the Levels around the focuses stay active. Off: every Level stays as saved."),
        JE_FIELD(LevelWorldComponent, neighbourSteps, .flags = Clamped, .min = 0.0f, .max = 64.0f, .label = "Neighbour Steps",
                 .tooltip = "How many side or corner steps from a focus's Level stay active.", .visibleIf = &levelWorldStreams),
        JE_FIELD(LevelWorldComponent, focus, .flags = ListWhole | ListElements,
                 .tooltip = "The GameObjects whose Levels stay active; none: the main camera.", .elementOps = &ops::Entity),
        JE_FIELD(LevelWorldComponent, confineCamera, .label = "Confine Camera",
                 .tooltip = "Entering a Level sets the bounds of the main camera's Camera Follow to its rectangle."),
    };

    constexpr FieldDesc kObjectLayerFields[] = {
        JE_FIELD(ObjectLayerComponent, snap, .enumDesc = &enums::kObjectSnap,
                 .tooltip = "Where a placed object sits in its cell: its centre, the middle of its bottom edge, its corner, or where it was dropped."),
    };

    constexpr FieldDesc kMapImportFields[] = {
        JE_FIELD(MapImportComponent, source, .flags = OmitIfDefault, .asset = AssetKind::MapSource,
                 .tooltip = "The Tiled or LDtk file it was imported from."),
        JE_FIELD(MapImportComponent, linked,
                 .tooltip = "A change of the file imports it again; what the file owns is read-only meanwhile."),
        JE_FIELD(MapImportComponent, autoLayers, .enumDesc = &enums::kMapAutoLayers, .label = "Auto Layers",
                 .tooltip = "Baked: the file's auto-layer tiles as they are. Rules: its rules as Tile Rules."),
        JE_FIELD(MapImportComponent, ids, .flags = ListWhole | ReadOnly | NoMcpWrite, .label = "Imported Items",
                 .tooltip = "What each item of the file became, matched by id on a re-import."),
    };

}

const ComponentDesc kLevelDesc{
    .type = ComponentType::LevelComponent, .cppName = "LevelComponent", .key = "level",
    .displayName = "Level", .icon = ICON_FA_SQUARE_FULL,
    .body = JE_STRUCT_DESC(LevelComponent, "LevelComponent", kLevelFields),
    .hasEnabled = false, .structural = false, JE_COMPONENT_ACCESS(LevelComponent),
};

const ComponentDesc kLevelWorldDesc{
    .type = ComponentType::LevelWorldComponent, .cppName = "LevelWorldComponent", .key = "levelworld",
    .displayName = "Level World", .icon = ICON_FA_MAP,
    .body = JE_STRUCT_DESC(LevelWorldComponent, "LevelWorldComponent", kLevelWorldFields),
    .hasEnabled = false, .structural = false, JE_COMPONENT_ACCESS(LevelWorldComponent),
};

const ComponentDesc kObjectLayerDesc{
    .type = ComponentType::ObjectLayerComponent, .cppName = "ObjectLayerComponent", .key = "objectlayer",
    .displayName = "Object Layer", .icon = ICON_FA_OBJECT_GROUP,
    .body = JE_STRUCT_DESC(ObjectLayerComponent, "ObjectLayerComponent", kObjectLayerFields),
    .hasEnabled = false, .structural = false, JE_COMPONENT_ACCESS(ObjectLayerComponent),
};

const ComponentDesc kMapImportDesc{
    .type = ComponentType::MapImportComponent, .cppName = "MapImportComponent", .key = "mapimport",
    .displayName = "Map Import", .icon = ICON_FA_FILE_IMPORT,
    .body = JE_STRUCT_DESC(MapImportComponent, "MapImportComponent", kMapImportFields),
    .hasEnabled = false, .structural = false, JE_COMPONENT_ACCESS(MapImportComponent),
};

}
