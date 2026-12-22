# Grid tilemaps (docs/specs/S50-grid-tilemap.md): the cell store, layouts, tilesets, terrains,
# chunk building and collider building; Tile Rules (docs/specs/S106-level-design.md): the asset,
# its pool, the solver and the generated-tile store.

set(JASPERENGINE_TILEMAP_SRCS
    core/tilemap/TilemapChunkBuilder.cpp
    core/tilemap/TilemapMeshAccess.cpp
    core/subsystem/TilemapSystem.cpp
    core/tilemap/TerrainSolver.cpp
    core/tilemap/TerrainTemplates.cpp
    core/tilemap/TileAlphaTrace.cpp
    core/tilemap/TileCells.cpp
    core/tilemap/TileEntries.cpp
    core/tilemap/TileRules.cpp
    core/tilemap/TileRulesPool.cpp
    core/tilemap/TileRuleSolver.cpp
    core/tilemap/TileGridLayout.cpp
    core/tilemap/Tileset.cpp
    core/tilemap/TilesetPool.cpp
    core/subsystem/TilemapColliders.cpp
    core/subsystem/TilemapValues.cpp
)
