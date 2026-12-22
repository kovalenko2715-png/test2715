# Objects on the grid's editor code (docs/specs/S106-level-design.md R48-R54, R96, R112, R119-R121):
# the prefab placement block, the place operation, the placement tool and Objects tab, and the
# edit_tilemap place op and get_tilemap object read-back.

list(APPEND JASPERENGINE_EDITOR_SOURCES
    ${EDITOR_DIR}/util/PrefabPlacement.cpp
    ${EDITOR_DIR}/command/type/PrefabPlacementCmd.cpp
    ${EDITOR_DIR}/tilemap/ObjectPlacement.cpp
    ${EDITOR_DIR}/tilemap/ObjectPlacementTool.cpp
    ${EDITOR_DIR}/mcp/tools/TilemapObjectOps.cpp
)
