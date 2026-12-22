// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#ifndef TILEMAP_TILE_VALUE_TABLE_H
#define TILEMAP_TILE_VALUE_TABLE_H

// A Values layer's value table as a cooked scene carries it (docs/specs/S106-level-design.md
// R138): the numbers, names, colours, groups, collision kinds and navigation areas of the Tile
// Rules asset's values, so a player's colliders, NavGrids and Lua value names work without the
// .tilerules. The editor never fills it on a scene's own component: the cook writes it into the
// cooked copy (`cooked` set), so an empty table that was cooked is told from no table.

#include "tilemap/TileRules.h"

#include <string_view>
#include <vector>

namespace jasperengine{

    struct TileValueTable{
        std::vector<TileValueDef> values;
        // written by the cook step: the table is the asset's (it may be empty)
        bool cooked = false;

        bool isSet() const { return cooked || !values.empty(); }
        const TileValueDef* find(int value) const {
            for (const TileValueDef& def : values){
                if (def.value == value)
                    return &def;
            }
            return nullptr;
        }
        // a value's number by name; 0 when none
        int findByName(std::string_view name) const {
            for (const TileValueDef& def : values){
                if (def.name == name)
                    return def.value;
            }
            return 0;
        }
        static TileValueTable of(const TileRulesData& data){
            TileValueTable table;
            table.values = data.values;
            table.cooked = true;
            return table;
        }
        bool operator==(const TileValueTable& o) const { return cooked == o.cooked && values == o.values; }
        bool operator!=(const TileValueTable& o) const { return !(*this == o); }
    };

}

#endif // TILEMAP_TILE_VALUE_TABLE_H
