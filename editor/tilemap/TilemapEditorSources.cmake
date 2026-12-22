# Grid tilemaps' editor code (docs/specs/S50-grid-tilemap.md): tileset editing, brushes, undo,
# importers, the Tile Palette and the Tileset Editor.

list(APPEND JASPERENGINE_EDITOR_SOURCES
    ${EDITOR_DIR}/tilemap/TilemapPixelArt.cpp
    ${EDITOR_DIR}/tilemap/import/ImportJsonReader.cpp
    ${EDITOR_DIR}/tilemap/import/LdtkImporter.cpp
    ${EDITOR_DIR}/tilemap/import/LdtkLevelDesign.cpp
    ${EDITOR_DIR}/tilemap/import/LdtkRules.cpp
    ${EDITOR_DIR}/tilemap/import/TiledImporter.cpp
    ${EDITOR_DIR}/tilemap/import/TilemapFromAseprite.cpp
    ${EDITOR_DIR}/tilemap/import/TilemapImportApply.cpp
    # S106 M9: the map import's level-design apply, its generated scripts and its dialog
    ${EDITOR_DIR}/tilemap/import/LevelImportApply.cpp
    ${EDITOR_DIR}/tilemap/import/LevelImportScripts.cpp
    ${EDITOR_DIR}/tilemap/import/MapImportDialog.cpp
    ${EDITOR_DIR}/scenetool/SceneTool.cpp
    ${EDITOR_DIR}/tilemap/TilePageTextures.cpp
    ${EDITOR_DIR}/tilemap/CreateTilemap.cpp
    ${EDITOR_DIR}/tilemap/TileLayerList.cpp
    ${EDITOR_DIR}/tilemap/TilePaletteWindow.cpp
    ${EDITOR_DIR}/tilemap/TilesetEditorWindow.cpp
    # S106 R105-R110: the Tile Rules window and its logic
    ${EDITOR_DIR}/tilemap/TileRulesWindow.cpp
    ${EDITOR_DIR}/tilemap/TileRulesWindowLogic.cpp
    ${EDITOR_DIR}/tilemap/TileRulesSceneLink.cpp
    ${EDITOR_DIR}/tilemap/TilemapSceneTools.cpp
    ${EDITOR_DIR}/reload/handlers/Tilesets.cpp
    ${EDITOR_DIR}/tilemap/TilemapBrush.cpp
    ${EDITOR_DIR}/tilemap/TilemapCellsCmd.cpp
    ${EDITOR_DIR}/tilemap/TilemapComposite.cpp
    ${EDITOR_DIR}/tilemap/TilemapConvert.cpp
    ${EDITOR_DIR}/tilemap/TilesetEdit.cpp
    ${EDITOR_DIR}/tilemap/TileRulesRefresh.cpp
    # S106: Tile Rules templates, documents and previews
    ${EDITOR_DIR}/tilemap/TileRuleTemplates.cpp
    ${EDITOR_DIR}/tilemap/TileRulesEdit.cpp
)
