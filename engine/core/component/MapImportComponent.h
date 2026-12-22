// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#ifndef MAP_IMPORT_COMPONENT_H
#define MAP_IMPORT_COMPONENT_H

#include "Export.h"
#include "asset/AssetRef.h"
#include "ecs/Entity.h"

#include <string>
#include <vector>

namespace jasperengine{

    // baked: the file's auto-layer tiles as baked tiles; rules: its rules as Tile Rules
    enum class MapAutoLayers { Baked, Rules };

    // one item of the source file (an LDtk iid, a Tiled object id) and the GameObject made from it
    struct JASPERENGINE_API MapImportId{
        std::string id;
        Entity entity = NULL_ENTITY;

        bool operator==(const MapImportId& o) const { return id == o.id && entity == o.entity; }
        bool operator!=(const MapImportId& o) const { return !(*this == o); }
    };

    // Map Import (docs/specs/S106-level-design.md D12, R68, R80): on the root GameObject of an
    // import (the Level World, the single Level, the Tiled Grid), where it came from and what each
    // source item became, so a linked re-import matches by source id. The entity of each id is a
    // reference copies and prefabs remap. Inert at run time.
    struct JASPERENGINE_API MapImportComponent{
        // the map file (path and GUID); its GUID is consulted first, so a moved file stays linked
        AssetRef source;
        // a change of the file imports it again; the properties it owns are read-only meanwhile
        bool linked = false;
        MapAutoLayers autoLayers = MapAutoLayers::Baked;
        std::vector<MapImportId> ids;
    };

}

#endif //MAP_IMPORT_COMPONENT_H
