# Values and Tile Rules in the editor (docs/specs/S106-level-design.md R94, R96, R104, R111, R119,
# R121, D11): the value brushes, the values overlay, a Rule layer's solve inputs, the tilemap made
# from a Tile Rules asset, the Tilemap Layer Inspector's Tile Rules rows, and edit_tilemap's values op
# with get_tilemap's values and generated tiles.

list(APPEND JASPERENGINE_EDITOR_SOURCES
    ${EDITOR_DIR}/tilemap/ValueBrush.cpp
    ${EDITOR_DIR}/tilemap/ValueOverlay.cpp
    ${EDITOR_DIR}/tilemap/RuleLayerContext.cpp
    ${EDITOR_DIR}/tilemap/RuleTilemapCreate.cpp
    ${EDITOR_DIR}/window/InspectorTilemapRules.cpp
    ${EDITOR_DIR}/mcp/tools/TilemapValueOps.cpp
)
